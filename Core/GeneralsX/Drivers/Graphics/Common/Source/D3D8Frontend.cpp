/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

////////////////////////////////////////////////////////////////////////////////
//
//  D3D8Frontend.cpp
//  Shared Direct3D 8 COM, state machine, FVF/VS transform, and resource frontend
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Extracted from WebGPUD3D8 over IGfxBackend
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "GraphicsDriver/GraphicsDriver.h"

#include "GraphicsDriver/Common/D3D8FormatUtils.h"
#include "GraphicsDriver/Common/D3D8ShaderIR.h"
#include "GraphicsDriver/Common/D3D8VertexLayout.h"
#include "GeneralsX/Diagnostics/PerfStats.h"

#include <d3d8.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{
namespace
{

#ifdef _WIN32
using D3D8Bool = BOOL;
#else
using D3D8Bool = WINBOOL;
#endif

constexpr uint32_t kTextureStageCount = 8u;
constexpr uint32_t kTextureStateCount = 32u;
constexpr size_t kStandardTransformCount = 7u;
constexpr size_t kFixedLightCount = 8u;
constexpr size_t kFvfLayoutCacheSize = 16u;
constexpr size_t kUpVertexMinBytes = 256u * 1024u;
constexpr size_t kUpIndexMinBytes = 64u * 1024u;

int standardTransformSlot(DWORD state)
{
	switch (state)
	{
		case D3DTS_WORLD:      return 0;
		case D3DTS_VIEW:       return 1;
		case D3DTS_PROJECTION: return 2;
		case D3DTS_TEXTURE0:   return 3;
		case D3DTS_TEXTURE1:   return 4;
		case D3DTS_TEXTURE2:   return 5;
		case D3DTS_TEXTURE3:   return 6;
		default:               return -1;
	}
}

constexpr uint32_t kVuDirtyWorld = 1u << 0;
constexpr uint32_t kVuDirtyView = 1u << 1;
constexpr uint32_t kVuDirtyProj = 1u << 2;
constexpr uint32_t kVuDirtyTex = 1u << 3;
constexpr uint32_t kVuDirtyViewport = 1u << 4;
constexpr uint32_t kVuDirtyMaterial = 1u << 5;
constexpr uint32_t kVuDirtyLights = 1u << 6;
constexpr uint32_t kVuDirtyClipPlanes = 1u << 7;
constexpr uint32_t kVuDirtyRenderState = 1u << 8;
constexpr uint32_t kVuDirtyAll = 0x1ffu;

uint32_t vertexUniformDirtyBitForRenderState(D3DRENDERSTATETYPE state)
{
	switch (state)
	{
		case D3DRS_AMBIENT:
			return kVuDirtyMaterial;
		case D3DRS_CLIPPLANEENABLE:
			return kVuDirtyClipPlanes;
		case D3DRS_LIGHTING:
		case D3DRS_COLORVERTEX:
		case D3DRS_NORMALIZENORMALS:
		case D3DRS_SPECULARENABLE:
		case D3DRS_DIFFUSEMATERIALSOURCE:
		case D3DRS_AMBIENTMATERIALSOURCE:
		case D3DRS_EMISSIVEMATERIALSOURCE:
		case D3DRS_SPECULARMATERIALSOURCE:
		case D3DRS_FOGENABLE:
		case D3DRS_FOGVERTEXMODE:
		case D3DRS_RANGEFOGENABLE:
		case D3DRS_FOGSTART:
		case D3DRS_FOGEND:
		case D3DRS_FOGDENSITY:
		case D3DRS_LOCALVIEWER:
			return kVuDirtyRenderState;
		default:
			return 0u;
	}
}

template<typename T>
HRESULT returnComObject(T *object, T **output)
{
	if (!output)
	{
		return D3DERR_INVALIDCALL;
	}
	*output = object;
	if (object)
	{
		object->AddRef();
	}
	return D3D_OK;
}

D3DMATRIX makeIdentityMatrix()
{
	D3DMATRIX matrix = {};
	matrix.m[0][0] = 1.0f;
	matrix.m[1][1] = 1.0f;
	matrix.m[2][2] = 1.0f;
	matrix.m[3][3] = 1.0f;
	return matrix;
}

D3DMATRIX multiplyMatrices(const D3DMATRIX &a, const D3DMATRIX &b)
{
	D3DMATRIX result = {};
	for (int row = 0; row < 4; ++row)
	{
		for (int column = 0; column < 4; ++column)
		{
			for (int index = 0; index < 4; ++index)
			{
				result.m[row][column] += a.m[row][index] * b.m[index][column];
			}
		}
	}
	return result;
}

void copyMatrix(const D3DMATRIX &src, float dst[16])
{
	std::memcpy(dst, &src.m[0][0], sizeof(float) * 16);
}

RHI::GfxBufferUpdateMode mapBufferUpdateMode(DWORD lockFlags)
{
	if (lockFlags & D3DLOCK_DISCARD)
	{
		return RHI::GfxBufferUpdateMode::Discard;
	}
	if (lockFlags & D3DLOCK_NOOVERWRITE)
	{
		return RHI::GfxBufferUpdateMode::NoOverwrite;
	}
	return RHI::GfxBufferUpdateMode::Default;
}

RHI::GfxBlendFactor mapBlendFactor(DWORD factor)
{
	switch (factor)
	{
		case D3DBLEND_ZERO:         return RHI::GfxBlendFactor::Zero;
		case D3DBLEND_ONE:          return RHI::GfxBlendFactor::One;
		case D3DBLEND_SRCCOLOR:     return RHI::GfxBlendFactor::SrcColor;
		case D3DBLEND_INVSRCCOLOR:  return RHI::GfxBlendFactor::InvSrcColor;
		case D3DBLEND_SRCALPHA:     return RHI::GfxBlendFactor::SrcAlpha;
		case D3DBLEND_INVSRCALPHA:  return RHI::GfxBlendFactor::InvSrcAlpha;
		case D3DBLEND_DESTALPHA:    return RHI::GfxBlendFactor::DstAlpha;
		case D3DBLEND_INVDESTALPHA: return RHI::GfxBlendFactor::InvDstAlpha;
		case D3DBLEND_DESTCOLOR:    return RHI::GfxBlendFactor::DstColor;
		case D3DBLEND_INVDESTCOLOR: return RHI::GfxBlendFactor::InvDstColor;
		default:                    return RHI::GfxBlendFactor::One;
	}
}

RHI::GfxCompareFunc mapCompareFunc(DWORD function)
{
	switch (function)
	{
		case D3DCMP_NEVER:        return RHI::GfxCompareFunc::Never;
		case D3DCMP_LESS:         return RHI::GfxCompareFunc::Less;
		case D3DCMP_EQUAL:        return RHI::GfxCompareFunc::Equal;
		case D3DCMP_LESSEQUAL:    return RHI::GfxCompareFunc::LessEqual;
		case D3DCMP_GREATER:      return RHI::GfxCompareFunc::Greater;
		case D3DCMP_NOTEQUAL:     return RHI::GfxCompareFunc::NotEqual;
		case D3DCMP_GREATEREQUAL: return RHI::GfxCompareFunc::GreaterEqual;
		default:                  return RHI::GfxCompareFunc::Always;
	}
}

RHI::GfxStencilOp mapStencilOp(DWORD operation)
{
	switch (operation)
	{
		case D3DSTENCILOP_ZERO:    return RHI::GfxStencilOp::Zero;
		case D3DSTENCILOP_REPLACE: return RHI::GfxStencilOp::Replace;
		case D3DSTENCILOP_INCRSAT: return RHI::GfxStencilOp::IncrSat;
		case D3DSTENCILOP_DECRSAT: return RHI::GfxStencilOp::DecrSat;
		case D3DSTENCILOP_INVERT:  return RHI::GfxStencilOp::Invert;
		case D3DSTENCILOP_INCR:    return RHI::GfxStencilOp::IncrWrap;
		case D3DSTENCILOP_DECR:    return RHI::GfxStencilOp::DecrWrap;
		default:                   return RHI::GfxStencilOp::Keep;
	}
}

RHI::GfxAddressMode mapAddressMode(DWORD address)
{
	switch (address)
	{
		case D3DTADDRESS_MIRROR:     return RHI::GfxAddressMode::Mirror;
		case D3DTADDRESS_BORDER:     return RHI::GfxAddressMode::Border;
		case D3DTADDRESS_CLAMP:
		case D3DTADDRESS_MIRRORONCE: return RHI::GfxAddressMode::Clamp;
		default:                     return RHI::GfxAddressMode::Wrap;
	}
}

RHI::GfxBlendOp mapBlendOp(DWORD op)
{
	switch (op)
	{
		case D3DBLENDOP_SUBTRACT:    return RHI::GfxBlendOp::Subtract;
		case D3DBLENDOP_REVSUBTRACT: return RHI::GfxBlendOp::RevSubtract;
		case D3DBLENDOP_MIN:         return RHI::GfxBlendOp::Min;
		case D3DBLENDOP_MAX:         return RHI::GfxBlendOp::Max;
		default:                     return RHI::GfxBlendOp::Add;
	}
}

RHI::GfxFillMode mapFillMode(DWORD mode)
{
	switch (mode)
	{
		case D3DFILL_WIREFRAME: return RHI::GfxFillMode::Wireframe;
		case D3DFILL_POINT:     return RHI::GfxFillMode::Point;
		default:                return RHI::GfxFillMode::Solid;
	}
}

uint32_t computePixelShaderDwordCount(const DWORD *function)
{
	if (!function || function[0] < D3DPS_VERSION(1, 0) || function[0] > D3DPS_VERSION(1, 4))
	{
		return 0u;
	}
	constexpr uint32_t kMaxTokens = 4096u;
	constexpr DWORD kParamBit = 0x80000000u;
	constexpr DWORD kOpComment = 0xFFFEu;
	constexpr DWORD kOpDef = 81u;
	for (uint32_t i = 1u; i < kMaxTokens;)
	{
		const DWORD token = function[i++];
		if (token == 0x0000FFFFu)
		{
			return i;
		}
		if ((token & kParamBit) != 0u)
		{
			continue;
		}
		const DWORD op = token & 0x0000FFFFu;
		uint32_t extra = 0u;
		if (op == kOpComment)
		{
			extra = (token >> 16) & 0x7FFFu;
		}
		else if (op == kOpDef)
		{
			extra = 5u;
		}
		if (i + extra > kMaxTokens)
		{
			return 0u;
		}
		i += extra;
	}
	return 0u;
}

RHI::GfxFilterMode mapFilterMode(DWORD filter)
{
	return (filter == D3DTEXF_LINEAR || filter == D3DTEXF_ANISOTROPIC)
		? RHI::GfxFilterMode::Linear
		: RHI::GfxFilterMode::Nearest;
}

class D3D8Direct3D;
class D3D8Device;
class D3D8Texture;

class D3D8VertexBuffer final : public IDirect3DVertexBuffer8
{
public:
	D3D8VertexBuffer(D3D8Device *device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool);
	~D3D8VertexBuffer();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **output) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8 **device) override;
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void *, DWORD, DWORD) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return D3DERR_NOTFOUND; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return D3DERR_NOTFOUND; }
	DWORD STDMETHODCALLTYPE SetPriority(DWORD priority) override { return std::exchange(m_priority, priority); }
	DWORD STDMETHODCALLTYPE GetPriority() override { return m_priority; }
	void STDMETHODCALLTYPE PreLoad() override {}
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_VERTEXBUFFER; }
	HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT size, BYTE **data, DWORD flags) override;
	HRESULT STDMETHODCALLTYPE Unlock() override;
	HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC *desc) override;

	const uint8_t *data() const { return m_data.data(); }
	bool hasCpuMirror() const { return !m_data.empty(); }
	UINT size() const { return m_size; }
	DWORD fvf() const { return m_fvf; }
	RHI::BufferHandle ensureGpuBuffer();

private:
	void ensureCpuMirror()
	{
		if (m_data.empty() && m_size > 0u)
		{
			m_data.resize(m_size);
		}
	}

	ULONG m_refs = 1;
	D3D8Device *m_device;
	std::vector<uint8_t> m_data;
	UINT m_size = 0;
	DWORD m_usage;
	DWORD m_fvf;
	D3DPOOL m_pool;
	DWORD m_priority = 0;
	RHI::BufferHandle m_gpuBuffer = RHI::kInvalidBuffer;
	bool m_locked = false;
	bool m_directMapped = false;
	UINT m_lockOffset = 0;
	UINT m_lockSize = 0;
	DWORD m_lockFlags = 0;
};

class D3D8IndexBuffer final : public IDirect3DIndexBuffer8
{
public:
	D3D8IndexBuffer(D3D8Device *device, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool);
	~D3D8IndexBuffer();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **output) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8 **device) override;
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void *, DWORD, DWORD) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return D3DERR_NOTFOUND; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return D3DERR_NOTFOUND; }
	DWORD STDMETHODCALLTYPE SetPriority(DWORD priority) override { return std::exchange(m_priority, priority); }
	DWORD STDMETHODCALLTYPE GetPriority() override { return m_priority; }
	void STDMETHODCALLTYPE PreLoad() override {}
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_INDEXBUFFER; }
	HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT size, BYTE **data, DWORD flags) override;
	HRESULT STDMETHODCALLTYPE Unlock() override;
	HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC *desc) override;

	const uint8_t *data() const { return m_data.data(); }
	bool hasCpuMirror() const { return !m_data.empty(); }
	UINT size() const { return m_size; }
	D3DFORMAT format() const { return m_format; }
	RHI::BufferHandle ensureGpuBuffer();

private:
	void ensureCpuMirror()
	{
		if (m_data.empty() && m_size > 0u)
		{
			m_data.resize(m_size);
		}
	}

	ULONG m_refs = 1;
	D3D8Device *m_device;
	std::vector<uint8_t> m_data;
	UINT m_size = 0;
	DWORD m_usage;
	D3DFORMAT m_format;
	D3DPOOL m_pool;
	DWORD m_priority = 0;
	RHI::BufferHandle m_gpuBuffer = RHI::kInvalidBuffer;
	bool m_locked = false;
	bool m_directMapped = false;
	UINT m_lockOffset = 0;
	UINT m_lockSize = 0;
	DWORD m_lockFlags = 0;
};

struct TextureLevel
{
	UINT width = 0;
	UINT height = 0;
	UINT pitch = 0;
	std::vector<uint8_t> data;
};

class D3D8Surface final : public IDirect3DSurface8
{
public:
	D3D8Surface(D3D8Device *device, UINT width, UINT height, D3DFORMAT format, DWORD usage, D3DPOOL pool, bool retainDevice = true, D3DMULTISAMPLE_TYPE multiSample = D3DMULTISAMPLE_NONE);
	D3D8Surface(D3D8Texture *texture, UINT level);
	~D3D8Surface();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **output) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8 **device) override;
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void *, DWORD, DWORD) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return D3DERR_NOTFOUND; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return D3DERR_NOTFOUND; }
	HRESULT STDMETHODCALLTYPE GetContainer(REFIID, void **container) override;
	HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC *desc) override;
	HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT *lockedRect, const RECT *rect, DWORD flags) override;
	HRESULT STDMETHODCALLTYPE UnlockRect() override;

	TextureLevel &level();
	const TextureLevel &level() const;
	D3DFORMAT format() const { return m_format; }
	UINT width() const { return level().width; }
	UINT height() const { return level().height; }
	DWORD usage() const { return m_usage; }
	D3DPOOL pool() const { return m_pool; }
	D3D8Texture *parentTexture() const { return m_texture; }
	UINT textureLevel() const { return m_level; }
	bool hasGpuResource() const;
	RHI::TextureHandle ensureRenderHandle(uint32_t &outMipLevel);
	RHI::TextureHandle resolveGpuHandleForCopy(const D3D8Surface *backBuffer, uint32_t &outMipLevel);
	void releaseGpuResource();
	void detachDevice() { m_device = nullptr; m_retainsDevice = false; }
	void markDirty();
	void markCleanGpuOnly();

private:
	ULONG m_refs = 1;
	D3D8Device *m_device = nullptr;
	D3D8Texture *m_texture = nullptr;
	UINT m_level = 0;
	D3DFORMAT m_format;
	DWORD m_usage;
	D3DPOOL m_pool;
	D3DMULTISAMPLE_TYPE m_multiSampleType = D3DMULTISAMPLE_NONE;
	TextureLevel m_storage;
	bool m_retainsDevice = true;
	RHI::TextureHandle m_gpuTexture = RHI::kInvalidTexture;
};

class D3D8Texture final : public IDirect3DTexture8
{
public:
	D3D8Texture(D3D8Device *device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool);
	~D3D8Texture();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **output) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8 **device) override;
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void *, DWORD, DWORD) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return D3DERR_NOTFOUND; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return D3DERR_NOTFOUND; }
	DWORD STDMETHODCALLTYPE SetPriority(DWORD priority) override { return std::exchange(m_priority, priority); }
	DWORD STDMETHODCALLTYPE GetPriority() override { return m_priority; }
	void STDMETHODCALLTYPE PreLoad() override;
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_TEXTURE; }
	DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override { return std::exchange(m_lod, lod); }
	DWORD STDMETHODCALLTYPE GetLOD() override { return m_lod; }
	DWORD STDMETHODCALLTYPE GetLevelCount() override { return static_cast<DWORD>(m_levels.size()); }
	HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC *desc) override;
	HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level, IDirect3DSurface8 **surface) override;
	HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT *lockedRect, const RECT *rect, DWORD flags) override;
	HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override;
	HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT *) override { markDirty(); return D3D_OK; }

	TextureLevel &level(UINT index) { return m_levels[index]; }
	const TextureLevel &level(UINT index) const { return m_levels[index]; }
	D3DFORMAT format() const { return m_format; }
	DWORD usage() const { return m_usage; }
	D3DPOOL pool() const { return m_pool; }
	bool isDepthStencil() const
	{
		return (m_usage & D3DUSAGE_DEPTHSTENCIL) != 0 || isDepthStencilFormat(m_format);
	}
	bool hasGpuHandle() const { return m_gpuHandle != RHI::kInvalidTexture; }
	bool isQueuedForPrePassUpload() const { return m_queuedForPrePassUpload; }
	void setQueuedForPrePassUpload(bool queued) { m_queuedForPrePassUpload = queued; }
	RHI::TextureHandle gpuHandle();
	void copyFrom(const D3D8Texture &source);
	void markDirty();
	void markCleanGpuOnly() { std::fill(m_dirtyLevels.begin(), m_dirtyLevels.end(), 0u); }
	bool upload();

private:

	ULONG m_refs = 1;
	D3D8Device *m_device;
	std::vector<TextureLevel> m_levels;
	std::vector<uint8_t> m_dirtyLevels;
	std::vector<uint8_t> m_lockedReadOnly;
	DWORD m_usage;
	D3DFORMAT m_format;
	D3DPOOL m_pool;
	DWORD m_priority = 0;
	DWORD m_lod = 0;
	RHI::TextureHandle m_gpuHandle = RHI::kInvalidTexture;
	bool m_queuedForPrePassUpload = false;
};

class D3D8Device final : public IDirect3DDevice8
{
public:
	D3D8Device(D3D8Direct3D *parent, RHI::IGfxBackend *backend, const D3DPRESENT_PARAMETERS &parameters);
	~D3D8Device();
	bool initialize();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **output) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override;
	UINT STDMETHODCALLTYPE GetAvailableTextureMem() override;
	HRESULT STDMETHODCALLTYPE ResourceManagerDiscardBytes(DWORD) override { return D3D_OK; }
	HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D8 **direct3D) override;
	HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS8 *caps) override;
	HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE *mode) override;
	HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *parameters) override;
	HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT, UINT, IDirect3DSurface8 *) override { return D3D_OK; }
	void STDMETHODCALLTYPE SetCursorPosition(UINT, UINT, DWORD) override {}
	D3D8Bool STDMETHODCALLTYPE ShowCursor(D3D8Bool show) override { return show; }
	HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS *, IDirect3DSwapChain8 **) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS *parameters) override;
	HRESULT STDMETHODCALLTYPE Present(const RECT *, const RECT *, HWND, const RGNDATA *) override;
	HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface8 **surface) override;
	HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS *status) override;
	void STDMETHODCALLTYPE SetGammaRamp(DWORD, const D3DGAMMARAMP *ramp) override;
	void STDMETHODCALLTYPE GetGammaRamp(D3DGAMMARAMP *ramp) override;
	HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DTexture8 **texture) override;
	HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture8 **) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture8 **) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer8 **buffer) override;
	HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer8 **buffer) override;
	HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE, D3D8Bool, IDirect3DSurface8 **surface) override;
	HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE, IDirect3DSurface8 **surface) override;
	HRESULT STDMETHODCALLTYPE CreateImageSurface(UINT width, UINT height, D3DFORMAT format, IDirect3DSurface8 **surface) override;
	HRESULT STDMETHODCALLTYPE CopyRects(IDirect3DSurface8 *source, const RECT *sourceRects, UINT rectCount, IDirect3DSurface8 *destination, const POINT *destinationPoints) override;
	HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture8 *source, IDirect3DBaseTexture8 *destination) override;
	HRESULT STDMETHODCALLTYPE GetFrontBuffer(IDirect3DSurface8 *destSurface) override;
	HRESULT STDMETHODCALLTYPE SetRenderTarget(IDirect3DSurface8 *renderTarget, IDirect3DSurface8 *depthStencil) override;
	HRESULT STDMETHODCALLTYPE GetRenderTarget(IDirect3DSurface8 **renderTarget) override;
	HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface8 **depthStencil) override;
	HRESULT STDMETHODCALLTYPE BeginScene() override;
	HRESULT STDMETHODCALLTYPE EndScene() override { return D3D_OK; }
	HRESULT STDMETHODCALLTYPE Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) override;
	HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *matrix) override;
	HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix) override;
	HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *matrix) override;
	HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT8 *viewport) override;
	HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT8 *viewport) override;
	HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL8 *material) override;
	HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL8 *material) override;
	HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT8 *light) override;
	HRESULT STDMETHODCALLTYPE GetLight(DWORD index, D3DLIGHT8 *light) override;
	HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, D3D8Bool enable) override;
	HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD index, D3D8Bool *enable) override;
	HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, const float *plane) override;
	HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD index, float *plane) override;
	HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override;
	HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state, DWORD *value) override;
	HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
	HRESULT STDMETHODCALLTYPE EndStateBlock(DWORD *token) override;
	HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD token) override;
	HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD token) override;
	HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD token) override;
	HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE type, DWORD *token) override;
	HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS8 *) override { return D3D_OK; }
	HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS8 *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, IDirect3DBaseTexture8 **texture) override;
	HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirect3DBaseTexture8 *texture) override;
	HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD *value) override;
	HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) override;
	HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD *passes) override { if (passes) *passes = 1; return passes ? D3D_OK : D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetInfo(DWORD, void *, DWORD) override { return S_FALSE; }
	HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT, const PALETTEENTRY *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT, PALETTEENTRY *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE type, UINT startVertex, UINT primitiveCount) override;
	HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, UINT minIndex, UINT vertexCount, UINT startIndex, UINT primitiveCount) override;
	HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT primitiveCount, const void *data, UINT stride) override;
	HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT minVertexIndex, UINT vertexCount, UINT primitiveCount, const void *indexData, D3DFORMAT indexFormat, const void *data, UINT stride) override;
	HRESULT STDMETHODCALLTYPE ProcessVertices(UINT, UINT, UINT, IDirect3DVertexBuffer8 *, DWORD) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD *declaration, const DWORD *function, DWORD *handle, DWORD usage) override;
	HRESULT STDMETHODCALLTYPE SetVertexShader(DWORD handle) override;
	HRESULT STDMETHODCALLTYPE GetVertexShader(DWORD *handle) override { if (handle) *handle = m_vertexShader; return handle ? D3D_OK : D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE DeleteVertexShader(DWORD handle) override;
	HRESULT STDMETHODCALLTYPE SetVertexShaderConstant(DWORD startRegister, const void *data, DWORD count) override;
	HRESULT STDMETHODCALLTYPE GetVertexShaderConstant(DWORD startRegister, void *data, DWORD count) override;
	HRESULT STDMETHODCALLTYPE GetVertexShaderDeclaration(DWORD handle, void *data, DWORD *size) override;
	HRESULT STDMETHODCALLTYPE GetVertexShaderFunction(DWORD handle, void *data, DWORD *size) override;
	HRESULT STDMETHODCALLTYPE SetStreamSource(UINT stream, IDirect3DVertexBuffer8 *buffer, UINT stride) override;
	HRESULT STDMETHODCALLTYPE GetStreamSource(UINT stream, IDirect3DVertexBuffer8 **buffer, UINT *stride) override;
	HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer8 *indices, UINT baseVertexIndex) override;
	HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer8 **indices, UINT *baseVertexIndex) override;
	HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD *function, DWORD *handle) override;
	HRESULT STDMETHODCALLTYPE SetPixelShader(DWORD handle) override;
	HRESULT STDMETHODCALLTYPE GetPixelShader(DWORD *handle) override { if (handle) *handle = m_pixelShader; return handle ? D3D_OK : D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE DeletePixelShader(DWORD handle) override;
	HRESULT STDMETHODCALLTYPE SetPixelShaderConstant(DWORD startRegister, const void *data, DWORD count) override;
	HRESULT STDMETHODCALLTYPE GetPixelShaderConstant(DWORD startRegister, void *data, DWORD count) override;
	HRESULT STDMETHODCALLTYPE GetPixelShaderFunction(DWORD, void *, DWORD *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT, const float *, const D3DRECTPATCH_INFO *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT, const float *, const D3DTRIPATCH_INFO *) override { return D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE DeletePatch(UINT) override { return D3D_OK; }

	RHI::IGfxBackend *backend() const { return m_backend; }
	const RHI::GfxAdapterInfo &adapterInfo() const;
	bool supportsGpuInstancing() const;
	bool drawIndexedInstanced(
		D3DPRIMITIVETYPE type,
		UINT minIndex,
		UINT vertexCount,
		UINT startIndex,
		UINT primitiveCount,
		const RHI::GfxRigidInstanceData *instances,
		UINT instanceCount);
	bool supportsGpuBillboardInstancing() const;
	bool drawBillboardsInstanced(
		const RHI::GfxBillboardInstanceData *instances,
		UINT instanceCount);
	void queueDirtyTexture(D3D8Texture *texture);
	void untrackDirtyTexture(D3D8Texture *texture);
	std::vector<uint8_t> &scratchRgba() { return m_scratchRgba; }

private:
	friend class D3D8Direct3D;

	void flushDirtyTextures();
	RHI::GfxRenderTargetBinding buildRenderTargetBinding() const;
	RHI::GfxViewport buildViewport() const;
	RHI::GfxPipelineState buildPipelineState(D3DPRIMITIVETYPE type, bool preserveStripTopology) const;
	RHI::GfxDrawBindings buildDrawBindings() const;
	RHI::GfxSamplerState buildSamplerState(UINT stage) const;
	const RHI::GfxVertexUniforms &getVertexUniforms() const;
	const RHI::GfxVertexUniforms &getPreTransformedUniforms() const;
	void updateVertexUniforms() const;
	bool canUseGpuFixedFunctionDraw(D3DPRIMITIVETYPE type) const;
	bool uploadUpScratchData(
		RHI::BufferHandle &handle,
		size_t &capacity,
		size_t &offset,
		bool &needsDiscard,
		RHI::GfxBufferType type,
		size_t minCapacity,
		const void *data,
		size_t sizeBytes,
		uint32_t &outOffsetBytes);
	bool lookupFvfLayout(DWORD fvf, UINT stride, RHI::GfxVertexLayout &outLayout) const;
	RHI::BufferHandle ensureFanIndexBuffer(uint32_t primitiveCount);
	void releaseInternalGpuBuffers();
	void resetUpRingState();
	const D3DMATRIX &getTransformRef(DWORD state) const;
	HRESULT tryDrawGpuBuffers(
		D3DPRIMITIVETYPE type,
		UINT stride,
		RHI::BufferHandle vbHandle,
		uint32_t vertexOffsetBytes,
		uint32_t vertexCount,
		RHI::BufferHandle ibHandle,
		RHI::GfxIndexFormat indexFormat,
		uint32_t indexStart,
		uint32_t indexCount,
		int32_t baseVertex,
		bool &outHandled,
		const RHI::GfxRigidInstanceData *instanceData = nullptr,
		uint32_t instanceCount = 1u);
	RHI::GfxSwapchainDesc buildSwapchainDesc(const D3DPRESENT_PARAMETERS &params, HWND window) const;
	HRESULT ensurePass(DWORD clearFlags, D3DCOLOR color, float depth, DWORD stencil, DWORD rectCount = 0, const D3DRECT *rects = nullptr);
	HRESULT draw(D3DPRIMITIVETYPE type, const void *vertexData, UINT vertexCount, UINT stride, const void *indexData, D3DFORMAT indexFormat, UINT indexCount, UINT baseVertex);
	RHI::GfxCanonicalVertex convertVertex(const uint8_t *source, UINT stride) const;
	UINT vertexCountFor(D3DPRIMITIVETYPE type, UINT primitiveCount) const;

	ULONG m_refs = 1;
	D3D8Direct3D *m_parent;
	RHI::IGfxBackend *m_backend;
	D3DPRESENT_PARAMETERS m_parameters;
	D3DDEVICE_CREATION_PARAMETERS m_creation = {};
	D3DVIEWPORT8 m_viewport = {};
	D3DMATERIAL8 m_material = {};
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Fixed arrays for hot D3D8 transforms & lights (0..7)
	std::array<D3DMATRIX, kStandardTransformCount> m_standardTransforms = {};
	std::unordered_map<DWORD, D3DMATRIX> m_extraTransforms;
	std::array<D3DLIGHT8, kFixedLightCount> m_fixedLights = {};
	std::array<bool, kFixedLightCount> m_fixedLightSet = {};
	std::array<D3D8Bool, kFixedLightCount> m_fixedLightEnabled = {};
	std::array<float, kFixedLightCount> m_fixedLightCosHalfTheta = {};
	std::array<float, kFixedLightCount> m_fixedLightCosHalfPhi = {};
	std::unordered_map<DWORD, D3DLIGHT8> m_extraLights;
	std::unordered_map<DWORD, D3D8Bool> m_extraLightEnabled;
	std::array<DWORD, 256> m_renderStates = {};
	std::array<std::array<DWORD, kTextureStateCount>, kTextureStageCount> m_textureStates = {};
	std::array<D3D8Texture *, kTextureStageCount> m_textures = {};
	D3D8VertexBuffer *m_vertexBuffer = nullptr;
	D3D8IndexBuffer *m_indexBuffer = nullptr;
	UINT m_vertexStride = 0;
	UINT m_baseVertex = 0;
	struct StoredVertexShader
	{
		VertexShaderProgram program;
		RHI::VertexShaderHandle backendHandle = RHI::kInvalidVertexShader;
	};
	struct StateBlockData
	{
		std::unordered_map<DWORD, DWORD> renderStates;
		std::unordered_map<DWORD, DWORD> textureStageStates;
		std::unordered_map<DWORD, D3DMATRIX> transforms;
		bool hasMaterial = false;
		D3DMATERIAL8 material = {};
		std::unordered_map<DWORD, D3DLIGHT8> lights;
		std::unordered_map<DWORD, D3D8Bool> lightEnabled;
		bool hasViewport = false;
		D3DVIEWPORT8 viewport = {};
		std::unordered_map<DWORD, std::array<float, 4>> clipPlanes;
		bool hasVertexShader = false;
		DWORD vertexShader = D3DFVF_XYZ;
		bool hasPixelShader = false;
		DWORD pixelShader = 0;
		std::unordered_map<DWORD, std::array<float, 4>> vsConstants;
		std::unordered_map<DWORD, std::array<float, 4>> psConstants;
		std::unordered_map<DWORD, D3D8Texture *> textures;
	};
	DWORD m_vertexShader = D3DFVF_XYZ;
	DWORD m_nextVertexShader = 1;
	std::unordered_map<DWORD, StoredVertexShader> m_vertexShaders;
	std::array<std::array<float, 4>, 96> m_vertexShaderConstants = {};
	bool m_recordingStateBlock = false;
	StateBlockData m_recordedStateBlock;
	DWORD m_nextStateBlock = 1;
	std::unordered_map<DWORD, StateBlockData> m_stateBlocks;
	struct StoredPixelShader
	{
		PixelShaderProgram fixedProgram;
		RHI::PixelShaderHandle backendHandle = RHI::kInvalidPixelShader;
		std::vector<uint32_t> bytecode;
	};
	DWORD m_pixelShader = 0;
	DWORD m_nextPixelShader = 1;
	std::unordered_map<DWORD, StoredPixelShader> m_pixelShaders;
	std::array<std::array<float, 4>, 8> m_pixelShaderConstants = {};
	std::array<std::array<float, 4>, 6> m_clipPlanes = {};
	D3DGAMMARAMP m_gammaRamp = {};
	D3D8Surface *m_backBuffer = nullptr;
	D3D8Surface *m_depthSurface = nullptr;
	D3D8Surface *m_renderTarget = nullptr;
	D3D8Surface *m_depthTarget = nullptr;
	std::vector<RHI::GfxCanonicalVertex> m_scratchVertices;
	std::vector<uint32_t> m_scratchIndices;
	RHI::BufferHandle m_upVertexBuffer = RHI::kInvalidBuffer;
	size_t m_upVertexBufferSize = 0;
	size_t m_upVertexBufferOffset = 0;
	bool m_upVertexNeedsDiscard = true;
	RHI::BufferHandle m_upIndexBuffer = RHI::kInvalidBuffer;
	size_t m_upIndexBufferSize = 0;
	size_t m_upIndexBufferOffset = 0;
	bool m_upIndexNeedsDiscard = true;
	RHI::BufferHandle m_fanIndexBuffer = RHI::kInvalidBuffer;
	uint32_t m_fanIndexPrimCapacity = 0;
	struct FvfLayoutCacheEntry
	{
		bool valid = false;
		DWORD fvf = 0u;
		UINT stride = 0u;
		RHI::GfxVertexLayout layout;
	};
	mutable std::array<FvfLayoutCacheEntry, kFvfLayoutCacheSize> m_fvfLayoutCache = {};
	mutable RHI::GfxVertexUniforms m_cachedVertexUniforms = {};
	mutable RHI::GfxVertexUniforms m_preTransformedUniforms = {};
	mutable RHI::GfxVertexUniforms m_customVsUniforms = {};
	mutable D3DMATRIX m_cachedWorldView = {};
	mutable uint32_t m_vertexUniformDirtyMask = kVuDirtyAll;
	mutable bool m_normalMatrixValid = false;
	mutable bool m_preTransformedUniformsDirty = true;
	mutable uint32_t m_vertexUniformVersion = 1u;
	mutable uint32_t m_combinerVersion = 1u;
	mutable bool m_combinerDirty = true;
	bool m_inRenderPass = false;
	std::vector<D3D8Texture *> m_dirtyTextures;
	std::vector<uint8_t> m_scratchRgba;
	// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Scratch buffer for CPU-premultiplied worldView instance matrices.
	std::vector<RHI::GfxRigidInstanceData> m_stagedInstancedWorldViews;
};

class D3D8Direct3D final : public IDirect3D8
{
public:
	explicit D3D8Direct3D(std::unique_ptr<RHI::IGfxBackend> backend);
	~D3D8Direct3D() = default;
	bool initialize();

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **output) override;
	ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice(void *) override { return D3DERR_INVALIDCALL; }
	UINT STDMETHODCALLTYPE GetAdapterCount() override { return 1; }
	HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT adapter, DWORD, D3DADAPTER_IDENTIFIER8 *identifier) override;
	UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT adapter) override;
	HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT adapter, UINT mode, D3DDISPLAYMODE *displayMode) override;
	HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE *displayMode) override;
	HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3D8Bool) override { return adapter == 0 ? D3D_OK : D3DERR_INVALIDCALL; }
	HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT adapter, D3DDEVTYPE, D3DFORMAT, DWORD usage, D3DRESOURCETYPE type, D3DFORMAT format) override;
	HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(UINT, D3DDEVTYPE, D3DFORMAT, D3D8Bool, D3DMULTISAMPLE_TYPE type) override;
	HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3DFORMAT depthFormat) override;
	HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT adapter, D3DDEVTYPE type, D3DCAPS8 *caps) override;
	HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT) override { return nullptr; }
	HRESULT STDMETHODCALLTYPE CreateDevice(UINT adapter, D3DDEVTYPE type, HWND window, DWORD behavior, D3DPRESENT_PARAMETERS *parameters, IDirect3DDevice8 **device) override;

	const RHI::GfxAdapterInfo &adapterInfo() const { return m_adapterInfo; }

private:
	ULONG m_refs = 1;
	std::unique_ptr<RHI::IGfxBackend> m_backend;
	RHI::GfxAdapterInfo m_adapterInfo;
};

// ============================================================================
// D3D8Device implementation
// ============================================================================

static_assert(sizeof(RigidInstanceMatrix) == sizeof(RHI::GfxRigidInstanceData),
	"RigidInstanceMatrix and GfxRigidInstanceData must match in size");
static_assert(offsetof(RigidInstanceMatrix, row0) == offsetof(RHI::GfxRigidInstanceData, row0) &&
	offsetof(RigidInstanceMatrix, row1) == offsetof(RHI::GfxRigidInstanceData, row1) &&
	offsetof(RigidInstanceMatrix, row2) == offsetof(RHI::GfxRigidInstanceData, row2),
	"RigidInstanceMatrix and GfxRigidInstanceData field offsets must match");

D3D8Device::D3D8Device(D3D8Direct3D *parent, RHI::IGfxBackend *backend, const D3DPRESENT_PARAMETERS &parameters) :
	m_parent(parent),
	m_backend(backend),
	m_parameters(parameters)
{
	m_parent->AddRef();
	const RHI::GfxAdapterInfo &info = m_parent->adapterInfo();
	if (!m_parameters.BackBufferWidth)
	{
		m_parameters.BackBufferWidth = info.defaultDisplayMode.width ? info.defaultDisplayMode.width : 1024U;
	}
	if (!m_parameters.BackBufferHeight)
	{
		m_parameters.BackBufferHeight = info.defaultDisplayMode.height ? info.defaultDisplayMode.height : 768U;
	}
	if (m_parameters.BackBufferFormat == D3DFMT_UNKNOWN)
	{
		m_parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
	}
	m_viewport = { 0, 0, m_parameters.BackBufferWidth, m_parameters.BackBufferHeight, 0.0f, 1.0f };
	m_material.Diffuse = { 1.0f, 1.0f, 1.0f, 1.0f };
	m_material.Ambient = m_material.Diffuse;
	const D3DMATRIX identity = makeIdentityMatrix();
	m_standardTransforms.fill(identity);
	m_renderStates[D3DRS_ZENABLE] = D3DZB_TRUE;
	m_renderStates[D3DRS_ZWRITEENABLE] = TRUE;
	m_renderStates[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
	m_renderStates[D3DRS_CULLMODE] = D3DCULL_CCW;
	m_renderStates[D3DRS_ALPHABLENDENABLE] = FALSE;
	m_renderStates[D3DRS_ALPHATESTENABLE] = FALSE;
	m_renderStates[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
	m_renderStates[D3DRS_SRCBLEND] = D3DBLEND_ONE;
	m_renderStates[D3DRS_COLORWRITEENABLE] = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
		D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA;
	m_renderStates[D3DRS_STENCILENABLE] = FALSE;
	m_renderStates[D3DRS_STENCILFAIL] = D3DSTENCILOP_KEEP;
	m_renderStates[D3DRS_STENCILZFAIL] = D3DSTENCILOP_KEEP;
	m_renderStates[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
	m_renderStates[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
	m_renderStates[D3DRS_STENCILMASK] = 0xffffffff;
	m_renderStates[D3DRS_STENCILWRITEMASK] = 0xffffffff;
	m_renderStates[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
	m_renderStates[D3DRS_TEXTUREFACTOR] = 0xffffffff;
	m_renderStates[D3DRS_LIGHTING] = TRUE;
	m_renderStates[D3DRS_SPECULARENABLE] = FALSE;
	m_renderStates[D3DRS_AMBIENT] = 0;
	m_renderStates[D3DRS_COLORVERTEX] = TRUE;
	m_renderStates[D3DRS_LOCALVIEWER] = TRUE;
	m_renderStates[D3DRS_NORMALIZENORMALS] = FALSE;
	m_renderStates[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
	m_renderStates[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
	m_renderStates[D3DRS_AMBIENTMATERIALSOURCE] = D3DMCS_MATERIAL;
	m_renderStates[D3DRS_EMISSIVEMATERIALSOURCE] = D3DMCS_MATERIAL;
	m_renderStates[D3DRS_FOGENABLE] = FALSE;
	m_renderStates[D3DRS_FOGCOLOR] = 0;
	m_renderStates[D3DRS_FOGSTART] = std::bit_cast<DWORD>(0.0f);
	m_renderStates[D3DRS_FOGEND] = std::bit_cast<DWORD>(1.0f);
	m_renderStates[D3DRS_FOGDENSITY] = std::bit_cast<DWORD>(1.0f);
	m_renderStates[D3DRS_FOGTABLEMODE] = D3DFOG_NONE;
	m_renderStates[D3DRS_FOGVERTEXMODE] = D3DFOG_NONE;
	m_renderStates[D3DRS_RANGEFOGENABLE] = FALSE;
	m_renderStates[D3DRS_FILLMODE] = D3DFILL_SOLID;
	m_renderStates[D3DRS_BLENDOP] = D3DBLENDOP_ADD;
	m_renderStates[D3DRS_ZBIAS] = 0;
	m_renderStates[D3DRS_CLIPPLANEENABLE] = 0;
	for (UINT index = 0; index < 256; ++index)
	{
		const WORD value = static_cast<WORD>(index * 257);
		m_gammaRamp.red[index] = value;
		m_gammaRamp.green[index] = value;
		m_gammaRamp.blue[index] = value;
	}
	for (UINT stageIndex = 0; stageIndex < m_textureStates.size(); ++stageIndex)
	{
		auto &stage = m_textureStates[stageIndex];
		stage[D3DTSS_ADDRESSU] = D3DTADDRESS_WRAP;
		stage[D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
		stage[D3DTSS_MAGFILTER] = D3DTEXF_POINT;
		stage[D3DTSS_MINFILTER] = D3DTEXF_POINT;
		stage[D3DTSS_MIPFILTER] = D3DTEXF_NONE;
		stage[D3DTSS_MAXANISOTROPY] = 1;
		stage[D3DTSS_COLOROP] = stageIndex == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
		stage[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
		stage[D3DTSS_COLORARG2] = D3DTA_DIFFUSE;
		stage[D3DTSS_COLORARG0] = D3DTA_CURRENT;
		stage[D3DTSS_ALPHAOP] = stageIndex == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
		stage[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
		stage[D3DTSS_ALPHAARG2] = D3DTA_DIFFUSE;
		stage[D3DTSS_ALPHAARG0] = D3DTA_CURRENT;
	}
	InstancedDrawHook hook;
	hook.deviceToken = static_cast<IDirect3DDevice8 *>(this);
	hook.supportsGpuInstancing = [](void *token) -> bool {
		return static_cast<D3D8Device *>(static_cast<IDirect3DDevice8 *>(token))->supportsGpuInstancing();
	};
	hook.drawIndexedInstanced = [](
		void *token,
		uint32_t primitiveType,
		uint32_t minVertexIndex,
		uint32_t numVertices,
		uint32_t startIndex,
		uint32_t primCount,
		const RigidInstanceMatrix *instances,
		uint32_t instanceCount) -> bool {
		return static_cast<D3D8Device *>(static_cast<IDirect3DDevice8 *>(token))->drawIndexedInstanced(
			static_cast<D3DPRIMITIVETYPE>(primitiveType),
			minVertexIndex,
			numVertices,
			startIndex,
			primCount,
			reinterpret_cast<const RHI::GfxRigidInstanceData *>(instances),
			instanceCount);
	};
	hook.supportsGpuBillboardInstancing = [](void *token) -> bool {
		return static_cast<D3D8Device *>(static_cast<IDirect3DDevice8 *>(token))->supportsGpuBillboardInstancing();
	};
	hook.drawBillboardsInstanced = [](
		void *token,
		const BillboardInstance *instances,
		uint32_t instanceCount) -> bool {
		return static_cast<D3D8Device *>(static_cast<IDirect3DDevice8 *>(token))->drawBillboardsInstanced(
			reinterpret_cast<const RHI::GfxBillboardInstanceData *>(instances),
			instanceCount);
	};
	registerInstancedDrawHook(hook);

	GpuTimerHook timerHook;
	timerHook.deviceToken = static_cast<IDirect3DDevice8 *>(this);
	timerHook.queryLastGpuFrameTimeNs = [](void *token) -> uint64_t {
		auto *dev = static_cast<D3D8Device *>(static_cast<IDirect3DDevice8 *>(token));
		return dev && dev->backend() ? dev->backend()->queryLastGpuFrameTimeNs() : 0u;
	};
	timerHook.queryLastGpuFrameSample = [](void *token, uint64_t *outSeq) -> uint64_t {
		auto *dev = static_cast<D3D8Device *>(static_cast<IDirect3DDevice8 *>(token));
		return dev && dev->backend() ? dev->backend()->queryLastGpuFrameSample(outSeq) : 0u;
	};
	registerGpuTimerHook(timerHook);
}

D3D8Device::~D3D8Device()
{
	unregisterGpuTimerHook(static_cast<IDirect3DDevice8 *>(this));
	unregisterInstancedDrawHook(static_cast<IDirect3DDevice8 *>(this));
	// Release all held COM resources BEFORE destroying the backend device so
	// every texture/surface releases its TextureHandle while the backend is live.
	for (D3D8Texture *dirtyTex : m_dirtyTextures)
	{
		if (dirtyTex)
		{
			dirtyTex->setQueuedForPrePassUpload(false);
		}
	}
	m_dirtyTextures.clear();
	for (D3D8Texture *texture : m_textures)
	{
		if (texture)
		{
			texture->Release();
		}
	}
	m_textures.fill(nullptr);
	if (m_vertexBuffer)
	{
		m_vertexBuffer->Release();
		m_vertexBuffer = nullptr;
	}
	if (m_indexBuffer)
	{
		m_indexBuffer->Release();
		m_indexBuffer = nullptr;
	}
	if (m_renderTarget)
	{
		m_renderTarget->Release();
		m_renderTarget = nullptr;
	}
	if (m_depthTarget)
	{
		m_depthTarget->Release();
		m_depthTarget = nullptr;
	}
	if (m_backBuffer)
	{
		m_backBuffer->releaseGpuResource();
		m_backBuffer->detachDevice();
		m_backBuffer->Release();
		m_backBuffer = nullptr;
	}
	if (m_depthSurface)
	{
		m_depthSurface->releaseGpuResource();
		m_depthSurface->detachDevice();
		m_depthSurface->Release();
		m_depthSurface = nullptr;
	}
	for (const auto &entry : m_pixelShaders)
	{
		if (entry.second.backendHandle != RHI::kInvalidPixelShader)
		{
			m_backend->destroyPixelShader(entry.second.backendHandle);
		}
	}
	m_pixelShaders.clear();
	for (const auto &entry : m_vertexShaders)
	{
		if (entry.second.backendHandle != RHI::kInvalidVertexShader)
		{
			m_backend->destroyVertexShader(entry.second.backendHandle);
		}
	}
	m_vertexShaders.clear();
	auto releaseSbTextures = [](StateBlockData &sb) {
		for (auto &texEntry : sb.textures)
		{
			if (texEntry.second)
			{
				texEntry.second->Release();
			}
		}
		sb.textures.clear();
	};
	releaseSbTextures(m_recordedStateBlock);
	for (auto &sbEntry : m_stateBlocks)
	{
		releaseSbTextures(sbEntry.second);
	}
	m_stateBlocks.clear();
	releaseInternalGpuBuffers();
	m_backend->destroyDevice();
	m_parent->Release();
}

const RHI::GfxAdapterInfo &D3D8Device::adapterInfo() const
{
	return m_parent->adapterInfo();
}

RHI::GfxSwapchainDesc D3D8Device::buildSwapchainDesc(const D3DPRESENT_PARAMETERS &params, HWND window) const
{
	const RHI::GfxAdapterInfo &info = m_parent->adapterInfo();
	RHI::GfxSwapchainDesc desc;
	desc.nativeWindow = static_cast<void *>(window);
	desc.width = params.BackBufferWidth ? params.BackBufferWidth : (info.defaultDisplayMode.width ? info.defaultDisplayMode.width : 1024U);
	desc.height = params.BackBufferHeight ? params.BackBufferHeight : (info.defaultDisplayMode.height ? info.defaultDisplayMode.height : 768U);
	desc.sampleCount = (params.MultiSampleType == D3DMULTISAMPLE_4_SAMPLES && info.supportsMSAA4x) ? 4U : 1U;
	desc.windowed = params.Windowed != FALSE;
	// GeneralsX @bugfix fbraz3 17/12/2026 Enable VSync by default for D3DPRESENT_INTERVAL_DEFAULT across all RHI backends.
	// Only D3DPRESENT_INTERVAL_IMMEDIATE disables VSync.
	desc.presentInterval = (params.FullScreen_PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE) ? 0U : 1U;
	return desc;
}

bool D3D8Device::initialize()
{
	const RHI::GfxSwapchainDesc swapDesc = buildSwapchainDesc(m_parameters, m_creation.hFocusWindow);
	if (!m_backend->createDevice(swapDesc))
	{
		return false;
	}
	const D3DMULTISAMPLE_TYPE msaaType = swapDesc.sampleCount == 4U ? D3DMULTISAMPLE_4_SAMPLES : D3DMULTISAMPLE_NONE;
	m_backBuffer = new D3D8Surface(this, m_parameters.BackBufferWidth, m_parameters.BackBufferHeight, m_parameters.BackBufferFormat, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT, false, msaaType);
	m_depthSurface = new D3D8Surface(this, m_parameters.BackBufferWidth, m_parameters.BackBufferHeight, m_parameters.AutoDepthStencilFormat, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT, false, msaaType);
	return true;
}

HRESULT D3D8Device::TestCooperativeLevel()
{
	return m_backend->isDeviceLost() ? D3DERR_DEVICENOTRESET : D3D_OK;
}

HRESULT D3D8Device::QueryInterface(REFIID, void **output)
{
	if (!output)
	{
		return E_POINTER;
	}
	*output = this;
	AddRef();
	return S_OK;
}

ULONG D3D8Device::AddRef()
{
	return ++m_refs;
}

ULONG D3D8Device::Release()
{
	const ULONG refs = --m_refs;
	if (!refs)
	{
		delete this;
	}
	return refs;
}

UINT D3D8Device::GetAvailableTextureMem()
{
	return m_parent->adapterInfo().availableTextureMem;
}

HRESULT D3D8Device::GetDirect3D(IDirect3D8 **direct3D)
{
	return returnComObject<IDirect3D8>(m_parent, direct3D);
}

HRESULT D3D8Device::GetDeviceCaps(D3DCAPS8 *caps)
{
	return m_parent->GetDeviceCaps(0, m_creation.DeviceType, caps);
}

HRESULT D3D8Device::GetDisplayMode(D3DDISPLAYMODE *mode)
{
	if (!mode)
	{
		return D3DERR_INVALIDCALL;
	}
	const UINT refresh = m_parent->adapterInfo().defaultDisplayMode.refreshRate;
	mode->Width = m_parameters.BackBufferWidth;
	mode->Height = m_parameters.BackBufferHeight;
	mode->RefreshRate = refresh ? refresh : 60U;
	mode->Format = m_parameters.BackBufferFormat != D3DFMT_UNKNOWN ? m_parameters.BackBufferFormat : D3DFMT_X8R8G8B8;
	return D3D_OK;
}

HRESULT D3D8Device::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *parameters)
{
	if (!parameters)
	{
		return D3DERR_INVALIDCALL;
	}
	*parameters = m_creation;
	return D3D_OK;
}

HRESULT D3D8Device::Reset(D3DPRESENT_PARAMETERS *parameters)
{
	if (!parameters)
	{
		return D3DERR_INVALIDCALL;
	}
	m_backend->endPass();
	m_inRenderPass = false;
	m_parameters = *parameters;
	const RHI::GfxAdapterInfo &info = m_parent->adapterInfo();
	if (!m_parameters.BackBufferWidth)
	{
		m_parameters.BackBufferWidth = info.defaultDisplayMode.width ? info.defaultDisplayMode.width : 1024U;
	}
	if (!m_parameters.BackBufferHeight)
	{
		m_parameters.BackBufferHeight = info.defaultDisplayMode.height ? info.defaultDisplayMode.height : 768U;
	}
	if (m_parameters.BackBufferFormat == D3DFMT_UNKNOWN)
	{
		m_parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
	}
	const bool wasDeviceLost = m_backend->isDeviceLost();
	releaseInternalGpuBuffers();
	const RHI::GfxSwapchainDesc swapDesc = buildSwapchainDesc(m_parameters, m_creation.hFocusWindow);
	if (!m_backend->resetDevice(swapDesc))
	{
		return D3DERR_DEVICELOST;
	}
	if (wasDeviceLost && m_backend->supportsCustomPixelShaders())
	{
		for (auto &entry : m_pixelShaders)
		{
			if (!entry.second.bytecode.empty())
			{
				entry.second.backendHandle = m_backend->createPixelShader(
					entry.second.bytecode.data(),
					static_cast<uint32_t>(entry.second.bytecode.size()));
			}
			else
			{
				entry.second.backendHandle = RHI::kInvalidPixelShader;
			}
		}
	}
	if (wasDeviceLost && m_backend->supportsCustomVertexShaders())
	{
		for (auto &entry : m_vertexShaders)
		{
			const auto &prog = entry.second.program;
			if (!prog.declaration.empty() && !prog.function.empty())
			{
				entry.second.backendHandle = m_backend->createVertexShader(
					reinterpret_cast<const uint32_t *>(prog.declaration.data()),
					static_cast<uint32_t>(prog.declaration.size()),
					reinterpret_cast<const uint32_t *>(prog.function.data()),
					static_cast<uint32_t>(prog.function.size()));
			}
			else
			{
				entry.second.backendHandle = RHI::kInvalidVertexShader;
			}
		}
	}
	if (m_renderTarget)
	{
		m_renderTarget->Release();
		m_renderTarget = nullptr;
	}
	if (m_depthTarget)
	{
		m_depthTarget->Release();
		m_depthTarget = nullptr;
	}
	if (m_backBuffer)
	{
		m_backBuffer->releaseGpuResource();
		m_backBuffer->detachDevice();
		m_backBuffer->Release();
	}
	if (m_depthSurface)
	{
		m_depthSurface->releaseGpuResource();
		m_depthSurface->detachDevice();
		m_depthSurface->Release();
	}
	const D3DMULTISAMPLE_TYPE msaaType = swapDesc.sampleCount == 4U ? D3DMULTISAMPLE_4_SAMPLES : D3DMULTISAMPLE_NONE;
	m_backBuffer = new D3D8Surface(this, m_parameters.BackBufferWidth, m_parameters.BackBufferHeight, m_parameters.BackBufferFormat, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT, false, msaaType);
	m_depthSurface = new D3D8Surface(this, m_parameters.BackBufferWidth, m_parameters.BackBufferHeight, m_parameters.AutoDepthStencilFormat, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT, false, msaaType);
	m_viewport = { 0, 0, m_parameters.BackBufferWidth, m_parameters.BackBufferHeight, 0.0f, 1.0f };
	m_vertexUniformDirtyMask = kVuDirtyAll;
	m_normalMatrixValid = false;
	m_preTransformedUniformsDirty = true;
	m_combinerDirty = true;
	resetUpRingState();
	return D3D_OK;
}

HRESULT D3D8Device::Present(const RECT *, const RECT *, HWND, const RGNDATA *)
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Reset streaming UP ring for next frame (present_ms timed in DX8Wrapper::End_Scene)
	m_inRenderPass = false;
	resetUpRingState();
	return m_backend->present() ? D3D_OK : D3DERR_DEVICELOST;
}

HRESULT D3D8Device::GetBackBuffer(UINT backBuffer, D3DBACKBUFFER_TYPE, IDirect3DSurface8 **surface)
{
	if (backBuffer || !surface)
	{
		return D3DERR_INVALIDCALL;
	}
	return returnComObject<IDirect3DSurface8>(m_backBuffer, surface);
}

HRESULT D3D8Device::GetRasterStatus(D3DRASTER_STATUS *status)
{
	if (!status)
	{
		return D3DERR_INVALIDCALL;
	}
	status->InVBlank = FALSE;
	status->ScanLine = 0;
	return D3D_OK;
}

void D3D8Device::SetGammaRamp(DWORD, const D3DGAMMARAMP *ramp)
{
	if (!ramp)
	{
		return;
	}
	m_gammaRamp = *ramp;
	m_backend->setGammaRamp(m_gammaRamp.red, m_gammaRamp.green, m_gammaRamp.blue);
}

void D3D8Device::GetGammaRamp(D3DGAMMARAMP *ramp)
{
	if (!ramp)
	{
		return;
	}
	*ramp = m_gammaRamp;
}

HRESULT D3D8Device::CreateTexture(UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DTexture8 **texture)
{
	if (!width || !height || !texture)
	{
		return D3DERR_INVALIDCALL;
	}
	*texture = new D3D8Texture(this, width, height, levels, usage, format, pool);
	return D3D_OK;
}

HRESULT D3D8Device::CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer8 **buffer)
{
	if (!length || !buffer)
	{
		return D3DERR_INVALIDCALL;
	}
	*buffer = new D3D8VertexBuffer(this, length, usage, fvf, pool);
	return D3D_OK;
}

HRESULT D3D8Device::CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer8 **buffer)
{
	if (!length || !buffer || (format != D3DFMT_INDEX16 && format != D3DFMT_INDEX32))
	{
		return D3DERR_INVALIDCALL;
	}
	*buffer = new D3D8IndexBuffer(this, length, usage, format, pool);
	return D3D_OK;
}

HRESULT D3D8Device::CreateRenderTarget(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE, D3D8Bool, IDirect3DSurface8 **surface)
{
	if (!surface)
	{
		return D3DERR_INVALIDCALL;
	}
	*surface = new D3D8Surface(this, width, height, format, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT);
	return D3D_OK;
}

HRESULT D3D8Device::CreateDepthStencilSurface(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE, IDirect3DSurface8 **surface)
{
	if (!surface)
	{
		return D3DERR_INVALIDCALL;
	}
	*surface = new D3D8Surface(this, width, height, format, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT);
	return D3D_OK;
}

HRESULT D3D8Device::CreateImageSurface(UINT width, UINT height, D3DFORMAT format, IDirect3DSurface8 **surface)
{
	if (!surface)
	{
		return D3DERR_INVALIDCALL;
	}
	*surface = new D3D8Surface(this, width, height, format, 0, D3DPOOL_SYSTEMMEM);
	return D3D_OK;
}

HRESULT D3D8Device::CopyRects(IDirect3DSurface8 *sourceInterface, const RECT *sourceRects, UINT rectCount, IDirect3DSurface8 *destinationInterface, const POINT *destinationPoints)
{
	auto *source = static_cast<D3D8Surface *>(sourceInterface);
	auto *destination = static_cast<D3D8Surface *>(destinationInterface);
	if (!source || !destination || source->format() != destination->format())
	{
		return D3DERR_INVALIDCALL;
	}
	const bool srcIsGpu = source->hasGpuResource() || source == m_backBuffer || (source->usage() & D3DUSAGE_RENDERTARGET) != 0;
	const bool dstIsGpu = destination == m_backBuffer || (destination->usage() & D3DUSAGE_RENDERTARGET) != 0 ||
		(destination->parentTexture() && destination->pool() == D3DPOOL_DEFAULT);
	if (srcIsGpu)
	{
		uint32_t srcMip = 0u;
		const RHI::TextureHandle srcHandle = source->resolveGpuHandleForCopy(m_backBuffer, srcMip);
		const UINT srcW = source->width();
		const UINT srcH = source->height();
		if (dstIsGpu)
		{
			uint32_t dstMip = 0u;
			const RHI::TextureHandle dstHandle = destination->resolveGpuHandleForCopy(m_backBuffer, dstMip);
			bool copied = false;
			if (!sourceRects || !rectCount)
			{
				const RHI::GfxRect fullRect = { 0u, 0u, srcW, srcH };
				copied = m_backend->copyTexture(srcHandle, srcMip, &fullRect, dstHandle, dstMip, 0u, 0u);
			}
			else
			{
				copied = true;
				for (UINT i = 0; i < rectCount; ++i)
				{
					const RECT &sr = sourceRects[i];
					const POINT dp = destinationPoints ? destinationPoints[i] : POINT { 0, 0 };
					const RHI::GfxRect rect = {
						static_cast<uint32_t>(sr.left),
						static_cast<uint32_t>(sr.top),
						static_cast<uint32_t>(sr.right),
						static_cast<uint32_t>(sr.bottom)
					};
					if (!m_backend->copyTexture(srcHandle, srcMip, &rect, dstHandle, dstMip,
						static_cast<uint32_t>(dp.x), static_cast<uint32_t>(dp.y)))
					{
						copied = false;
						break;
					}
				}
			}
			if (copied)
			{
				destination->markCleanGpuOnly();
				return D3D_OK;
			}
		}
		else
		{
			TextureLevel &destinationLevel = destination->level();
			auto copyReadbackRect = [&](const RHI::GfxRect &rect, UINT dstX, UINT dstY) -> bool {
				const UINT w = rect.right > rect.left ? (rect.right - rect.left) : 0u;
				const UINT h = rect.bottom > rect.top ? (rect.bottom - rect.top) : 0u;
				if (!w || !h)
				{
					return true;
				}
				std::vector<uint8_t> &rgba = m_scratchRgba;
				rgba.resize(static_cast<size_t>(w) * h * 4u);
				if (!m_backend->readbackTexture(srcHandle, srcMip, &rect, rgba.data(), w * 4u))
				{
					return false;
				}
				const UINT dstBpp = destinationLevel.width ? destinationLevel.pitch / destinationLevel.width : 4u;
				uint8_t *dstPtr = destinationLevel.data.data() + static_cast<size_t>(dstY) * destinationLevel.pitch + static_cast<size_t>(dstX) * dstBpp;
				return convertFromRGBA8(rgba.data(), w * 4u, w, h, destination->format(), dstPtr, destinationLevel.pitch);
			};
			bool readOk = false;
			if (!sourceRects || !rectCount)
			{
				const RHI::GfxRect fullRect = { 0u, 0u, (std::min)(srcW, destination->width()), (std::min)(srcH, destination->height()) };
				readOk = copyReadbackRect(fullRect, 0u, 0u);
			}
			else
			{
				readOk = true;
				for (UINT i = 0; i < rectCount; ++i)
				{
					const RECT &sr = sourceRects[i];
					const POINT dp = destinationPoints ? destinationPoints[i] : POINT { 0, 0 };
					const RHI::GfxRect rect = {
						static_cast<uint32_t>(sr.left),
						static_cast<uint32_t>(sr.top),
						static_cast<uint32_t>(sr.right),
						static_cast<uint32_t>(sr.bottom)
					};
					if (!copyReadbackRect(rect, static_cast<UINT>(dp.x), static_cast<UINT>(dp.y)))
					{
						readOk = false;
						break;
					}
				}
			}
			if (readOk)
			{
				destination->markDirty();
				return D3D_OK;
			}
			// GeneralsX @bugfix fbraz3 27/12/2026 Do not fall through to unpopulated CPU backbuffer
			// data when GPU readback fails; surface failure to callers such as W3DScreenshot.
			if (source == m_backBuffer)
			{
				return D3DERR_INVALIDCALL;
			}
		}
	}
	TextureLevel &sourceLevel = source->level();
	TextureLevel &destinationLevel = destination->level();
	if (!sourceRects || !rectCount)
	{
		destinationLevel.data = sourceLevel.data;
		destination->markDirty();
		return D3D_OK;
	}
	const UINT bytesPerPixel = sourceLevel.width ? sourceLevel.pitch / sourceLevel.width : 0;
	const bool compressed = isCompressedFormat(source->format());
	const UINT blockBytes = source->format() == D3DFMT_DXT1 ? 8U : 16U;
	for (UINT rectIndex = 0; rectIndex < rectCount; ++rectIndex)
	{
		const RECT &sourceRect = sourceRects[rectIndex];
		const POINT destinationPoint = destinationPoints ? destinationPoints[rectIndex] : POINT { 0, 0 };
		const UINT width = static_cast<UINT>(sourceRect.right - sourceRect.left);
		const UINT height = static_cast<UINT>(sourceRect.bottom - sourceRect.top);
		if (compressed)
		{
			const UINT copyBytes = (std::max)(1U, (width + 3U) / 4U) * blockBytes;
			const UINT blockRows = (std::max)(1U, (height + 3U) / 4U);
			const UINT srcBlockX = static_cast<UINT>(sourceRect.left) / 4U;
			const UINT srcBlockY = static_cast<UINT>(sourceRect.top) / 4U;
			const UINT dstBlockX = static_cast<UINT>(destinationPoint.x) / 4U;
			const UINT dstBlockY = static_cast<UINT>(destinationPoint.y) / 4U;
			for (UINT by = 0; by < blockRows; ++by)
			{
				const uint8_t *sourceRow = sourceLevel.data.data() + static_cast<size_t>(srcBlockY + by) * sourceLevel.pitch + static_cast<size_t>(srcBlockX) * blockBytes;
				uint8_t *destinationRow = destinationLevel.data.data() + static_cast<size_t>(dstBlockY + by) * destinationLevel.pitch + static_cast<size_t>(dstBlockX) * blockBytes;
				std::memcpy(destinationRow, sourceRow, copyBytes);
			}
		}
		else
		{
			for (UINT y = 0; y < height; ++y)
			{
				const uint8_t *sourceRow = sourceLevel.data.data() + static_cast<size_t>(sourceRect.top + y) * sourceLevel.pitch + sourceRect.left * bytesPerPixel;
				uint8_t *destinationRow = destinationLevel.data.data() + static_cast<size_t>(destinationPoint.y + y) * destinationLevel.pitch + destinationPoint.x * bytesPerPixel;
				std::memcpy(destinationRow, sourceRow, static_cast<size_t>(width) * bytesPerPixel);
			}
		}
	}
	destination->markDirty();
	return D3D_OK;
}

HRESULT D3D8Device::UpdateTexture(IDirect3DBaseTexture8 *source, IDirect3DBaseTexture8 *destination)
{
	if (!source || !destination || source->GetType() != D3DRTYPE_TEXTURE || destination->GetType() != D3DRTYPE_TEXTURE)
	{
		return D3DERR_INVALIDCALL;
	}
	static_cast<D3D8Texture *>(destination)->copyFrom(*static_cast<D3D8Texture *>(source));
	return D3D_OK;
}

HRESULT D3D8Device::GetFrontBuffer(IDirect3DSurface8 *destSurface)
{
	auto *destination = static_cast<D3D8Surface *>(destSurface);
	if (!destination || !m_backBuffer)
	{
		return D3DERR_INVALIDCALL;
	}
	TextureLevel &destinationLevel = destination->level();
	const UINT w = (std::min)(m_backBuffer->width(), destinationLevel.width);
	const UINT h = (std::min)(m_backBuffer->height(), destinationLevel.height);
	if (!w || !h)
	{
		return D3D_OK;
	}
	const RHI::GfxRect rect = { 0u, 0u, w, h };
	std::vector<uint8_t> &rgba = m_scratchRgba;
	rgba.resize(static_cast<size_t>(w) * h * 4u);
	if (!m_backend->readbackTexture(RHI::kInvalidTexture, 0u, &rect, rgba.data(), w * 4u))
	{
		return D3DERR_INVALIDCALL;
	}
	if (!convertFromRGBA8(rgba.data(), w * 4u, w, h, destination->format(), destinationLevel.data.data(), destinationLevel.pitch))
	{
		return D3DERR_INVALIDCALL;
	}
	destination->markDirty();
	return D3D_OK;
}

HRESULT D3D8Device::SetRenderTarget(IDirect3DSurface8 *renderTarget, IDirect3DSurface8 *depthStencil)
{
	m_backend->endPass();
	m_inRenderPass = false;
	if (m_renderTarget)
	{
		m_renderTarget->Release();
	}
	m_renderTarget = static_cast<D3D8Surface *>(renderTarget);
	if (m_renderTarget)
	{
		m_renderTarget->AddRef();
	}
	if (m_depthTarget)
	{
		m_depthTarget->Release();
	}
	m_depthTarget = static_cast<D3D8Surface *>(depthStencil);
	if (m_depthTarget)
	{
		m_depthTarget->AddRef();
	}
	D3D8Surface *activeColor = m_renderTarget ? m_renderTarget : m_backBuffer;
	if (activeColor)
	{
		m_viewport = { 0u, 0u, activeColor->width(), activeColor->height(), 0.0f, 1.0f };
		m_vertexUniformDirtyMask |= kVuDirtyViewport;
		m_preTransformedUniformsDirty = true;
	}
	return D3D_OK;
}

HRESULT D3D8Device::GetRenderTarget(IDirect3DSurface8 **renderTarget)
{
	return returnComObject<IDirect3DSurface8>(m_renderTarget ? m_renderTarget : m_backBuffer, renderTarget);
}

HRESULT D3D8Device::GetDepthStencilSurface(IDirect3DSurface8 **depthStencil)
{
	return returnComObject<IDirect3DSurface8>(m_depthTarget ? m_depthTarget : m_depthSurface, depthStencil);
}

RHI::GfxRenderTargetBinding D3D8Device::buildRenderTargetBinding() const
{
	RHI::GfxRenderTargetBinding target;
	const bool customColorTarget = m_renderTarget && m_renderTarget != m_backBuffer;
	if (customColorTarget)
	{
		target.colorTexture = m_renderTarget->ensureRenderHandle(target.colorMipLevel);
		target.useDefaultDepth = false;
		if (m_depthTarget && m_depthTarget->width() == m_renderTarget->width() && m_depthTarget->height() == m_renderTarget->height())
		{
			if (m_depthTarget == m_depthSurface)
			{
				target.useDefaultDepth = true;
			}
			else
			{
				target.depthTexture = m_depthTarget->ensureRenderHandle(target.depthMipLevel);
			}
		}
	}
	else
	{
		target.colorTexture = RHI::kInvalidTexture;
		if (!m_depthTarget || m_depthTarget == m_depthSurface)
		{
			target.useDefaultDepth = true;
		}
		else
		{
			target.useDefaultDepth = false;
			target.depthTexture = m_depthTarget->ensureRenderHandle(target.depthMipLevel);
		}
	}
	return target;
}

RHI::GfxViewport D3D8Device::buildViewport() const
{
	return {
		m_viewport.X,
		m_viewport.Y,
		m_viewport.Width,
		m_viewport.Height,
		m_viewport.MinZ,
		m_viewport.MaxZ
	};
}

void D3D8Device::queueDirtyTexture(D3D8Texture *texture)
{
	if (!texture || texture->isQueuedForPrePassUpload())
	{
		return;
	}
	texture->setQueuedForPrePassUpload(true);
	m_dirtyTextures.push_back(texture);
}

void D3D8Device::untrackDirtyTexture(D3D8Texture *texture)
{
	if (!texture)
	{
		return;
	}
	for (size_t i = 0; i < m_dirtyTextures.size(); ++i)
	{
		if (m_dirtyTextures[i] == texture)
		{
			m_dirtyTextures[i] = m_dirtyTextures.back();
			m_dirtyTextures.pop_back();
			break;
		}
	}
	texture->setQueuedForPrePassUpload(false);
}

void D3D8Device::flushDirtyTextures()
{
	if (m_dirtyTextures.empty())
	{
		return;
	}
	std::vector<D3D8Texture *> pending;
	pending.swap(m_dirtyTextures);
	for (D3D8Texture *texture : pending)
	{
		if (!texture)
		{
			continue;
		}
		texture->setQueuedForPrePassUpload(false);
		texture->upload();
	}
}

HRESULT D3D8Device::ensurePass(DWORD clearFlags, D3DCOLOR color, float depth, DWORD stencil, DWORD rectCount, const D3DRECT *rects)
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Flush dirty dynamic textures before opening a render pass to prevent mid-pass breaks.
	if (!m_inRenderPass && !m_dirtyTextures.empty())
	{
		flushDirtyTextures();
	}
	const RHI::GfxRenderTargetBinding target = buildRenderTargetBinding();
	const bool customColorTarget = m_renderTarget && m_renderTarget != m_backBuffer;
	if (customColorTarget && target.colorTexture == RHI::kInvalidTexture)
	{
		return D3DERR_DRIVERINTERNALERROR;
	}
	RHI::GfxClearParams clear;
	if (clearFlags & D3DCLEAR_TARGET)
	{
		clear.flags |= RHI::GfxClear_Color;
	}
	if (clearFlags & D3DCLEAR_ZBUFFER)
	{
		clear.flags |= RHI::GfxClear_Depth;
	}
	if (clearFlags & D3DCLEAR_STENCIL)
	{
		clear.flags |= RHI::GfxClear_Stencil;
	}
	clear.color[0] = static_cast<float>((color >> 16) & 0xff) / 255.0f;
	clear.color[1] = static_cast<float>((color >> 8) & 0xff) / 255.0f;
	clear.color[2] = static_cast<float>(color & 0xff) / 255.0f;
	clear.color[3] = static_cast<float>((color >> 24) & 0xff) / 255.0f;
	clear.depth = depth;
	clear.stencil = stencil;
	const RHI::GfxViewport vp = buildViewport();
	if (clear.flags == RHI::GfxClear_None || !rectCount || !rects)
	{
		if (!m_backend->beginPass(target, vp, clear))
		{
			return D3DERR_DEVICELOST;
		}
		m_inRenderPass = true;
		return D3D_OK;
	}
	for (DWORD offset = 0; offset < rectCount; offset += 8U)
	{
		const DWORD batch = (std::min)(DWORD{ 8 }, rectCount - offset);
		clear.rectCount = batch;
		for (DWORD i = 0; i < batch; ++i)
		{
			const D3DRECT &r = rects[offset + i];
			clear.rects[i] = {
				static_cast<uint32_t>(r.x1 < 0 ? 0 : r.x1),
				static_cast<uint32_t>(r.y1 < 0 ? 0 : r.y1),
				static_cast<uint32_t>(r.x2 < 0 ? 0 : r.x2),
				static_cast<uint32_t>(r.y2 < 0 ? 0 : r.y2)
			};
		}
		if (!m_backend->beginPass(target, vp, clear))
		{
			return D3DERR_DEVICELOST;
		}
		m_inRenderPass = true;
	}
	return D3D_OK;
}

HRESULT D3D8Device::BeginScene()
{
	return ensurePass(0, 0, 1.0f, 0);
}

HRESULT D3D8Device::Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
	return ensurePass(flags & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL), color, z, stencil, count, rects);
}

const D3DMATRIX &D3D8Device::getTransformRef(DWORD state) const
{
	static const D3DMATRIX kIdentity = makeIdentityMatrix();
	const int slot = standardTransformSlot(state);
	if (slot >= 0)
	{
		return m_standardTransforms[static_cast<size_t>(slot)];
	}
	const auto found = m_extraTransforms.find(state);
	return found == m_extraTransforms.end() ? kIdentity : found->second;
}

HRESULT D3D8Device::SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *matrix)
{
	if (!matrix)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.transforms[state] = *matrix;
		return D3D_OK;
	}
	const int slot = standardTransformSlot(state);
	if (slot >= 0)
	{
		D3DMATRIX &dst = m_standardTransforms[static_cast<size_t>(slot)];
		if (std::memcmp(&dst, matrix, sizeof(D3DMATRIX)) == 0)
		{
			return D3D_OK;
		}
		dst = *matrix;
		if (slot == 0)
		{
			m_vertexUniformDirtyMask |= kVuDirtyWorld;
		}
		else if (slot == 1)
		{
			m_vertexUniformDirtyMask |= kVuDirtyView;
		}
		else if (slot == 2)
		{
			m_vertexUniformDirtyMask |= kVuDirtyProj;
		}
		else
		{
			m_vertexUniformDirtyMask |= kVuDirtyTex;
		}
		return D3D_OK;
	}
	const auto found = m_extraTransforms.find(state);
	if (found != m_extraTransforms.end() && std::memcmp(&found->second, matrix, sizeof(D3DMATRIX)) == 0)
	{
		return D3D_OK;
	}
	m_extraTransforms[state] = *matrix;
	return D3D_OK;
}

HRESULT D3D8Device::GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix)
{
	if (!matrix)
	{
		return D3DERR_INVALIDCALL;
	}
	*matrix = getTransformRef(state);
	return D3D_OK;
}

HRESULT D3D8Device::MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *matrix)
{
	if (!matrix)
	{
		return D3DERR_INVALIDCALL;
	}
	const D3DMATRIX current = getTransformRef(state);
	// D3D8 MultiplyTransform pre-multiplies: result = matrix * current.
	const D3DMATRIX next = multiplyMatrices(*matrix, current);
	return SetTransform(state, &next);
}

HRESULT D3D8Device::SetViewport(const D3DVIEWPORT8 *viewport)
{
	if (!viewport)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.hasViewport = true;
		m_recordedStateBlock.viewport = *viewport;
		return D3D_OK;
	}
	if (std::memcmp(&m_viewport, viewport, sizeof(D3DVIEWPORT8)) == 0)
	{
		return D3D_OK;
	}
	m_viewport = *viewport;
	m_vertexUniformDirtyMask |= kVuDirtyViewport;
	m_preTransformedUniformsDirty = true;
	m_backend->setViewport(buildViewport());
	return D3D_OK;
}

HRESULT D3D8Device::GetViewport(D3DVIEWPORT8 *viewport)
{
	if (!viewport)
	{
		return D3DERR_INVALIDCALL;
	}
	*viewport = m_viewport;
	return D3D_OK;
}

HRESULT D3D8Device::SetMaterial(const D3DMATERIAL8 *material)
{
	if (!material)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.hasMaterial = true;
		m_recordedStateBlock.material = *material;
		return D3D_OK;
	}
	if (std::memcmp(&m_material, material, sizeof(D3DMATERIAL8)) == 0)
	{
		return D3D_OK;
	}
	m_material = *material;
	m_vertexUniformDirtyMask |= kVuDirtyMaterial;
	return D3D_OK;
}

HRESULT D3D8Device::GetMaterial(D3DMATERIAL8 *material)
{
	if (!material)
	{
		return D3DERR_INVALIDCALL;
	}
	*material = m_material;
	return D3D_OK;
}

HRESULT D3D8Device::SetLight(DWORD index, const D3DLIGHT8 *light)
{
	if (!light)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.lights[index] = *light;
		return D3D_OK;
	}
	if (index < kFixedLightCount)
	{
		if (m_fixedLightSet[index] && std::memcmp(&m_fixedLights[index], light, sizeof(D3DLIGHT8)) == 0)
		{
			return D3D_OK;
		}
		m_fixedLights[index] = *light;
		m_fixedLightSet[index] = true;
		if (light->Type == D3DLIGHT_SPOT)
		{
			m_fixedLightCosHalfTheta[index] = std::cos(light->Theta * 0.5f);
			m_fixedLightCosHalfPhi[index] = std::cos(light->Phi * 0.5f);
		}
		else
		{
			m_fixedLightCosHalfTheta[index] = 1.0f;
			m_fixedLightCosHalfPhi[index] = 1.0f;
		}
		if (m_fixedLightEnabled[index] != FALSE)
		{
			m_vertexUniformDirtyMask |= kVuDirtyLights;
		}
		return D3D_OK;
	}
	const auto found = m_extraLights.find(index);
	if (found != m_extraLights.end() && std::memcmp(&found->second, light, sizeof(D3DLIGHT8)) == 0)
	{
		return D3D_OK;
	}
	m_extraLights[index] = *light;
	return D3D_OK;
}

HRESULT D3D8Device::GetLight(DWORD index, D3DLIGHT8 *light)
{
	if (!light)
	{
		return D3DERR_INVALIDCALL;
	}
	if (index < kFixedLightCount)
	{
		if (!m_fixedLightSet[index])
		{
			return D3DERR_INVALIDCALL;
		}
		*light = m_fixedLights[index];
		return D3D_OK;
	}
	const auto found = m_extraLights.find(index);
	if (found == m_extraLights.end())
	{
		return D3DERR_INVALIDCALL;
	}
	*light = found->second;
	return D3D_OK;
}

HRESULT D3D8Device::LightEnable(DWORD index, D3D8Bool enable)
{
	const D3D8Bool normalized = enable ? TRUE : FALSE;
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.lightEnabled[index] = normalized;
		return D3D_OK;
	}
	if (index < kFixedLightCount)
	{
		if (m_fixedLightEnabled[index] == normalized)
		{
			return D3D_OK;
		}
		m_fixedLightEnabled[index] = normalized;
		m_vertexUniformDirtyMask |= kVuDirtyLights;
		return D3D_OK;
	}
	m_extraLightEnabled[index] = normalized;
	return D3D_OK;
}

HRESULT D3D8Device::GetLightEnable(DWORD index, D3D8Bool *enable)
{
	if (!enable)
	{
		return D3DERR_INVALIDCALL;
	}
	if (index < kFixedLightCount)
	{
		*enable = m_fixedLightEnabled[index];
		return D3D_OK;
	}
	const auto found = m_extraLightEnabled.find(index);
	*enable = (found != m_extraLightEnabled.end()) ? found->second : FALSE;
	return D3D_OK;
}

HRESULT D3D8Device::SetClipPlane(DWORD index, const float *plane)
{
	if (index >= m_clipPlanes.size() || !plane)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		std::array<float, 4> p = {};
		std::memcpy(p.data(), plane, sizeof(float) * 4);
		m_recordedStateBlock.clipPlanes[index] = p;
		return D3D_OK;
	}
	if (std::memcmp(m_clipPlanes[index].data(), plane, sizeof(float) * 4) == 0)
	{
		return D3D_OK;
	}
	std::memcpy(m_clipPlanes[index].data(), plane, sizeof(float) * 4);
	m_vertexUniformDirtyMask |= kVuDirtyClipPlanes;
	return D3D_OK;
}

HRESULT D3D8Device::GetClipPlane(DWORD index, float *plane)
{
	if (index >= m_clipPlanes.size() || !plane)
	{
		return D3DERR_INVALIDCALL;
	}
	std::memcpy(plane, m_clipPlanes[index].data(), sizeof(float) * 4);
	return D3D_OK;
}

HRESULT D3D8Device::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
{
	if (static_cast<UINT>(state) >= m_renderStates.size())
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.renderStates[state] = value;
		return D3D_OK;
	}
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Skip redundant render states and dirty vertex uniforms only for VS-visible states
	GeneralsX::Diagnostics::PerfStats::incSetRenderStateCall();
	if (m_renderStates[state] == value)
	{
		GeneralsX::Diagnostics::PerfStats::incSetRenderStateSkipped();
		return D3D_OK;
	}
	m_renderStates[state] = value;
	const uint32_t dirtyBit = vertexUniformDirtyBitForRenderState(state);
	if (dirtyBit != 0u)
	{
		m_vertexUniformDirtyMask |= dirtyBit;
		if (state == D3DRS_FOGENABLE)
		{
			m_preTransformedUniformsDirty = true;
		}
	}
	if (state == D3DRS_TEXTUREFACTOR || state == D3DRS_FOGCOLOR ||
		state == D3DRS_ALPHAREF || state == D3DRS_ALPHAFUNC ||
		state == D3DRS_ALPHATESTENABLE || state == D3DRS_SPECULARENABLE)
	{
		m_combinerDirty = true;
	}
	return D3D_OK;
}

HRESULT D3D8Device::GetRenderState(D3DRENDERSTATETYPE state, DWORD *value)
{
	if (!value || static_cast<UINT>(state) >= m_renderStates.size())
	{
		return D3DERR_INVALIDCALL;
	}
	*value = m_renderStates[state];
	return D3D_OK;
}

HRESULT D3D8Device::BeginStateBlock()
{
	if (m_recordingStateBlock)
	{
		return D3DERR_INVALIDCALL;
	}
	for (auto &texEntry : m_recordedStateBlock.textures)
	{
		if (texEntry.second) texEntry.second->Release();
	}
	m_recordedStateBlock = {};
	m_recordingStateBlock = true;
	return D3D_OK;
}

HRESULT D3D8Device::EndStateBlock(DWORD *token)
{
	if (!token || !m_recordingStateBlock)
	{
		return D3DERR_INVALIDCALL;
	}
	while (!m_nextStateBlock || m_stateBlocks.contains(m_nextStateBlock))
	{
		++m_nextStateBlock;
	}
	const DWORD assigned = m_nextStateBlock++;
	m_stateBlocks.emplace(assigned, std::move(m_recordedStateBlock));
	m_recordedStateBlock = {};
	m_recordingStateBlock = false;
	*token = assigned;
	return D3D_OK;
}

HRESULT D3D8Device::ApplyStateBlock(DWORD token)
{
	const auto it = m_stateBlocks.find(token);
	if (it == m_stateBlocks.end())
	{
		return D3DERR_INVALIDCALL;
	}
	const StateBlockData &sb = it->second;
	uint32_t vertexDirtyMask = 0u;
	bool preTransformedDirty = false;
	for (const auto &rs : sb.renderStates)
	{
		if (rs.first < m_renderStates.size() && m_renderStates[rs.first] != rs.second)
		{
			m_renderStates[rs.first] = rs.second;
			const uint32_t dirtyBit = vertexUniformDirtyBitForRenderState(static_cast<D3DRENDERSTATETYPE>(rs.first));
			if (dirtyBit != 0u)
			{
				vertexDirtyMask |= dirtyBit;
				if (rs.first == D3DRS_FOGENABLE)
				{
					preTransformedDirty = true;
				}
			}
			if (rs.first == D3DRS_TEXTUREFACTOR || rs.first == D3DRS_FOGCOLOR ||
				rs.first == D3DRS_ALPHAREF || rs.first == D3DRS_ALPHAFUNC ||
				rs.first == D3DRS_ALPHATESTENABLE || rs.first == D3DRS_SPECULARENABLE)
			{
				m_combinerDirty = true;
			}
		}
	}
	for (const auto &tss : sb.textureStageStates)
	{
		const DWORD stage = tss.first >> 8U;
		const DWORD type = tss.first & 0xffU;
		if (stage < kTextureStageCount && type < kTextureStateCount && m_textureStates[stage][type] != tss.second)
		{
			m_textureStates[stage][type] = tss.second;
			if (type == D3DTSS_TEXCOORDINDEX || type == D3DTSS_TEXTURETRANSFORMFLAGS)
			{
				vertexDirtyMask |= kVuDirtyTex;
				if (type == D3DTSS_TEXCOORDINDEX)
				{
					preTransformedDirty = true;
				}
			}
			if (type != D3DTSS_ADDRESSU && type != D3DTSS_ADDRESSV &&
				type != D3DTSS_MAGFILTER && type != D3DTSS_MINFILTER &&
				type != D3DTSS_MIPFILTER && type != D3DTSS_MAXANISOTROPY &&
				type != D3DTSS_MAXMIPLEVEL && type != D3DTSS_MIPMAPLODBIAS &&
				type != D3DTSS_BORDERCOLOR && type != D3DTSS_TEXCOORDINDEX)
			{
				m_combinerDirty = true;
			}
		}
	}
	for (const auto &tr : sb.transforms)
	{
		const int slot = standardTransformSlot(tr.first);
		if (slot >= 0)
		{
			D3DMATRIX &dst = m_standardTransforms[static_cast<size_t>(slot)];
			if (std::memcmp(&dst, &tr.second, sizeof(D3DMATRIX)) != 0)
			{
				dst = tr.second;
				vertexDirtyMask |= (slot == 0) ? kVuDirtyWorld : (slot == 1) ? kVuDirtyView : (slot == 2) ? kVuDirtyProj : kVuDirtyTex;
			}
		}
		else
		{
			const auto found = m_extraTransforms.find(tr.first);
			if (found == m_extraTransforms.end() || std::memcmp(&found->second, &tr.second, sizeof(D3DMATRIX)) != 0)
			{
				m_extraTransforms[tr.first] = tr.second;
			}
		}
	}
	if (sb.hasMaterial && std::memcmp(&m_material, &sb.material, sizeof(D3DMATERIAL8)) != 0)
	{
		m_material = sb.material;
		vertexDirtyMask |= kVuDirtyMaterial;
	}
	for (const auto &l : sb.lights)
	{
		if (l.first < kFixedLightCount)
		{
			if (!m_fixedLightSet[l.first] || std::memcmp(&m_fixedLights[l.first], &l.second, sizeof(D3DLIGHT8)) != 0)
			{
				m_fixedLights[l.first] = l.second;
				m_fixedLightSet[l.first] = true;
				if (l.second.Type == D3DLIGHT_SPOT)
				{
					m_fixedLightCosHalfTheta[l.first] = std::cos(l.second.Theta * 0.5f);
					m_fixedLightCosHalfPhi[l.first] = std::cos(l.second.Phi * 0.5f);
				}
				else
				{
					m_fixedLightCosHalfTheta[l.first] = 1.0f;
					m_fixedLightCosHalfPhi[l.first] = 1.0f;
				}
				if (m_fixedLightEnabled[l.first] != FALSE)
				{
					vertexDirtyMask |= kVuDirtyLights;
				}
			}
		}
		else
		{
			m_extraLights[l.first] = l.second;
		}
	}
	for (const auto &le : sb.lightEnabled)
	{
		const D3D8Bool normalized = le.second ? TRUE : FALSE;
		if (le.first < kFixedLightCount)
		{
			if (m_fixedLightEnabled[le.first] != normalized)
			{
				m_fixedLightEnabled[le.first] = normalized;
				vertexDirtyMask |= kVuDirtyLights;
			}
		}
		else
		{
			m_extraLightEnabled[le.first] = normalized;
		}
	}
	if (sb.hasViewport && std::memcmp(&m_viewport, &sb.viewport, sizeof(D3DVIEWPORT8)) != 0)
	{
		m_viewport = sb.viewport;
		m_backend->setViewport(buildViewport());
		vertexDirtyMask |= kVuDirtyViewport;
		preTransformedDirty = true;
	}
	for (const auto &cp : sb.clipPlanes)
	{
		if (cp.first < m_clipPlanes.size() && std::memcmp(m_clipPlanes[cp.first].data(), cp.second.data(), sizeof(float) * 4) != 0)
		{
			m_clipPlanes[cp.first] = cp.second;
			vertexDirtyMask |= kVuDirtyClipPlanes;
		}
	}
	if (sb.hasVertexShader)
	{
		if (!(sb.vertexShader & 0x80000000U) || m_vertexShaders.contains(sb.vertexShader))
		{
			m_vertexShader = sb.vertexShader;
		}
	}
	if (sb.hasPixelShader)
	{
		if (!sb.pixelShader || m_pixelShaders.contains(sb.pixelShader))
		{
			m_pixelShader = sb.pixelShader;
		}
	}
	for (const auto &vc : sb.vsConstants)
	{
		if (vc.first < m_vertexShaderConstants.size())
		{
			m_vertexShaderConstants[vc.first] = vc.second;
		}
	}
	for (const auto &pc : sb.psConstants)
	{
		if (pc.first < m_pixelShaderConstants.size())
		{
			m_pixelShaderConstants[pc.first] = pc.second;
		}
	}
	for (const auto &texEntry : sb.textures)
	{
		if (texEntry.first < m_textures.size() && m_textures[texEntry.first] != texEntry.second)
		{
			if (texEntry.second) texEntry.second->AddRef();
			if (m_textures[texEntry.first]) m_textures[texEntry.first]->Release();
			m_textures[texEntry.first] = texEntry.second;
		}
	}
	if (vertexDirtyMask != 0u)
	{
		m_vertexUniformDirtyMask |= vertexDirtyMask;
	}
	if (preTransformedDirty)
	{
		m_preTransformedUniformsDirty = true;
	}
	return D3D_OK;
}

HRESULT D3D8Device::CaptureStateBlock(DWORD token)
{
	const auto it = m_stateBlocks.find(token);
	if (it == m_stateBlocks.end())
	{
		return D3DERR_INVALIDCALL;
	}
	StateBlockData &sb = it->second;
	for (auto &rs : sb.renderStates)
	{
		if (rs.first < m_renderStates.size()) rs.second = m_renderStates[rs.first];
	}
	for (auto &tss : sb.textureStageStates)
	{
		const DWORD stage = tss.first >> 8U;
		const DWORD type = tss.first & 0xffU;
		if (stage < kTextureStageCount && type < kTextureStateCount)
		{
			tss.second = m_textureStates[stage][type];
		}
	}
	for (auto &tr : sb.transforms)
	{
		tr.second = getTransformRef(tr.first);
	}
	if (sb.hasMaterial)
	{
		sb.material = m_material;
	}
	for (auto &l : sb.lights)
	{
		if (l.first < kFixedLightCount)
		{
			if (m_fixedLightSet[l.first]) l.second = m_fixedLights[l.first];
		}
		else
		{
			const auto found = m_extraLights.find(l.first);
			if (found != m_extraLights.end()) l.second = found->second;
		}
	}
	for (auto &le : sb.lightEnabled)
	{
		if (le.first < kFixedLightCount)
		{
			le.second = m_fixedLightEnabled[le.first];
		}
		else
		{
			const auto found = m_extraLightEnabled.find(le.first);
			le.second = (found != m_extraLightEnabled.end()) ? found->second : FALSE;
		}
	}
	if (sb.hasViewport)
	{
		sb.viewport = m_viewport;
	}
	for (auto &cp : sb.clipPlanes)
	{
		if (cp.first < m_clipPlanes.size()) cp.second = m_clipPlanes[cp.first];
	}
	if (sb.hasVertexShader) sb.vertexShader = m_vertexShader;
	if (sb.hasPixelShader) sb.pixelShader = m_pixelShader;
	for (auto &vc : sb.vsConstants)
	{
		if (vc.first < m_vertexShaderConstants.size()) vc.second = m_vertexShaderConstants[vc.first];
	}
	for (auto &pc : sb.psConstants)
	{
		if (pc.first < m_pixelShaderConstants.size()) pc.second = m_pixelShaderConstants[pc.first];
	}
	for (auto &texEntry : sb.textures)
	{
		if (texEntry.first < m_textures.size())
		{
			D3D8Texture *live = m_textures[texEntry.first];
			if (live) live->AddRef();
			if (texEntry.second) texEntry.second->Release();
			texEntry.second = live;
		}
	}
	return D3D_OK;
}

HRESULT D3D8Device::DeleteStateBlock(DWORD token)
{
	const auto it = m_stateBlocks.find(token);
	if (it == m_stateBlocks.end())
	{
		return D3DERR_INVALIDCALL;
	}
	for (auto &texEntry : it->second.textures)
	{
		if (texEntry.second) texEntry.second->Release();
	}
	m_stateBlocks.erase(it);
	return D3D_OK;
}

HRESULT D3D8Device::CreateStateBlock(D3DSTATEBLOCKTYPE type, DWORD *token)
{
	if (!token || m_recordingStateBlock || (type != D3DSBT_ALL && type != D3DSBT_PIXELSTATE && type != D3DSBT_VERTEXSTATE))
	{
		return D3DERR_INVALIDCALL;
	}
	StateBlockData sb;
	auto isPixelRs = [](DWORD s) -> bool {
		switch (s)
		{
			case D3DRS_ZENABLE: case D3DRS_FILLMODE: case D3DRS_SHADEMODE: case D3DRS_ZWRITEENABLE:
			case D3DRS_ALPHATESTENABLE: case D3DRS_LASTPIXEL: case D3DRS_SRCBLEND: case D3DRS_DESTBLEND:
			case D3DRS_ZFUNC: case D3DRS_ALPHAREF: case D3DRS_ALPHAFUNC: case D3DRS_DITHERENABLE:
			case D3DRS_ALPHABLENDENABLE: case D3DRS_FOGENABLE: case D3DRS_FOGCOLOR: case D3DRS_FOGTABLEMODE:
			case D3DRS_STENCILENABLE: case D3DRS_STENCILFAIL: case D3DRS_STENCILZFAIL: case D3DRS_STENCILPASS:
			case D3DRS_STENCILFUNC: case D3DRS_STENCILREF: case D3DRS_STENCILMASK: case D3DRS_STENCILWRITEMASK:
			case D3DRS_TEXTUREFACTOR: case D3DRS_COLORWRITEENABLE: case D3DRS_BLENDOP: case D3DRS_ZBIAS:
				return true;
			default:
				return false;
		}
	};
	auto isVertexRs = [](DWORD s) -> bool {
		switch (s)
		{
			case D3DRS_CULLMODE: case D3DRS_FOGENABLE: case D3DRS_FOGCOLOR: case D3DRS_FOGSTART:
			case D3DRS_FOGEND: case D3DRS_FOGDENSITY: case D3DRS_RANGEFOGENABLE: case D3DRS_AMBIENT:
			case D3DRS_COLORVERTEX: case D3DRS_FOGVERTEXMODE: case D3DRS_CLIPPING: case D3DRS_LIGHTING:
			case D3DRS_NORMALIZENORMALS: case D3DRS_LOCALVIEWER: case D3DRS_SPECULARENABLE:
			case D3DRS_DIFFUSEMATERIALSOURCE: case D3DRS_SPECULARMATERIALSOURCE:
			case D3DRS_AMBIENTMATERIALSOURCE: case D3DRS_EMISSIVEMATERIALSOURCE: case D3DRS_CLIPPLANEENABLE:
				return true;
			default:
				return false;
		}
	};

	for (DWORD rs = 0; rs < m_renderStates.size(); ++rs)
	{
		if (type == D3DSBT_ALL || (type == D3DSBT_PIXELSTATE && isPixelRs(rs)) || (type == D3DSBT_VERTEXSTATE && isVertexRs(rs)))
		{
			sb.renderStates[rs] = m_renderStates[rs];
		}
	}
	for (DWORD stage = 0; stage < kTextureStageCount; ++stage)
	{
		for (DWORD ts = 0; ts < kTextureStateCount; ++ts)
		{
			const bool isVertTss = (ts == D3DTSS_TEXCOORDINDEX || ts == D3DTSS_TEXTURETRANSFORMFLAGS);
			if (type == D3DSBT_ALL || (type == D3DSBT_VERTEXSTATE && isVertTss) || (type == D3DSBT_PIXELSTATE && !isVertTss))
			{
				sb.textureStageStates[(stage << 8U) | ts] = m_textureStates[stage][ts];
			}
		}
	}
	if (type == D3DSBT_ALL || type == D3DSBT_PIXELSTATE)
	{
		sb.hasPixelShader = true;
		sb.pixelShader = m_pixelShader;
		for (DWORD i = 0; i < m_pixelShaderConstants.size(); ++i)
		{
			sb.psConstants[i] = m_pixelShaderConstants[i];
		}
	}
	if (type == D3DSBT_ALL || type == D3DSBT_VERTEXSTATE)
	{
		sb.hasVertexShader = true;
		sb.vertexShader = m_vertexShader;
		for (DWORD i = 0; i < m_vertexShaderConstants.size(); ++i)
		{
			sb.vsConstants[i] = m_vertexShaderConstants[i];
		}
	}
	if (type == D3DSBT_ALL)
	{
		sb.transforms = m_extraTransforms;
		sb.transforms[D3DTS_WORLD] = m_standardTransforms[0];
		sb.transforms[D3DTS_VIEW] = m_standardTransforms[1];
		sb.transforms[D3DTS_PROJECTION] = m_standardTransforms[2];
		for (DWORD stage = 0; stage < 4; ++stage)
		{
			sb.transforms[static_cast<DWORD>(D3DTS_TEXTURE0) + stage] = m_standardTransforms[3u + stage];
		}
		sb.hasMaterial = true;
		sb.material = m_material;
		sb.lights = m_extraLights;
		sb.lightEnabled = m_extraLightEnabled;
		for (DWORD i = 0; i < kFixedLightCount; ++i)
		{
			if (m_fixedLightSet[i])
			{
				sb.lights[i] = m_fixedLights[i];
			}
			sb.lightEnabled[i] = m_fixedLightEnabled[i];
		}
		sb.hasViewport = true;
		sb.viewport = m_viewport;
		for (DWORD i = 0; i < m_clipPlanes.size(); ++i)
		{
			sb.clipPlanes[i] = m_clipPlanes[i];
		}
		for (DWORD stage = 0; stage < m_textures.size(); ++stage)
		{
			if (m_textures[stage])
			{
				m_textures[stage]->AddRef();
			}
			sb.textures[stage] = m_textures[stage];
		}
	}

	while (!m_nextStateBlock || m_stateBlocks.contains(m_nextStateBlock))
	{
		++m_nextStateBlock;
	}
	const DWORD assigned = m_nextStateBlock++;
	m_stateBlocks.emplace(assigned, std::move(sb));
	*token = assigned;
	return D3D_OK;
}

HRESULT D3D8Device::GetTexture(DWORD stage, IDirect3DBaseTexture8 **texture)
{
	if (stage >= m_textures.size() || !texture)
	{
		return D3DERR_INVALIDCALL;
	}
	*texture = m_textures[stage];
	if (*texture)
	{
		(*texture)->AddRef();
	}
	return D3D_OK;
}

HRESULT D3D8Device::SetTexture(DWORD stage, IDirect3DBaseTexture8 *texture)
{
	if (stage >= m_textures.size())
	{
		return D3DERR_INVALIDCALL;
	}
	if (texture && texture->GetType() != D3DRTYPE_TEXTURE)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		if (texture) texture->AddRef();
		auto &slot = m_recordedStateBlock.textures[stage];
		if (slot) slot->Release();
		slot = static_cast<D3D8Texture *>(texture);
		return D3D_OK;
	}
	if (m_textures[stage] == static_cast<D3D8Texture *>(texture))
	{
		return D3D_OK;
	}
	if (texture)
	{
		texture->AddRef();
	}
	if (m_textures[stage])
	{
		m_textures[stage]->Release();
	}
	m_textures[stage] = static_cast<D3D8Texture *>(texture);
	return D3D_OK;
}

HRESULT D3D8Device::GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD *value)
{
	if (!value || stage >= kTextureStageCount || static_cast<UINT>(type) >= kTextureStateCount)
	{
		return D3DERR_INVALIDCALL;
	}
	*value = m_textureStates[stage][type];
	return D3D_OK;
}

HRESULT D3D8Device::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value)
{
	if (stage >= kTextureStageCount || static_cast<UINT>(type) >= kTextureStateCount)
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.textureStageStates[(stage << 8U) | static_cast<DWORD>(type)] = value;
		return D3D_OK;
	}
	if (m_textureStates[stage][type] == value)
	{
		return D3D_OK;
	}
	m_textureStates[stage][type] = value;
	if (type == D3DTSS_TEXCOORDINDEX || type == D3DTSS_TEXTURETRANSFORMFLAGS)
	{
		m_vertexUniformDirtyMask |= kVuDirtyTex;
		if (type == D3DTSS_TEXCOORDINDEX)
		{
			m_preTransformedUniformsDirty = true;
		}
	}
	if (type != D3DTSS_ADDRESSU && type != D3DTSS_ADDRESSV &&
		type != D3DTSS_MAGFILTER && type != D3DTSS_MINFILTER &&
		type != D3DTSS_MIPFILTER && type != D3DTSS_MAXANISOTROPY &&
		type != D3DTSS_MAXMIPLEVEL && type != D3DTSS_MIPMAPLODBIAS &&
		type != D3DTSS_BORDERCOLOR && type != D3DTSS_TEXCOORDINDEX)
	{
		m_combinerDirty = true;
	}
	return D3D_OK;
}

HRESULT D3D8Device::CreateVertexShader(const DWORD *declaration, const DWORD *function, DWORD *handle, DWORD)
{
	if (!handle)
	{
		return D3DERR_INVALIDCALL;
	}
	StoredVertexShader stored;
	if (!parseVertexShader(declaration, function, stored.program))
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_backend->supportsCustomVertexShaders() && !stored.program.declaration.empty() && !stored.program.function.empty())
	{
		stored.backendHandle = m_backend->createVertexShader(
			reinterpret_cast<const uint32_t *>(stored.program.declaration.data()),
			static_cast<uint32_t>(stored.program.declaration.size()),
			reinterpret_cast<const uint32_t *>(stored.program.function.data()),
			static_cast<uint32_t>(stored.program.function.size()));
	}
	const DWORD shaderHandle = 0x80000000U | m_nextVertexShader++;
	m_vertexShaders.emplace(shaderHandle, std::move(stored));
	*handle = shaderHandle;
	return D3D_OK;
}

HRESULT D3D8Device::SetVertexShader(DWORD handle)
{
	if (!m_recordingStateBlock && m_vertexShader == handle)
	{
		return D3D_OK;
	}
	if ((handle & 0x80000000U) && !m_vertexShaders.contains(handle))
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.hasVertexShader = true;
		m_recordedStateBlock.vertexShader = handle;
		return D3D_OK;
	}
	m_vertexShader = handle;
	return D3D_OK;
}

HRESULT D3D8Device::DeleteVertexShader(DWORD handle)
{
	const auto found = m_vertexShaders.find(handle);
	if (found == m_vertexShaders.end())
	{
		return D3DERR_INVALIDCALL;
	}
	if (found->second.backendHandle != RHI::kInvalidVertexShader)
	{
		m_backend->destroyVertexShader(found->second.backendHandle);
	}
	m_vertexShaders.erase(found);
	if (m_vertexShader == handle)
	{
		m_vertexShader = D3DFVF_XYZ;
	}
	return D3D_OK;
}

HRESULT D3D8Device::SetVertexShaderConstant(DWORD startRegister, const void *data, DWORD count)
{
	if (!data || startRegister + count > m_vertexShaderConstants.size())
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		const float *src = static_cast<const float *>(data);
		for (DWORD i = 0; i < count; ++i)
		{
			std::array<float, 4> c = {};
			std::memcpy(c.data(), src + i * 4, sizeof(float) * 4);
			m_recordedStateBlock.vsConstants[startRegister + i] = c;
		}
		return D3D_OK;
	}
	std::memcpy(m_vertexShaderConstants.data() + startRegister, data, count * sizeof(m_vertexShaderConstants[0]));
	return D3D_OK;
}

HRESULT D3D8Device::GetVertexShaderConstant(DWORD startRegister, void *data, DWORD count)
{
	if (!data || startRegister + count > m_vertexShaderConstants.size())
	{
		return D3DERR_INVALIDCALL;
	}
	std::memcpy(data, m_vertexShaderConstants.data() + startRegister, count * sizeof(m_vertexShaderConstants[0]));
	return D3D_OK;
}

HRESULT D3D8Device::GetVertexShaderDeclaration(DWORD handle, void *data, DWORD *size)
{
	const auto found = m_vertexShaders.find(handle);
	if (found == m_vertexShaders.end() || !size)
	{
		return D3DERR_INVALIDCALL;
	}
	const DWORD requiredSize = static_cast<DWORD>(found->second.program.declaration.size() * sizeof(DWORD));
	if (!data)
	{
		*size = requiredSize;
		return D3D_OK;
	}
	if (*size < requiredSize)
	{
		*size = requiredSize;
		return D3DERR_MOREDATA;
	}
	std::memcpy(data, found->second.program.declaration.data(), requiredSize);
	*size = requiredSize;
	return D3D_OK;
}

HRESULT D3D8Device::GetVertexShaderFunction(DWORD handle, void *data, DWORD *size)
{
	const auto found = m_vertexShaders.find(handle);
	if (found == m_vertexShaders.end() || !size)
	{
		return D3DERR_INVALIDCALL;
	}
	const DWORD requiredSize = static_cast<DWORD>(found->second.program.function.size() * sizeof(DWORD));
	if (!data)
	{
		*size = requiredSize;
		return D3D_OK;
	}
	if (*size < requiredSize)
	{
		*size = requiredSize;
		return D3DERR_MOREDATA;
	}
	std::memcpy(data, found->second.program.function.data(), requiredSize);
	*size = requiredSize;
	return D3D_OK;
}

HRESULT D3D8Device::SetStreamSource(UINT stream, IDirect3DVertexBuffer8 *buffer, UINT stride)
{
	if (stream)
	{
		return D3DERR_INVALIDCALL;
	}
	D3D8VertexBuffer *typedBuffer = static_cast<D3D8VertexBuffer *>(buffer);
	if (m_vertexBuffer == typedBuffer && m_vertexStride == stride)
	{
		return D3D_OK;
	}
	if (buffer)
	{
		buffer->AddRef();
	}
	if (m_vertexBuffer)
	{
		m_vertexBuffer->Release();
	}
	m_vertexBuffer = typedBuffer;
	m_vertexStride = stride;
	return D3D_OK;
}

HRESULT D3D8Device::GetStreamSource(UINT stream, IDirect3DVertexBuffer8 **buffer, UINT *stride)
{
	if (stream || !buffer || !stride)
	{
		return D3DERR_INVALIDCALL;
	}
	*buffer = m_vertexBuffer;
	if (*buffer)
	{
		(*buffer)->AddRef();
	}
	*stride = m_vertexStride;
	return D3D_OK;
}

HRESULT D3D8Device::SetIndices(IDirect3DIndexBuffer8 *indices, UINT baseVertexIndex)
{
	D3D8IndexBuffer *typedIndices = static_cast<D3D8IndexBuffer *>(indices);
	if (m_indexBuffer == typedIndices && m_baseVertex == baseVertexIndex)
	{
		return D3D_OK;
	}
	if (indices)
	{
		indices->AddRef();
	}
	if (m_indexBuffer)
	{
		m_indexBuffer->Release();
	}
	m_indexBuffer = typedIndices;
	m_baseVertex = baseVertexIndex;
	return D3D_OK;
}

HRESULT D3D8Device::GetIndices(IDirect3DIndexBuffer8 **indices, UINT *baseVertexIndex)
{
	if (!indices || !baseVertexIndex)
	{
		return D3DERR_INVALIDCALL;
	}
	*indices = m_indexBuffer;
	if (*indices)
	{
		(*indices)->AddRef();
	}
	*baseVertexIndex = m_baseVertex;
	return D3D_OK;
}

HRESULT D3D8Device::CreatePixelShader(const DWORD *function, DWORD *handle)
{
	if (!handle || !function)
	{
		return D3DERR_INVALIDCALL;
	}
	*handle = 0;
	StoredPixelShader stored;
	if (m_backend->supportsCustomPixelShaders())
	{
		const uint32_t dwordCount = computePixelShaderDwordCount(function);
		if (dwordCount == 0u)
		{
			return D3DERR_INVALIDCALL;
		}
		const uint32_t *rawDwords = reinterpret_cast<const uint32_t *>(function);
		stored.backendHandle = m_backend->createPixelShader(rawDwords, dwordCount);
		if (stored.backendHandle == RHI::kInvalidPixelShader)
		{
			return D3DERR_INVALIDCALL;
		}
		stored.bytecode.assign(rawDwords, rawDwords + dwordCount);
	}
	else if (!parsePixelShader(function, stored.fixedProgram))
	{
		return D3DERR_INVALIDCALL;
	}
	while (!m_nextPixelShader || m_pixelShaders.contains(m_nextPixelShader))
	{
		++m_nextPixelShader;
	}
	*handle = m_nextPixelShader++;
	m_pixelShaders.emplace(*handle, std::move(stored));
	return D3D_OK;
}

HRESULT D3D8Device::SetPixelShader(DWORD handle)
{
	if (!m_recordingStateBlock && m_pixelShader == handle)
	{
		return D3D_OK;
	}
	if (handle && !m_pixelShaders.contains(handle))
	{
		return D3DERR_INVALIDCALL;
	}
	if (m_recordingStateBlock)
	{
		m_recordedStateBlock.hasPixelShader = true;
		m_recordedStateBlock.pixelShader = handle;
		return D3D_OK;
	}
	m_pixelShader = handle;
	m_combinerDirty = true;
	return D3D_OK;
}

HRESULT D3D8Device::DeletePixelShader(DWORD handle)
{
	const auto found = m_pixelShaders.find(handle);
	if (!handle || found == m_pixelShaders.end())
	{
		return D3DERR_INVALIDCALL;
	}
	if (found->second.backendHandle != RHI::kInvalidPixelShader)
	{
		m_backend->destroyPixelShader(found->second.backendHandle);
	}
	m_pixelShaders.erase(found);
	if (m_pixelShader == handle)
	{
		m_pixelShader = 0;
		m_combinerDirty = true;
	}
	return D3D_OK;
}

HRESULT D3D8Device::SetPixelShaderConstant(DWORD startRegister, const void *data, DWORD count)
{
	if (!data || startRegister + count > m_pixelShaderConstants.size())
	{
		return D3DERR_INVALIDCALL;
	}
	const float *src = static_cast<const float *>(data);
	if (m_recordingStateBlock)
	{
		for (DWORD i = 0; i < count; ++i)
		{
			std::array<float, 4> c = {};
			std::memcpy(c.data(), src + i * 4, sizeof(float) * 4);
			m_recordedStateBlock.psConstants[startRegister + i] = c;
		}
		return D3D_OK;
	}
	for (DWORD i = 0; i < count; ++i)
	{
		std::memcpy(m_pixelShaderConstants[startRegister + i].data(), src + i * 4, sizeof(float) * 4);
	}
	return D3D_OK;
}

HRESULT D3D8Device::GetPixelShaderConstant(DWORD startRegister, void *data, DWORD count)
{
	if (!data || startRegister + count > m_pixelShaderConstants.size())
	{
		return D3DERR_INVALIDCALL;
	}
	float *dst = static_cast<float *>(data);
	for (DWORD i = 0; i < count; ++i)
	{
		std::memcpy(dst + i * 4, m_pixelShaderConstants[startRegister + i].data(), sizeof(float) * 4);
	}
	return D3D_OK;
}

UINT D3D8Device::vertexCountFor(D3DPRIMITIVETYPE type, UINT primitiveCount) const
{
	switch (type)
	{
		case D3DPT_POINTLIST:     return primitiveCount;
		case D3DPT_LINELIST:      return primitiveCount * 2;
		case D3DPT_LINESTRIP:     return primitiveCount + 1;
		case D3DPT_TRIANGLELIST:  return primitiveCount * 3;
		case D3DPT_TRIANGLESTRIP:
		case D3DPT_TRIANGLEFAN:   return primitiveCount + 2;
		default:                  return 0;
	}
}

RHI::GfxPipelineState D3D8Device::buildPipelineState(D3DPRIMITIVETYPE type, bool preserveStripTopology) const
{
	RHI::GfxPipelineState state;
	switch (type)
	{
		case D3DPT_POINTLIST:
			state.topology = RHI::GfxPrimitiveTopology::PointList;
			break;
		case D3DPT_LINELIST:
			state.topology = RHI::GfxPrimitiveTopology::LineList;
			break;
		case D3DPT_LINESTRIP:
			state.topology = preserveStripTopology ? RHI::GfxPrimitiveTopology::LineStrip : RHI::GfxPrimitiveTopology::LineList;
			break;
		case D3DPT_TRIANGLESTRIP:
			state.topology = preserveStripTopology ? RHI::GfxPrimitiveTopology::TriangleStrip : RHI::GfxPrimitiveTopology::TriangleList;
			break;
		default:
			state.topology = RHI::GfxPrimitiveTopology::TriangleList;
			break;
	}
	state.alphaBlendEnable = m_renderStates[D3DRS_ALPHABLENDENABLE] != FALSE;
	state.srcBlend = mapBlendFactor(m_renderStates[D3DRS_SRCBLEND]);
	state.dstBlend = mapBlendFactor(m_renderStates[D3DRS_DESTBLEND]);
	state.blendOp = mapBlendOp(m_renderStates[D3DRS_BLENDOP]);
	state.colorWriteMask = m_renderStates[D3DRS_COLORWRITEENABLE] & 0x0fU;
	state.depthTestEnable = m_renderStates[D3DRS_ZENABLE] != D3DZB_FALSE;
	state.depthWriteEnable = m_renderStates[D3DRS_ZWRITEENABLE] != FALSE;
	state.depthFunc = mapCompareFunc(m_renderStates[D3DRS_ZFUNC]);
	switch (m_renderStates[D3DRS_CULLMODE])
	{
		case D3DCULL_CW:  state.cullMode = RHI::GfxCullMode::Front; break;
		case D3DCULL_CCW: state.cullMode = RHI::GfxCullMode::Back; break;
		default:          state.cullMode = RHI::GfxCullMode::None; break;
	}
	state.fillMode = mapFillMode(m_renderStates[D3DRS_FILLMODE]);
	state.zBias = static_cast<int32_t>(m_renderStates[D3DRS_ZBIAS]);
	state.clipPlaneMask = m_renderStates[D3DRS_CLIPPLANEENABLE] & 0x3fU;
	state.stencilEnable = m_renderStates[D3DRS_STENCILENABLE] != FALSE;
	state.stencilFunc = mapCompareFunc(m_renderStates[D3DRS_STENCILFUNC]);
	state.stencilFail = mapStencilOp(m_renderStates[D3DRS_STENCILFAIL]);
	state.stencilDepthFail = mapStencilOp(m_renderStates[D3DRS_STENCILZFAIL]);
	state.stencilPass = mapStencilOp(m_renderStates[D3DRS_STENCILPASS]);
	state.stencilReadMask = m_renderStates[D3DRS_STENCILMASK] & 0xffU;
	state.stencilWriteMask = m_renderStates[D3DRS_STENCILWRITEMASK] & 0xffU;
	state.stencilRef = m_renderStates[D3DRS_STENCILREF] & 0xffU;
	return state;
}

RHI::GfxSamplerState D3D8Device::buildSamplerState(UINT stage) const
{
	const auto &states = m_textureStates[stage];
	const DWORD maxAnisotropy = std::clamp(states[D3DTSS_MAXANISOTROPY], DWORD{ 1 }, DWORD{ 16 });
	const bool anisotropic = states[D3DTSS_MINFILTER] == D3DTEXF_ANISOTROPIC || states[D3DTSS_MAGFILTER] == D3DTEXF_ANISOTROPIC;
	RHI::GfxSamplerState sampler;
	sampler.addressU = mapAddressMode(states[D3DTSS_ADDRESSU]);
	sampler.addressV = mapAddressMode(states[D3DTSS_ADDRESSV]);
	sampler.magFilter = anisotropic ? RHI::GfxFilterMode::Linear : mapFilterMode(states[D3DTSS_MAGFILTER]);
	sampler.minFilter = anisotropic ? RHI::GfxFilterMode::Linear : mapFilterMode(states[D3DTSS_MINFILTER]);
	sampler.mipFilter = states[D3DTSS_MIPFILTER] == D3DTEXF_LINEAR ? RHI::GfxFilterMode::Linear : RHI::GfxFilterMode::Nearest;
	sampler.mipDisable = states[D3DTSS_MIPFILTER] == D3DTEXF_NONE;
	sampler.anisotropic = anisotropic;
	sampler.maxMipLevel = states[D3DTSS_MAXMIPLEVEL];
	sampler.maxAnisotropy = anisotropic ? maxAnisotropy : 1U;
	sampler.mipLodBias = std::bit_cast<float>(static_cast<uint32_t>(states[D3DTSS_MIPMAPLODBIAS]));
	sampler.borderColor = static_cast<uint32_t>(states[D3DTSS_BORDERCOLOR]);
	return sampler;
}

RHI::GfxDrawBindings D3D8Device::buildDrawBindings() const
{
	RHI::GfxDrawBindings bindings;
	for (UINT stage = 0; stage < 4U; ++stage)
	{
		if (m_textures[stage] && (m_pixelShader || m_textureStates[stage][D3DTSS_COLOROP] != D3DTOP_DISABLE))
		{
			bindings.textures[stage] = m_textures[stage]->gpuHandle();
		}
		bindings.samplers[stage] = buildSamplerState(stage);
		bindings.colorArg0[stage] = m_textureStates[stage][D3DTSS_COLORARG0];
		bindings.alphaArg0[stage] = m_textureStates[stage][D3DTSS_ALPHAARG0];
		bindings.texTransformFlags[stage] = m_textureStates[stage][D3DTSS_TEXTURETRANSFORMFLAGS];
		bindings.bumpEnvMat[stage] = {
			std::bit_cast<float>(static_cast<uint32_t>(m_textureStates[stage][D3DTSS_BUMPENVMAT00])),
			std::bit_cast<float>(static_cast<uint32_t>(m_textureStates[stage][D3DTSS_BUMPENVMAT01])),
			std::bit_cast<float>(static_cast<uint32_t>(m_textureStates[stage][D3DTSS_BUMPENVMAT10])),
			std::bit_cast<float>(static_cast<uint32_t>(m_textureStates[stage][D3DTSS_BUMPENVMAT11]))
		};
		bindings.bumpEnvLum[stage] = {
			std::bit_cast<float>(static_cast<uint32_t>(m_textureStates[stage][D3DTSS_BUMPENVLSCALE])),
			std::bit_cast<float>(static_cast<uint32_t>(m_textureStates[stage][D3DTSS_BUMPENVLOFFSET]))
		};
	}

	uint32_t pixelShaderMode = 0;
	uint32_t pixelShaderTextureCount = 0;
	if (m_pixelShader)
	{
		const auto program = m_pixelShaders.find(m_pixelShader);
		if (program != m_pixelShaders.end())
		{
			bindings.pixelShader = program->second.backendHandle;
			pixelShaderMode = program->second.fixedProgram.mode;
			pixelShaderTextureCount = program->second.fixedProgram.textureCount;
		}
		bindings.pixelShaderConstants = m_pixelShaderConstants;
	}
	const DWORD textureFactor = m_renderStates[D3DRS_TEXTUREFACTOR];
	const DWORD fogColor = m_renderStates[D3DRS_FOGCOLOR];
	bindings.uniforms = {
		m_textureStates[0][D3DTSS_COLOROP],
		m_textureStates[0][D3DTSS_COLORARG1],
		m_textureStates[0][D3DTSS_COLORARG2],
		m_textureStates[0][D3DTSS_ALPHAOP],
		m_textureStates[0][D3DTSS_ALPHAARG1],
		m_textureStates[0][D3DTSS_ALPHAARG2],
		m_textureStates[1][D3DTSS_COLOROP],
		m_textureStates[1][D3DTSS_COLORARG1],
		m_textureStates[1][D3DTSS_COLORARG2],
		m_textureStates[1][D3DTSS_ALPHAOP],
		m_textureStates[1][D3DTSS_ALPHAARG1],
		m_textureStates[1][D3DTSS_ALPHAARG2],
		m_textureStates[2][D3DTSS_COLOROP],
		m_textureStates[2][D3DTSS_COLORARG1],
		m_textureStates[2][D3DTSS_COLORARG2],
		m_textureStates[2][D3DTSS_ALPHAOP],
		m_textureStates[2][D3DTSS_ALPHAARG1],
		m_textureStates[2][D3DTSS_ALPHAARG2],
		m_textureStates[3][D3DTSS_COLOROP],
		m_textureStates[3][D3DTSS_COLORARG1],
		m_textureStates[3][D3DTSS_COLORARG2],
		m_textureStates[3][D3DTSS_ALPHAOP],
		m_textureStates[3][D3DTSS_ALPHAARG1],
		m_textureStates[3][D3DTSS_ALPHAARG2],
		{
			static_cast<float>((textureFactor >> 16) & 0xff) / 255.0f,
			static_cast<float>((textureFactor >> 8) & 0xff) / 255.0f,
			static_cast<float>(textureFactor & 0xff) / 255.0f,
			static_cast<float>((textureFactor >> 24) & 0xff) / 255.0f,
		},
		{
			static_cast<float>((fogColor >> 16) & 0xff) / 255.0f,
			static_cast<float>((fogColor >> 8) & 0xff) / 255.0f,
			static_cast<float>(fogColor & 0xff) / 255.0f,
			1.0f,
		},
		static_cast<float>(m_renderStates[D3DRS_ALPHAREF] & 0xff) / 255.0f,
		m_renderStates[D3DRS_ALPHAFUNC],
		m_renderStates[D3DRS_ALPHATESTENABLE],
		0U,
		pixelShaderMode,
		pixelShaderTextureCount,
		(m_renderStates[D3DRS_SPECULARENABLE] != FALSE) ? 1U : 0U,
		0U,
	};
	if (m_combinerDirty)
	{
		++m_combinerVersion;
		if (m_combinerVersion == 0u)
		{
			m_combinerVersion = 1u;
		}
		m_combinerDirty = false;
	}
	bindings.combinerVersion = m_combinerVersion;
	return bindings;
}

const RHI::GfxVertexUniforms &D3D8Device::getPreTransformedUniforms() const
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 XYZRHW draws only consume viewport, texCoordIndex, and fogEnable.
	if (m_preTransformedUniformsDirty)
	{
		GeneralsX::Diagnostics::PerfStats::incVertexUniformRebuild();
		m_preTransformedUniforms.viewport[0] = static_cast<float>(m_viewport.X);
		m_preTransformedUniforms.viewport[1] = static_cast<float>(m_viewport.Y);
		m_preTransformedUniforms.viewport[2] = static_cast<float>(m_viewport.Width);
		m_preTransformedUniforms.viewport[3] = static_cast<float>(m_viewport.Height);
		for (uint32_t stage = 0u; stage < 4u; ++stage)
		{
			m_preTransformedUniforms.texCoordIndex[stage] = m_textureStates[stage][D3DTSS_TEXCOORDINDEX];
		}
		m_preTransformedUniforms.fogEnable = (m_renderStates[D3DRS_FOGENABLE] != FALSE) ? 1u : 0u;
		m_preTransformedUniforms.version = m_vertexUniformVersion++;
		m_preTransformedUniformsDirty = false;
	}
	return m_preTransformedUniforms;
}

const RHI::GfxVertexUniforms &D3D8Device::getVertexUniforms() const
{
	updateVertexUniforms();
	return m_cachedVertexUniforms;
}

void D3D8Device::updateVertexUniforms() const
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Incrementally update dirty vertex uniform blocks and defer normalMatrix.
	const uint32_t mask = m_vertexUniformDirtyMask;
	RHI::GfxVertexUniforms &uniforms = m_cachedVertexUniforms;
	const bool needNormalCheck = (mask & (kVuDirtyWorld | kVuDirtyView | kVuDirtyTex | kVuDirtyRenderState)) != 0u || !m_normalMatrixValid;
	if (mask == 0u && !needNormalCheck)
	{
		return;
	}

	auto copyColorValue = [](const D3DCOLORVALUE &c, float dst[4]) {
		dst[0] = c.r;
		dst[1] = c.g;
		dst[2] = c.b;
		dst[3] = c.a;
	};

	if (mask != 0u)
	{
		GeneralsX::Diagnostics::PerfStats::incVertexUniformRebuild();
		const D3DMATRIX &worldMatrix = m_standardTransforms[0];
		const D3DMATRIX &viewMatrix = m_standardTransforms[1];
		const D3DMATRIX &projMatrix = m_standardTransforms[2];

		if (mask & (kVuDirtyWorld | kVuDirtyView))
		{
			if (mask & kVuDirtyWorld)
			{
				copyMatrix(worldMatrix, uniforms.world);
			}
			if (mask & kVuDirtyView)
			{
				copyMatrix(viewMatrix, uniforms.view);
			}
			m_cachedWorldView = multiplyMatrices(worldMatrix, viewMatrix);
			copyMatrix(m_cachedWorldView, uniforms.worldView);
			m_normalMatrixValid = false;
		}
		if (mask & (kVuDirtyWorld | kVuDirtyView | kVuDirtyProj))
		{
			if (mask & kVuDirtyProj)
			{
				copyMatrix(projMatrix, uniforms.projection);
			}
			const D3DMATRIX worldViewProj = multiplyMatrices(m_cachedWorldView, projMatrix);
			copyMatrix(worldViewProj, uniforms.worldViewProj);
		}
		if (mask & kVuDirtyTex)
		{
			for (uint32_t stage = 0u; stage < 4u; ++stage)
			{
				copyMatrix(m_standardTransforms[3u + stage], uniforms.textureMatrices[stage]);
				uniforms.texCoordIndex[stage] = m_textureStates[stage][D3DTSS_TEXCOORDINDEX];
				uniforms.texTransformFlags[stage] = m_textureStates[stage][D3DTSS_TEXTURETRANSFORMFLAGS];
			}
		}
		if (mask & kVuDirtyViewport)
		{
			uniforms.viewport[0] = static_cast<float>(m_viewport.X);
			uniforms.viewport[1] = static_cast<float>(m_viewport.Y);
			uniforms.viewport[2] = static_cast<float>(m_viewport.Width);
			uniforms.viewport[3] = static_cast<float>(m_viewport.Height);
		}
		if (mask & kVuDirtyMaterial)
		{
			copyColorValue(m_material.Diffuse, uniforms.materialDiffuse);
			copyColorValue(m_material.Ambient, uniforms.materialAmbient);
			copyColorValue(m_material.Specular, uniforms.materialSpecular);
			copyColorValue(m_material.Emissive, uniforms.materialEmissive);
			uniforms.materialPower = m_material.Power;

			const DWORD ambientColor = m_renderStates[D3DRS_AMBIENT];
			uniforms.globalAmbient[0] = static_cast<float>((ambientColor >> 16) & 0xff) / 255.0f;
			uniforms.globalAmbient[1] = static_cast<float>((ambientColor >> 8) & 0xff) / 255.0f;
			uniforms.globalAmbient[2] = static_cast<float>(ambientColor & 0xff) / 255.0f;
			uniforms.globalAmbient[3] = static_cast<float>((ambientColor >> 24) & 0xff) / 255.0f;
		}
		if (mask & kVuDirtyClipPlanes)
		{
			uniforms.clipPlaneMask = m_renderStates[D3DRS_CLIPPLANEENABLE] & 0x3fu;
			for (uint32_t planeIdx = 0u; planeIdx < 6u; ++planeIdx)
			{
				std::memcpy(uniforms.clipPlanes[planeIdx], m_clipPlanes[planeIdx].data(), sizeof(float) * 4);
			}
		}
		if (mask & kVuDirtyRenderState)
		{
			uniforms.lightingEnable = (m_renderStates[D3DRS_LIGHTING] != FALSE) ? 1u : 0u;
			uniforms.colorVertex = (m_renderStates[D3DRS_COLORVERTEX] != FALSE) ? 1u : 0u;
			uniforms.normalizeNormals = (m_renderStates[D3DRS_NORMALIZENORMALS] != FALSE) ? 1u : 0u;
			uniforms.specularEnable = (m_renderStates[D3DRS_SPECULARENABLE] != FALSE) ? 1u : 0u;
			uniforms.localViewer = (m_renderStates[D3DRS_LOCALVIEWER] != FALSE) ? 1u : 0u;
			uniforms.diffuseSource = m_renderStates[D3DRS_DIFFUSEMATERIALSOURCE];
			uniforms.ambientSource = m_renderStates[D3DRS_AMBIENTMATERIALSOURCE];
			uniforms.emissiveSource = m_renderStates[D3DRS_EMISSIVEMATERIALSOURCE];
			uniforms.specularSource = m_renderStates[D3DRS_SPECULARMATERIALSOURCE];

			uniforms.fogEnable = (m_renderStates[D3DRS_FOGENABLE] != FALSE) ? 1u : 0u;
			uniforms.fogVertexMode = m_renderStates[D3DRS_FOGVERTEXMODE];
			uniforms.rangeFogEnable = (m_renderStates[D3DRS_RANGEFOGENABLE] != FALSE) ? 1u : 0u;
			uniforms.fogStart = std::bit_cast<float>(m_renderStates[D3DRS_FOGSTART]);
			uniforms.fogEnd = std::bit_cast<float>(m_renderStates[D3DRS_FOGEND]);
			uniforms.fogDensity = std::bit_cast<float>(m_renderStates[D3DRS_FOGDENSITY]);
		}
		if (mask & kVuDirtyLights)
		{
			for (uint32_t i = 0u; i < 8u; ++i)
			{
				RHI::GfxLightData &dst = uniforms.lights[i];
				if (m_fixedLightEnabled[i] == FALSE || !m_fixedLightSet[i])
				{
					dst = {};
					continue;
				}
				const D3DLIGHT8 &src = m_fixedLights[i];
				dst.type = static_cast<uint32_t>(src.Type);
				dst.enabled = 1u;
				dst.range = src.Range;
				dst.falloff = src.Falloff;
				dst.position[0] = src.Position.x;
				dst.position[1] = src.Position.y;
				dst.position[2] = src.Position.z;
				dst.position[3] = 1.0f;
				dst.direction[0] = src.Direction.x;
				dst.direction[1] = src.Direction.y;
				dst.direction[2] = src.Direction.z;
				dst.direction[3] = 0.0f;
				copyColorValue(src.Diffuse, dst.diffuse);
				copyColorValue(src.Ambient, dst.ambient);
				copyColorValue(src.Specular, dst.specular);
				dst.attenuation[0] = src.Attenuation0;
				dst.attenuation[1] = src.Attenuation1;
				dst.attenuation[2] = src.Attenuation2;
				dst.spotAngles[0] = m_fixedLightCosHalfTheta[i];
				dst.spotAngles[1] = m_fixedLightCosHalfPhi[i];
				dst.spotAngles[2] = src.Theta;
				dst.spotAngles[3] = src.Phi;
			}
		}
		m_vertexUniformDirtyMask = 0u;
	}

	bool updatedNormalMatrix = false;
	if (!m_normalMatrixValid)
	{
		bool needsNormalMatrix = (uniforms.lightingEnable != 0u);
		if (!needsNormalMatrix)
		{
			for (uint32_t stage = 0u; stage < 4u; ++stage)
			{
				const DWORD genMode = uniforms.texCoordIndex[stage] & 0xffff0000u;
				if (genMode == D3DTSS_TCI_CAMERASPACENORMAL || genMode == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR)
				{
					needsNormalMatrix = true;
					break;
				}
			}
		}
		if (needsNormalMatrix)
		{
			const D3DMATRIX identity = makeIdentityMatrix();
			const D3DMATRIX &worldView = m_cachedWorldView;
			const float det =
				worldView.m[0][0] * (worldView.m[1][1] * worldView.m[2][2] - worldView.m[1][2] * worldView.m[2][1]) -
				worldView.m[0][1] * (worldView.m[1][0] * worldView.m[2][2] - worldView.m[1][2] * worldView.m[2][0]) +
				worldView.m[0][2] * (worldView.m[1][0] * worldView.m[2][1] - worldView.m[1][1] * worldView.m[2][0]);
			copyMatrix(identity, uniforms.normalMatrix);
			if (std::abs(det) > 1.0e-20f)
			{
				const float invDet = 1.0f / det;
				uniforms.normalMatrix[0]  = (worldView.m[1][1] * worldView.m[2][2] - worldView.m[1][2] * worldView.m[2][1]) * invDet;
				uniforms.normalMatrix[1]  = (worldView.m[1][2] * worldView.m[2][0] - worldView.m[1][0] * worldView.m[2][2]) * invDet;
				uniforms.normalMatrix[2]  = (worldView.m[1][0] * worldView.m[2][1] - worldView.m[1][1] * worldView.m[2][0]) * invDet;
				uniforms.normalMatrix[4]  = (worldView.m[0][2] * worldView.m[2][1] - worldView.m[0][1] * worldView.m[2][2]) * invDet;
				uniforms.normalMatrix[5]  = (worldView.m[0][0] * worldView.m[2][2] - worldView.m[0][2] * worldView.m[2][0]) * invDet;
				uniforms.normalMatrix[6]  = (worldView.m[0][1] * worldView.m[2][0] - worldView.m[0][0] * worldView.m[2][1]) * invDet;
				uniforms.normalMatrix[8]  = (worldView.m[0][1] * worldView.m[1][2] - worldView.m[0][2] * worldView.m[1][1]) * invDet;
				uniforms.normalMatrix[9]  = (worldView.m[0][2] * worldView.m[1][0] - worldView.m[0][0] * worldView.m[1][2]) * invDet;
				uniforms.normalMatrix[10] = (worldView.m[0][0] * worldView.m[1][1] - worldView.m[0][1] * worldView.m[1][0]) * invDet;
			}
			m_normalMatrixValid = true;
			updatedNormalMatrix = true;
		}
	}

	if (mask != 0u || updatedNormalMatrix)
	{
		uniforms.version = m_vertexUniformVersion++;
	}
}

bool D3D8Device::canUseGpuFixedFunctionDraw(D3DPRIMITIVETYPE type) const
{
	(void)type;
	return m_parent->adapterInfo().supportsGpuFixedFunction &&
		(m_vertexShaders.empty() || !m_vertexShaders.contains(m_vertexShader));
}

bool D3D8Device::lookupFvfLayout(DWORD fvf, UINT stride, RHI::GfxVertexLayout &outLayout) const
{
	const size_t slot = (static_cast<size_t>(fvf) ^ (static_cast<size_t>(stride) * 2654435761u)) % kFvfLayoutCacheSize;
	FvfLayoutCacheEntry &entry = m_fvfLayoutCache[slot];
	if (entry.valid && entry.fvf == fvf && entry.stride == stride)
	{
		outLayout = entry.layout;
		return true;
	}
	RHI::GfxVertexLayout built;
	if (!buildVertexLayoutFromFVF(fvf, stride, built))
	{
		return false;
	}
	entry.valid = true;
	entry.fvf = fvf;
	entry.stride = stride;
	entry.layout = built;
	outLayout = built;
	return true;
}

void D3D8Device::resetUpRingState()
{
	m_upVertexBufferOffset = 0u;
	m_upVertexNeedsDiscard = true;
	m_upIndexBufferOffset = 0u;
	m_upIndexNeedsDiscard = true;
}

bool D3D8Device::uploadUpScratchData(
	RHI::BufferHandle &handle,
	size_t &capacity,
	size_t &offset,
	bool &needsDiscard,
	RHI::GfxBufferType type,
	size_t minCapacity,
	const void *data,
	size_t sizeBytes,
	uint32_t &outOffsetBytes)
{
	if (!data || sizeBytes == 0u)
	{
		return false;
	}
	if (handle == RHI::kInvalidBuffer || capacity < sizeBytes)
	{
		if (handle != RHI::kInvalidBuffer)
		{
			m_backend->destroyBuffer(handle);
			handle = RHI::kInvalidBuffer;
			capacity = 0u;
		}
		size_t newCapacity = (std::max)(minCapacity, (sizeBytes + 4095u) & ~size_t(4095u));
		RHI::GfxBufferDesc desc;
		desc.type = type;
		desc.usage = RHI::GfxBufferUsage::Dynamic;
		desc.sizeBytes = static_cast<uint32_t>(newCapacity);
		handle = m_backend->createBuffer(desc);
		if (handle == RHI::kInvalidBuffer)
		{
			return false;
		}
		capacity = newCapacity;
		offset = 0u;
		needsDiscard = true;
	}
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Sub-allocate Draw*UP payloads via NoOverwrite ring within each frame
	const size_t alignedOffset = (offset + 15u) & ~size_t(15u);
	const bool wrap = needsDiscard || (alignedOffset + sizeBytes > capacity);
	const size_t uploadOffset = wrap ? 0u : alignedOffset;
	const RHI::GfxBufferUpdateMode mode = wrap ? RHI::GfxBufferUpdateMode::Discard : RHI::GfxBufferUpdateMode::NoOverwrite;
	if (!m_backend->updateBuffer(handle, static_cast<uint32_t>(uploadOffset), data, static_cast<uint32_t>(sizeBytes), mode))
	{
		return false;
	}
	GeneralsX::Diagnostics::PerfStats::incBufferUpload();
	needsDiscard = false;
	offset = uploadOffset + sizeBytes;
	outOffsetBytes = static_cast<uint32_t>(uploadOffset);
	return true;
}

RHI::BufferHandle D3D8Device::ensureFanIndexBuffer(uint32_t primitiveCount)
{
	if (primitiveCount == 0u)
	{
		return RHI::kInvalidBuffer;
	}
	if (m_fanIndexBuffer != RHI::kInvalidBuffer && m_fanIndexPrimCapacity >= primitiveCount)
	{
		return m_fanIndexBuffer;
	}
	const uint32_t newPrimCapacity = (std::max)(primitiveCount, m_fanIndexPrimCapacity ? (m_fanIndexPrimCapacity * 2u) : 64u);
	const size_t requiredBytes = static_cast<size_t>(newPrimCapacity) * 3u * sizeof(uint32_t);
	if (m_fanIndexBuffer != RHI::kInvalidBuffer)
	{
		m_backend->destroyBuffer(m_fanIndexBuffer);
		m_fanIndexBuffer = RHI::kInvalidBuffer;
		m_fanIndexPrimCapacity = 0u;
	}
	RHI::GfxBufferDesc desc;
	desc.type = RHI::GfxBufferType::Index;
	desc.usage = RHI::GfxBufferUsage::Dynamic;
	desc.sizeBytes = static_cast<uint32_t>(requiredBytes);
	m_fanIndexBuffer = m_backend->createBuffer(desc);
	if (m_fanIndexBuffer == RHI::kInvalidBuffer)
	{
		return RHI::kInvalidBuffer;
	}
	m_scratchIndices.resize(static_cast<size_t>(newPrimCapacity) * 3u);
	for (uint32_t i = 0u; i < newPrimCapacity; ++i)
	{
		m_scratchIndices[static_cast<size_t>(i) * 3u + 0u] = 0u;
		m_scratchIndices[static_cast<size_t>(i) * 3u + 1u] = i + 1u;
		m_scratchIndices[static_cast<size_t>(i) * 3u + 2u] = i + 2u;
	}
	if (!m_backend->updateBuffer(
			m_fanIndexBuffer,
			0u,
			m_scratchIndices.data(),
			static_cast<uint32_t>(requiredBytes),
			RHI::GfxBufferUpdateMode::Discard))
	{
		m_backend->destroyBuffer(m_fanIndexBuffer);
		m_fanIndexBuffer = RHI::kInvalidBuffer;
		m_fanIndexPrimCapacity = 0u;
		return RHI::kInvalidBuffer;
	}
	m_fanIndexPrimCapacity = newPrimCapacity;
	return m_fanIndexBuffer;
}

void D3D8Device::releaseInternalGpuBuffers()
{
	if (m_upVertexBuffer != RHI::kInvalidBuffer)
	{
		m_backend->destroyBuffer(m_upVertexBuffer);
		m_upVertexBuffer = RHI::kInvalidBuffer;
		m_upVertexBufferSize = 0u;
	}
	if (m_upIndexBuffer != RHI::kInvalidBuffer)
	{
		m_backend->destroyBuffer(m_upIndexBuffer);
		m_upIndexBuffer = RHI::kInvalidBuffer;
		m_upIndexBufferSize = 0u;
	}
	if (m_fanIndexBuffer != RHI::kInvalidBuffer)
	{
		m_backend->destroyBuffer(m_fanIndexBuffer);
		m_fanIndexBuffer = RHI::kInvalidBuffer;
		m_fanIndexPrimCapacity = 0u;
	}
	resetUpRingState();
}

HRESULT D3D8Device::tryDrawGpuBuffers(
	D3DPRIMITIVETYPE type,
	UINT stride,
	RHI::BufferHandle vbHandle,
	uint32_t vertexOffsetBytes,
	uint32_t vertexCount,
	RHI::BufferHandle ibHandle,
	RHI::GfxIndexFormat indexFormat,
	uint32_t indexStart,
	uint32_t indexCount,
	int32_t baseVertex,
	bool &outHandled,
	const RHI::GfxRigidInstanceData *instanceData,
	uint32_t instanceCount)
{
	outHandled = false;
	if (!m_parent->adapterInfo().supportsGpuFixedFunction || vbHandle == RHI::kInvalidBuffer || stride == 0u)
	{
		return D3D_OK;
	}

	const auto vsIt = m_vertexShaders.empty() ? m_vertexShaders.end() : m_vertexShaders.find(m_vertexShader);
	const bool useCustomVs = (vsIt != m_vertexShaders.end()) &&
		(vsIt->second.backendHandle != RHI::kInvalidVertexShader);

	RHI::GfxVertexLayout layout;
	if (useCustomVs)
	{
		layout.stride = stride;
	}
	else if (vsIt == m_vertexShaders.end())
	{
		const DWORD fvf = m_vertexShader ? m_vertexShader : (m_vertexBuffer ? m_vertexBuffer->fvf() : D3DFVF_XYZ);
		if (!lookupFvfLayout(fvf, stride, layout))
		{
			return D3D_OK;
		}
	}
	else
	{
		return D3D_OK;
	}

	if (FAILED(ensurePass(0, 0, 1.0f, 0)))
	{
		outHandled = true;
		return D3DERR_INVALIDCALL;
	}

	RHI::GfxGpuDrawDesc drawDesc;
	drawDesc.pipeline = buildPipelineState(type, true);
	drawDesc.bindings = buildDrawBindings();
	drawDesc.vertexLayout = layout;
	if (useCustomVs)
	{
		m_customVsUniforms.viewport[0] = static_cast<float>(m_viewport.X);
		m_customVsUniforms.viewport[1] = static_cast<float>(m_viewport.Y);
		m_customVsUniforms.viewport[2] = static_cast<float>(m_viewport.Width);
		m_customVsUniforms.viewport[3] = static_cast<float>(m_viewport.Height);
		m_customVsUniforms.fogEnable = (m_renderStates[D3DRS_FOGENABLE] != FALSE) ? 1u : 0u;
		drawDesc.vertexUniforms = &m_customVsUniforms;
		drawDesc.vertexShader = vsIt->second.backendHandle;
		drawDesc.vertexShaderConstants = &m_vertexShaderConstants;
	}
	else if (layout.preTransformed)
	{
		drawDesc.vertexUniforms = &getPreTransformedUniforms();
	}
	else
	{
		drawDesc.vertexUniforms = &getVertexUniforms();
	}
	drawDesc.vertexBuffer = vbHandle;
	drawDesc.vertexOffsetBytes = vertexOffsetBytes;
	drawDesc.vertexCount = vertexCount;
	drawDesc.indexBuffer = ibHandle;
	drawDesc.indexFormat = indexFormat;
	drawDesc.indexStart = indexStart;
	drawDesc.indexCount = indexCount;
	drawDesc.baseVertex = baseVertex;
	drawDesc.instanceData = instanceData;
	drawDesc.instanceCount = instanceCount > 0u ? instanceCount : 1u;
	outHandled = true;
	GeneralsX::Diagnostics::PerfStats::incDrawCall();
	const bool ok = m_backend->drawGpuBuffers(drawDesc);
	if (ok && drawDesc.instanceData != nullptr && drawDesc.instanceCount > 1u)
	{
		GeneralsX::Diagnostics::PerfStats::addInstancedDraw(drawDesc.instanceCount);
	}
	return ok ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
}

bool D3D8Device::supportsGpuInstancing() const
{
	const RHI::GfxAdapterInfo &info = m_parent->adapterInfo();
	return info.supportsGpuFixedFunction && info.supportsGpuInstancing;
}

bool D3D8Device::drawIndexedInstanced(
	D3DPRIMITIVETYPE type,
	UINT minIndex,
	UINT vertexCount,
	UINT startIndex,
	UINT primitiveCount,
	const RHI::GfxRigidInstanceData *instances,
	UINT instanceCount)
{
	if (!supportsGpuInstancing() ||
		!instances ||
		instanceCount < 2u ||
		!m_vertexBuffer ||
		!m_indexBuffer ||
		!m_vertexStride ||
		primitiveCount == 0u ||
		(type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP))
	{
		return false;
	}
	if (!m_vertexShaders.empty() && m_vertexShaders.find(m_vertexShader) != m_vertexShaders.end())
	{
		return false;
	}
	// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Clip planes require world-space positions; fall back to ffp_vs.
	if (m_renderStates[D3DRS_CLIPPLANEENABLE] != 0u)
	{
		return false;
	}
	const D3DMATRIX &viewMatrix = m_standardTransforms[1];
	if (viewMatrix.m[0][3] != 0.0f ||
		viewMatrix.m[1][3] != 0.0f ||
		viewMatrix.m[2][3] != 0.0f ||
		viewMatrix.m[3][3] != 1.0f)
	{
		return false;
	}

	const UINT indexCount = vertexCountFor(type, primitiveCount);
	const UINT indexSize = m_indexBuffer->format() == D3DFMT_INDEX32 ? 4u : 2u;
	const size_t indexOffset = static_cast<size_t>(startIndex) * indexSize;
	const size_t vertexOffset = static_cast<size_t>(m_baseVertex + minIndex) * m_vertexStride;
	if (indexOffset + static_cast<size_t>(indexCount) * indexSize > m_indexBuffer->size() ||
		vertexOffset + static_cast<size_t>(vertexCount) * m_vertexStride > m_vertexBuffer->size())
	{
		return false;
	}

	const RHI::BufferHandle vbHandle = m_vertexBuffer->ensureGpuBuffer();
	const RHI::BufferHandle ibHandle = m_indexBuffer->ensureGpuBuffer();
	if (vbHandle == RHI::kInvalidBuffer || ibHandle == RHI::kInvalidBuffer)
	{
		return false;
	}

	// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Premultiply each instance world matrix with view using multiplyMatrices()
	// so ffp_instanced_vs executes the exact same worldView * localPos + projection * cameraPos math as ffp_vs.
	m_stagedInstancedWorldViews.resize(instanceCount);
	for (UINT i = 0u; i < instanceCount; ++i)
	{
		D3DMATRIX instWorld;
		instWorld.m[0][0] = instances[i].row0[0]; instWorld.m[0][1] = instances[i].row1[0]; instWorld.m[0][2] = instances[i].row2[0]; instWorld.m[0][3] = 0.0f;
		instWorld.m[1][0] = instances[i].row0[1]; instWorld.m[1][1] = instances[i].row1[1]; instWorld.m[1][2] = instances[i].row2[1]; instWorld.m[1][3] = 0.0f;
		instWorld.m[2][0] = instances[i].row0[2]; instWorld.m[2][1] = instances[i].row1[2]; instWorld.m[2][2] = instances[i].row2[2]; instWorld.m[2][3] = 0.0f;
		instWorld.m[3][0] = instances[i].row0[3]; instWorld.m[3][1] = instances[i].row1[3]; instWorld.m[3][2] = instances[i].row2[3]; instWorld.m[3][3] = 1.0f;
		const D3DMATRIX instWorldView = multiplyMatrices(instWorld, viewMatrix);
		RHI::GfxRigidInstanceData &dst = m_stagedInstancedWorldViews[i];
		dst.row0[0] = instWorldView.m[0][0]; dst.row0[1] = instWorldView.m[1][0]; dst.row0[2] = instWorldView.m[2][0]; dst.row0[3] = instWorldView.m[3][0];
		dst.row1[0] = instWorldView.m[0][1]; dst.row1[1] = instWorldView.m[1][1]; dst.row1[2] = instWorldView.m[2][1]; dst.row1[3] = instWorldView.m[3][1];
		dst.row2[0] = instWorldView.m[0][2]; dst.row2[1] = instWorldView.m[1][2]; dst.row2[2] = instWorldView.m[2][2]; dst.row2[3] = instWorldView.m[3][2];
	}

	const RHI::GfxIndexFormat idxFmt = (m_indexBuffer->format() == D3DFMT_INDEX32)
		? RHI::GfxIndexFormat::UInt32
		: RHI::GfxIndexFormat::UInt16;
	bool handled = false;
	const HRESULT hr = tryDrawGpuBuffers(
		type,
		m_vertexStride,
		vbHandle,
		0u,
		vertexCount,
		ibHandle,
		idxFmt,
		startIndex,
		indexCount,
		static_cast<int32_t>(m_baseVertex),
		handled,
		m_stagedInstancedWorldViews.data(),
		instanceCount);
	return handled && SUCCEEDED(hr);
}

bool D3D8Device::supportsGpuBillboardInstancing() const
{
	const RHI::GfxAdapterInfo &info = m_parent->adapterInfo();
	return info.supportsGpuFixedFunction && info.supportsGpuBillboardInstancing;
}

bool D3D8Device::drawBillboardsInstanced(
	const RHI::GfxBillboardInstanceData *instances,
	UINT instanceCount)
{
	if (!supportsGpuBillboardInstancing() ||
		!instances ||
		instanceCount == 0u)
	{
		return false;
	}
	if (!m_vertexShaders.empty() && m_vertexShaders.find(m_vertexShader) != m_vertexShaders.end())
	{
		return false;
	}
	if (m_textureStates[0][D3DTSS_TEXCOORDINDEX] != 0u ||
		(m_textureStates[0][D3DTSS_TEXTURETRANSFORMFLAGS] & 0xffu) != 0u)
	{
		return false;
	}
	if (FAILED(ensurePass(0, 0, 1.0f, 0)))
	{
		return false;
	}

	RHI::GfxBillboardDrawDesc drawDesc;
	drawDesc.pipeline = buildPipelineState(D3DPT_TRIANGLELIST, true);
	drawDesc.bindings = buildDrawBindings();
	drawDesc.vertexUniforms = &getVertexUniforms();
	drawDesc.instances = instances;
	drawDesc.instanceCount = instanceCount;
	GeneralsX::Diagnostics::PerfStats::incDrawCall();
	const bool ok = m_backend->drawGpuBillboards(drawDesc);
	if (ok)
	{
		GeneralsX::Diagnostics::PerfStats::addBillboardDraw(instanceCount);
	}
	return ok;
}

RHI::GfxCanonicalVertex D3D8Device::convertVertex(const uint8_t *source, UINT stride) const
{
	const auto programmableShader = m_vertexShaders.find(m_vertexShader);
	if (programmableShader != m_vertexShaders.end())
	{
		RHI::GfxCanonicalVertex evaluated = evaluateVertexShader(
			programmableShader->second.program,
			m_vertexShaderConstants,
			m_viewport.Width,
			m_viewport.Height,
			source,
			stride);
		if (m_renderStates[D3DRS_FOGENABLE] == FALSE)
		{
			evaluated.fog = 1.0f;
		}
		return evaluated;
	}

	RHI::GfxCanonicalVertex output = {};
	std::fill(std::begin(output.color), std::end(output.color), 1.0f);
	output.fog = 1.0f;
	const DWORD fvf = m_vertexShader ? m_vertexShader : (m_vertexBuffer ? m_vertexBuffer->fvf() : D3DFVF_XYZ);
	const DWORD positionType = fvf & D3DFVF_POSITION_MASK;
	UINT offset = 0;
	std::array<float, 4> cameraPosition = {};
	const D3DMATRIX &worldMatrix = m_standardTransforms[0];
	const D3DMATRIX &viewMatrix = m_standardTransforms[1];
	auto transform = [](const std::array<float, 4> &input, const D3DMATRIX &matrix) {
		std::array<float, 4> result = {};
		for (int column = 0; column < 4; ++column)
		{
			for (int row = 0; row < 4; ++row)
			{
				result[column] += input[row] * matrix.m[row][column];
			}
		}
		return result;
	};
	if (positionType == D3DFVF_XYZRHW)
	{
		const float *position = reinterpret_cast<const float *>(source);
		const float vpWidth = m_viewport.Width ? static_cast<float>(m_viewport.Width) : 1.0f;
		const float vpHeight = m_viewport.Height ? static_cast<float>(m_viewport.Height) : 1.0f;
		output.position[0] = ((position[0] - static_cast<float>(m_viewport.X)) / vpWidth) * 2.0f - 1.0f;
		output.position[1] = 1.0f - ((position[1] - static_cast<float>(m_viewport.Y)) / vpHeight) * 2.0f;
		output.position[2] = position[2];
		output.position[3] = 1.0f;
		offset = 4 * sizeof(float);
	}
	else
	{
		std::array<float, 4> position = {
			reinterpret_cast<const float *>(source)[0],
			reinterpret_cast<const float *>(source)[1],
			reinterpret_cast<const float *>(source)[2],
			1.0f,
		};
		position = transform(position, worldMatrix);
		cameraPosition = transform(position, viewMatrix);
		position = transform(cameraPosition, m_standardTransforms[2]);
		std::copy(position.begin(), position.end(), output.position);
		offset = 3 * sizeof(float);
		if (positionType >= D3DFVF_XYZB1 && positionType <= D3DFVF_XYZB5)
		{
			offset += ((positionType - D3DFVF_XYZB1) / 2 + 1) * sizeof(float);
		}
	}
	if (m_viewport.Width > 0 && m_viewport.Height > 0)
	{
		output.position[0] += output.position[3] / static_cast<float>(m_viewport.Width);
		output.position[1] -= output.position[3] / static_cast<float>(m_viewport.Height);
	}
	std::array<float, 3> cameraNormal = {};
	if (fvf & D3DFVF_NORMAL)
	{
		const float *normal = reinterpret_cast<const float *>(source + offset);
		float worldView[3][3] = {};
		for (int row = 0; row < 3; ++row)
		{
			for (int column = 0; column < 3; ++column)
			{
				for (int index = 0; index < 3; ++index)
				{
					worldView[row][column] += worldMatrix.m[row][index] * viewMatrix.m[index][column];
				}
			}
		}
		const float determinant =
			worldView[0][0] * (worldView[1][1] * worldView[2][2] - worldView[1][2] * worldView[2][1]) -
			worldView[0][1] * (worldView[1][0] * worldView[2][2] - worldView[1][2] * worldView[2][0]) +
			worldView[0][2] * (worldView[1][0] * worldView[2][1] - worldView[1][1] * worldView[2][0]);
		if (std::abs(determinant) > 1.0e-20f)
		{
			const float inverseDeterminant = 1.0f / determinant;
			const float inverse[3][3] = {
				{ (worldView[1][1] * worldView[2][2] - worldView[1][2] * worldView[2][1]) * inverseDeterminant,
				  (worldView[0][2] * worldView[2][1] - worldView[0][1] * worldView[2][2]) * inverseDeterminant,
				  (worldView[0][1] * worldView[1][2] - worldView[0][2] * worldView[1][1]) * inverseDeterminant },
				{ (worldView[1][2] * worldView[2][0] - worldView[1][0] * worldView[2][2]) * inverseDeterminant,
				  (worldView[0][0] * worldView[2][2] - worldView[0][2] * worldView[2][0]) * inverseDeterminant,
				  (worldView[0][2] * worldView[1][0] - worldView[0][0] * worldView[1][2]) * inverseDeterminant },
				{ (worldView[1][0] * worldView[2][1] - worldView[1][1] * worldView[2][0]) * inverseDeterminant,
				  (worldView[0][1] * worldView[2][0] - worldView[0][0] * worldView[2][1]) * inverseDeterminant,
				  (worldView[0][0] * worldView[1][1] - worldView[0][1] * worldView[1][0]) * inverseDeterminant }
			};
			for (int column = 0; column < 3; ++column)
			{
				for (int row = 0; row < 3; ++row)
				{
					cameraNormal[column] += normal[row] * inverse[column][row];
				}
			}
		}
		offset += 3 * sizeof(float);
		if (m_renderStates[D3DRS_NORMALIZENORMALS] != FALSE)
		{
			const float length = std::sqrt(cameraNormal[0] * cameraNormal[0] + cameraNormal[1] * cameraNormal[1] + cameraNormal[2] * cameraNormal[2]);
			if (length > 0.0f)
			{
				for (float &component : cameraNormal)
				{
					component /= length;
				}
			}
		}
	}
	if (positionType != D3DFVF_XYZRHW && m_renderStates[D3DRS_FOGENABLE] != FALSE)
	{
		const DWORD fogMode = m_renderStates[D3DRS_FOGVERTEXMODE];
		const float fogDistance = m_renderStates[D3DRS_RANGEFOGENABLE] != FALSE
			? std::sqrt(cameraPosition[0] * cameraPosition[0] + cameraPosition[1] * cameraPosition[1] + cameraPosition[2] * cameraPosition[2])
			: std::abs(cameraPosition[2]);
		const float fogDensity = std::bit_cast<float>(m_renderStates[D3DRS_FOGDENSITY]);
		switch (fogMode)
		{
			case D3DFOG_LINEAR:
			{
				const float fogStart = std::bit_cast<float>(m_renderStates[D3DRS_FOGSTART]);
				const float fogEnd = std::bit_cast<float>(m_renderStates[D3DRS_FOGEND]);
				output.fog = fogEnd == fogStart ? (fogDistance <= fogEnd ? 1.0f : 0.0f)
					: (fogEnd - fogDistance) / (fogEnd - fogStart);
				break;
			}
			case D3DFOG_EXP:
				output.fog = std::exp(-fogDensity * fogDistance);
				break;
			case D3DFOG_EXP2:
			{
				const float densityDistance = fogDensity * fogDistance;
				output.fog = std::exp(-densityDistance * densityDistance);
				break;
			}
			default:
				break;
		}
		output.fog = std::clamp(output.fog, 0.0f, 1.0f);
	}
	if (fvf & D3DFVF_PSIZE)
	{
		offset += sizeof(float);
	}
	std::array<float, 4> diffuse = { 1.0f, 1.0f, 1.0f, 1.0f };
	std::array<float, 4> specular = {};
	if (fvf & D3DFVF_DIFFUSE)
	{
		const DWORD color = *reinterpret_cast<const DWORD *>(source + offset);
		diffuse[0] = static_cast<float>((color >> 16) & 0xff) / 255.0f;
		diffuse[1] = static_cast<float>((color >> 8) & 0xff) / 255.0f;
		diffuse[2] = static_cast<float>(color & 0xff) / 255.0f;
		diffuse[3] = static_cast<float>((color >> 24) & 0xff) / 255.0f;
		offset += sizeof(DWORD);
	}
	if (fvf & D3DFVF_SPECULAR)
	{
		const DWORD color = *reinterpret_cast<const DWORD *>(source + offset);
		specular[0] = static_cast<float>((color >> 16) & 0xff) / 255.0f;
		specular[1] = static_cast<float>((color >> 8) & 0xff) / 255.0f;
		specular[2] = static_cast<float>(color & 0xff) / 255.0f;
		specular[3] = static_cast<float>((color >> 24) & 0xff) / 255.0f;
		if (m_renderStates[D3DRS_FOGENABLE] != FALSE && m_renderStates[D3DRS_FOGVERTEXMODE] == D3DFOG_NONE)
		{
			output.fog = specular[3];
		}
		offset += sizeof(DWORD);
	}
	std::copy(diffuse.begin(), diffuse.end(), output.color);
	if (positionType != D3DFVF_XYZRHW && m_renderStates[D3DRS_LIGHTING] != FALSE)
	{
		auto colorValue = [](const D3DCOLORVALUE &value) {
			return std::array<float, 4>{ value.r, value.g, value.b, value.a };
		};
		auto materialSource = [&](DWORD state, const D3DCOLORVALUE &material) {
			if (m_renderStates[D3DRS_COLORVERTEX] != FALSE)
			{
				if (state == D3DMCS_COLOR1 && (fvf & D3DFVF_DIFFUSE)) return diffuse;
				if (state == D3DMCS_COLOR2 && (fvf & D3DFVF_SPECULAR)) return specular;
			}
			return colorValue(material);
		};
		std::array<float, 4> lightAmbient = {};
		std::array<float, 4> lightDiffuse = {};
		for (DWORD index = 0; index < 8; ++index)
		{
			if (m_fixedLightEnabled[index] == FALSE || !m_fixedLightSet[index])
			{
				continue;
			}
			const D3DLIGHT8 &light = m_fixedLights[index];
			std::array<float, 4> position = { light.Position.x, light.Position.y, light.Position.z, 1.0f };
			std::array<float, 4> direction = { light.Direction.x, light.Direction.y, light.Direction.z, 0.0f };
			position = transform(position, viewMatrix);
			direction = transform(direction, viewMatrix);
			const float directionLength = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
			if (directionLength > 0.0f)
			{
				for (int component = 0; component < 3; ++component)
				{
					direction[component] /= directionLength;
				}
			}
			std::array<float, 3> hitDirection = {
				position[0] - cameraPosition[0], position[1] - cameraPosition[1], position[2] - cameraPosition[2]
			};
			const float distance = std::sqrt(hitDirection[0] * hitDirection[0] + hitDirection[1] * hitDirection[1] + hitDirection[2] * hitDirection[2]);
			if (light.Type == D3DLIGHT_DIRECTIONAL)
			{
				hitDirection = { -direction[0], -direction[1], -direction[2] };
			}
			else if (distance > 0.0f)
			{
				for (float &component : hitDirection)
				{
					component /= distance;
				}
			}
			float attenuation = 1.0f;
			if (light.Type != D3DLIGHT_DIRECTIONAL)
			{
				const float denominator = light.Attenuation0 + distance * light.Attenuation1 + distance * distance * light.Attenuation2;
				attenuation = denominator > 0.0f ? 1.0f / denominator : (std::numeric_limits<float>::max)();
				if (distance > light.Range)
				{
					attenuation = 0.0f;
				}
			}
			if (light.Type == D3DLIGHT_SPOT)
			{
				const float rho = -(hitDirection[0] * direction[0] + hitDirection[1] * direction[1] + hitDirection[2] * direction[2]);
				const float theta = std::cos(light.Theta * 0.5f);
				const float phi = std::cos(light.Phi * 0.5f);
				float spot = 0.0f;
				if (rho > theta)
				{
					spot = 1.0f;
				}
				else if (rho > phi && theta != phi)
				{
					spot = std::pow((rho - phi) / (theta - phi), light.Falloff);
				}
				attenuation *= std::clamp(spot, 0.0f, 1.0f);
			}
			const float diffuseFactor = (fvf & D3DFVF_NORMAL)
				? std::clamp(cameraNormal[0] * hitDirection[0] + cameraNormal[1] * hitDirection[1] + cameraNormal[2] * hitDirection[2], 0.0f, 1.0f) * attenuation
				: 0.0f;
			const auto ambient = colorValue(light.Ambient);
			const auto direct = colorValue(light.Diffuse);
			for (int component = 0; component < 4; ++component)
			{
				lightAmbient[component] += ambient[component] * attenuation;
				lightDiffuse[component] += direct[component] * diffuseFactor;
			}
		}
		const auto materialDiffuse = materialSource(m_renderStates[D3DRS_DIFFUSEMATERIALSOURCE], m_material.Diffuse);
		const auto materialAmbient = materialSource(m_renderStates[D3DRS_AMBIENTMATERIALSOURCE], m_material.Ambient);
		const auto materialEmissive = materialSource(m_renderStates[D3DRS_EMISSIVEMATERIALSOURCE], m_material.Emissive);
		const DWORD ambientColor = m_renderStates[D3DRS_AMBIENT];
		const std::array<float, 4> globalAmbient = {
			static_cast<float>((ambientColor >> 16) & 0xff) / 255.0f,
			static_cast<float>((ambientColor >> 8) & 0xff) / 255.0f,
			static_cast<float>(ambientColor & 0xff) / 255.0f,
			static_cast<float>((ambientColor >> 24) & 0xff) / 255.0f
		};
		for (int component = 0; component < 4; ++component)
		{
			output.color[component] = std::clamp(
				materialEmissive[component] + materialAmbient[component] * (globalAmbient[component] + lightAmbient[component]) +
				materialDiffuse[component] * lightDiffuse[component], 0.0f, 1.0f);
		}
		output.color[3] = materialDiffuse[3];
	}
	const UINT textureCount = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
	std::array<std::array<float, 2>, 4> sourceUV = {};
	for (UINT stage = 0; stage < (std::min)(textureCount, 4U); ++stage)
	{
		const UINT sizeBits = (fvf >> (16 + stage * 2)) & 3;
		const UINT coordinateCount = sizeBits == 0 ? 2 : sizeBits == 1 ? 3 : sizeBits == 2 ? 4 : 1;
		if (offset + coordinateCount * sizeof(float) > stride)
		{
			break;
		}
		const float *coordinates = reinterpret_cast<const float *>(source + offset);
		sourceUV[stage][0] = coordinates[0];
		sourceUV[stage][1] = coordinateCount > 1 ? coordinates[1] : 0.0f;
		offset += coordinateCount * sizeof(float);
	}
	for (UINT stage = 0; stage < 4; ++stage)
	{
		const DWORD coordinateState = m_textureStates[stage][D3DTSS_TEXCOORDINDEX];
		const DWORD generationMode = coordinateState & 0xffff0000U;
		std::array<float, 4> coordinates = {};
		if (positionType != D3DFVF_XYZRHW && generationMode == D3DTSS_TCI_CAMERASPACEPOSITION)
		{
			coordinates = cameraPosition;
		}
		else if (positionType != D3DFVF_XYZRHW && generationMode == D3DTSS_TCI_CAMERASPACENORMAL)
		{
			coordinates = { cameraNormal[0], cameraNormal[1], cameraNormal[2], 1.0f };
		}
		else if (positionType != D3DFVF_XYZRHW && generationMode == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR)
		{
			const float camLen = std::sqrt(cameraPosition[0] * cameraPosition[0] + cameraPosition[1] * cameraPosition[1] + cameraPosition[2] * cameraPosition[2]);
			const float viewVec[3] = {
				camLen > 0.0f ? cameraPosition[0] / camLen : 0.0f,
				camLen > 0.0f ? cameraPosition[1] / camLen : 0.0f,
				camLen > 0.0f ? cameraPosition[2] / camLen : 1.0f
			};
			const float dotNV = viewVec[0] * cameraNormal[0] + viewVec[1] * cameraNormal[1] + viewVec[2] * cameraNormal[2];
			coordinates = {
				viewVec[0] - 2.0f * dotNV * cameraNormal[0],
				viewVec[1] - 2.0f * dotNV * cameraNormal[1],
				viewVec[2] - 2.0f * dotNV * cameraNormal[2],
				1.0f
			};
		}
		else
		{
			const UINT coordinateIndex = coordinateState & 0xffffU;
			const auto &selected = sourceUV[coordinateIndex < sourceUV.size() ? coordinateIndex : 0];
			coordinates = { selected[0], selected[1], 1.0f, 0.0f };
		}
		const DWORD transformFlags = m_textureStates[stage][D3DTSS_TEXTURETRANSFORMFLAGS];
		// GeneralsX @bugfix Mr. Meeseeks 22/12/2026 D3D8 pre-transformed (XYZRHW) vertices skip D3DTS_TEXTURE* matrix transforms
		if (positionType != D3DFVF_XYZRHW && transformFlags != D3DTTFF_DISABLE)
		{
			const D3DMATRIX &textureTransform = m_standardTransforms[3u + stage];
			{
				std::array<float, 4> transformed = {};
				for (int column = 0; column < 4; ++column)
				{
					for (int row = 0; row < 4; ++row)
					{
						transformed[column] += coordinates[row] * textureTransform.m[row][column];
					}
				}
				coordinates = transformed;
			}
			if ((transformFlags & D3DTTFF_PROJECTED) != 0)
			{
				const DWORD count = transformFlags & 0xffU;
				const float q = (count == D3DTTFF_COUNT4) ? coordinates[3] : coordinates[2];
				if (std::abs(q) > 1.0e-20f)
				{
					coordinates[0] /= q;
					coordinates[1] /= q;
				}
			}
		}
		output.uv[stage][0] = coordinates[0];
		output.uv[stage][1] = coordinates[1];
	}
	return output;
}

HRESULT D3D8Device::draw(D3DPRIMITIVETYPE type, const void *vertexData, UINT vertexCount, UINT stride, const void *indexData, D3DFORMAT indexFormat, UINT indexCount, UINT baseVertex)
{
	if (!vertexData || !vertexCount || !stride || FAILED(ensurePass(0, 0, 1.0f, 0)))
	{
		return D3DERR_INVALIDCALL;
	}
	const UINT sourceCount = indexData ? indexCount : vertexCount;
	size_t expandedCount = sourceCount;
	switch (type)
	{
		case D3DPT_POINTLIST:
		case D3DPT_LINELIST:
		case D3DPT_TRIANGLELIST:
			break;
		case D3DPT_LINESTRIP:
			expandedCount = sourceCount > 1 ? static_cast<size_t>(sourceCount - 1) * 2 : 0;
			break;
		case D3DPT_TRIANGLESTRIP:
		case D3DPT_TRIANGLEFAN:
			expandedCount = sourceCount > 2 ? static_cast<size_t>(sourceCount - 2) * 3 : 0;
			break;
		default:
			return D3DERR_INVALIDCALL;
	}
	if (!expandedCount)
	{
		return D3D_OK;
	}
	const auto *bytes = static_cast<const uint8_t *>(vertexData);
	auto sourceIndex = [&](UINT index) -> UINT {
		if (!indexData) return index;
		if (indexFormat == D3DFMT_INDEX32) return reinterpret_cast<const uint32_t *>(indexData)[index];
		return reinterpret_cast<const uint16_t *>(indexData)[index];
	};
	auto forEachExpandedIndex = [&](auto &&append) {
		switch (type)
		{
			case D3DPT_POINTLIST:
			case D3DPT_LINELIST:
			case D3DPT_TRIANGLELIST:
				for (UINT index = 0; index < sourceCount; ++index)
				{
					if (!append(sourceIndex(index))) return false;
				}
				break;
			case D3DPT_LINESTRIP:
				for (UINT index = 0; index + 1 < sourceCount; ++index)
				{
					if (!append(sourceIndex(index)) || !append(sourceIndex(index + 1))) return false;
				}
				break;
			case D3DPT_TRIANGLESTRIP:
				for (UINT index = 0; index + 2 < sourceCount; ++index)
				{
					if (!append(sourceIndex(index + (index & 1)))
						|| !append(sourceIndex(index + 1 - (index & 1)))
						|| !append(sourceIndex(index + 2))) return false;
				}
				break;
			case D3DPT_TRIANGLEFAN:
				for (UINT index = 1; index + 1 < sourceCount; ++index)
				{
					if (!append(sourceIndex(0)) || !append(sourceIndex(index))
						|| !append(sourceIndex(index + 1))) return false;
				}
				break;
			default:
				return false;
		}
		return true;
	};

	const size_t expandedVertexBytes = expandedCount * sizeof(RHI::GfxCanonicalVertex);
	const size_t compactVertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	const size_t indexBytes = expandedCount * sizeof(uint32_t);
	const bool useIndices = (compactVertexBytes + indexBytes) < expandedVertexBytes;

	m_scratchVertices.clear();
	m_scratchIndices.clear();
	if (useIndices)
	{
		m_scratchIndices.reserve(expandedCount);
		auto appendIndex = [&](UINT index) {
			if (index < baseVertex || index - baseVertex >= vertexCount) return false;
			m_scratchIndices.push_back(index - baseVertex);
			return true;
		};
		if (!forEachExpandedIndex(appendIndex))
		{
			return D3DERR_INVALIDCALL;
		}
		m_scratchVertices.reserve(vertexCount);
		for (UINT index = 0; index < vertexCount; ++index)
		{
			m_scratchVertices.push_back(convertVertex(bytes + static_cast<size_t>(index) * stride, stride));
		}
	}
	else
	{
		m_scratchVertices.reserve(expandedCount);
		auto appendVertex = [&](UINT index) {
			if (index < baseVertex || index - baseVertex >= vertexCount) return false;
			m_scratchVertices.push_back(convertVertex(bytes + static_cast<size_t>(index - baseVertex) * stride, stride));
			return true;
		};
		if (!forEachExpandedIndex(appendVertex))
		{
			return D3DERR_INVALIDCALL;
		}
	}

	const RHI::GfxPipelineState pipeline = buildPipelineState(type, false);
	const RHI::GfxDrawBindings bindings = buildDrawBindings();
	GeneralsX::Diagnostics::PerfStats::incDrawCall();
	const bool ok = m_backend->drawVertices(
		pipeline,
		bindings,
		m_scratchVertices.data(),
		static_cast<uint32_t>(m_scratchVertices.size()),
		useIndices ? m_scratchIndices.data() : nullptr,
		useIndices ? static_cast<uint32_t>(m_scratchIndices.size()) : 0U);
	return ok ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
}

HRESULT D3D8Device::DrawPrimitive(D3DPRIMITIVETYPE type, UINT startVertex, UINT primitiveCount)
{
	if (!m_vertexBuffer || !m_vertexStride)
	{
		return D3DERR_INVALIDCALL;
	}
	if (primitiveCount == 0)
	{
		return D3D_OK;
	}
	const UINT count = vertexCountFor(type, primitiveCount);
	const size_t offset = static_cast<size_t>(startVertex) * m_vertexStride;
	if (offset + static_cast<size_t>(count) * m_vertexStride > m_vertexBuffer->size())
	{
		return D3DERR_INVALIDCALL;
	}

	if (m_parent->adapterInfo().supportsGpuFixedFunction)
	{
		const RHI::BufferHandle vbHandle = m_vertexBuffer->ensureGpuBuffer();
		D3DPRIMITIVETYPE effectiveType = type;
		RHI::BufferHandle ibHandle = RHI::kInvalidBuffer;
		RHI::GfxIndexFormat indexFmt = RHI::GfxIndexFormat::UInt16;
		uint32_t indexCount = 0u;
		if (type == D3DPT_TRIANGLEFAN)
		{
			ibHandle = ensureFanIndexBuffer(primitiveCount);
			if (ibHandle != RHI::kInvalidBuffer)
			{
				effectiveType = D3DPT_TRIANGLELIST;
				indexFmt = RHI::GfxIndexFormat::UInt32;
				indexCount = primitiveCount * 3u;
			}
		}
		if (type != D3DPT_TRIANGLEFAN || ibHandle != RHI::kInvalidBuffer)
		{
			bool handled = false;
			const HRESULT hr = tryDrawGpuBuffers(
				effectiveType,
				m_vertexStride,
				vbHandle,
				static_cast<uint32_t>(offset),
				count,
				ibHandle,
				indexFmt,
				0u,
				indexCount,
				0,
				handled);
			if (handled)
			{
				return hr;
			}
		}
	}

	if (!m_vertexBuffer->hasCpuMirror())
	{
		return D3DERR_INVALIDCALL;
	}
	return draw(type, m_vertexBuffer->data() + offset, count, m_vertexStride, nullptr, D3DFMT_UNKNOWN, count, 0);
}

HRESULT D3D8Device::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, UINT minIndex, UINT vertexCount, UINT startIndex, UINT primitiveCount)
{
	if (!m_vertexBuffer || !m_indexBuffer || !m_vertexStride)
	{
		return D3DERR_INVALIDCALL;
	}
	if (primitiveCount == 0)
	{
		return D3D_OK;
	}
	const UINT indexCount = vertexCountFor(type, primitiveCount);
	const UINT indexSize = m_indexBuffer->format() == D3DFMT_INDEX32 ? 4 : 2;
	const size_t indexOffset = static_cast<size_t>(startIndex) * indexSize;
	const size_t vertexOffset = static_cast<size_t>(m_baseVertex + minIndex) * m_vertexStride;
	if (indexOffset + static_cast<size_t>(indexCount) * indexSize > m_indexBuffer->size() ||
		vertexOffset + static_cast<size_t>(vertexCount) * m_vertexStride > m_vertexBuffer->size())
	{
		return D3DERR_INVALIDCALL;
	}

	if (m_parent->adapterInfo().supportsGpuFixedFunction)
	{
		const RHI::BufferHandle vbHandle = m_vertexBuffer->ensureGpuBuffer();
		D3DPRIMITIVETYPE effectiveType = type;
		RHI::BufferHandle ibHandle = RHI::kInvalidBuffer;
		RHI::GfxIndexFormat effectiveIdxFmt = m_indexBuffer->format() == D3DFMT_INDEX32 ? RHI::GfxIndexFormat::UInt32 : RHI::GfxIndexFormat::UInt16;
		uint32_t effectiveIdxStart = startIndex;
		uint32_t effectiveIdxCount = indexCount;

		if (type == D3DPT_TRIANGLEFAN && m_indexBuffer->hasCpuMirror())
		{
			const uint8_t *rawIdxBytes = m_indexBuffer->data() + indexOffset;
			m_scratchIndices.resize(static_cast<size_t>(primitiveCount) * 3u);
			auto readIdx = [&](UINT idx) -> uint32_t {
				if (indexSize == 4u)
				{
					return reinterpret_cast<const uint32_t *>(rawIdxBytes)[idx];
				}
				return reinterpret_cast<const uint16_t *>(rawIdxBytes)[idx];
			};
			const uint32_t firstIdx = readIdx(0u);
			for (UINT i = 0u; i < primitiveCount; ++i)
			{
				m_scratchIndices[static_cast<size_t>(i) * 3u + 0u] = firstIdx;
				m_scratchIndices[static_cast<size_t>(i) * 3u + 1u] = readIdx(i + 1u);
				m_scratchIndices[static_cast<size_t>(i) * 3u + 2u] = readIdx(i + 2u);
			}
			const size_t fanIdxBytes = m_scratchIndices.size() * sizeof(uint32_t);
			uint32_t fanIdxOffsetBytes = 0u;
			if (uploadUpScratchData(
					m_upIndexBuffer,
					m_upIndexBufferSize,
					m_upIndexBufferOffset,
					m_upIndexNeedsDiscard,
					RHI::GfxBufferType::Index,
					kUpIndexMinBytes,
					m_scratchIndices.data(),
					fanIdxBytes,
					fanIdxOffsetBytes))
			{
				effectiveType = D3DPT_TRIANGLELIST;
				ibHandle = m_upIndexBuffer;
				effectiveIdxFmt = RHI::GfxIndexFormat::UInt32;
				effectiveIdxStart = fanIdxOffsetBytes / static_cast<uint32_t>(sizeof(uint32_t));
				effectiveIdxCount = primitiveCount * 3u;
			}
		}
		else
		{
			ibHandle = m_indexBuffer->ensureGpuBuffer();
		}

		if (ibHandle != RHI::kInvalidBuffer)
		{
			bool handled = false;
			const HRESULT hr = tryDrawGpuBuffers(
				effectiveType,
				m_vertexStride,
				vbHandle,
				0u,
				vertexCount,
				ibHandle,
				effectiveIdxFmt,
				effectiveIdxStart,
				effectiveIdxCount,
				static_cast<int32_t>(m_baseVertex),
				handled);
			if (handled)
			{
				return hr;
			}
		}
	}

	if (!m_vertexBuffer->hasCpuMirror() || !m_indexBuffer->hasCpuMirror())
	{
		return D3DERR_INVALIDCALL;
	}
	return draw(type, m_vertexBuffer->data() + vertexOffset, vertexCount, m_vertexStride, m_indexBuffer->data() + indexOffset, m_indexBuffer->format(), indexCount, minIndex);
}

HRESULT D3D8Device::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT primitiveCount, const void *data, UINT stride)
{
	if (primitiveCount == 0)
	{
		return D3D_OK;
	}
	GeneralsX::Diagnostics::PerfStats::incUpDrawCall();
	const UINT count = vertexCountFor(type, primitiveCount);
	if (m_parent->adapterInfo().supportsGpuFixedFunction && data && stride && count)
	{
		const size_t vbBytes = static_cast<size_t>(count) * stride;
		uint32_t vbOffsetBytes = 0u;
		if (uploadUpScratchData(
				m_upVertexBuffer,
				m_upVertexBufferSize,
				m_upVertexBufferOffset,
				m_upVertexNeedsDiscard,
				RHI::GfxBufferType::Vertex,
				kUpVertexMinBytes,
				data,
				vbBytes,
				vbOffsetBytes))
		{
			D3DPRIMITIVETYPE effectiveType = type;
			RHI::BufferHandle ibHandle = RHI::kInvalidBuffer;
			RHI::GfxIndexFormat indexFmt = RHI::GfxIndexFormat::UInt16;
			uint32_t indexCount = 0u;
			if (type == D3DPT_TRIANGLEFAN)
			{
				ibHandle = ensureFanIndexBuffer(primitiveCount);
				if (ibHandle != RHI::kInvalidBuffer)
				{
					effectiveType = D3DPT_TRIANGLELIST;
					indexFmt = RHI::GfxIndexFormat::UInt32;
					indexCount = primitiveCount * 3u;
				}
			}
			if (type != D3DPT_TRIANGLEFAN || ibHandle != RHI::kInvalidBuffer)
			{
				bool handled = false;
				const HRESULT hr = tryDrawGpuBuffers(
					effectiveType,
					stride,
					m_upVertexBuffer,
					vbOffsetBytes,
					count,
					ibHandle,
					indexFmt,
					0u,
					indexCount,
					0,
					handled);
				if (handled)
				{
					return hr;
				}
			}
		}
	}
	return draw(type, data, count, stride, nullptr, D3DFMT_UNKNOWN, count, 0);
}

HRESULT D3D8Device::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT minVertexIndex, UINT vertexCount, UINT primitiveCount, const void *indexData, D3DFORMAT indexFormat, const void *data, UINT stride)
{
	if (primitiveCount == 0)
	{
		return D3D_OK;
	}
	GeneralsX::Diagnostics::PerfStats::incUpDrawCall();
	const UINT indexCount = vertexCountFor(type, primitiveCount);
	if (m_parent->adapterInfo().supportsGpuFixedFunction && data && indexData && stride && vertexCount && indexCount)
	{
		const size_t vbBytes = static_cast<size_t>(vertexCount) * stride;
		const bool isIdx32 = (indexFormat == D3DFMT_INDEX32);
		const size_t rawIdxSize = isIdx32 ? sizeof(uint32_t) : sizeof(uint16_t);
		bool ibPrepared = false;
		uint32_t ibOffsetBytes = 0u;
		D3DPRIMITIVETYPE effectiveType = type;
		RHI::GfxIndexFormat effectiveIdxFmt = isIdx32 ? RHI::GfxIndexFormat::UInt32 : RHI::GfxIndexFormat::UInt16;
		uint32_t effectiveIdxCount = indexCount;

		if (minVertexIndex == 0u && type != D3DPT_TRIANGLEFAN)
		{
			const size_t ibBytes = static_cast<size_t>(indexCount) * rawIdxSize;
			ibPrepared = uploadUpScratchData(
				m_upIndexBuffer,
				m_upIndexBufferSize,
				m_upIndexBufferOffset,
				m_upIndexNeedsDiscard,
				RHI::GfxBufferType::Index,
				kUpIndexMinBytes,
				indexData,
				ibBytes,
				ibOffsetBytes);
		}
		else
		{
			auto readAndValidateIdx = [&](UINT idx, uint32_t &outVal) -> bool {
				const uint32_t rawVal = isIdx32
					? reinterpret_cast<const uint32_t *>(indexData)[idx]
					: reinterpret_cast<const uint16_t *>(indexData)[idx];
				if (rawVal < minVertexIndex || (rawVal - minVertexIndex) >= vertexCount)
				{
					return false;
				}
				outVal = rawVal - minVertexIndex;
				return true;
			};

			bool indicesValid = true;
			if (type == D3DPT_TRIANGLEFAN)
			{
				m_scratchIndices.resize(static_cast<size_t>(primitiveCount) * 3u);
				uint32_t firstIdx = 0u;
				indicesValid = readAndValidateIdx(0u, firstIdx);
				for (UINT i = 0u; indicesValid && i < primitiveCount; ++i)
				{
					uint32_t i1 = 0u, i2 = 0u;
					if (!readAndValidateIdx(i + 1u, i1) || !readAndValidateIdx(i + 2u, i2))
					{
						indicesValid = false;
						break;
					}
					m_scratchIndices[static_cast<size_t>(i) * 3u + 0u] = firstIdx;
					m_scratchIndices[static_cast<size_t>(i) * 3u + 1u] = i1;
					m_scratchIndices[static_cast<size_t>(i) * 3u + 2u] = i2;
				}
				effectiveType = D3DPT_TRIANGLELIST;
				effectiveIdxCount = primitiveCount * 3u;
			}
			else
			{
				m_scratchIndices.resize(indexCount);
				for (UINT i = 0u; i < indexCount; ++i)
				{
					if (!readAndValidateIdx(i, m_scratchIndices[i]))
					{
						indicesValid = false;
						break;
					}
				}
			}

			if (!indicesValid)
			{
				return D3DERR_INVALIDCALL;
			}
			const size_t ibBytes = m_scratchIndices.size() * sizeof(uint32_t);
			effectiveIdxFmt = RHI::GfxIndexFormat::UInt32;
			ibPrepared = uploadUpScratchData(
				m_upIndexBuffer,
				m_upIndexBufferSize,
				m_upIndexBufferOffset,
				m_upIndexNeedsDiscard,
				RHI::GfxBufferType::Index,
				kUpIndexMinBytes,
				m_scratchIndices.data(),
				ibBytes,
				ibOffsetBytes);
		}

		uint32_t vbOffsetBytes = 0u;
		if (ibPrepared &&
			uploadUpScratchData(
				m_upVertexBuffer,
				m_upVertexBufferSize,
				m_upVertexBufferOffset,
				m_upVertexNeedsDiscard,
				RHI::GfxBufferType::Vertex,
				kUpVertexMinBytes,
				data,
				vbBytes,
				vbOffsetBytes))
		{
			const uint32_t idxElemBytes = (effectiveIdxFmt == RHI::GfxIndexFormat::UInt32) ? 4u : 2u;
			bool handled = false;
			const HRESULT hr = tryDrawGpuBuffers(
				effectiveType,
				stride,
				m_upVertexBuffer,
				vbOffsetBytes,
				vertexCount,
				m_upIndexBuffer,
				effectiveIdxFmt,
				ibOffsetBytes / idxElemBytes,
				effectiveIdxCount,
				0,
				handled);
			if (handled)
			{
				return hr;
			}
		}
	}
	return draw(type, data, vertexCount, stride, indexData, indexFormat, indexCount, minVertexIndex);
}

// ============================================================================
// D3D8VertexBuffer implementation
// ============================================================================

D3D8VertexBuffer::D3D8VertexBuffer(D3D8Device *device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool) :
	m_device(device),
	m_size(length),
	m_usage(usage),
	m_fvf(fvf),
	m_pool(pool)
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Defer CPU shadow mirror allocation for GPU-direct-mapped dynamic vertex buffers.
	if ((m_usage & D3DUSAGE_DYNAMIC) == 0 || !m_device->adapterInfo().supportsGpuFixedFunction)
	{
		m_data.resize(length);
	}
	m_device->AddRef();
}

D3D8VertexBuffer::~D3D8VertexBuffer()
{
	if (m_directMapped && m_gpuBuffer != RHI::kInvalidBuffer)
	{
		m_device->backend()->unmapBuffer(m_gpuBuffer);
		m_directMapped = false;
	}
	if (m_gpuBuffer != RHI::kInvalidBuffer)
	{
		m_device->backend()->destroyBuffer(m_gpuBuffer);
		m_gpuBuffer = RHI::kInvalidBuffer;
	}
	m_device->Release();
}

HRESULT D3D8VertexBuffer::QueryInterface(REFIID, void **output)
{
	if (!output) return E_POINTER;
	*output = this;
	AddRef();
	return S_OK;
}

ULONG D3D8VertexBuffer::AddRef()
{
	return ++m_refs;
}

ULONG D3D8VertexBuffer::Release()
{
	const ULONG refs = --m_refs;
	if (!refs) delete this;
	return refs;
}

HRESULT D3D8VertexBuffer::GetDevice(IDirect3DDevice8 **device)
{
	return returnComObject<IDirect3DDevice8>(m_device, device);
}

HRESULT D3D8VertexBuffer::Lock(UINT offset, UINT size, BYTE **data, DWORD flags)
{
	if (!data || offset > m_size || (size && static_cast<size_t>(offset) + size > m_size))
	{
		return D3DERR_INVALIDCALL;
	}
	const UINT lockSize = size ? size : (m_size - offset);
	m_locked = true;
	m_directMapped = false;
	m_lockOffset = offset;
	m_lockSize = lockSize;
	m_lockFlags = flags;
	if ((m_usage & D3DUSAGE_DYNAMIC) != 0 &&
		!(flags & D3DLOCK_READONLY) &&
		(flags & (D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)) != 0 &&
		m_device->adapterInfo().supportsGpuFixedFunction)
	{
		if (m_gpuBuffer == RHI::kInvalidBuffer)
		{
			RHI::GfxBufferDesc desc;
			desc.type = RHI::GfxBufferType::Vertex;
			desc.usage = RHI::GfxBufferUsage::Dynamic;
			desc.sizeBytes = m_size;
			m_gpuBuffer = m_device->backend()->createBuffer(desc);
		}
		if (m_gpuBuffer != RHI::kInvalidBuffer)
		{
			void *mapped = m_device->backend()->mapBuffer(m_gpuBuffer, offset, lockSize, mapBufferUpdateMode(flags));
			if (mapped)
			{
				*data = static_cast<BYTE *>(mapped);
				m_directMapped = true;
				return D3D_OK;
			}
		}
	}
	ensureCpuMirror();
	*data = m_data.data() + offset;
	return D3D_OK;
}

HRESULT D3D8VertexBuffer::Unlock()
{
	if (m_locked)
	{
		m_locked = false;
		if (m_directMapped)
		{
			m_directMapped = false;
			if (m_gpuBuffer != RHI::kInvalidBuffer)
			{
				m_device->backend()->unmapBuffer(m_gpuBuffer);
			}
			return D3D_OK;
		}
		if (!(m_lockFlags & D3DLOCK_READONLY) && m_device->adapterInfo().supportsGpuFixedFunction)
		{
			const bool newlyCreated = (m_gpuBuffer == RHI::kInvalidBuffer);
			if (newlyCreated)
			{
				RHI::GfxBufferDesc desc;
				desc.type = RHI::GfxBufferType::Vertex;
				desc.usage = (m_usage & D3DUSAGE_DYNAMIC) ? RHI::GfxBufferUsage::Dynamic : RHI::GfxBufferUsage::Static;
				desc.sizeBytes = m_size;
				m_gpuBuffer = m_device->backend()->createBuffer(desc);
			}
			if (m_gpuBuffer != RHI::kInvalidBuffer)
			{
				GeneralsX::Diagnostics::PerfStats::incBufferUpload();
				if (newlyCreated && (m_lockOffset != 0u || m_lockSize != m_size))
				{
					ensureCpuMirror();
					m_device->backend()->updateBuffer(m_gpuBuffer, 0u, m_data.data(), m_size, RHI::GfxBufferUpdateMode::Default);
				}
				else if (m_lockSize > 0u)
				{
					m_device->backend()->updateBuffer(
						m_gpuBuffer,
						m_lockOffset,
						m_data.data() + m_lockOffset,
						m_lockSize,
						mapBufferUpdateMode(m_lockFlags));
				}
			}
		}
	}
	return D3D_OK;
}

RHI::BufferHandle D3D8VertexBuffer::ensureGpuBuffer()
{
	if (m_gpuBuffer != RHI::kInvalidBuffer)
	{
		return m_gpuBuffer;
	}
	if (!m_device->adapterInfo().supportsGpuFixedFunction || m_size == 0u)
	{
		return RHI::kInvalidBuffer;
	}
	ensureCpuMirror();
	RHI::GfxBufferDesc desc;
	desc.type = RHI::GfxBufferType::Vertex;
	desc.usage = (m_usage & D3DUSAGE_DYNAMIC) ? RHI::GfxBufferUsage::Dynamic : RHI::GfxBufferUsage::Static;
	desc.sizeBytes = m_size;
	m_gpuBuffer = m_device->backend()->createBuffer(desc);
	if (m_gpuBuffer != RHI::kInvalidBuffer)
	{
		m_device->backend()->updateBuffer(m_gpuBuffer, 0u, m_data.data(), m_size, RHI::GfxBufferUpdateMode::Default);
	}
	return m_gpuBuffer;
}

HRESULT D3D8VertexBuffer::GetDesc(D3DVERTEXBUFFER_DESC *desc)
{
	if (!desc) return D3DERR_INVALIDCALL;
	*desc = {};
	desc->Format = D3DFMT_VERTEXDATA;
	desc->Type = D3DRTYPE_VERTEXBUFFER;
	desc->Usage = m_usage;
	desc->Pool = m_pool;
	desc->Size = m_size;
	desc->FVF = m_fvf;
	return D3D_OK;
}

// ============================================================================
// D3D8IndexBuffer implementation
// ============================================================================

D3D8IndexBuffer::D3D8IndexBuffer(D3D8Device *device, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool) :
	m_device(device),
	m_size(length),
	m_usage(usage),
	m_format(format),
	m_pool(pool)
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Defer CPU shadow mirror allocation for GPU-direct-mapped dynamic index buffers.
	if ((m_usage & D3DUSAGE_DYNAMIC) == 0 || !m_device->adapterInfo().supportsGpuFixedFunction)
	{
		m_data.resize(length);
	}
	m_device->AddRef();
}

D3D8IndexBuffer::~D3D8IndexBuffer()
{
	if (m_directMapped && m_gpuBuffer != RHI::kInvalidBuffer)
	{
		m_device->backend()->unmapBuffer(m_gpuBuffer);
		m_directMapped = false;
	}
	if (m_gpuBuffer != RHI::kInvalidBuffer)
	{
		m_device->backend()->destroyBuffer(m_gpuBuffer);
		m_gpuBuffer = RHI::kInvalidBuffer;
	}
	m_device->Release();
}

HRESULT D3D8IndexBuffer::QueryInterface(REFIID, void **output)
{
	if (!output) return E_POINTER;
	*output = this;
	AddRef();
	return S_OK;
}

ULONG D3D8IndexBuffer::AddRef()
{
	return ++m_refs;
}

ULONG D3D8IndexBuffer::Release()
{
	const ULONG refs = --m_refs;
	if (!refs) delete this;
	return refs;
}

HRESULT D3D8IndexBuffer::GetDevice(IDirect3DDevice8 **device)
{
	return returnComObject<IDirect3DDevice8>(m_device, device);
}

HRESULT D3D8IndexBuffer::Lock(UINT offset, UINT size, BYTE **data, DWORD flags)
{
	if (!data || offset > m_size || (size && static_cast<size_t>(offset) + size > m_size))
	{
		return D3DERR_INVALIDCALL;
	}
	const UINT lockSize = size ? size : (m_size - offset);
	m_locked = true;
	m_directMapped = false;
	m_lockOffset = offset;
	m_lockSize = lockSize;
	m_lockFlags = flags;
	if ((m_usage & D3DUSAGE_DYNAMIC) != 0 &&
		!(flags & D3DLOCK_READONLY) &&
		(flags & (D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)) != 0 &&
		m_device->adapterInfo().supportsGpuFixedFunction)
	{
		if (m_gpuBuffer == RHI::kInvalidBuffer)
		{
			RHI::GfxBufferDesc desc;
			desc.type = RHI::GfxBufferType::Index;
			desc.usage = RHI::GfxBufferUsage::Dynamic;
			desc.sizeBytes = m_size;
			m_gpuBuffer = m_device->backend()->createBuffer(desc);
		}
		if (m_gpuBuffer != RHI::kInvalidBuffer)
		{
			void *mapped = m_device->backend()->mapBuffer(m_gpuBuffer, offset, lockSize, mapBufferUpdateMode(flags));
			if (mapped)
			{
				*data = static_cast<BYTE *>(mapped);
				m_directMapped = true;
				return D3D_OK;
			}
		}
	}
	ensureCpuMirror();
	*data = m_data.data() + offset;
	return D3D_OK;
}

HRESULT D3D8IndexBuffer::Unlock()
{
	if (m_locked)
	{
		m_locked = false;
		if (m_directMapped)
		{
			m_directMapped = false;
			if (m_gpuBuffer != RHI::kInvalidBuffer)
			{
				m_device->backend()->unmapBuffer(m_gpuBuffer);
			}
			return D3D_OK;
		}
		if (!(m_lockFlags & D3DLOCK_READONLY) && m_device->adapterInfo().supportsGpuFixedFunction)
		{
			const bool newlyCreated = (m_gpuBuffer == RHI::kInvalidBuffer);
			if (newlyCreated)
			{
				RHI::GfxBufferDesc desc;
				desc.type = RHI::GfxBufferType::Index;
				desc.usage = (m_usage & D3DUSAGE_DYNAMIC) ? RHI::GfxBufferUsage::Dynamic : RHI::GfxBufferUsage::Static;
				desc.sizeBytes = m_size;
				m_gpuBuffer = m_device->backend()->createBuffer(desc);
			}
			if (m_gpuBuffer != RHI::kInvalidBuffer)
			{
				GeneralsX::Diagnostics::PerfStats::incBufferUpload();
				if (newlyCreated && (m_lockOffset != 0u || m_lockSize != m_size))
				{
					ensureCpuMirror();
					m_device->backend()->updateBuffer(m_gpuBuffer, 0u, m_data.data(), m_size, RHI::GfxBufferUpdateMode::Default);
				}
				else if (m_lockSize > 0u)
				{
					m_device->backend()->updateBuffer(
						m_gpuBuffer,
						m_lockOffset,
						m_data.data() + m_lockOffset,
						m_lockSize,
						mapBufferUpdateMode(m_lockFlags));
				}
			}
		}
	}
	return D3D_OK;
}

RHI::BufferHandle D3D8IndexBuffer::ensureGpuBuffer()
{
	if (m_gpuBuffer != RHI::kInvalidBuffer)
	{
		return m_gpuBuffer;
	}
	if (!m_device->adapterInfo().supportsGpuFixedFunction || m_size == 0u)
	{
		return RHI::kInvalidBuffer;
	}
	ensureCpuMirror();
	RHI::GfxBufferDesc desc;
	desc.type = RHI::GfxBufferType::Index;
	desc.usage = (m_usage & D3DUSAGE_DYNAMIC) ? RHI::GfxBufferUsage::Dynamic : RHI::GfxBufferUsage::Static;
	desc.sizeBytes = m_size;
	m_gpuBuffer = m_device->backend()->createBuffer(desc);
	if (m_gpuBuffer != RHI::kInvalidBuffer)
	{
		m_device->backend()->updateBuffer(m_gpuBuffer, 0u, m_data.data(), m_size, RHI::GfxBufferUpdateMode::Default);
	}
	return m_gpuBuffer;
}

HRESULT D3D8IndexBuffer::GetDesc(D3DINDEXBUFFER_DESC *desc)
{
	if (!desc) return D3DERR_INVALIDCALL;
	*desc = {};
	desc->Format = m_format;
	desc->Type = D3DRTYPE_INDEXBUFFER;
	desc->Usage = m_usage;
	desc->Pool = m_pool;
	desc->Size = m_size;
	return D3D_OK;
}

// ============================================================================
// D3D8Texture implementation
// ============================================================================

D3D8Texture::D3D8Texture(D3D8Device *device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool) :
	m_device(device),
	m_usage(usage),
	m_format(format),
	m_pool(pool)
{
	m_device->AddRef();
	if (!levels)
	{
		levels = 1;
		for (UINT extent = (std::max)(width, height); extent > 1; extent >>= 1)
		{
			++levels;
		}
	}
	m_levels.reserve(levels);
	m_dirtyLevels.assign(levels, 1u);
	m_lockedReadOnly.assign(levels, 0u);
	for (UINT levelIndex = 0; levelIndex < levels; ++levelIndex)
	{
		TextureLevel storage;
		storage.width = (std::max)(1U, width >> levelIndex);
		storage.height = (std::max)(1U, height >> levelIndex);
		storage.pitch = formatRowPitch(format, storage.width);
		storage.data.resize(static_cast<size_t>(storage.pitch) * formatRowCount(format, storage.height));
		m_levels.push_back(std::move(storage));
	}
}

D3D8Texture::~D3D8Texture()
{
	if (m_queuedForPrePassUpload && m_device)
	{
		m_device->untrackDirtyTexture(this);
	}
	if (m_gpuHandle != RHI::kInvalidTexture)
	{
		m_device->backend()->destroyTexture(m_gpuHandle);
		m_gpuHandle = RHI::kInvalidTexture;
	}
	m_device->Release();
}

HRESULT D3D8Texture::QueryInterface(REFIID, void **output)
{
	if (!output) return E_POINTER;
	*output = this;
	AddRef();
	return S_OK;
}

ULONG D3D8Texture::AddRef()
{
	return ++m_refs;
}

ULONG D3D8Texture::Release()
{
	const ULONG refs = --m_refs;
	if (!refs) delete this;
	return refs;
}

HRESULT D3D8Texture::GetDevice(IDirect3DDevice8 **device)
{
	return returnComObject<IDirect3DDevice8>(m_device, device);
}

void D3D8Texture::PreLoad()
{
	upload();
}

HRESULT D3D8Texture::GetLevelDesc(UINT levelIndex, D3DSURFACE_DESC *desc)
{
	if (!desc || levelIndex >= m_levels.size())
	{
		return D3DERR_INVALIDCALL;
	}
	const TextureLevel &storage = m_levels[levelIndex];
	*desc = {};
	desc->Format = m_format;
	desc->Type = D3DRTYPE_SURFACE;
	desc->Usage = m_usage;
	desc->Pool = m_pool;
	desc->Size = static_cast<UINT>(storage.data.size());
	desc->Width = storage.width;
	desc->Height = storage.height;
	return D3D_OK;
}

HRESULT D3D8Texture::GetSurfaceLevel(UINT levelIndex, IDirect3DSurface8 **surface)
{
	if (!surface || levelIndex >= m_levels.size())
	{
		return D3DERR_INVALIDCALL;
	}
	*surface = new D3D8Surface(this, levelIndex);
	return D3D_OK;
}

HRESULT D3D8Texture::LockRect(UINT levelIndex, D3DLOCKED_RECT *lockedRect, const RECT *rect, DWORD flags)
{
	if (!lockedRect || levelIndex >= m_levels.size())
	{
		return D3DERR_INVALIDCALL;
	}
	TextureLevel &storage = m_levels[levelIndex];
	if (rect && (rect->left < 0 || rect->top < 0 || rect->right > static_cast<LONG>(storage.width) || rect->bottom > static_cast<LONG>(storage.height)))
	{
		return D3DERR_INVALIDCALL;
	}
	const UINT x = rect ? static_cast<UINT>(rect->left) : 0;
	const UINT y = rect ? static_cast<UINT>(rect->top) : 0;
	lockedRect->Pitch = storage.pitch;
	if (isCompressedFormat(m_format))
	{
		const UINT blockBytes = (m_format == D3DFMT_DXT1) ? 8U : 16U;
		lockedRect->pBits = storage.data.data() + static_cast<size_t>(y / 4U) * storage.pitch + static_cast<size_t>(x / 4U) * blockBytes;
	}
	else
	{
		const UINT bytesPerPixel = storage.width ? storage.pitch / storage.width : 0;
		lockedRect->pBits = storage.data.data() + static_cast<size_t>(y) * storage.pitch + x * bytesPerPixel;
	}
	const bool readOnly = (flags & D3DLOCK_READONLY) != 0;
	m_lockedReadOnly[levelIndex] = readOnly ? 1u : 0u;
	if (!readOnly)
	{
		m_dirtyLevels[levelIndex] = 1u;
	}
	return D3D_OK;
}

HRESULT D3D8Texture::UnlockRect(UINT levelIndex)
{
	if (levelIndex >= m_levels.size())
	{
		return D3DERR_INVALIDCALL;
	}
	if (!m_lockedReadOnly[levelIndex])
	{
		m_dirtyLevels[levelIndex] = 1u;
		// GeneralsX @performance Mr. Meeseeks 24/12/2026 Queue newly created and existing non-systemmem textures for pre-pass upload.
		if (m_device && m_pool != D3DPOOL_SYSTEMMEM && !(m_usage & D3DUSAGE_RENDERTARGET) && !isDepthStencil())
		{
			m_device->queueDirtyTexture(this);
		}
	}
	m_lockedReadOnly[levelIndex] = 0u;
	return D3D_OK;
}

bool D3D8Texture::upload()
{
	const bool anyDirty = std::any_of(m_dirtyLevels.begin(), m_dirtyLevels.end(), [](uint8_t d) { return d != 0; });
	if (!anyDirty && m_gpuHandle != RHI::kInvalidTexture)
	{
		return true;
	}
	if (isDepthStencil())
	{
		if (m_gpuHandle == RHI::kInvalidTexture)
		{
			RHI::GfxTextureDesc desc;
			desc.width = m_levels[0].width;
			desc.height = m_levels[0].height;
			desc.mipLevels = static_cast<uint32_t>(m_levels.size());
			desc.format = RHI::GfxPixelFormat::Depth24Stencil8;
			desc.usage = RHI::GfxTextureUsage_DepthStencil | RHI::GfxTextureUsage_Sampled;
			m_gpuHandle = m_device->backend()->createTexture(desc);
			if (m_gpuHandle == RHI::kInvalidTexture)
			{
				return false;
			}
		}
		markCleanGpuOnly();
		return true;
	}

	const bool blockMultiple4 = (m_levels[0].width & 3U) == 0U && (m_levels[0].height & 3U) == 0U;
	const RHI::GfxPixelFormat compressedFormat = (m_device->adapterInfo().supportsBCCompression && blockMultiple4)
		? toCompressedGfxFormat(m_format)
		: RHI::GfxPixelFormat::Unknown;
	const bool compressed = compressedFormat != RHI::GfxPixelFormat::Unknown;
	const bool bgraDirect = !compressed && !(m_usage & D3DUSAGE_RENDERTARGET) && m_pool != D3DPOOL_DEFAULT &&
		m_device->adapterInfo().supportsBgraTextures && m_format == D3DFMT_A8R8G8B8;
	const bool fullUpload = (m_gpuHandle == RHI::kInvalidTexture);
	if (fullUpload)
	{
		RHI::GfxTextureDesc desc;
		desc.width = m_levels[0].width;
		desc.height = m_levels[0].height;
		desc.mipLevels = static_cast<uint32_t>(m_levels.size());
		desc.format = compressed ? compressedFormat : (bgraDirect ? RHI::GfxPixelFormat::BGRA8Unorm : RHI::GfxPixelFormat::RGBA8Unorm);
		const bool isRenderTarget = !compressed && (m_usage & D3DUSAGE_RENDERTARGET) != 0;
		desc.usage = RHI::GfxTextureUsage_Sampled | (isRenderTarget ? RHI::GfxTextureUsage_RenderTarget : 0U);
		m_gpuHandle = m_device->backend()->createTexture(desc);
		if (m_gpuHandle == RHI::kInvalidTexture)
		{
			return false;
		}
	}

	std::vector<uint8_t> &rgba = m_device->scratchRgba();
	for (UINT levelIndex = 0; levelIndex < m_levels.size(); ++levelIndex)
	{
		if (!fullUpload && !m_dirtyLevels[levelIndex])
		{
			continue;
		}
		const TextureLevel &storage = m_levels[levelIndex];
		const uint8_t *source = storage.data.data();
		uint32_t rowBytes = storage.pitch;
		uint32_t rowCount = formatRowCount(m_format, storage.height);
		if (!compressed && !bgraDirect)
		{
			convertToRGBA8(source, storage.width, storage.height, m_format, rgba);
			source = rgba.data();
			rowBytes = storage.width * 4U;
			rowCount = storage.height;
		}
		GeneralsX::Diagnostics::PerfStats::incTextureUpload();
		if (!m_device->backend()->uploadTextureMip(
			m_gpuHandle,
			levelIndex,
			storage.width,
			storage.height,
			source,
			rowBytes,
			rowCount))
		{
			return false;
		}
	}
	markCleanGpuOnly();
	return true;
}

RHI::TextureHandle D3D8Texture::gpuHandle()
{
	return upload() ? m_gpuHandle : RHI::kInvalidTexture;
}

void D3D8Texture::copyFrom(const D3D8Texture &source)
{
	const size_t count = (std::min)(m_levels.size(), source.m_levels.size());
	for (size_t index = 0; index < count; ++index)
	{
		m_levels[index].data = source.m_levels[index].data;
		m_dirtyLevels[index] = 1u;
	}
	if (m_device && m_pool != D3DPOOL_SYSTEMMEM && !(m_usage & D3DUSAGE_RENDERTARGET) && !isDepthStencil())
	{
		m_device->queueDirtyTexture(this);
	}
}

void D3D8Texture::markDirty()
{
	std::fill(m_dirtyLevels.begin(), m_dirtyLevels.end(), 1u);
	if (m_device && m_pool != D3DPOOL_SYSTEMMEM && !(m_usage & D3DUSAGE_RENDERTARGET) && !isDepthStencil())
	{
		m_device->queueDirtyTexture(this);
	}
}

// ============================================================================
// D3D8Surface implementation
// ============================================================================

D3D8Surface::D3D8Surface(D3D8Device *device, UINT width, UINT height, D3DFORMAT format, DWORD usage, D3DPOOL pool, bool retainDevice, D3DMULTISAMPLE_TYPE multiSample) :
	m_device(device),
	m_format(format),
	m_usage(usage),
	m_pool(pool),
	m_multiSampleType(multiSample),
	m_retainsDevice(retainDevice)
{
	if (m_retainsDevice && m_device)
	{
		m_device->AddRef();
	}
	m_storage.width = width;
	m_storage.height = height;
	m_storage.pitch = formatRowPitch(format, width);
	m_storage.data.resize(static_cast<size_t>(m_storage.pitch) * formatRowCount(format, height));
}

D3D8Surface::D3D8Surface(D3D8Texture *texture, UINT levelIndex) :
	m_texture(texture),
	m_level(levelIndex),
	m_format(texture->format()),
	m_usage(texture->usage()),
	m_pool(texture->pool())
{
	m_texture->AddRef();
	IDirect3DDevice8 *device = nullptr;
	m_texture->GetDevice(&device);
	m_device = static_cast<D3D8Device *>(device);
}

D3D8Surface::~D3D8Surface()
{
	releaseGpuResource();
	if (m_texture)
	{
		m_texture->Release();
	}
	if (m_device && m_retainsDevice)
	{
		m_device->Release();
	}
}

void D3D8Surface::releaseGpuResource()
{
	if (m_gpuTexture != RHI::kInvalidTexture && m_device)
	{
		m_device->backend()->destroyTexture(m_gpuTexture);
	}
	m_gpuTexture = RHI::kInvalidTexture;
}

HRESULT D3D8Surface::QueryInterface(REFIID, void **output)
{
	if (!output) return E_POINTER;
	*output = this;
	AddRef();
	return S_OK;
}

ULONG D3D8Surface::AddRef()
{
	return ++m_refs;
}

ULONG D3D8Surface::Release()
{
	const ULONG refs = --m_refs;
	if (!refs) delete this;
	return refs;
}

HRESULT D3D8Surface::GetDevice(IDirect3DDevice8 **device)
{
	return returnComObject<IDirect3DDevice8>(m_device, device);
}

HRESULT D3D8Surface::GetContainer(REFIID, void **container)
{
	if (!container || !m_texture)
	{
		return E_NOINTERFACE;
	}
	*container = m_texture;
	m_texture->AddRef();
	return S_OK;
}

HRESULT D3D8Surface::GetDesc(D3DSURFACE_DESC *desc)
{
	if (!desc) return D3DERR_INVALIDCALL;
	const TextureLevel &storage = level();
	*desc = {};
	desc->Format = m_format;
	desc->Type = D3DRTYPE_SURFACE;
	desc->Usage = m_usage;
	desc->Pool = m_pool;
	desc->MultiSampleType = m_multiSampleType;
	desc->Size = static_cast<UINT>(storage.data.size());
	desc->Width = storage.width;
	desc->Height = storage.height;
	return D3D_OK;
}

HRESULT D3D8Surface::LockRect(D3DLOCKED_RECT *lockedRect, const RECT *rect, DWORD flags)
{
	if (m_texture)
	{
		return m_texture->LockRect(m_level, lockedRect, rect, flags);
	}
	if (!lockedRect) return D3DERR_INVALIDCALL;
	const UINT x = rect ? static_cast<UINT>(rect->left) : 0;
	const UINT y = rect ? static_cast<UINT>(rect->top) : 0;
	const UINT bytesPerPixel = m_storage.width ? m_storage.pitch / m_storage.width : 0;
	lockedRect->Pitch = m_storage.pitch;
	lockedRect->pBits = m_storage.data.data() + static_cast<size_t>(y) * m_storage.pitch + x * bytesPerPixel;
	return D3D_OK;
}

HRESULT D3D8Surface::UnlockRect()
{
	return m_texture ? m_texture->UnlockRect(m_level) : D3D_OK;
}

TextureLevel &D3D8Surface::level()
{
	return m_texture ? m_texture->level(m_level) : m_storage;
}

const TextureLevel &D3D8Surface::level() const
{
	return m_texture ? m_texture->level(m_level) : m_storage;
}

void D3D8Surface::markDirty()
{
	if (m_texture)
	{
		m_texture->markDirty();
	}
}

void D3D8Surface::markCleanGpuOnly()
{
	if (m_texture)
	{
		m_texture->markCleanGpuOnly();
	}
}

bool D3D8Surface::hasGpuResource() const
{
	if (m_texture)
	{
		return m_texture->hasGpuHandle();
	}
	return m_gpuTexture != RHI::kInvalidTexture;
}

RHI::TextureHandle D3D8Surface::resolveGpuHandleForCopy(const D3D8Surface *backBuffer, uint32_t &outMipLevel)
{
	if (this == backBuffer)
	{
		outMipLevel = 0;
		return RHI::kInvalidTexture;
	}
	if (m_texture)
	{
		outMipLevel = m_level;
		return m_texture->gpuHandle();
	}
	return ensureRenderHandle(outMipLevel);
}

RHI::TextureHandle D3D8Surface::ensureRenderHandle(uint32_t &outMipLevel)
{
	if (m_texture)
	{
		outMipLevel = m_level;
		return m_texture->gpuHandle();
	}
	outMipLevel = 0;
	if (m_gpuTexture != RHI::kInvalidTexture)
	{
		return m_gpuTexture;
	}
	if (!m_device || !(m_usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)))
	{
		return RHI::kInvalidTexture;
	}
	const bool depth = (m_usage & D3DUSAGE_DEPTHSTENCIL) != 0;
	RHI::GfxTextureDesc desc;
	desc.width = m_storage.width;
	desc.height = m_storage.height;
	desc.mipLevels = 1;
	desc.format = depth ? RHI::GfxPixelFormat::Depth24Stencil8 : RHI::GfxPixelFormat::RGBA8Unorm;
	desc.usage = depth ? RHI::GfxTextureUsage_DepthStencil : RHI::GfxTextureUsage_RenderTarget;
	m_gpuTexture = m_device->backend()->createTexture(desc);
	return m_gpuTexture;
}

// ============================================================================
// D3D8Direct3D implementation
// ============================================================================

D3D8Direct3D::D3D8Direct3D(std::unique_ptr<RHI::IGfxBackend> backend) :
	m_backend(std::move(backend))
{
}

bool D3D8Direct3D::initialize()
{
	if (!m_backend || !m_backend->initializeAdapter())
	{
		return false;
	}
	m_adapterInfo = m_backend->queryAdapterInfo();
	if (m_adapterInfo.displayModes.empty())
	{
		m_adapterInfo.displayModes = {
			{ 800U, 600U, 60U },
			{ 1024U, 768U, 60U },
			{ 1280U, 720U, 60U },
			{ 1280U, 800U, 60U },
			{ 1600U, 900U, 60U },
			{ 1920U, 1080U, 60U },
		};
	}
	if (!m_adapterInfo.defaultDisplayMode.width || !m_adapterInfo.defaultDisplayMode.height)
	{
		m_adapterInfo.defaultDisplayMode = { 1024U, 768U, 60U };
	}
	return true;
}

HRESULT D3D8Direct3D::QueryInterface(REFIID, void **output)
{
	if (!output) return E_POINTER;
	*output = this;
	AddRef();
	return S_OK;
}

ULONG D3D8Direct3D::Release()
{
	const ULONG refs = --m_refs;
	if (!refs) delete this;
	return refs;
}

HRESULT D3D8Direct3D::GetAdapterIdentifier(UINT adapter, DWORD, D3DADAPTER_IDENTIFIER8 *identifier)
{
	if (adapter || !identifier)
	{
		return D3DERR_INVALIDCALL;
	}
	*identifier = {};
	std::strncpy(identifier->Driver, m_adapterInfo.driverName.c_str(), sizeof(identifier->Driver) - 1);
	std::strncpy(identifier->Description, m_adapterInfo.description.c_str(), sizeof(identifier->Description) - 1);
	identifier->VendorId = m_adapterInfo.vendorId;
	identifier->DeviceId = m_adapterInfo.deviceId;
	identifier->WHQLLevel = m_adapterInfo.whqlLevel;
	return D3D_OK;
}

UINT D3D8Direct3D::GetAdapterModeCount(UINT adapter)
{
	return adapter == 0 ? static_cast<UINT>(m_adapterInfo.displayModes.size()) : 0U;
}

HRESULT D3D8Direct3D::EnumAdapterModes(UINT adapter, UINT modeIndex, D3DDISPLAYMODE *displayMode)
{
	if (adapter || modeIndex >= m_adapterInfo.displayModes.size() || !displayMode)
	{
		return D3DERR_INVALIDCALL;
	}
	const RHI::GfxDisplayMode &mode = m_adapterInfo.displayModes[modeIndex];
	displayMode->Width = mode.width;
	displayMode->Height = mode.height;
	displayMode->RefreshRate = mode.refreshRate;
	displayMode->Format = D3DFMT_X8R8G8B8;
	return D3D_OK;
}

HRESULT D3D8Direct3D::GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE *displayMode)
{
	if (adapter || !displayMode)
	{
		return D3DERR_INVALIDCALL;
	}
	displayMode->Width = m_adapterInfo.defaultDisplayMode.width;
	displayMode->Height = m_adapterInfo.defaultDisplayMode.height;
	displayMode->RefreshRate = m_adapterInfo.defaultDisplayMode.refreshRate;
	displayMode->Format = D3DFMT_X8R8G8B8;
	return D3D_OK;
}

HRESULT D3D8Direct3D::CheckDeviceFormat(UINT adapter, D3DDEVTYPE, D3DFORMAT, DWORD usage, D3DRESOURCETYPE type, D3DFORMAT format)
{
	if (adapter || (type != D3DRTYPE_TEXTURE && type != D3DRTYPE_SURFACE))
	{
		return D3DERR_NOTAVAILABLE;
	}
	if (usage & D3DUSAGE_DEPTHSTENCIL)
	{
		return (format == D3DFMT_D16 || format == D3DFMT_D24S8 || format == D3DFMT_D24X8 || format == D3DFMT_D32) ? D3D_OK : D3DERR_NOTAVAILABLE;
	}
	switch (format)
	{
		case D3DFMT_A8R8G8B8:
		case D3DFMT_X8R8G8B8:
		case D3DFMT_R5G6B5:
			return D3D_OK;
		case D3DFMT_R8G8B8:
		case D3DFMT_A4R4G4B4:
		case D3DFMT_X4R4G4B4:
		case D3DFMT_A1R5G5B5:
		case D3DFMT_X1R5G5B5:
		case D3DFMT_L8:
		case D3DFMT_A8:
		case D3DFMT_A8L8:
		case D3DFMT_DXT1:
		case D3DFMT_DXT2:
		case D3DFMT_DXT3:
		case D3DFMT_DXT4:
		case D3DFMT_DXT5:
			return (usage & D3DUSAGE_RENDERTARGET) ? D3DERR_NOTAVAILABLE : D3D_OK;
		case D3DFMT_V8U8:
			return (!m_adapterInfo.supportsBumpEnvMap || (usage & D3DUSAGE_RENDERTARGET)) ? D3DERR_NOTAVAILABLE : D3D_OK;
		default:
			return D3DERR_NOTAVAILABLE;
	}
}

HRESULT D3D8Direct3D::CheckDeviceMultiSampleType(UINT, D3DDEVTYPE, D3DFORMAT, D3D8Bool, D3DMULTISAMPLE_TYPE type)
{
	if (type == D3DMULTISAMPLE_NONE)
	{
		return D3D_OK;
	}
	if (type == D3DMULTISAMPLE_4_SAMPLES && m_adapterInfo.supportsMSAA4x)
	{
		return D3D_OK;
	}
	return D3DERR_NOTAVAILABLE;
}

HRESULT D3D8Direct3D::CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3DFORMAT depthFormat)
{
	if (adapter)
	{
		return D3DERR_INVALIDCALL;
	}
	return (depthFormat == D3DFMT_D16 || depthFormat == D3DFMT_D24S8 || depthFormat == D3DFMT_D24X8 || depthFormat == D3DFMT_D32) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT D3D8Direct3D::GetDeviceCaps(UINT adapter, D3DDEVTYPE type, D3DCAPS8 *caps)
{
	if (adapter || !caps)
	{
		return D3DERR_INVALIDCALL;
	}
	*caps = {};
	caps->DeviceType = type;
	caps->AdapterOrdinal = adapter;
	caps->Caps = D3DCAPS_READ_SCANLINE;
	caps->DevCaps = D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX;
	if (m_adapterInfo.supportsGpuFixedFunction)
	{
		caps->DevCaps |= D3DDEVCAPS_HWTRANSFORMANDLIGHT;
		caps->VertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 |
			D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS;
		if (m_adapterInfo.supportsSpecular)
		{
			caps->VertexProcessingCaps |= D3DVTXPCAPS_LOCALVIEWER;
		}
	}
	caps->PrimitiveMiscCaps = D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE;
	if (m_adapterInfo.supportsBlendOp)
	{
		caps->PrimitiveMiscCaps |= D3DPMISCCAPS_BLENDOP;
	}
	caps->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGRANGE;
	if (m_adapterInfo.supportsZBias)
	{
		caps->RasterCaps |= D3DPRASTERCAPS_ZBIAS;
	}
	if (m_adapterInfo.supportsGammaRamp)
	{
		caps->Caps2 = D3DCAPS2_FULLSCREENGAMMA;
	}
	caps->ZCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_ALWAYS | D3DPCMPCAPS_LESSEQUAL | D3DPCMPCAPS_LESS |
		D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATER | D3DPCMPCAPS_GREATEREQUAL;
	caps->SrcBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
		D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
		D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR;
	caps->DestBlendCaps = caps->SrcBlendCaps;
	caps->AlphaCmpCaps = caps->ZCmpCaps;
	caps->StencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO | D3DSTENCILCAPS_REPLACE |
		D3DSTENCILCAPS_INCRSAT | D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT |
		D3DSTENCILCAPS_INCR | D3DSTENCILCAPS_DECR;
	caps->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
	if (m_adapterInfo.supportsSpecular)
	{
		caps->ShadeCaps |= D3DPSHADECAPS_SPECULARGOURAUDRGB;
	}
	caps->TextureCaps = D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_PERSPECTIVE;
	if (m_adapterInfo.supportsGpuFixedFunction)
	{
		caps->TextureCaps |= D3DPTEXTURECAPS_PROJECTED;
	}
	caps->TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR;
	if (m_adapterInfo.maxAnisotropy > 1u)
	{
		caps->TextureFilterCaps |= D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MAGFANISOTROPIC;
	}
	caps->TextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_MIRROR;
	if (m_adapterInfo.supportsBorderAddress)
	{
		caps->TextureAddressCaps |= D3DPTADDRESSCAPS_BORDER;
	}
	caps->TextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 |
		D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X | D3DTEXOPCAPS_MODULATE4X | D3DTEXOPCAPS_ADD |
		D3DTEXOPCAPS_ADDSIGNED | D3DTEXOPCAPS_ADDSIGNED2X | D3DTEXOPCAPS_SUBTRACT | D3DTEXOPCAPS_ADDSMOOTH |
		D3DTEXOPCAPS_BLENDDIFFUSEALPHA | D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDFACTORALPHA |
		D3DTEXOPCAPS_BLENDTEXTUREALPHAPM | D3DTEXOPCAPS_BLENDCURRENTALPHA |
		D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA |
		D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA |
		D3DTEXOPCAPS_MULTIPLYADD | D3DTEXOPCAPS_LERP;
	if (m_adapterInfo.supportsDot3)
	{
		caps->TextureOpCaps |= D3DTEXOPCAPS_DOTPRODUCT3;
	}
	if (m_adapterInfo.supportsBumpEnvMap)
	{
		caps->TextureOpCaps |= D3DTEXOPCAPS_BUMPENVMAP | D3DTEXOPCAPS_BUMPENVMAPLUMINANCE;
	}
	caps->MaxTextureWidth = m_adapterInfo.maxTextureSize;
	caps->MaxTextureHeight = m_adapterInfo.maxTextureSize;
	caps->MaxTextureRepeat = m_adapterInfo.maxTextureSize;
	caps->MaxTextureAspectRatio = m_adapterInfo.maxTextureSize;
	caps->MaxAnisotropy = m_adapterInfo.maxAnisotropy;
	caps->MaxVertexW = 1.0e10f;
	caps->GuardBandLeft = -1.0e10f;
	caps->GuardBandTop = -1.0e10f;
	caps->GuardBandRight = 1.0e10f;
	caps->GuardBandBottom = 1.0e10f;
	caps->MaxActiveLights = 8;
	caps->MaxUserClipPlanes = m_adapterInfo.supportsGpuFixedFunction ? 6 : 0;
	caps->MaxVertexBlendMatrices = 1;
	caps->MaxPrimitiveCount = 0x00ffffff;
	caps->MaxVertexIndex = 0x00ffffff;
	caps->MaxStreams = 1;
	caps->MaxStreamStride = 255;
	caps->VertexShaderVersion = D3DVS_VERSION(1, 1);
	caps->MaxVertexShaderConst = 96;
	caps->MaxSimultaneousTextures = 4;
	caps->MaxTextureBlendStages = 4;
	caps->PixelShaderVersion = m_backend->supportsCustomPixelShaders() ? D3DPS_VERSION(1, 4) : D3DPS_VERSION(1, 1);
	caps->MaxPixelShaderValue = 1.0f;
	caps->MaxPointSize = 1.0f;
	return D3D_OK;
}

HRESULT D3D8Direct3D::CreateDevice(UINT adapter, D3DDEVTYPE type, HWND window, DWORD behavior, D3DPRESENT_PARAMETERS *parameters, IDirect3DDevice8 **device)
{
	if (adapter || !parameters || !device)
	{
		return D3DERR_INVALIDCALL;
	}
	auto *created = new D3D8Device(this, m_backend.get(), *parameters);
	created->m_creation.AdapterOrdinal = adapter;
	created->m_creation.DeviceType = type;
	created->m_creation.hFocusWindow = window;
	created->m_creation.BehaviorFlags = behavior;
	if (!created->initialize())
	{
		created->Release();
		return D3DERR_NOTAVAILABLE;
	}
	m_adapterInfo = m_backend->queryAdapterInfo();
	*device = created;
	return D3D_OK;
}

} // namespace

::IDirect3D8 *createD3D8Frontend(std::unique_ptr<RHI::IGfxBackend> backend)
{
	auto *direct3D = new D3D8Direct3D(std::move(backend));
	if (!direct3D->initialize())
	{
		direct3D->Release();
		return nullptr;
	}
	return direct3D;
}

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
