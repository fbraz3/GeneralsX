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
//  D3D11Backend.cpp
//  IGfxBackend implementation backed by native Windows Direct3D 11 (DXGI + D3D11)
//  GeneralsX @feature Antigravity 10/12/2026 Phase 3D Direct3D 11 backend
//
////////////////////////////////////////////////////////////////////////////////

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "D3D11Backend.h"

#include "D3D11Shaders.h"
#include "GraphicsDriver/GpuSelection.h"
#include "GraphicsDriver/GraphicsDriver.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D11
{
namespace
{

using PfnCreateDXGIFactory1 = HRESULT(WINAPI *)(REFIID riid, void **ppFactory);

constexpr size_t kMaxStateCacheEntries = 3800u;
std::atomic<D3D11Backend *> g_activeD3D11Backend{ nullptr };
std::unordered_map<uint64_t, std::vector<uint8_t>> g_dxbcBytecodeCache;

template <typename T>
void safeRelease(T *&ptr)
{
	if (ptr)
	{
		ptr->Release();
		ptr = nullptr;
	}
}

// GeneralsX @performance Antigravity 25/12/2026 Safe incremental LRU eviction preserving currently bound D3D11 state objects
template <typename StateT>
struct CachedD3D11State
{
	StateT *object = nullptr;
	uint64_t lastUsedTick = 0u;
};

template <typename MapT, typename ProtectFn>
void evictOldestHalfStateCache(MapT &cache, ProtectFn &&isProtected)
{
	if (cache.size() < kMaxStateCacheEntries)
	{
		return;
	}

	std::vector<uint64_t> ticks;
	ticks.reserve(cache.size());
	for (const auto &kv : cache)
	{
		if (!isProtected(kv.first, kv.second.object))
		{
			ticks.push_back(kv.second.lastUsedTick);
		}
	}
	if (ticks.empty())
	{
		return;
	}

	const size_t evictCount = (std::max<size_t>)(1u, ticks.size() / 2u);
	std::nth_element(ticks.begin(), ticks.begin() + static_cast<ptrdiff_t>(evictCount - 1u), ticks.end());
	const uint64_t cutoffTick = ticks[evictCount - 1u];

	size_t evicted = 0u;
	for (auto it = cache.begin(); it != cache.end() && evicted < evictCount; )
	{
		if (!isProtected(it->first, it->second.object) && it->second.lastUsedTick <= cutoffTick)
		{
			safeRelease(it->second.object);
			it = cache.erase(it);
			++evicted;
		}
		else
		{
			++it;
		}
	}
}

uint64_t fnv1a64(const void *data, size_t len, uint64_t seed = 14695981039346656037ull)
{
	const uint8_t *bytes = static_cast<const uint8_t *>(data);
	uint64_t h = seed;
	for (size_t i = 0; i < len; ++i)
	{
		h ^= bytes[i];
		h *= 1099511628211ull;
	}
	return h;
}

void writeReason(char *reasonBuffer, size_t reasonSize, const char *message)
{
	if (reasonBuffer && reasonSize > 0u)
	{
		std::snprintf(reasonBuffer, reasonSize, "%s", message ? message : "");
	}
}

std::string wideToUtf8(const WCHAR *wide)
{
	if (!wide || wide[0] == L'\0')
	{
		return {};
	}
	const int required = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
	if (required <= 1)
	{
		return {};
	}
	std::string out(static_cast<size_t>(required - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), required, nullptr, nullptr);
	return out;
}

HMODULE loadSystemDll(const wchar_t *dllName, std::wstring *outPath = nullptr)
{
	if (!dllName || dllName[0] == L'\0')
	{
		return nullptr;
	}
	wchar_t sysDir[MAX_PATH] = {};
	const UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
	if (len == 0u || len >= MAX_PATH)
	{
		return nullptr;
	}
	wchar_t fullPath[MAX_PATH] = {};
	if (swprintf_s(fullPath, MAX_PATH, L"%ls\\%ls", sysDir, dllName) <= 0)
	{
		return nullptr;
	}
	HMODULE mod = LoadLibraryExW(fullPath, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (mod && outPath)
	{
		wchar_t resolved[MAX_PATH] = {};
		const DWORD n = GetModuleFileNameW(mod, resolved, MAX_PATH);
		*outPath = (n > 0u && n < MAX_PATH) ? resolved : fullPath;
	}
	return mod;
}

HMODULE loadD3DCompilerModule(pD3DCompile &outCompile)
{
	static constexpr const wchar_t *kCompilerDlls[] = {
		L"d3dcompiler_47.dll",
		L"d3dcompiler_43.dll"
	};
	for (const wchar_t *dllName : kCompilerDlls)
	{
		HMODULE mod = loadSystemDll(dllName);
		if (!mod && std::wcscmp(dllName, L"d3dcompiler_47.dll") == 0)
		{
			mod = LoadLibraryW(dllName);
		}
		if (!mod)
		{
			continue;
		}
		auto compileFn = reinterpret_cast<pD3DCompile>(GetProcAddress(mod, "D3DCompile"));
		if (compileFn)
		{
			outCompile = compileFn;
			return mod;
		}
		FreeLibrary(mod);
	}
	outCompile = nullptr;
	return nullptr;
}

GpuDeviceKind classifyDxgiAdapter(const DXGI_ADAPTER_DESC1 &desc)
{
	if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u ||
		(desc.Flags & DXGI_ADAPTER_FLAG_REMOTE) != 0u)
	{
		return GpuDeviceKind::Cpu;
	}
	if (desc.VendorId == 0x8086u && desc.DedicatedVideoMemory <= (512ull * 1024ull * 1024ull))
	{
		return GpuDeviceKind::Integrated;
	}
	// AMD/ARM APUs allocate >= 512 MB carved-out UMA while shared RAM far exceeds dedicated VRAM.
	if ((desc.VendorId == 0x1002u || desc.VendorId == 0x5143u || desc.VendorId == 0x13B5u) &&
		desc.DedicatedVideoMemory <= (2048ull * 1024ull * 1024ull) &&
		desc.SharedSystemMemory > desc.DedicatedVideoMemory * 2ull)
	{
		return GpuDeviceKind::Integrated;
	}
	if (desc.DedicatedVideoMemory > (256ull * 1024ull * 1024ull))
	{
		return GpuDeviceKind::Discrete;
	}
	return GpuDeviceKind::Integrated;
}

bool isCompressedFormat(RHI::GfxPixelFormat format)
{
	return format == RHI::GfxPixelFormat::BC1RGBAUnorm ||
		format == RHI::GfxPixelFormat::BC2RGBAUnorm ||
		format == RHI::GfxPixelFormat::BC3RGBAUnorm;
}

DXGI_FORMAT toDxgiFormat(RHI::GfxPixelFormat format)
{
	switch (format)
	{
		case RHI::GfxPixelFormat::RGBA8Unorm:      return DXGI_FORMAT_R8G8B8A8_UNORM;
		case RHI::GfxPixelFormat::BGRA8Unorm:      return DXGI_FORMAT_B8G8R8A8_UNORM;
		case RHI::GfxPixelFormat::BC1RGBAUnorm:    return DXGI_FORMAT_BC1_UNORM;
		case RHI::GfxPixelFormat::BC2RGBAUnorm:    return DXGI_FORMAT_BC2_UNORM;
		case RHI::GfxPixelFormat::BC3RGBAUnorm:    return DXGI_FORMAT_BC3_UNORM;
		case RHI::GfxPixelFormat::Depth24Stencil8: return DXGI_FORMAT_D24_UNORM_S8_UINT;
		default:                                   return DXGI_FORMAT_UNKNOWN;
	}
}

DXGI_FORMAT toDxgiVertexFormat(RHI::GfxVertexAttrFormat format)
{
	switch (format)
	{
		case RHI::GfxVertexAttrFormat::Float1:     return DXGI_FORMAT_R32_FLOAT;
		case RHI::GfxVertexAttrFormat::Float2:     return DXGI_FORMAT_R32G32_FLOAT;
		case RHI::GfxVertexAttrFormat::Float3:     return DXGI_FORMAT_R32G32B32_FLOAT;
		case RHI::GfxVertexAttrFormat::Float4:     return DXGI_FORMAT_R32G32B32A32_FLOAT;
		case RHI::GfxVertexAttrFormat::ColorBGRA8: return DXGI_FORMAT_B8G8R8A8_UNORM;
		default:                                   return DXGI_FORMAT_R32G32B32A32_FLOAT;
	}
}

D3D11_PRIMITIVE_TOPOLOGY toD3D11Topology(RHI::GfxPrimitiveTopology topology)
{
	switch (topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
		case RHI::GfxPrimitiveTopology::LineList:      return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
		case RHI::GfxPrimitiveTopology::LineStrip:     return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
		case RHI::GfxPrimitiveTopology::TriangleStrip: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
	}
}

D3D11_BLEND toD3D11Blend(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return D3D11_BLEND_ZERO;
		case RHI::GfxBlendFactor::One:         return D3D11_BLEND_ONE;
		case RHI::GfxBlendFactor::SrcColor:    return D3D11_BLEND_SRC_COLOR;
		case RHI::GfxBlendFactor::InvSrcColor: return D3D11_BLEND_INV_SRC_COLOR;
		case RHI::GfxBlendFactor::SrcAlpha:    return D3D11_BLEND_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcAlpha: return D3D11_BLEND_INV_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstAlpha:    return D3D11_BLEND_DEST_ALPHA;
		case RHI::GfxBlendFactor::InvDstAlpha: return D3D11_BLEND_INV_DEST_ALPHA;
		case RHI::GfxBlendFactor::DstColor:    return D3D11_BLEND_DEST_COLOR;
		case RHI::GfxBlendFactor::InvDstColor: return D3D11_BLEND_INV_DEST_COLOR;
		default:                               return D3D11_BLEND_ONE;
	}
}

// Direct3D 11 forbids *_COLOR blend factors in SrcBlendAlpha/DestBlendAlpha.
D3D11_BLEND toD3D11AlphaBlend(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::SrcColor:    return D3D11_BLEND_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcColor: return D3D11_BLEND_INV_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstColor:    return D3D11_BLEND_DEST_ALPHA;
		case RHI::GfxBlendFactor::InvDstColor: return D3D11_BLEND_INV_DEST_ALPHA;
		default:                               return toD3D11Blend(factor);
	}
}

D3D11_BLEND_OP toD3D11BlendOp(RHI::GfxBlendOp op)
{
	switch (op)
	{
		case RHI::GfxBlendOp::Subtract:    return D3D11_BLEND_OP_SUBTRACT;
		case RHI::GfxBlendOp::RevSubtract: return D3D11_BLEND_OP_REV_SUBTRACT;
		case RHI::GfxBlendOp::Min:         return D3D11_BLEND_OP_MIN;
		case RHI::GfxBlendOp::Max:         return D3D11_BLEND_OP_MAX;
		case RHI::GfxBlendOp::Add:
		default:                           return D3D11_BLEND_OP_ADD;
	}
}

D3D11_COMPARISON_FUNC toD3D11CompareFunc(RHI::GfxCompareFunc func)
{
	switch (func)
	{
		case RHI::GfxCompareFunc::Never:        return D3D11_COMPARISON_NEVER;
		case RHI::GfxCompareFunc::Less:         return D3D11_COMPARISON_LESS;
		case RHI::GfxCompareFunc::Equal:        return D3D11_COMPARISON_EQUAL;
		case RHI::GfxCompareFunc::LessEqual:    return D3D11_COMPARISON_LESS_EQUAL;
		case RHI::GfxCompareFunc::Greater:      return D3D11_COMPARISON_GREATER;
		case RHI::GfxCompareFunc::NotEqual:     return D3D11_COMPARISON_NOT_EQUAL;
		case RHI::GfxCompareFunc::GreaterEqual: return D3D11_COMPARISON_GREATER_EQUAL;
		case RHI::GfxCompareFunc::Always:
		default:                                return D3D11_COMPARISON_ALWAYS;
	}
}

D3D11_STENCIL_OP toD3D11StencilOp(RHI::GfxStencilOp op)
{
	switch (op)
	{
		case RHI::GfxStencilOp::Zero:     return D3D11_STENCIL_OP_ZERO;
		case RHI::GfxStencilOp::Replace:  return D3D11_STENCIL_OP_REPLACE;
		case RHI::GfxStencilOp::IncrSat:  return D3D11_STENCIL_OP_INCR_SAT;
		case RHI::GfxStencilOp::DecrSat:  return D3D11_STENCIL_OP_DECR_SAT;
		case RHI::GfxStencilOp::Invert:   return D3D11_STENCIL_OP_INVERT;
		case RHI::GfxStencilOp::IncrWrap: return D3D11_STENCIL_OP_INCR;
		case RHI::GfxStencilOp::DecrWrap: return D3D11_STENCIL_OP_DECR;
		case RHI::GfxStencilOp::Keep:
		default:                          return D3D11_STENCIL_OP_KEEP;
	}
}

D3D11_CULL_MODE toD3D11CullMode(RHI::GfxCullMode mode)
{
	switch (mode)
	{
		case RHI::GfxCullMode::Front: return D3D11_CULL_FRONT;
		case RHI::GfxCullMode::Back:  return D3D11_CULL_BACK;
		case RHI::GfxCullMode::None:
		default:                      return D3D11_CULL_NONE;
	}
}

D3D11_TEXTURE_ADDRESS_MODE toD3D11AddressMode(RHI::GfxAddressMode mode)
{
	switch (mode)
	{
		case RHI::GfxAddressMode::Mirror: return D3D11_TEXTURE_ADDRESS_MIRROR;
		case RHI::GfxAddressMode::Clamp:  return D3D11_TEXTURE_ADDRESS_CLAMP;
		case RHI::GfxAddressMode::Border: return D3D11_TEXTURE_ADDRESS_BORDER;
		case RHI::GfxAddressMode::Wrap:
		default:                          return D3D11_TEXTURE_ADDRESS_WRAP;
	}
}

D3D11_FILTER toD3D11Filter(const RHI::GfxSamplerState &state)
{
	if (state.anisotropic && state.maxAnisotropy > 1u)
	{
		return D3D11_FILTER_ANISOTROPIC;
	}
	const bool minLin = (state.minFilter == RHI::GfxFilterMode::Linear);
	const bool magLin = (state.magFilter == RHI::GfxFilterMode::Linear);
	const bool mipLin = (!state.mipDisable && state.mipFilter == RHI::GfxFilterMode::Linear);
	const uint32_t key = (minLin ? 4u : 0u) | (magLin ? 2u : 0u) | (mipLin ? 1u : 0u);
	switch (key)
	{
		case 0u: return D3D11_FILTER_MIN_MAG_MIP_POINT;
		case 1u: return D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR;
		case 2u: return D3D11_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT;
		case 3u: return D3D11_FILTER_MIN_POINT_MAG_MIP_LINEAR;
		case 4u: return D3D11_FILTER_MIN_LINEAR_MAG_MIP_POINT;
		case 5u: return D3D11_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR;
		case 6u: return D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
		case 7u:
		default: return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	}
}

uint32_t fvfFlagsFromLayout(const RHI::GfxVertexLayout &layout)
{
	// Default all 4 UV slots to 2D expansion (covers dummy/omitted slots too),
	// clearing the bit only when a slot carries 3D/4D coordinates.
	uint32_t flags = (layout.preTransformed ? kD3D11FvfFlag_PreTransformed : 0u) |
		kD3D11FvfFlag_Tex0Is2D |
		kD3D11FvfFlag_Tex1Is2D |
		kD3D11FvfFlag_Tex2Is2D |
		kD3D11FvfFlag_Tex3Is2D;
	for (uint32_t i = 0u; i < layout.attributeCount; ++i)
	{
		const auto &attr = layout.attributes[i];
		switch (attr.semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kD3D11FvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kD3D11FvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kD3D11FvfFlag_HasSpecular; break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:
			case RHI::GfxVertexAttrSemantic::TexCoord1:
			case RHI::GfxVertexAttrSemantic::TexCoord2:
			case RHI::GfxVertexAttrSemantic::TexCoord3:
			{
				if (attr.format == RHI::GfxVertexAttrFormat::Float3 ||
					attr.format == RHI::GfxVertexAttrFormat::Float4)
				{
					const uint32_t stage = static_cast<uint32_t>(attr.semantic) -
						static_cast<uint32_t>(RHI::GfxVertexAttrSemantic::TexCoord0);
					flags &= ~(1u << (4u + stage));
				}
				break;
			}
			default: break;
		}
	}
	return flags;
}

uint32_t blendKeyFromPipeline(const RHI::GfxPipelineState &pipeline)
{
	return (pipeline.alphaBlendEnable ? 1u : 0u) |
		((static_cast<uint32_t>(pipeline.srcBlend) & 0x1fu) << 1u) |
		((static_cast<uint32_t>(pipeline.dstBlend) & 0x1fu) << 6u) |
		((static_cast<uint32_t>(pipeline.blendOp) & 0x7u) << 11u) |
		((pipeline.colorWriteMask & 0x0fu) << 14u);
}

uint64_t depthStencilKeyFromPipeline(const RHI::GfxPipelineState &pipeline)
{
	uint64_t key = 0u;
	key |= (pipeline.depthTestEnable ? 1ull : 0ull);
	key |= (pipeline.depthWriteEnable ? 1ull : 0ull) << 1u;
	key |= (static_cast<uint64_t>(pipeline.depthFunc) & 0xfull) << 2u;
	key |= (pipeline.stencilEnable ? 1ull : 0ull) << 6u;
	key |= (static_cast<uint64_t>(pipeline.stencilFunc) & 0xfull) << 7u;
	key |= (static_cast<uint64_t>(pipeline.stencilFail) & 0xfull) << 11u;
	key |= (static_cast<uint64_t>(pipeline.stencilDepthFail) & 0xfull) << 15u;
	key |= (static_cast<uint64_t>(pipeline.stencilPass) & 0xfull) << 19u;
	key |= (static_cast<uint64_t>(pipeline.stencilReadMask) & 0xffull) << 23u;
	key |= (static_cast<uint64_t>(pipeline.stencilWriteMask) & 0xffull) << 31u;
	return key;
}

uint64_t rasterizerKeyFromPipeline(const RHI::GfxPipelineState &pipeline)
{
	uint64_t key = static_cast<uint64_t>(pipeline.cullMode) & 0x3ull;
	key |= (static_cast<uint64_t>(pipeline.fillMode) & 0x3ull) << 2u;
	key |= (static_cast<uint64_t>(static_cast<uint32_t>(pipeline.zBias)) << 8u);
	return key;
}

uint64_t samplerKeyFromState(const RHI::GfxSamplerState &state)
{
	uint32_t lodBiasBits = 0u;
	std::memcpy(&lodBiasBits, &state.mipLodBias, sizeof(lodBiasBits));
	const uint64_t packed[] = {
		static_cast<uint64_t>(state.addressU) |
		(static_cast<uint64_t>(state.addressV) << 4u) |
		(static_cast<uint64_t>(state.magFilter) << 8u) |
		(static_cast<uint64_t>(state.minFilter) << 10u) |
		(static_cast<uint64_t>(state.mipFilter) << 12u) |
		(state.mipDisable ? (1ull << 14u) : 0ull) |
		(state.anisotropic ? (1ull << 15u) : 0ull) |
		(static_cast<uint64_t>(state.maxMipLevel) << 16u) |
		(static_cast<uint64_t>(state.maxAnisotropy) << 24u) |
		(static_cast<uint64_t>(lodBiasBits) << 32u),
		static_cast<uint64_t>(state.borderColor)
	};
	return fnv1a64(packed, sizeof(packed));
}

HWND resolveTargetWindow(void *nativeWindow)
{
	if (nativeWindow)
	{
		return static_cast<HWND>(nativeWindow);
	}
#ifdef SAGE_USE_SDL3
	if (void *sdlWin = getSDLWindow())
	{
		const SDL_PropertiesID props = SDL_GetWindowProperties(static_cast<SDL_Window *>(sdlWin));
		if (props != 0u)
		{
			return static_cast<HWND>(
				SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
		}
	}
#endif
	return nullptr;
}

void collectOutputsModes(IDXGIAdapter1 *adapter, std::vector<RHI::GfxDisplayMode> &modes)
{
	if (!adapter)
	{
		return;
	}
	for (UINT outIdx = 0u; outIdx < 8u; ++outIdx)
	{
		IDXGIOutput *output = nullptr;
		if (adapter->EnumOutputs(outIdx, &output) == DXGI_ERROR_NOT_FOUND || !output)
		{
			break;
		}
		UINT modeCount = 0u;
		if (SUCCEEDED(output->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, 0u, &modeCount, nullptr)) && modeCount > 0u)
		{
			std::vector<DXGI_MODE_DESC> dxgiModes(modeCount);
			if (SUCCEEDED(output->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, 0u, &modeCount, dxgiModes.data())))
			{
				for (UINT m = 0u; m < modeCount; ++m)
				{
					const uint32_t w = dxgiModes[m].Width;
					const uint32_t h = dxgiModes[m].Height;
					const uint32_t hz = dxgiModes[m].RefreshRate.Denominator > 0u
						? static_cast<uint32_t>((static_cast<double>(dxgiModes[m].RefreshRate.Numerator) / dxgiModes[m].RefreshRate.Denominator) + 0.5)
						: 60u;
					if (w < 640u || h < 480u)
					{
						continue;
					}
					const uint32_t normHz = hz ? hz : 60u;
					const bool duplicate = std::any_of(
						modes.begin(),
						modes.end(),
						[w, h, normHz](const RHI::GfxDisplayMode &existing) {
							return existing.width == w && existing.height == h && existing.refreshRate == normHz;
						});
					if (!duplicate)
					{
						modes.push_back({ w, h, normHz });
					}
				}
			}
		}
		output->Release();
	}
}

struct D3D11TextureResource
{
	RHI::GfxTextureDesc desc = {};
	DXGI_FORMAT dxgiFormat = DXGI_FORMAT_UNKNOWN;
	bool isDepth = false;
	bool alive = false;
	ID3D11Texture2D *texture = nullptr;
	ID3D11ShaderResourceView *srv = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;
	std::vector<ID3D11RenderTargetView *> mipRtvs;
};

struct D3D11BufferResource
{
	RHI::GfxBufferDesc desc = {};
	ID3D11Buffer *buffer = nullptr;
	std::vector<uint8_t> shadow;
	bool shadowValid = false;
	bool mapped = false;
	bool alive = false;
};

struct D3D11CustomVertexShader
{
	ID3D11VertexShader *shader = nullptr;
	ID3D11InputLayout *inputLayout = nullptr;
};

} // namespace

struct D3D11Backend::Impl
{
	std::string *externalErrorSink = nullptr;

	HMODULE dxgiLib = nullptr;
	HMODULE d3d11Lib = nullptr;
	HMODULE d3dCompilerLib = nullptr;
	std::wstring loadedDxgiPath;
	std::wstring loadedD3D11Path;
	PfnCreateDXGIFactory1 createDXGIFactory1 = nullptr;
	PFN_D3D11_CREATE_DEVICE d3d11CreateDevice = nullptr;
	pD3DCompile d3dCompile = nullptr;

	IDXGIFactory1 *factory = nullptr;
	IDXGIAdapter1 *adapter = nullptr;
	ID3D11Device *device = nullptr;
	ID3D11DeviceContext *context = nullptr;
	IDXGISwapChain *swapChain = nullptr;
	HWND targetHwnd = nullptr;
	bool flipModelActive = false;
	bool allowTearingSupported = false;

	ID3D11Texture2D *backbufferTex = nullptr;
	ID3D11RenderTargetView *backbufferRTV = nullptr;
	ID3D11Texture2D *msaaColorTex = nullptr;
	ID3D11RenderTargetView *msaaColorRTV = nullptr;
	bool msaaActive = false;
	bool msaaNeedsResolve = false;

	ID3D11Texture2D *defaultDepthTex = nullptr;
	ID3D11DepthStencilView *defaultDSV = nullptr;

	ID3D11Texture2D *offscreenDepthTex = nullptr;
	ID3D11DepthStencilView *offscreenDepthDSV = nullptr;
	uint32_t offscreenDepthW = 0u;
	uint32_t offscreenDepthH = 0u;

	ID3D11Texture2D *stagingReadTex = nullptr;
	uint32_t stagingReadW = 0u;
	uint32_t stagingReadH = 0u;
	DXGI_FORMAT stagingReadFmt = DXGI_FORMAT_UNKNOWN;

	ID3D11Texture1D *gammaLutTex = nullptr;
	ID3D11ShaderResourceView *gammaLutSRV = nullptr;
	ID3D11SamplerState *gammaSampler = nullptr;
	bool gammaEnable = false;

	ID3D11VertexShader *canonicalVS = nullptr;
	ID3D11VertexShader *ffpVS = nullptr;
	ID3D11VertexShader *ffpInstancedVS = nullptr;
	ID3D11VertexShader *ffpBillboardVS = nullptr;
	ID3D11PixelShader *combinerPS = nullptr;
	ID3D11PixelShader *combinerNoDiscardPS = nullptr;
	ID3D11PixelShader *combinerFastTex0ModPS = nullptr;
	ID3D11PixelShader *combinerFastDiffusePS = nullptr;
	std::vector<uint8_t> ffpVSBytecode;
	std::vector<uint8_t> ffpInstancedVSBytecode;
	ID3D11InputLayout *canonicalInputLayout = nullptr;
	ID3D11InputLayout *ffpBillboardInputLayout = nullptr;
	ID3D11Buffer *dummyAttrVB = nullptr;
	ID3D11Buffer *vsCB = nullptr;
	ID3D11Buffer *vsCustomConstCB = nullptr;
	ID3D11Buffer *psCB = nullptr;
	ID3D11Buffer *psConstCB = nullptr;
	ID3D11RasterizerState *scissorClearRS = nullptr;

	ID3D11Texture2D *fallbackTexture = nullptr;
	ID3D11ShaderResourceView *fallbackSRV = nullptr;
	ID3D11SamplerState *defaultSampler = nullptr;

	ID3D11Buffer *canonicalVB = nullptr;
	uint32_t canonicalVBCapacity = 0u;
	uint32_t canonicalVBOffset = 0u;

	ID3D11Buffer *canonicalIB = nullptr;
	uint32_t canonicalIBCapacity = 0u;
	uint32_t canonicalIBOffset = 0u;

	ID3D11Buffer *instanceVB = nullptr;
	uint32_t instanceVBCapacity = 0u;
	uint32_t instanceVBOffset = 0u;

	// GeneralsX @performance Antigravity 25/12/2026 LRU state caches and O(1) flat vector handle tables
	uint64_t stateCacheTick = 0u;
	std::unordered_map<uint32_t, CachedD3D11State<ID3D11BlendState>> blendCache;
	std::unordered_map<uint64_t, CachedD3D11State<ID3D11DepthStencilState>> depthStencilCache;
	std::unordered_map<uint64_t, CachedD3D11State<ID3D11RasterizerState>> rasterizerCache;
	std::unordered_map<uint64_t, CachedD3D11State<ID3D11SamplerState>> samplerCache;
	std::unordered_map<uint64_t, CachedD3D11State<ID3D11InputLayout>> ffpInputLayoutCache;

	std::vector<D3D11TextureResource> textureSlots;
	std::vector<RHI::TextureHandle> freeTextureSlots;
	std::vector<D3D11BufferResource> bufferSlots;
	std::vector<RHI::BufferHandle> freeBufferSlots;
	std::unordered_map<RHI::PixelShaderHandle, ID3D11PixelShader *> customPixelShaders;
	std::unordered_map<RHI::VertexShaderHandle, D3D11CustomVertexShader> customVertexShaders;
	RHI::PixelShaderHandle nextPixelShaderHandle = 1u;
	RHI::VertexShaderHandle nextVertexShaderHandle = 1u;

	RHI::GfxAdapterInfo adapterInfo = {};
	RHI::GfxSwapchainDesc swapchainDesc = {};
	uint32_t swapchainWidth = 1024u;
	uint32_t swapchainHeight = 768u;
	bool adapterInitialized = false;
	bool deviceReady = false;
	bool deviceLost = false;
	bool swapOccluded = false;
	bool renderPassActive = false;
	struct GpuTimerSlot
	{
		ID3D11Query *disjoint = nullptr;
		ID3D11Query *start    = nullptr;
		ID3D11Query *end      = nullptr;
		uint64_t seq          = 0u;
		bool active           = false;
	};
	static constexpr uint32_t kGpuTimerSlots = 3u;
	std::array<GpuTimerSlot, kGpuTimerSlots> gpuTimers = {};
	uint32_t gpuTimerWriteIdx = 0u;
	bool gpuTimerFrameOpen = false;
	uint64_t nextGpuTimerSeq = 1u;
	uint64_t lastGpuFrameTimeNs = 0u;
	uint64_t lastGpuFrameSeq = 0u;
	RHI::GfxRenderTargetBinding activeTarget = {};
	RHI::GfxViewport activeViewport = {};
	bool hasActiveViewport = false;

	uint32_t lastVertexUniformVersion = 0u;
	uint32_t lastVertexUniformFvfFlags = UINT32_MAX;
	bool hasLastVsBlock = false;
	D3D11VsCustomConstantsBlock lastVsCustomBlock = {};
	bool hasLastVsCustomBlock = false;
	D3D11CombinerUniformBlock lastPsBlock = {};
	bool hasLastPsBlock = false;
	uint32_t lastCombinerVersion = 0u;
	bool lastCombinerGamma = false;
	std::array<std::array<float, 4>, 8> lastPsConsts = {};
	bool hasLastPsConsts = false;
	uint32_t boundBlendKey = UINT32_MAX;
	uint64_t boundDepthStencilKey = UINT64_MAX;
	uint32_t boundStencilRef = UINT32_MAX;
	uint64_t boundRasterizerKey = UINT64_MAX;
	ID3D11InputLayout *boundInputLayout = nullptr;
	ID3D11VertexShader *boundVS = nullptr;
	ID3D11PixelShader *boundPS = nullptr;
	D3D11_PRIMITIVE_TOPOLOGY boundTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
	ID3D11Buffer *boundVb0 = nullptr;
	UINT boundVb0Stride = 0u;
	UINT boundVb0Offset = 0u;
	bool boundDummyVb1 = false;
	ID3D11Buffer *boundIb = nullptr;
	DXGI_FORMAT boundIbFormat = DXGI_FORMAT_UNKNOWN;
	UINT boundIbOffset = 0u;
	std::array<ID3D11ShaderResourceView *, 4> boundSRVs = {};
	std::array<ID3D11SamplerState *, 4> boundSamplers = {};

	std::string lastError;

	D3D11TextureResource *findTexture(RHI::TextureHandle handle)
	{
		if (handle == RHI::kInvalidTexture || handle >= textureSlots.size())
		{
			return nullptr;
		}
		D3D11TextureResource &slot = textureSlots[handle];
		return slot.alive ? &slot : nullptr;
	}

	RHI::TextureHandle allocateTextureSlot(D3D11TextureResource &&res)
	{
		res.alive = true;
		if (!freeTextureSlots.empty())
		{
			const RHI::TextureHandle handle = freeTextureSlots.back();
			freeTextureSlots.pop_back();
			textureSlots[handle] = std::move(res);
			return handle;
		}
		if (textureSlots.empty())
		{
			textureSlots.emplace_back(); // slot 0 reserved for kInvalidTexture
		}
		const RHI::TextureHandle handle = static_cast<RHI::TextureHandle>(textureSlots.size());
		textureSlots.emplace_back(std::move(res));
		return handle;
	}

	D3D11BufferResource *findBuffer(RHI::BufferHandle handle)
	{
		if (handle == RHI::kInvalidBuffer || handle >= bufferSlots.size())
		{
			return nullptr;
		}
		D3D11BufferResource &slot = bufferSlots[handle];
		return slot.alive ? &slot : nullptr;
	}

	RHI::BufferHandle allocateBufferSlot(D3D11BufferResource &&res)
	{
		res.alive = true;
		if (!freeBufferSlots.empty())
		{
			const RHI::BufferHandle handle = freeBufferSlots.back();
			freeBufferSlots.pop_back();
			bufferSlots[handle] = std::move(res);
			return handle;
		}
		if (bufferSlots.empty())
		{
			bufferSlots.emplace_back(); // slot 0 reserved for kInvalidBuffer
		}
		const RHI::BufferHandle handle = static_cast<RHI::BufferHandle>(bufferSlots.size());
		bufferSlots.emplace_back(std::move(res));
		return handle;
	}

	// GeneralsX @performance Antigravity 25/12/2026 Cache IA vertex/index buffer bindings
	void bindVertexBuffer0(ID3D11Buffer *vb, UINT stride, UINT offset, bool needDummyVb1)
	{
		const bool vb0Changed = (boundVb0 != vb || boundVb0Stride != stride || boundVb0Offset != offset);
		const bool vb1Changed = (needDummyVb1 && !boundDummyVb1);
		if (!vb0Changed && !vb1Changed)
		{
			return;
		}
		if (vb1Changed)
		{
			ID3D11Buffer *vbs[2] = { vb, dummyAttrVB };
			const UINT strides[2] = { stride, 16u };
			const UINT offsets[2] = { offset, 0u };
			context->IASetVertexBuffers(0u, 2u, vbs, strides, offsets);
			boundDummyVb1 = true;
		}
		else
		{
			context->IASetVertexBuffers(0u, 1u, &vb, &stride, &offset);
		}
		boundVb0 = vb;
		boundVb0Stride = stride;
		boundVb0Offset = offset;
	}

	void bindIndexBuffer(ID3D11Buffer *ib, DXGI_FORMAT fmt, UINT offset)
	{
		if (boundIb == ib && boundIbFormat == fmt && boundIbOffset == offset)
		{
			return;
		}
		context->IASetIndexBuffer(ib, fmt, offset);
		boundIb = ib;
		boundIbFormat = fmt;
		boundIbOffset = offset;
	}

	void setError(const std::string &err)
	{
		lastError = err;
		if (externalErrorSink)
		{
			*externalErrorSink = err;
		}
	}

	bool loadModules()
	{
		if (!dxgiLib)
		{
			dxgiLib = loadSystemDll(L"dxgi.dll", &loadedDxgiPath);
			if (!dxgiLib)
			{
				setError("Failed to load System32\\dxgi.dll");
				return false;
			}
			createDXGIFactory1 = reinterpret_cast<PfnCreateDXGIFactory1>(
				GetProcAddress(dxgiLib, "CreateDXGIFactory1"));
			if (!createDXGIFactory1)
			{
				setError("Failed to resolve CreateDXGIFactory1 in dxgi.dll");
				return false;
			}
		}

		if (!d3d11Lib)
		{
			d3d11Lib = loadSystemDll(L"d3d11.dll", &loadedD3D11Path);
			if (!d3d11Lib)
			{
				setError("Failed to load System32\\d3d11.dll");
				return false;
			}
			d3d11CreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
				GetProcAddress(d3d11Lib, "D3D11CreateDevice"));
			if (!d3d11CreateDevice)
			{
				setError("Failed to resolve D3D11CreateDevice in d3d11.dll");
				return false;
			}
		}

		if (!d3dCompilerLib)
		{
			d3dCompilerLib = loadD3DCompilerModule(d3dCompile);
			if (!d3dCompilerLib || !d3dCompile)
			{
				setError("Failed to load d3dcompiler_47.dll (D3DCompile)");
				return false;
			}
		}

		return true;
	}

	void unloadModules()
	{
		createDXGIFactory1 = nullptr;
		d3d11CreateDevice = nullptr;
		d3dCompile = nullptr;
		loadedDxgiPath.clear();
		loadedD3D11Path.clear();
		if (d3dCompilerLib)
		{
			FreeLibrary(d3dCompilerLib);
			d3dCompilerLib = nullptr;
		}
		if (d3d11Lib)
		{
			FreeLibrary(d3d11Lib);
			d3d11Lib = nullptr;
		}
		if (dxgiLib)
		{
			FreeLibrary(dxgiLib);
			dxgiLib = nullptr;
		}
	}

	void resetCachedState()
	{
		lastVertexUniformVersion = 0u;
		lastVertexUniformFvfFlags = UINT32_MAX;
		hasLastVsBlock = false;
		hasLastVsCustomBlock = false;
		hasLastPsBlock = false;
		lastCombinerVersion = 0u;
		lastCombinerGamma = false;
		hasLastPsConsts = false;
		boundBlendKey = UINT32_MAX;
		boundDepthStencilKey = UINT64_MAX;
		boundStencilRef = UINT32_MAX;
		boundRasterizerKey = UINT64_MAX;
		boundInputLayout = nullptr;
		boundVS = nullptr;
		boundPS = nullptr;
		boundTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
		boundVb0 = nullptr;
		boundVb0Stride = 0u;
		boundVb0Offset = 0u;
		boundDummyVb1 = false;
		boundIb = nullptr;
		boundIbFormat = DXGI_FORMAT_UNKNOWN;
		boundIbOffset = 0u;
		boundSRVs.fill(nullptr);
		boundSamplers.fill(nullptr);
		hasActiveViewport = false;
		if (context)
		{
			// GeneralsX @performance Antigravity 25/12/2026 Bind immutable cbuffer pointers once per device init/reset
			if (vsCB)
			{
				context->VSSetConstantBuffers(0u, 1u, &vsCB);
			}
			if (vsCustomConstCB)
			{
				context->VSSetConstantBuffers(2u, 1u, &vsCustomConstCB);
			}
			if (psCB)
			{
				context->PSSetConstantBuffers(0u, 1u, &psCB);
			}
			if (psConstCB)
			{
				context->PSSetConstantBuffers(1u, 1u, &psConstCB);
			}
			if (gammaLutSRV && gammaSampler)
			{
				context->PSSetShaderResources(4u, 1u, &gammaLutSRV);
				context->PSSetSamplers(4u, 1u, &gammaSampler);
			}
		}
	}

	bool compileOrGetCachedDxbc(const char *cacheTag, const char *source, const char *target, std::vector<uint8_t> &outDxbc)
	{
		if (!source || !target)
		{
			return false;
		}
		const size_t srcLen = std::strlen(source);
		const uint64_t key = fnv1a64(target, std::strlen(target), fnv1a64(source, srcLen, fnv1a64(cacheTag, std::strlen(cacheTag))));
		const auto cachedIt = g_dxbcBytecodeCache.find(key);
		if (cachedIt != g_dxbcBytecodeCache.end() && !cachedIt->second.empty())
		{
			outDxbc = cachedIt->second;
			return true;
		}

		if (!d3dCompile)
		{
			return false;
		}
		ID3DBlob *blob = nullptr;
		ID3DBlob *errBlob = nullptr;
		const HRESULT hr = d3dCompile(
			source,
			srcLen,
			nullptr,
			nullptr,
			nullptr,
			"main",
			target,
			D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
			0u,
			&blob,
			&errBlob);
		if (FAILED(hr) || !blob)
		{
			if (errBlob && errBlob->GetBufferPointer())
			{
				setError(static_cast<const char *>(errBlob->GetBufferPointer()));
				fprintf(stderr, "ERROR: D3D11 shader compile (%s) failed: %s\n", target, lastError.c_str());
			}
			else
			{
				setError("D3DCompile failed");
			}
			safeRelease(errBlob);
			safeRelease(blob);
			return false;
		}
		safeRelease(errBlob);

		const uint8_t *bytes = static_cast<const uint8_t *>(blob->GetBufferPointer());
		outDxbc.assign(bytes, bytes + blob->GetBufferSize());
		safeRelease(blob);
		g_dxbcBytecodeCache[key] = outDxbc;
		return true;
	}

	bool createShadersAndSharedResources()
	{
		std::vector<uint8_t> canonDxbc;
		std::vector<uint8_t> billboardDxbc;
		std::vector<uint8_t> psDxbc;
		if (!compileOrGetCachedDxbc("canon_vs", getCanonicalVertexShaderHlsl(), "vs_4_0", canonDxbc) ||
			!compileOrGetCachedDxbc("ffp_vs", getFfpVertexShaderHlsl(), "vs_4_0", ffpVSBytecode) ||
			!compileOrGetCachedDxbc("ffp_instanced_vs", getFfpInstancedVertexShaderHlsl(), "vs_4_0", ffpInstancedVSBytecode) ||
			!compileOrGetCachedDxbc("ffp_billboard_vs", getFfpBillboardVertexShaderHlsl(), "vs_4_0", billboardDxbc) ||
			!compileOrGetCachedDxbc("combiner_ps", getCombinerPixelShaderHlsl(), "ps_4_0", psDxbc))
		{
			return false;
		}

		if (FAILED(device->CreateVertexShader(canonDxbc.data(), canonDxbc.size(), nullptr, &canonicalVS)) ||
			FAILED(device->CreateVertexShader(ffpVSBytecode.data(), ffpVSBytecode.size(), nullptr, &ffpVS)) ||
			FAILED(device->CreateVertexShader(ffpInstancedVSBytecode.data(), ffpInstancedVSBytecode.size(), nullptr, &ffpInstancedVS)) ||
			FAILED(device->CreateVertexShader(billboardDxbc.data(), billboardDxbc.size(), nullptr, &ffpBillboardVS)) ||
			FAILED(device->CreatePixelShader(psDxbc.data(), psDxbc.size(), nullptr, &combinerPS)))
		{
			setError("Failed to create D3D11 shader objects");
			return false;
		}
		// GeneralsX @performance Mr. Meeseeks 27/12/2026 Optional specialized pixel shaders; fall back to combinerPS if unavailable.
		auto createOptionalPs = [&](const char *cacheKey, const char *hlsl, ID3D11PixelShader *&outPs) {
			std::vector<uint8_t> optDxbc;
			if (!compileOrGetCachedDxbc(cacheKey, hlsl, "ps_4_0", optDxbc) ||
				FAILED(device->CreatePixelShader(optDxbc.data(), optDxbc.size(), nullptr, &outPs)))
			{
				fprintf(stderr, "[GeneralsX/D3D11] Optional pixel shader %s unavailable, using combinerPS fallback\n", cacheKey);
				fflush(stderr);
				safeRelease(outPs);
			}
		};
		createOptionalPs("combiner_no_discard_ps", getCombinerNoDiscardPixelShaderHlsl(), combinerNoDiscardPS);
		createOptionalPs("combiner_fast_tex0_mod_ps", getCombinerFastTex0ModPixelShaderHlsl(), combinerFastTex0ModPS);
		createOptionalPs("combiner_fast_diffuse_ps", getCombinerFastDiffusePixelShaderHlsl(), combinerFastDiffusePS);

		static constexpr D3D11_INPUT_ELEMENT_DESC kBillboardElements[] = {
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT,   0,  0u, D3D11_INPUT_PER_INSTANCE_DATA, 1u },
			{ "COLOR",    0, DXGI_FORMAT_B8G8R8A8_UNORM,    0, 12u, D3D11_INPUT_PER_INSTANCE_DATA, 1u },
			{ "TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16u, D3D11_INPUT_PER_INSTANCE_DATA, 1u },
			{ "TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32u, D3D11_INPUT_PER_INSTANCE_DATA, 1u },
		};
		if (FAILED(device->CreateInputLayout(
				kBillboardElements,
				static_cast<UINT>(std::size(kBillboardElements)),
				billboardDxbc.data(),
				billboardDxbc.size(),
				&ffpBillboardInputLayout)))
		{
			setError("Failed to create billboard D3D11 input layout");
			return false;
		}

		static constexpr D3D11_INPUT_ELEMENT_DESC kCanonicalElements[] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(RHI::GfxCanonicalVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(RHI::GfxCanonicalVertex, color),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[0]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[1]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[2]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[3]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 4, DXGI_FORMAT_R32_FLOAT,          0, offsetof(RHI::GfxCanonicalVertex, fog),      D3D11_INPUT_PER_VERTEX_DATA, 0 },
		};
		if (FAILED(device->CreateInputLayout(
				kCanonicalElements,
				static_cast<UINT>(std::size(kCanonicalElements)),
				canonDxbc.data(),
				canonDxbc.size(),
				&canonicalInputLayout)))
		{
			setError("Failed to create canonical D3D11 input layout");
			return false;
		}

		// Zeroed 16-byte dummy VB bound at slot 1 for omitted FFP vertex attributes.
		const float dummyData[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		D3D11_BUFFER_DESC dummyDesc = {};
		dummyDesc.ByteWidth = sizeof(dummyData);
		dummyDesc.Usage = D3D11_USAGE_IMMUTABLE;
		dummyDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		D3D11_SUBRESOURCE_DATA dummyInit = { dummyData, 0u, 0u };
		if (FAILED(device->CreateBuffer(&dummyDesc, &dummyInit, &dummyAttrVB)))
		{
			setError("Failed to create dummy vertex buffer");
			return false;
		}

		auto createDynamicCB = [this](UINT byteWidth, ID3D11Buffer **outBuf) -> bool {
			D3D11_BUFFER_DESC desc = {};
			desc.ByteWidth = byteWidth;
			desc.Usage = D3D11_USAGE_DYNAMIC;
			desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			return SUCCEEDED(device->CreateBuffer(&desc, nullptr, outBuf));
		};
		if (!createDynamicCB(sizeof(D3D11VertexUniformBlock), &vsCB) ||
			!createDynamicCB(sizeof(D3D11VsCustomConstantsBlock), &vsCustomConstCB) ||
			!createDynamicCB(sizeof(D3D11CombinerUniformBlock), &psCB) ||
			!createDynamicCB(sizeof(D3D11PsConstantsBlock), &psConstCB))
		{
			setError("Failed to create D3D11 constant buffers");
			return false;
		}

		const uint32_t whitePixel = 0xffffffffu;
		D3D11_TEXTURE2D_DESC texDesc = {};
		texDesc.Width = 1u;
		texDesc.Height = 1u;
		texDesc.MipLevels = 1u;
		texDesc.ArraySize = 1u;
		texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		texDesc.SampleDesc.Count = 1u;
		texDesc.Usage = D3D11_USAGE_IMMUTABLE;
		texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA texInit = { &whitePixel, sizeof(uint32_t), 0u };
		if (FAILED(device->CreateTexture2D(&texDesc, &texInit, &fallbackTexture)) ||
			FAILED(device->CreateShaderResourceView(fallbackTexture, nullptr, &fallbackSRV)))
		{
			setError("Failed to create fallback 1x1 texture");
			return false;
		}

		std::array<uint16_t, 256 * 4> identityLut = {};
		for (uint32_t i = 0u; i < 256u; ++i)
		{
			const uint16_t val = static_cast<uint16_t>(i * 257u);
			identityLut[i * 4u + 0u] = val;
			identityLut[i * 4u + 1u] = val;
			identityLut[i * 4u + 2u] = val;
			identityLut[i * 4u + 3u] = 65535u;
		}
		D3D11_TEXTURE1D_DESC gammaDesc = {};
		gammaDesc.Width = 256u;
		gammaDesc.MipLevels = 1u;
		gammaDesc.ArraySize = 1u;
		gammaDesc.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
		gammaDesc.Usage = D3D11_USAGE_DEFAULT;
		gammaDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA gammaInit = { identityLut.data(), static_cast<UINT>(sizeof(identityLut)), 0u };
		if (FAILED(device->CreateTexture1D(&gammaDesc, &gammaInit, &gammaLutTex)) ||
			FAILED(device->CreateShaderResourceView(gammaLutTex, nullptr, &gammaLutSRV)))
		{
			setError("Failed to create gamma LUT texture");
			return false;
		}
		D3D11_SAMPLER_DESC gammaSampDesc = {};
		gammaSampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		gammaSampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		gammaSampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		gammaSampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		gammaSampDesc.MaxAnisotropy = 1u;
		gammaSampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		gammaSampDesc.MaxLOD = D3D11_FLOAT32_MAX;
		if (FAILED(device->CreateSamplerState(&gammaSampDesc, &gammaSampler)))
		{
			setError("Failed to create gamma sampler");
			return false;
		}
		if (FAILED(device->CreateSamplerState(&gammaSampDesc, &defaultSampler)))
		{
			setError("Failed to create default sampler");
			return false;
		}

		return true;
	}

	bool createBackbufferResources(uint32_t width, uint32_t height, uint32_t requestedSamples)
	{
		const uint32_t w = (std::max)(1u, width);
		const uint32_t h = (std::max)(1u, height);
		if (FAILED(swapChain->GetBuffer(0u, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&backbufferTex))) ||
			FAILED(device->CreateRenderTargetView(backbufferTex, nullptr, &backbufferRTV)))
		{
			setError("Failed to create D3D11 backbuffer render target view");
			return false;
		}

		uint32_t sampleCount = 1u;
		if (requestedSamples == 4u && adapterInfo.supportsMSAA4x)
		{
			sampleCount = 4u;
		}

		if (sampleCount > 1u)
		{
			D3D11_TEXTURE2D_DESC msaaDesc = {};
			msaaDesc.Width = w;
			msaaDesc.Height = h;
			msaaDesc.MipLevels = 1u;
			msaaDesc.ArraySize = 1u;
			msaaDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			msaaDesc.SampleDesc.Count = sampleCount;
			msaaDesc.SampleDesc.Quality = 0u;
			msaaDesc.Usage = D3D11_USAGE_DEFAULT;
			msaaDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
			if (FAILED(device->CreateTexture2D(&msaaDesc, nullptr, &msaaColorTex)) ||
				FAILED(device->CreateRenderTargetView(msaaColorTex, nullptr, &msaaColorRTV)))
			{
				safeRelease(msaaColorRTV);
				safeRelease(msaaColorTex);
				sampleCount = 1u;
			}
		}

		msaaActive = (sampleCount > 1u);
		msaaNeedsResolve = false;

		D3D11_TEXTURE2D_DESC depthDesc = {};
		depthDesc.Width = w;
		depthDesc.Height = h;
		depthDesc.MipLevels = 1u;
		depthDesc.ArraySize = 1u;
		depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		depthDesc.SampleDesc.Count = sampleCount;
		depthDesc.SampleDesc.Quality = 0u;
		depthDesc.Usage = D3D11_USAGE_DEFAULT;
		depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		if (FAILED(device->CreateTexture2D(&depthDesc, nullptr, &defaultDepthTex)) ||
			FAILED(device->CreateDepthStencilView(defaultDepthTex, nullptr, &defaultDSV)))
		{
			setError("Failed to create D3D11 default depth-stencil buffer");
			return false;
		}

		swapchainWidth = w;
		swapchainHeight = h;
		return true;
	}

	void releaseBackbufferResources()
	{
		safeRelease(msaaColorRTV);
		safeRelease(msaaColorTex);
		msaaActive = false;
		msaaNeedsResolve = false;
		safeRelease(backbufferRTV);
		safeRelease(backbufferTex);
		safeRelease(defaultDSV);
		safeRelease(defaultDepthTex);
		safeRelease(offscreenDepthDSV);
		safeRelease(offscreenDepthTex);
		offscreenDepthW = 0u;
		offscreenDepthH = 0u;
	}

	void resolveMsaaBackbufferIfNeeded()
	{
		if (msaaActive && msaaNeedsResolve && backbufferTex && msaaColorTex && context)
		{
			context->ResolveSubresource(backbufferTex, 0u, msaaColorTex, 0u, DXGI_FORMAT_R8G8B8A8_UNORM);
			msaaNeedsResolve = false;
		}
	}

	ID3D11DepthStencilView *getOrCreateOffscreenDepth(uint32_t width, uint32_t height)
	{
		const uint32_t w = (std::max)(1u, width);
		const uint32_t h = (std::max)(1u, height);
		if (offscreenDepthDSV && offscreenDepthW == w && offscreenDepthH == h)
		{
			return offscreenDepthDSV;
		}
		safeRelease(offscreenDepthDSV);
		safeRelease(offscreenDepthTex);
		offscreenDepthW = 0u;
		offscreenDepthH = 0u;

		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = w;
		desc.Height = h;
		desc.MipLevels = 1u;
		desc.ArraySize = 1u;
		desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		desc.SampleDesc.Count = 1u;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		if (FAILED(device->CreateTexture2D(&desc, nullptr, &offscreenDepthTex)) ||
			FAILED(device->CreateDepthStencilView(offscreenDepthTex, nullptr, &offscreenDepthDSV)))
		{
			safeRelease(offscreenDepthDSV);
			safeRelease(offscreenDepthTex);
			return nullptr;
		}
		offscreenDepthW = w;
		offscreenDepthH = h;
		return offscreenDepthDSV;
	}

	ID3D11Texture2D *getOrCreateStagingTexture(uint32_t width, uint32_t height, DXGI_FORMAT fmt)
	{
		if (stagingReadTex && stagingReadW == width && stagingReadH == height && stagingReadFmt == fmt)
		{
			return stagingReadTex;
		}
		safeRelease(stagingReadTex);
		stagingReadW = 0u;
		stagingReadH = 0u;
		stagingReadFmt = DXGI_FORMAT_UNKNOWN;

		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = (std::max)(1u, width);
		desc.Height = (std::max)(1u, height);
		desc.MipLevels = 1u;
		desc.ArraySize = 1u;
		desc.Format = fmt;
		desc.SampleDesc.Count = 1u;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(device->CreateTexture2D(&desc, nullptr, &stagingReadTex)) || !stagingReadTex)
		{
			return nullptr;
		}
		stagingReadW = width;
		stagingReadH = height;
		stagingReadFmt = fmt;
		return stagingReadTex;
	}

	bool ensureDynamicBuffer(ID3D11Buffer *&buf, uint32_t &capacity, uint32_t &offset, UINT bindFlag, uint32_t requiredBytes)
	{
		if (!buf || requiredBytes > capacity)
		{
			if (buf)
			{
				// Prevent pointer-reuse aliasing in cached IA bindings when reallocating dynamic ring buffers.
				if (boundVb0 == buf)
				{
					boundVb0 = nullptr;
					boundVb0Stride = 0u;
					boundVb0Offset = 0u;
				}
				if (boundIb == buf)
				{
					boundIb = nullptr;
					boundIbFormat = DXGI_FORMAT_UNKNOWN;
					boundIbOffset = 0u;
				}
			}
			safeRelease(buf);
			capacity = (std::max)(requiredBytes, capacity ? capacity * 2u : 256u * 1024u);
			offset = 0u;
			D3D11_BUFFER_DESC desc = {};
			desc.ByteWidth = capacity;
			desc.Usage = D3D11_USAGE_DYNAMIC;
			desc.BindFlags = bindFlag;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if (FAILED(device->CreateBuffer(&desc, nullptr, &buf)))
			{
				capacity = 0u;
				return false;
			}
		}
		return true;
	}

	bool appendDynamicData(
		ID3D11Buffer *&buf,
		uint32_t &capacity,
		uint32_t &offset,
		UINT bindFlag,
		const void *data,
		uint32_t bytes,
		uint32_t alignment,
		uint32_t &outStartOffset)
	{
		if (!ensureDynamicBuffer(buf, capacity, offset, bindFlag, bytes))
		{
			return false;
		}
		const uint32_t alignedOffset = (offset + (alignment - 1u)) & ~(alignment - 1u);
		D3D11_MAP mapMode = D3D11_MAP_WRITE_NO_OVERWRITE;
		uint32_t writeOffset = alignedOffset;
		if (alignedOffset + bytes > capacity)
		{
			mapMode = D3D11_MAP_WRITE_DISCARD;
			writeOffset = 0u;
		}

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(context->Map(buf, 0u, mapMode, 0u, &mapped)))
		{
			return false;
		}
		std::memcpy(static_cast<uint8_t *>(mapped.pData) + writeOffset, data, bytes);
		context->Unmap(buf, 0u);
		offset = writeOffset + bytes;
		outStartOffset = writeOffset;
		return true;
	}

	template <typename T>
	bool uploadConstantBuffer(ID3D11Buffer *cb, const T &value)
	{
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(context->Map(cb, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)))
		{
			return false;
		}
		std::memcpy(mapped.pData, &value, sizeof(T));
		context->Unmap(cb, 0u);
		return true;
	}

	ID3D11BlendState *getOrCreateBlendState(const RHI::GfxPipelineState &pipeline, uint32_t key)
	{
		const auto it = blendCache.find(key);
		if (it != blendCache.end())
		{
			it->second.lastUsedTick = ++stateCacheTick;
			return it->second.object;
		}
		if (blendCache.size() >= kMaxStateCacheEntries)
		{
			evictOldestHalfStateCache(blendCache, [this](uint32_t k, ID3D11BlendState *) {
				return k == boundBlendKey;
			});
		}
		D3D11_BLEND_DESC desc = {};
		desc.RenderTarget[0].BlendEnable = pipeline.alphaBlendEnable ? TRUE : FALSE;
		desc.RenderTarget[0].SrcBlend = toD3D11Blend(pipeline.srcBlend);
		desc.RenderTarget[0].DestBlend = toD3D11Blend(pipeline.dstBlend);
		desc.RenderTarget[0].BlendOp = toD3D11BlendOp(pipeline.blendOp);
		desc.RenderTarget[0].SrcBlendAlpha = toD3D11AlphaBlend(pipeline.srcBlend);
		desc.RenderTarget[0].DestBlendAlpha = toD3D11AlphaBlend(pipeline.dstBlend);
		desc.RenderTarget[0].BlendOpAlpha = toD3D11BlendOp(pipeline.blendOp);
		UINT8 writeMask = 0u;
		if (pipeline.colorWriteMask & RHI::GfxColorWrite_Red)   writeMask |= D3D11_COLOR_WRITE_ENABLE_RED;
		if (pipeline.colorWriteMask & RHI::GfxColorWrite_Green) writeMask |= D3D11_COLOR_WRITE_ENABLE_GREEN;
		if (pipeline.colorWriteMask & RHI::GfxColorWrite_Blue)  writeMask |= D3D11_COLOR_WRITE_ENABLE_BLUE;
		if (pipeline.colorWriteMask & RHI::GfxColorWrite_Alpha) writeMask |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
		desc.RenderTarget[0].RenderTargetWriteMask = writeMask;

		ID3D11BlendState *state = nullptr;
		const HRESULT hr = device->CreateBlendState(&desc, &state);
		if (FAILED(hr) || !state)
		{
			return nullptr;
		}
		blendCache.emplace(key, CachedD3D11State<ID3D11BlendState>{ state, ++stateCacheTick });
		return state;
	}

	ID3D11DepthStencilState *getOrCreateDepthStencilState(const RHI::GfxPipelineState &pipeline, uint64_t key)
	{
		const auto it = depthStencilCache.find(key);
		if (it != depthStencilCache.end())
		{
			it->second.lastUsedTick = ++stateCacheTick;
			return it->second.object;
		}
		if (depthStencilCache.size() >= kMaxStateCacheEntries)
		{
			evictOldestHalfStateCache(depthStencilCache, [this](uint64_t k, ID3D11DepthStencilState *) {
				return k == boundDepthStencilKey;
			});
		}
		D3D11_DEPTH_STENCIL_DESC desc = {};
		desc.DepthEnable = pipeline.depthTestEnable ? TRUE : FALSE;
		desc.DepthWriteMask = (pipeline.depthTestEnable && pipeline.depthWriteEnable)
			? D3D11_DEPTH_WRITE_MASK_ALL
			: D3D11_DEPTH_WRITE_MASK_ZERO;
		desc.DepthFunc = toD3D11CompareFunc(pipeline.depthFunc);
		desc.StencilEnable = pipeline.stencilEnable ? TRUE : FALSE;
		desc.StencilReadMask = static_cast<UINT8>(pipeline.stencilReadMask & 0xffu);
		desc.StencilWriteMask = static_cast<UINT8>(pipeline.stencilWriteMask & 0xffu);
		const D3D11_COMPARISON_FUNC stencilFunc = toD3D11CompareFunc(pipeline.stencilFunc);
		const D3D11_STENCIL_OP sFail = toD3D11StencilOp(pipeline.stencilFail);
		const D3D11_STENCIL_OP sDepthFail = toD3D11StencilOp(pipeline.stencilDepthFail);
		const D3D11_STENCIL_OP sPass = toD3D11StencilOp(pipeline.stencilPass);
		desc.FrontFace = { sFail, sDepthFail, sPass, stencilFunc };
		desc.BackFace = desc.FrontFace;

		ID3D11DepthStencilState *state = nullptr;
		if (FAILED(device->CreateDepthStencilState(&desc, &state)))
		{
			return nullptr;
		}
		depthStencilCache.emplace(key, CachedD3D11State<ID3D11DepthStencilState>{ state, ++stateCacheTick });
		return state;
	}

	ID3D11RasterizerState *getOrCreateRasterizerState(const RHI::GfxPipelineState &pipeline, uint64_t key)
	{
		const auto it = rasterizerCache.find(key);
		if (it != rasterizerCache.end())
		{
			it->second.lastUsedTick = ++stateCacheTick;
			return it->second.object;
		}
		if (rasterizerCache.size() >= kMaxStateCacheEntries)
		{
			evictOldestHalfStateCache(rasterizerCache, [this](uint64_t k, ID3D11RasterizerState *) {
				return k == boundRasterizerKey;
			});
		}
		D3D11_RASTERIZER_DESC desc = {};
		desc.FillMode = (pipeline.fillMode == RHI::GfxFillMode::Wireframe) ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
		desc.CullMode = toD3D11CullMode(pipeline.cullMode);
		desc.FrontCounterClockwise = FALSE; // D3D8 clockwise front faces
		desc.DepthClipEnable = TRUE;
		if (pipeline.zBias != 0)
		{
			desc.DepthBias = -pipeline.zBias * 2;
			desc.SlopeScaledDepthBias = -1.0f;
			desc.DepthBiasClamp = 0.0f;
		}

		ID3D11RasterizerState *state = nullptr;
		if (FAILED(device->CreateRasterizerState(&desc, &state)))
		{
			return nullptr;
		}
		rasterizerCache.emplace(key, CachedD3D11State<ID3D11RasterizerState>{ state, ++stateCacheTick });
		return state;
	}

	ID3D11SamplerState *getOrCreateSamplerState(const RHI::GfxSamplerState &state)
	{
		const uint64_t key = samplerKeyFromState(state);
		const auto it = samplerCache.find(key);
		if (it != samplerCache.end())
		{
			it->second.lastUsedTick = ++stateCacheTick;
			return it->second.object;
		}
		if (samplerCache.size() >= kMaxStateCacheEntries)
		{
			evictOldestHalfStateCache(samplerCache, [this](uint64_t, ID3D11SamplerState *obj) {
				for (ID3D11SamplerState *bound : boundSamplers)
				{
					if (bound == obj)
					{
						return true;
					}
				}
				return false;
			});
		}
		D3D11_SAMPLER_DESC desc = {};
		desc.Filter = toD3D11Filter(state);
		desc.AddressU = toD3D11AddressMode(state.addressU);
		desc.AddressV = toD3D11AddressMode(state.addressV);
		desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		desc.MipLODBias = state.mipLodBias;
		desc.MaxAnisotropy = state.anisotropic ? (std::max)(1u, (std::min)(state.maxAnisotropy, 16u)) : 1u;
		desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		desc.BorderColor[0] = static_cast<float>((state.borderColor >> 16) & 0xffu) / 255.0f;
		desc.BorderColor[1] = static_cast<float>((state.borderColor >> 8) & 0xffu) / 255.0f;
		desc.BorderColor[2] = static_cast<float>(state.borderColor & 0xffu) / 255.0f;
		desc.BorderColor[3] = static_cast<float>((state.borderColor >> 24) & 0xffu) / 255.0f;
		desc.MinLOD = state.mipDisable ? 0.0f : static_cast<FLOAT>((std::min)(state.maxMipLevel, 31u));
		desc.MaxLOD = state.mipDisable ? 0.0f : D3D11_FLOAT32_MAX;

		ID3D11SamplerState *sampler = nullptr;
		if (FAILED(device->CreateSamplerState(&desc, &sampler)))
		{
			return nullptr;
		}
		samplerCache.emplace(key, CachedD3D11State<ID3D11SamplerState>{ sampler, ++stateCacheTick });
		return sampler;
	}

	ID3D11InputLayout *getOrCreateFfpInputLayout(const RHI::GfxVertexLayout &layout, bool instanced = false)
	{
		const uint64_t cacheKey = static_cast<uint64_t>(layout.fvfKey) | (instanced ? (1ull << 32) : 0ull);
		const auto it = ffpInputLayoutCache.find(cacheKey);
		if (it != ffpInputLayoutCache.end())
		{
			it->second.lastUsedTick = ++stateCacheTick;
			return it->second.object;
		}
		if (ffpInputLayoutCache.size() >= kMaxStateCacheEntries)
		{
			evictOldestHalfStateCache(ffpInputLayoutCache, [this](uint64_t, ID3D11InputLayout *obj) {
				return obj == boundInputLayout;
			});
		}

		struct SemanticSlotInfo
		{
			const char *semanticName;
			UINT semanticIndex;
			DXGI_FORMAT fallbackFormat;
		};
		static constexpr SemanticSlotInfo kSlots[8] = {
			{ "POSITION", 0u, DXGI_FORMAT_R32G32B32A32_FLOAT },
			{ "NORMAL",   0u, DXGI_FORMAT_R32G32B32_FLOAT },
			{ "COLOR",    0u, DXGI_FORMAT_R32G32B32A32_FLOAT },
			{ "COLOR",    1u, DXGI_FORMAT_R32G32B32A32_FLOAT },
			{ "TEXCOORD", 0u, DXGI_FORMAT_R32G32B32A32_FLOAT },
			{ "TEXCOORD", 1u, DXGI_FORMAT_R32G32B32A32_FLOAT },
			{ "TEXCOORD", 2u, DXGI_FORMAT_R32G32B32A32_FLOAT },
			{ "TEXCOORD", 3u, DXGI_FORMAT_R32G32B32A32_FLOAT },
		};

		std::array<D3D11_INPUT_ELEMENT_DESC, 11> elements = {};
		for (size_t i = 0u; i < 8u; ++i)
		{
			elements[i].SemanticName = kSlots[i].semanticName;
			elements[i].SemanticIndex = kSlots[i].semanticIndex;
			elements[i].Format = kSlots[i].fallbackFormat;
			elements[i].InputSlot = 1u; // Zeroed dummy buffer by default
			elements[i].AlignedByteOffset = 0u;
			elements[i].InputSlotClass = D3D11_INPUT_PER_INSTANCE_DATA;
			elements[i].InstanceDataStepRate = 0u;
		}

		for (uint32_t i = 0u; i < layout.attributeCount; ++i)
		{
			const RHI::GfxVertexAttribute &attr = layout.attributes[i];
			size_t slotIdx = 0u;
			switch (attr.semantic)
			{
				case RHI::GfxVertexAttrSemantic::Position:
				case RHI::GfxVertexAttrSemantic::PositionRHW: slotIdx = 0u; break;
				case RHI::GfxVertexAttrSemantic::Normal:      slotIdx = 1u; break;
				case RHI::GfxVertexAttrSemantic::Diffuse:     slotIdx = 2u; break;
				case RHI::GfxVertexAttrSemantic::Specular:    slotIdx = 3u; break;
				case RHI::GfxVertexAttrSemantic::TexCoord0:   slotIdx = 4u; break;
				case RHI::GfxVertexAttrSemantic::TexCoord1:   slotIdx = 5u; break;
				case RHI::GfxVertexAttrSemantic::TexCoord2:   slotIdx = 6u; break;
				case RHI::GfxVertexAttrSemantic::TexCoord3:   slotIdx = 7u; break;
				default: continue;
			}
			elements[slotIdx].Format = toDxgiVertexFormat(attr.format);
			elements[slotIdx].InputSlot = 0u;
			elements[slotIdx].AlignedByteOffset = attr.offset;
			elements[slotIdx].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
			elements[slotIdx].InstanceDataStepRate = 0u;
		}

		UINT elemCount = 8u;
		const std::vector<uint8_t> &sigBytes = instanced ? ffpInstancedVSBytecode : ffpVSBytecode;
		if (instanced)
		{
			elements[8]  = { "TEXCOORD", 5u, DXGI_FORMAT_R32G32B32A32_FLOAT, 2u, 0u,  D3D11_INPUT_PER_INSTANCE_DATA, 1u };
			elements[9]  = { "TEXCOORD", 6u, DXGI_FORMAT_R32G32B32A32_FLOAT, 2u, 16u, D3D11_INPUT_PER_INSTANCE_DATA, 1u };
			elements[10] = { "TEXCOORD", 7u, DXGI_FORMAT_R32G32B32A32_FLOAT, 2u, 32u, D3D11_INPUT_PER_INSTANCE_DATA, 1u };
			elemCount = 11u;
		}

		ID3D11InputLayout *il = nullptr;
		if (FAILED(device->CreateInputLayout(
				elements.data(),
				elemCount,
				sigBytes.data(),
				sigBytes.size(),
				&il)))
		{
			return nullptr;
		}
		ffpInputLayoutCache.emplace(cacheKey, CachedD3D11State<ID3D11InputLayout>{ il, ++stateCacheTick });
		return il;
	}

	bool bindCommonState(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxVertexLayout *vertexLayout,
		const RHI::GfxDrawBindings &bindings,
		const RHI::GfxVertexUniforms *vertexUniforms,
		RHI::VertexShaderHandle customVertexShader = RHI::kInvalidVertexShader,
		uint8_t instancingMode = 0u)
	{
		ID3D11VertexShader *targetVS = isFfp
			? (instancingMode == 2u ? ffpBillboardVS : (instancingMode == 1u ? ffpInstancedVS : ffpVS))
			: canonicalVS;
		ID3D11InputLayout *inputLayout = isFfp
			? (instancingMode == 2u
				? ffpBillboardInputLayout
				: (vertexLayout ? getOrCreateFfpInputLayout(*vertexLayout, instancingMode == 1u) : nullptr))
			: canonicalInputLayout;
		bool usingCustomVS = false;
		if (isFfp && customVertexShader != RHI::kInvalidVertexShader)
		{
			const auto vsIt = customVertexShaders.find(customVertexShader);
			if (vsIt == customVertexShaders.end() || !vsIt->second.shader || !vsIt->second.inputLayout)
			{
				return false;
			}
			targetVS = vsIt->second.shader;
			inputLayout = vsIt->second.inputLayout;
			usingCustomVS = true;
		}
		if (!inputLayout)
		{
			return false;
		}
		if (boundInputLayout != inputLayout)
		{
			context->IASetInputLayout(inputLayout);
			boundInputLayout = inputLayout;
		}

		const D3D11_PRIMITIVE_TOPOLOGY topo = toD3D11Topology(pipeline.topology);
		if (boundTopology != topo)
		{
			context->IASetPrimitiveTopology(topo);
			boundTopology = topo;
		}

		if (boundVS != targetVS)
		{
			context->VSSetShader(targetVS, nullptr, 0u);
			boundVS = targetVS;
		}

		ID3D11PixelShader *targetPS = combinerPS;
		bool usingCustomPS = false;
		if (bindings.pixelShader != RHI::kInvalidPixelShader)
		{
			const auto psIt = customPixelShaders.find(bindings.pixelShader);
			if (psIt != customPixelShaders.end() && psIt->second)
			{
				targetPS = psIt->second;
				usingCustomPS = true;
			}
		}
		if (!usingCustomPS)
		{
			const uint8_t variant = RHI::selectCombinerVariant(bindings, gammaEnable, false);
			if (variant == RHI::kGfxCombinerVariant_FastDiffuse && combinerFastDiffusePS)
			{
				targetPS = combinerFastDiffusePS;
			}
			else if (variant == RHI::kGfxCombinerVariant_FastTex0Mod && combinerFastTex0ModPS)
			{
				targetPS = combinerFastTex0ModPS;
			}
			else if (variant == RHI::kGfxCombinerVariant_NoDiscard && combinerNoDiscardPS)
			{
				targetPS = combinerNoDiscardPS;
			}
		}
		if (boundPS != targetPS)
		{
			context->PSSetShader(targetPS, nullptr, 0u);
			boundPS = targetPS;
		}

		const uint32_t blendKey = blendKeyFromPipeline(pipeline);
		if (boundBlendKey != blendKey)
		{
			ID3D11BlendState *bs = getOrCreateBlendState(pipeline, blendKey);
			if (!bs)
			{
				return false;
			}
			static constexpr float kBlendFactor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			context->OMSetBlendState(bs, kBlendFactor, 0xffffffffu);
			boundBlendKey = blendKey;
		}

		const uint64_t dsKey = depthStencilKeyFromPipeline(pipeline);
		const uint32_t stencilRef = pipeline.stencilEnable ? (pipeline.stencilRef & 0xffu) : 0u;
		if (boundDepthStencilKey != dsKey || boundStencilRef != stencilRef)
		{
			ID3D11DepthStencilState *dss = getOrCreateDepthStencilState(pipeline, dsKey);
			if (!dss)
			{
				return false;
			}
			context->OMSetDepthStencilState(dss, stencilRef);
			boundDepthStencilKey = dsKey;
			boundStencilRef = stencilRef;
		}

		const uint64_t rsKey = rasterizerKeyFromPipeline(pipeline);
		if (boundRasterizerKey != rsKey)
		{
			ID3D11RasterizerState *rs = getOrCreateRasterizerState(pipeline, rsKey);
			if (!rs)
			{
				return false;
			}
			context->RSSetState(rs);
			boundRasterizerKey = rsKey;
		}

		if (!usingCustomVS && isFfp && vertexUniforms && vertexLayout)
		{
			const uint32_t fvfFlags = fvfFlagsFromLayout(*vertexLayout);
			const bool versionMatches =
				hasLastVsBlock &&
				vertexUniforms->version != 0u &&
				vertexUniforms->version == lastVertexUniformVersion &&
				fvfFlags == lastVertexUniformFvfFlags;
			if (!versionMatches)
			{
				D3D11_MAPPED_SUBRESOURCE mapped = {};
				if (FAILED(context->Map(vsCB, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)) || !mapped.pData)
				{
					return false;
				}
				packD3D11VertexUniformBlockInto(
					*static_cast<D3D11VertexUniformBlock *>(mapped.pData),
					*vertexUniforms,
					fvfFlags);
				context->Unmap(vsCB, 0u);
				lastVertexUniformVersion = vertexUniforms->version;
				lastVertexUniformFvfFlags = fvfFlags;
				hasLastVsBlock = true;
			}
		}

		// Always fall through to memcmp when combinerVersion == 0u (synthetic/internal draws).
		const bool combinerVersionMatches =
			hasLastPsBlock &&
			bindings.combinerVersion != 0u &&
			bindings.combinerVersion == lastCombinerVersion &&
			gammaEnable == lastCombinerGamma;
		if (!combinerVersionMatches)
		{
			const D3D11CombinerUniformBlock psBlock = packD3D11CombinerUniformBlock(bindings, gammaEnable);
			if (!hasLastPsBlock || std::memcmp(&psBlock, &lastPsBlock, sizeof(psBlock)) != 0)
			{
				if (!uploadConstantBuffer(psCB, psBlock))
				{
					return false;
				}
				lastPsBlock = psBlock;
				hasLastPsBlock = true;
			}
			lastCombinerVersion = bindings.combinerVersion;
			lastCombinerGamma = gammaEnable;
		}

		if (usingCustomPS)
		{
			if (!hasLastPsConsts || std::memcmp(&bindings.pixelShaderConstants, &lastPsConsts, sizeof(lastPsConsts)) != 0)
			{
				D3D11PsConstantsBlock constBlock;
				std::memcpy(constBlock.constants, bindings.pixelShaderConstants.data(), sizeof(constBlock.constants));
				if (!uploadConstantBuffer(psConstCB, constBlock))
				{
					return false;
				}
				lastPsConsts = bindings.pixelShaderConstants;
				hasLastPsConsts = true;
			}
		}

		std::array<ID3D11ShaderResourceView *, 4> srvs = {};
		std::array<ID3D11SamplerState *, 4> samplers = {};
		for (size_t s = 0u; s < 4u; ++s)
		{
			ID3D11ShaderResourceView *srv = fallbackSRV;
			ID3D11SamplerState *sampler = defaultSampler;
			if (bindings.textures[s] != RHI::kInvalidTexture)
			{
				const D3D11TextureResource *texRes = findTexture(bindings.textures[s]);
				if (texRes && texRes->srv)
				{
					srv = texRes->srv;
					sampler = getOrCreateSamplerState(bindings.samplers[s]);
					if (!sampler)
					{
						return false;
					}
				}
			}
			srvs[s] = srv;
			samplers[s] = sampler;
		}

		if (srvs != boundSRVs)
		{
			context->PSSetShaderResources(0u, 4u, srvs.data());
			boundSRVs = srvs;
		}
		if (samplers != boundSamplers)
		{
			context->PSSetSamplers(0u, 4u, samplers.data());
			boundSamplers = samplers;
		}

		return true;
	}

	void destroyDeviceObjectsOnly()
	{
		if (context)
		{
			context->ClearState();
			context->Flush();
		}

		for (auto &kv : customPixelShaders)
		{
			safeRelease(kv.second);
		}
		customPixelShaders.clear();

		for (auto &kv : customVertexShaders)
		{
			safeRelease(kv.second.shader);
			safeRelease(kv.second.inputLayout);
		}
		customVertexShaders.clear();

		for (D3D11TextureResource &res : textureSlots)
		{
			if (!res.alive)
			{
				continue;
			}
			for (ID3D11RenderTargetView *rtv : res.mipRtvs)
			{
				safeRelease(rtv);
			}
			res.mipRtvs.clear();
			safeRelease(res.dsv);
			safeRelease(res.srv);
			safeRelease(res.texture);
			res.alive = false;
		}
		textureSlots.clear();
		freeTextureSlots.clear();

		for (D3D11BufferResource &res : bufferSlots)
		{
			if (!res.alive)
			{
				continue;
			}
			if (res.mapped && res.buffer && context)
			{
				context->Unmap(res.buffer, 0u);
				res.mapped = false;
			}
			safeRelease(res.buffer);
			res.shadow.clear();
			res.shadowValid = false;
			res.alive = false;
		}
		bufferSlots.clear();
		freeBufferSlots.clear();

		for (auto &kv : blendCache)          { safeRelease(kv.second.object); }
		for (auto &kv : depthStencilCache)   { safeRelease(kv.second.object); }
		for (auto &kv : rasterizerCache)     { safeRelease(kv.second.object); }
		for (auto &kv : samplerCache)        { safeRelease(kv.second.object); }
		for (auto &kv : ffpInputLayoutCache) { safeRelease(kv.second.object); }
		blendCache.clear();
		depthStencilCache.clear();
		rasterizerCache.clear();
		samplerCache.clear();
		ffpInputLayoutCache.clear();
		stateCacheTick = 0u;

		safeRelease(stagingReadTex);
		stagingReadW = 0u;
		stagingReadH = 0u;
		stagingReadFmt = DXGI_FORMAT_UNKNOWN;

		safeRelease(defaultSampler);
		safeRelease(gammaSampler);
		safeRelease(gammaLutSRV);
		safeRelease(gammaLutTex);

		safeRelease(canonicalVB);
		safeRelease(canonicalIB);
		safeRelease(instanceVB);
		canonicalVBCapacity = 0u;
		canonicalVBOffset = 0u;
		canonicalIBCapacity = 0u;
		canonicalIBOffset = 0u;
		instanceVBCapacity = 0u;
		instanceVBOffset = 0u;

		safeRelease(fallbackSRV);
		safeRelease(fallbackTexture);
		safeRelease(scissorClearRS);
		safeRelease(psConstCB);
		safeRelease(vsCustomConstCB);
		safeRelease(vsCB);
		safeRelease(psCB);
		safeRelease(dummyAttrVB);
		safeRelease(ffpBillboardInputLayout);
		safeRelease(canonicalInputLayout);
		ffpVSBytecode.clear();
		ffpInstancedVSBytecode.clear();
		safeRelease(combinerFastDiffusePS);
		safeRelease(combinerFastTex0ModPS);
		safeRelease(combinerNoDiscardPS);
		safeRelease(combinerPS);
		safeRelease(ffpBillboardVS);
		safeRelease(ffpInstancedVS);
		safeRelease(ffpVS);
		safeRelease(canonicalVS);

		for (GpuTimerSlot &t : gpuTimers)
		{
			safeRelease(t.end);
			safeRelease(t.start);
			safeRelease(t.disjoint);
			t.seq = 0u;
			t.active = false;
		}
		gpuTimerWriteIdx = 0u;
		gpuTimerFrameOpen = false;
		nextGpuTimerSeq = 1u;
		lastGpuFrameTimeNs = 0u;
		lastGpuFrameSeq = 0u;

		releaseBackbufferResources();

		safeRelease(swapChain);
		safeRelease(context);
		safeRelease(device);
		targetHwnd = nullptr;
		flipModelActive = false;
		deviceReady = false;
		deviceLost = false;
		swapOccluded = false;
		renderPassActive = false;
		resetCachedState();
	}
};

bool probeD3D11Support(char *reasonBuffer, size_t reasonSize)
{
	HMODULE dxgi = loadSystemDll(L"dxgi.dll");
	if (!dxgi)
	{
		writeReason(reasonBuffer, reasonSize, "System32\\dxgi.dll not found");
		return false;
	}
	auto createFactoryFn = reinterpret_cast<PfnCreateDXGIFactory1>(
		GetProcAddress(dxgi, "CreateDXGIFactory1"));
	if (!createFactoryFn)
	{
		FreeLibrary(dxgi);
		writeReason(reasonBuffer, reasonSize, "CreateDXGIFactory1 missing in dxgi.dll");
		return false;
	}

	HMODULE d3d11 = loadSystemDll(L"d3d11.dll");
	if (!d3d11)
	{
		FreeLibrary(dxgi);
		writeReason(reasonBuffer, reasonSize, "System32\\d3d11.dll not found");
		return false;
	}
	auto createDeviceFn = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
		GetProcAddress(d3d11, "D3D11CreateDevice"));
	if (!createDeviceFn)
	{
		FreeLibrary(d3d11);
		FreeLibrary(dxgi);
		writeReason(reasonBuffer, reasonSize, "D3D11CreateDevice missing in d3d11.dll");
		return false;
	}

	pD3DCompile compileFn = nullptr;
	HMODULE d3dCompiler = loadD3DCompilerModule(compileFn);
	if (!d3dCompiler || !compileFn)
	{
		FreeLibrary(d3d11);
		FreeLibrary(dxgi);
		writeReason(reasonBuffer, reasonSize, "d3dcompiler_47.dll not found");
		return false;
	}

	IDXGIFactory1 *factory = nullptr;
	bool hasAdapter = false;
	if (SUCCEEDED(createFactoryFn(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory)
	{
		IDXGIAdapter1 *adapter = nullptr;
		for (UINT idx = 0u; factory->EnumAdapters1(idx, &adapter) != DXGI_ERROR_NOT_FOUND; ++idx)
		{
			DXGI_ADAPTER_DESC1 desc = {};
			if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0u)
			{
				hasAdapter = true;
				adapter->Release();
				break;
			}
			adapter->Release();
			adapter = nullptr;
		}
		factory->Release();
	}

	FreeLibrary(d3dCompiler);
	FreeLibrary(d3d11);
	FreeLibrary(dxgi);

	if (!hasAdapter)
	{
		writeReason(reasonBuffer, reasonSize, "No hardware DXGI graphics adapter available");
		return false;
	}
	writeReason(reasonBuffer, reasonSize, "");
	return true;
}

D3D11Backend::D3D11Backend(std::string *externalErrorSink) :
	m_impl(std::make_unique<Impl>())
{
	m_impl->externalErrorSink = externalErrorSink;
	g_activeD3D11Backend.store(this, std::memory_order_release);
}

D3D11Backend::~D3D11Backend()
{
	D3D11Backend *expected = this;
	g_activeD3D11Backend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	destroyDevice();
}

const std::string &D3D11Backend::lastError() const
{
	return m_impl->lastError;
}

bool D3D11Backend::canSubmitFrameActive()
{
	D3D11Backend *active = g_activeD3D11Backend.load(std::memory_order_acquire);
	return active ? active->canSubmitFrame() : true;
}

bool D3D11Backend::canSubmitFrame() const
{
	if (m_impl->targetHwnd && IsIconic(m_impl->targetHwnd))
	{
		return false;
	}
	if (m_impl->swapOccluded && m_impl->swapChain)
	{
		const HRESULT hr = m_impl->swapChain->Present(0u, DXGI_PRESENT_TEST);
		if (hr == DXGI_STATUS_OCCLUDED)
		{
			return false;
		}
		m_impl->swapOccluded = false;
	}
	return true;
}

bool D3D11Backend::isDeviceLost() const
{
	return m_impl->deviceLost;
}

bool D3D11Backend::initializeAdapter()
{
	if (m_impl->adapterInitialized)
	{
		return true;
	}

	m_impl->lastError.clear();
	if (!m_impl->loadModules())
	{
		m_impl->unloadModules();
		return false;
	}

	if (FAILED(m_impl->createDXGIFactory1(
			__uuidof(IDXGIFactory1),
			reinterpret_cast<void **>(&m_impl->factory))) ||
		!m_impl->factory)
	{
		m_impl->setError("CreateDXGIFactory1 failed");
		m_impl->unloadModules();
		return false;
	}

	IDXGIFactory5 *factory5 = nullptr;
	if (SUCCEEDED(m_impl->factory->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void **>(&factory5))) && factory5)
	{
		BOOL allowTearing = FALSE;
		if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))))
		{
			m_impl->allowTearingSupported = (allowTearing == TRUE);
		}
		factory5->Release();
	}

	std::vector<IDXGIAdapter1 *> adapters;
	std::vector<DXGI_ADAPTER_DESC1> descs;
	std::vector<GpuCandidate> candidates;

	// Prefer DXGI 1.6 high-performance ordering when available (respects Windows per-app GPU setting / Optimus).
	IDXGIFactory6 *factory6 = nullptr;
	if (SUCCEEDED(m_impl->factory->QueryInterface(__uuidof(IDXGIFactory6), reinterpret_cast<void **>(&factory6))) && factory6)
	{
		// GeneralsX @bugfix Antigravity 25/12/2026 Disambiguate 2 GB discrete GPUs from APUs via DXGI 1.6 HIGH_PERFORMANCE vs MINIMUM_POWER LUID
		LUID minPowerLuid = {};
		bool hasMinPowerLuid = false;
		IDXGIAdapter1 *minPowerAdapter = nullptr;
		if (SUCCEEDED(factory6->EnumAdapterByGpuPreference(
				0u,
				DXGI_GPU_PREFERENCE_MINIMUM_POWER,
				__uuidof(IDXGIAdapter1),
				reinterpret_cast<void **>(&minPowerAdapter))) && minPowerAdapter)
		{
			DXGI_ADAPTER_DESC1 minDesc = {};
			if (SUCCEEDED(minPowerAdapter->GetDesc1(&minDesc)) &&
				(minDesc.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)) == 0u)
			{
				minPowerLuid = minDesc.AdapterLuid;
				hasMinPowerLuid = true;
			}
			minPowerAdapter->Release();
		}

		IDXGIAdapter1 *enumAdapter = nullptr;
		for (UINT idx = 0u;
			factory6->EnumAdapterByGpuPreference(
				idx,
				DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
				__uuidof(IDXGIAdapter1),
				reinterpret_cast<void **>(&enumAdapter)) != DXGI_ERROR_NOT_FOUND;
			++idx)
		{
			DXGI_ADAPTER_DESC1 desc = {};
			if (SUCCEEDED(enumAdapter->GetDesc1(&desc)))
			{
				const bool isHardware = (desc.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)) == 0u;
				GpuCandidate candidate;
				candidate.kind = classifyDxgiAdapter(desc);
				if (idx == 0u && isHardware && hasMinPowerLuid &&
					(desc.AdapterLuid.LowPart != minPowerLuid.LowPart ||
					 desc.AdapterLuid.HighPart != minPowerLuid.HighPart))
				{
					candidate.kind = GpuDeviceKind::Discrete;
				}
				candidate.dedicatedVideoMemory = desc.DedicatedVideoMemory;
				candidate.name = wideToUtf8(desc.Description);
				adapters.push_back(enumAdapter);
				descs.push_back(desc);
				candidates.push_back(std::move(candidate));
			}
			else
			{
				enumAdapter->Release();
			}
			enumAdapter = nullptr;
		}
		factory6->Release();
	}

	if (adapters.empty())
	{
		IDXGIAdapter1 *enumAdapter = nullptr;
		for (UINT idx = 0u; m_impl->factory->EnumAdapters1(idx, &enumAdapter) != DXGI_ERROR_NOT_FOUND; ++idx)
		{
			DXGI_ADAPTER_DESC1 desc = {};
			if (SUCCEEDED(enumAdapter->GetDesc1(&desc)))
			{
				GpuCandidate candidate;
				candidate.kind = classifyDxgiAdapter(desc);
				candidate.dedicatedVideoMemory = desc.DedicatedVideoMemory;
				candidate.name = wideToUtf8(desc.Description);
				adapters.push_back(enumAdapter);
				descs.push_back(desc);
				candidates.push_back(std::move(candidate));
			}
			else
			{
				enumAdapter->Release();
			}
			enumAdapter = nullptr;
		}
	}

	const int chosenIdx = chooseBestGpu(candidates.data(), candidates.size());
	if (adapters.empty() || chosenIdx < 0)
	{
		for (IDXGIAdapter1 *ad : adapters)
		{
			ad->Release();
		}
		safeRelease(m_impl->factory);
		m_impl->unloadModules();
		m_impl->setError("No usable DXGI adapters enumerated");
		return false;
	}

	const size_t chosen = static_cast<size_t>(chosenIdx);
	m_impl->adapter = adapters[chosen];
	m_impl->adapter->AddRef();

	const DXGI_ADAPTER_DESC1 &chosenDesc = descs[chosen];
	RHI::GfxAdapterInfo &info = m_impl->adapterInfo;
	info = {};
	info.driverName = "d3d11";
	info.description = candidates[chosen].name.empty() ? "Direct3D 11 Adapter" : candidates[chosen].name;
	info.vendorId = chosenDesc.VendorId;
	info.deviceId = chosenDesc.DeviceId;
	info.whqlLevel = 1u;
	info.maxTextureSize = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	info.maxAnisotropy = D3D11_MAX_MAXANISOTROPY;
	info.availableTextureMem = chosenDesc.DedicatedVideoMemory > 0u
		? static_cast<uint32_t>((std::min<uint64_t>)(chosenDesc.DedicatedVideoMemory, 2147483647ull))
		: (256u * 1024u * 1024u);
	info.supportsBCCompression = true;
	info.supportsMSAA4x = true; // Mandatory for R8G8B8A8_UNORM on FL10_0+, verified on device creation.
	info.supportsGpuFixedFunction = true;
	info.supportsGpuInstancing = true;
	info.supportsGpuBillboardInstancing = true;
	info.supportsZBias = true;
	info.supportsBlendOp = true;
	info.supportsBorderAddress = true;
	info.supportsGammaRamp = true;
	info.supportsDot3 = true;
	info.supportsSpecular = true;
	info.supportsBgraTextures = true;
	info.supportsBumpEnvMap = true;

	collectOutputsModes(m_impl->adapter, info.displayModes);
	// On Optimus / Switchable laptops, discrete adapters often have 0 outputs; scan other adapters for display modes.
	if (info.displayModes.empty())
	{
		for (IDXGIAdapter1 *ad : adapters)
		{
			collectOutputsModes(ad, info.displayModes);
		}
	}

	for (IDXGIAdapter1 *ad : adapters)
	{
		ad->Release();
	}

	if (info.displayModes.empty())
	{
		info.displayModes = {
			{ 800u, 600u, 60u },
			{ 1024u, 768u, 60u },
			{ 1280u, 720u, 60u },
			{ 1920u, 1080u, 60u }
		};
	}

	DEVMODEW desktopMode = {};
	desktopMode.dmSize = sizeof(desktopMode);
	if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &desktopMode) &&
		desktopMode.dmPelsWidth > 0u && desktopMode.dmPelsHeight > 0u)
	{
		info.defaultDisplayMode = {
			static_cast<uint32_t>(desktopMode.dmPelsWidth),
			static_cast<uint32_t>(desktopMode.dmPelsHeight),
			desktopMode.dmDisplayFrequency ? static_cast<uint32_t>(desktopMode.dmDisplayFrequency) : 60u
		};
	}
	else
	{
		info.defaultDisplayMode = info.displayModes.back();
	}

	m_impl->adapterInitialized = true;
	return true;
}

RHI::GfxAdapterInfo D3D11Backend::queryAdapterInfo() const
{
	return m_impl->adapterInfo;
}

bool D3D11Backend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	if (!m_impl->adapterInitialized && !initializeAdapter())
	{
		return false;
	}
	m_impl->destroyDeviceObjectsOnly();

	HWND hwnd = resolveTargetWindow(desc.nativeWindow);
	if (!hwnd)
	{
		m_impl->setError("No valid HWND provided for Direct3D 11 swapchain");
		return false;
	}

	static constexpr D3D_FEATURE_LEVEL kFeatureLevels[] = {
		D3D_FEATURE_LEVEL_11_0,
		D3D_FEATURE_LEVEL_10_1,
		D3D_FEATURE_LEVEL_10_0
	};
	D3D_FEATURE_LEVEL achievedLevel = D3D_FEATURE_LEVEL_11_0;
	UINT createFlags = 0u;
#if defined(_DEBUG) && defined(RTS_DEBUG)
	createFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

	HRESULT hr = m_impl->d3d11CreateDevice(
		m_impl->adapter,
		m_impl->adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
		nullptr,
		createFlags,
		kFeatureLevels,
		static_cast<UINT>(std::size(kFeatureLevels)),
		D3D11_SDK_VERSION,
		&m_impl->device,
		&achievedLevel,
		&m_impl->context);
	if (FAILED(hr) && (createFlags & D3D11_CREATE_DEVICE_DEBUG) != 0u)
	{
		hr = m_impl->d3d11CreateDevice(
			m_impl->adapter,
			m_impl->adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
			nullptr,
			0u,
			kFeatureLevels,
			static_cast<UINT>(std::size(kFeatureLevels)),
			D3D11_SDK_VERSION,
			&m_impl->device,
			&achievedLevel,
			&m_impl->context);
	}
	if (FAILED(hr) || !m_impl->device || !m_impl->context)
	{
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "D3D11CreateDevice failed (hr=0x%08lx)", static_cast<unsigned long>(hr));
		m_impl->setError(errBuf);
		fprintf(stderr, "[GXGFX] d3d11=%ls dxgi=%ls FAILED: %s\n",
			m_impl->loadedD3D11Path.c_str(), m_impl->loadedDxgiPath.c_str(), errBuf);
		fflush(stderr);
		m_impl->destroyDeviceObjectsOnly();
		return false;
	}

	m_impl->adapterInfo.maxTextureSize = (achievedLevel >= D3D_FEATURE_LEVEL_11_0) ? 16384u : 8192u;
	UINT msaaQuality = 0u;
	const HRESULT msaaHr = m_impl->device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4u, &msaaQuality);
	m_impl->adapterInfo.supportsMSAA4x = (SUCCEEDED(msaaHr) && msaaQuality > 0u);

	const uint32_t width = (std::max)(1u, desc.width);
	const uint32_t height = (std::max)(1u, desc.height);
	const bool wantFlipTearing = m_impl->allowTearingSupported;

	IDXGIFactory2 *factory2 = nullptr;
	if (SUCCEEDED(m_impl->factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(&factory2))) && factory2)
	{
		DXGI_SWAP_CHAIN_DESC1 scDesc1 = {};
		scDesc1.Width = width;
		scDesc1.Height = height;
		scDesc1.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		scDesc1.SampleDesc.Count = 1u;
		scDesc1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		scDesc1.BufferCount = 2u;
		scDesc1.Scaling = DXGI_SCALING_STRETCH;
		scDesc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		scDesc1.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
		scDesc1.Flags = wantFlipTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

		IDXGISwapChain1 *swapChain1 = nullptr;
		hr = factory2->CreateSwapChainForHwnd(m_impl->device, hwnd, &scDesc1, nullptr, nullptr, &swapChain1);
		if (SUCCEEDED(hr) && swapChain1)
		{
			m_impl->swapChain = swapChain1;
			m_impl->flipModelActive = true;
		}
		factory2->Release();
	}

	if (!m_impl->swapChain)
	{
		DXGI_SWAP_CHAIN_DESC scDesc = {};
		scDesc.BufferDesc.Width = width;
		scDesc.BufferDesc.Height = height;
		scDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		scDesc.SampleDesc.Count = 1u;
		scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		scDesc.BufferCount = 2u;
		scDesc.OutputWindow = hwnd;
		scDesc.Windowed = TRUE;
		scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		scDesc.Flags = wantFlipTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

		hr = m_impl->factory->CreateSwapChain(m_impl->device, &scDesc, &m_impl->swapChain);
		if (SUCCEEDED(hr) && m_impl->swapChain)
		{
			m_impl->flipModelActive = true;
		}
		else
		{
			scDesc.BufferCount = 1u;
			scDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
			scDesc.Flags = 0u;
			m_impl->flipModelActive = false;
			hr = m_impl->factory->CreateSwapChain(m_impl->device, &scDesc, &m_impl->swapChain);
		}
	}

	if (FAILED(hr) || !m_impl->swapChain)
	{
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "CreateSwapChain failed (hr=0x%08lx)", static_cast<unsigned long>(hr));
		m_impl->setError(errBuf);
		fprintf(stderr, "[GXGFX] d3d11=%ls dxgi=%ls FAILED: %s\n",
			m_impl->loadedD3D11Path.c_str(), m_impl->loadedDxgiPath.c_str(), errBuf);
		fflush(stderr);
		m_impl->destroyDeviceObjectsOnly();
		return false;
	}

	m_impl->targetHwnd = hwnd;
	m_impl->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

	if (!m_impl->createBackbufferResources(width, height, desc.sampleCount) ||
		!m_impl->createShadersAndSharedResources())
	{
		m_impl->destroyDeviceObjectsOnly();
		return false;
	}

	m_impl->swapchainDesc = desc;
	m_impl->swapchainDesc.width = width;
	m_impl->swapchainDesc.height = height;
	m_impl->deviceReady = true;
	m_impl->deviceLost = false;
	m_impl->swapOccluded = false;
	m_impl->resetCachedState();

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Create asynchronous GPU timestamp query ring for DRS
	for (auto &t : m_impl->gpuTimers)
	{
		D3D11_QUERY_DESC qd = {};
		qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
		if (SUCCEEDED(m_impl->device->CreateQuery(&qd, &t.disjoint)))
		{
			qd.Query = D3D11_QUERY_TIMESTAMP;
			if (FAILED(m_impl->device->CreateQuery(&qd, &t.start)) ||
				FAILED(m_impl->device->CreateQuery(&qd, &t.end)))
			{
				safeRelease(t.end);
				safeRelease(t.start);
				safeRelease(t.disjoint);
			}
		}
		t.active = false;
	}

	fprintf(stderr, "[GXGFX] d3d11=%ls dxgi=%ls\n",
		m_impl->loadedD3D11Path.c_str(),
		m_impl->loadedDxgiPath.c_str());
	fprintf(stderr, "[GXGFX] backend=d3d11 adapter=\"%s\" feature_level=0x%x msaa=%ux tearing=%u\n",
		m_impl->adapterInfo.description.c_str(),
		static_cast<unsigned>(achievedLevel),
		m_impl->msaaActive ? 4u : 1u,
		(m_impl->flipModelActive && m_impl->allowTearingSupported) ? 1u : 0u);
	fflush(stderr);
	return true;
}

void D3D11Backend::destroyDevice()
{
	m_impl->destroyDeviceObjectsOnly();
	safeRelease(m_impl->adapter);
	safeRelease(m_impl->factory);
	m_impl->unloadModules();
	m_impl->adapterInitialized = false;
}

bool D3D11Backend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	HWND hwnd = resolveTargetWindow(desc.nativeWindow);
	if (!m_impl->deviceReady || !m_impl->swapChain || m_impl->deviceLost || (hwnd && hwnd != m_impl->targetHwnd))
	{
		return createDevice(desc);
	}

	endPass();
	m_impl->context->OMSetRenderTargets(0u, nullptr, nullptr);
	m_impl->releaseBackbufferResources();
	m_impl->context->Flush();

	const uint32_t width = (std::max)(1u, desc.width);
	const uint32_t height = (std::max)(1u, desc.height);
	const UINT scFlags = (m_impl->flipModelActive && m_impl->allowTearingSupported)
		? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING
		: 0u;
	const HRESULT hr = m_impl->swapChain->ResizeBuffers(0u, width, height, DXGI_FORMAT_UNKNOWN, scFlags);
	if (FAILED(hr))
	{
		if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
		{
			m_impl->deviceLost = true;
			return createDevice(desc);
		}
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "IDXGISwapChain::ResizeBuffers failed (hr=0x%08lx)", static_cast<unsigned long>(hr));
		m_impl->setError(errBuf);
		fprintf(stderr, "[GXGFX] %s\n", errBuf);
		fflush(stderr);
		return false;
	}

	if (!m_impl->createBackbufferResources(width, height, desc.sampleCount))
	{
		return false;
	}

	m_impl->swapchainDesc = desc;
	m_impl->swapchainDesc.width = width;
	m_impl->swapchainDesc.height = height;
	m_impl->swapOccluded = false;
	m_impl->resetCachedState();
	return true;
}

RHI::PixelShaderHandle D3D11Backend::createPixelShader(const uint32_t *bytecode, uint32_t dwordCount)
{
	if (!m_impl->deviceReady || !bytecode || dwordCount < 2u)
	{
		return RHI::kInvalidPixelShader;
	}

	std::string hlsl;
	std::string err;
	if (!translateD3D8PixelShaderToHlsl(bytecode, dwordCount, hlsl, &err))
	{
		fprintf(stderr, "[GXGFX] ps_1_x translation failed: %s\n", err.c_str());
		fflush(stderr);
		return RHI::kInvalidPixelShader;
	}

	std::vector<uint8_t> psDxbc;
	if (!m_impl->compileOrGetCachedDxbc("d3d8_ps", hlsl.c_str(), "ps_4_0", psDxbc))
	{
		return RHI::kInvalidPixelShader;
	}

	ID3D11PixelShader *shader = nullptr;
	if (FAILED(m_impl->device->CreatePixelShader(psDxbc.data(), psDxbc.size(), nullptr, &shader)) || !shader)
	{
		return RHI::kInvalidPixelShader;
	}

	const RHI::PixelShaderHandle handle = m_impl->nextPixelShaderHandle++;
	m_impl->customPixelShaders.emplace(handle, shader);
	return handle;
}

void D3D11Backend::destroyPixelShader(RHI::PixelShaderHandle handle)
{
	const auto it = m_impl->customPixelShaders.find(handle);
	if (it == m_impl->customPixelShaders.end())
	{
		return;
	}
	if (m_impl->boundPS == it->second)
	{
		m_impl->boundPS = nullptr;
		if (m_impl->context)
		{
			m_impl->context->PSSetShader(m_impl->combinerPS, nullptr, 0u);
		}
	}
	safeRelease(it->second);
	m_impl->customPixelShaders.erase(it);
}

RHI::VertexShaderHandle D3D11Backend::createVertexShader(
	const uint32_t *decl,
	uint32_t declDwords,
	const uint32_t *func,
	uint32_t funcDwords)
{
	if (!m_impl->deviceReady || !decl || !func || declDwords < 1u || funcDwords < 2u)
	{
		return RHI::kInvalidVertexShader;
	}

	std::string hlsl;
	std::vector<D3D11VsInputElement> inputs;
	std::string err;
	if (!translateD3D8VertexShaderToHlsl(decl, declDwords, func, funcDwords, hlsl, inputs, &err))
	{
		fprintf(stderr, "[GXGFX] vs_1_x translation failed: %s\n", err.c_str());
		fflush(stderr);
		return RHI::kInvalidVertexShader;
	}

	std::vector<uint8_t> vsDxbc;
	if (!m_impl->compileOrGetCachedDxbc("d3d8_vs", hlsl.c_str(), "vs_4_0", vsDxbc))
	{
		return RHI::kInvalidVertexShader;
	}

	ID3D11VertexShader *shader = nullptr;
	if (FAILED(m_impl->device->CreateVertexShader(vsDxbc.data(), vsDxbc.size(), nullptr, &shader)) || !shader)
	{
		return RHI::kInvalidVertexShader;
	}

	auto vsdTypeToDxgi = [](uint32_t dataType) -> DXGI_FORMAT {
		switch (dataType)
		{
			case 0u: return DXGI_FORMAT_R32_FLOAT;
			case 1u: return DXGI_FORMAT_R32G32_FLOAT;
			case 2u: return DXGI_FORMAT_R32G32B32_FLOAT;
			case 3u: return DXGI_FORMAT_R32G32B32A32_FLOAT;
			case 4u: return DXGI_FORMAT_B8G8R8A8_UNORM;
			case 5u: return DXGI_FORMAT_R8G8B8A8_UINT;
			case 6u: return DXGI_FORMAT_R16G16_SINT;
			case 7u: return DXGI_FORMAT_R16G16B16A16_SINT;
			default: return DXGI_FORMAT_R32G32B32A32_FLOAT;
		}
	};

	std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
	if (inputs.empty())
	{
		elements.push_back({ "TEXCOORD", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, 0u, D3D11_INPUT_PER_VERTEX_DATA, 0u });
	}
	else
	{
		elements.reserve(inputs.size());
		for (const auto &in : inputs)
		{
			elements.push_back({
				"TEXCOORD",
				in.semanticIndex,
				vsdTypeToDxgi(in.dataType),
				0u,
				in.offset,
				D3D11_INPUT_PER_VERTEX_DATA,
				0u
			});
		}
	}

	ID3D11InputLayout *inputLayout = nullptr;
	if (FAILED(m_impl->device->CreateInputLayout(
			elements.data(),
			static_cast<UINT>(elements.size()),
			vsDxbc.data(),
			vsDxbc.size(),
			&inputLayout)) || !inputLayout)
	{
		safeRelease(shader);
		return RHI::kInvalidVertexShader;
	}

	const RHI::VertexShaderHandle handle = m_impl->nextVertexShaderHandle++;
	m_impl->customVertexShaders.emplace(handle, D3D11CustomVertexShader{ shader, inputLayout });
	return handle;
}

void D3D11Backend::destroyVertexShader(RHI::VertexShaderHandle handle)
{
	const auto it = m_impl->customVertexShaders.find(handle);
	if (it == m_impl->customVertexShaders.end())
	{
		return;
	}
	if (m_impl->boundVS == it->second.shader)
	{
		m_impl->boundVS = nullptr;
		if (m_impl->context)
		{
			m_impl->context->VSSetShader(m_impl->ffpVS, nullptr, 0u);
		}
	}
	if (m_impl->boundInputLayout == it->second.inputLayout)
	{
		m_impl->boundInputLayout = nullptr;
	}
	safeRelease(it->second.shader);
	safeRelease(it->second.inputLayout);
	m_impl->customVertexShaders.erase(it);
}

RHI::TextureHandle D3D11Backend::createTexture(const RHI::GfxTextureDesc &desc)
{
	if (!m_impl->deviceReady || !desc.width || !desc.height)
	{
		return RHI::kInvalidTexture;
	}

	const DXGI_FORMAT dxgiFmt = toDxgiFormat(desc.format);
	if (dxgiFmt == DXGI_FORMAT_UNKNOWN)
	{
		return RHI::kInvalidTexture;
	}

	const bool isDepth = (desc.format == RHI::GfxPixelFormat::Depth24Stencil8) ||
		((desc.usage & RHI::GfxTextureUsage_DepthStencil) != 0u);
	const bool sampledDepth = isDepth && ((desc.usage & RHI::GfxTextureUsage_Sampled) != 0u);
	const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);

	D3D11_TEXTURE2D_DESC texDesc = {};
	texDesc.Width = desc.width;
	texDesc.Height = desc.height;
	texDesc.MipLevels = mipLevels;
	texDesc.ArraySize = 1u;
	texDesc.Format = sampledDepth ? DXGI_FORMAT_R24G8_TYPELESS : dxgiFmt;
	texDesc.SampleDesc.Count = 1u;
	texDesc.Usage = D3D11_USAGE_DEFAULT;
	if (isDepth)
	{
		texDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL | (sampledDepth ? D3D11_BIND_SHADER_RESOURCE : 0u);
	}
	else
	{
		texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if ((desc.usage & RHI::GfxTextureUsage_RenderTarget) != 0u)
		{
			texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
		}
	}

	ID3D11Texture2D *tex = nullptr;
	if (FAILED(m_impl->device->CreateTexture2D(&texDesc, nullptr, &tex)) || !tex)
	{
		return RHI::kInvalidTexture;
	}

	D3D11TextureResource res;
	res.desc = desc;
	res.desc.mipLevels = mipLevels;
	res.dxgiFormat = dxgiFmt;
	res.isDepth = isDepth;
	res.texture = tex;

	if (isDepth)
	{
		D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
		dsvDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
		if (FAILED(m_impl->device->CreateDepthStencilView(tex, &dsvDesc, &res.dsv)))
		{
			safeRelease(tex);
			return RHI::kInvalidTexture;
		}
		if (sampledDepth)
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MipLevels = mipLevels;
			if (FAILED(m_impl->device->CreateShaderResourceView(tex, &srvDesc, &res.srv)))
			{
				safeRelease(res.dsv);
				safeRelease(tex);
				return RHI::kInvalidTexture;
			}
		}
	}
	else
	{
		if (FAILED(m_impl->device->CreateShaderResourceView(tex, nullptr, &res.srv)))
		{
			safeRelease(tex);
			return RHI::kInvalidTexture;
		}
		if ((desc.usage & RHI::GfxTextureUsage_RenderTarget) != 0u)
		{
			res.mipRtvs.resize(mipLevels, nullptr);
			for (uint32_t mip = 0u; mip < mipLevels; ++mip)
			{
				D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
				rtvDesc.Format = dxgiFmt;
				rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
				rtvDesc.Texture2D.MipSlice = mip;
				if (FAILED(m_impl->device->CreateRenderTargetView(tex, &rtvDesc, &res.mipRtvs[mip])))
				{
					for (ID3D11RenderTargetView *rtv : res.mipRtvs)
					{
						safeRelease(rtv);
					}
					safeRelease(res.srv);
					safeRelease(tex);
					return RHI::kInvalidTexture;
				}
			}
		}
	}

	return m_impl->allocateTextureSlot(std::move(res));
}

void D3D11Backend::destroyTexture(RHI::TextureHandle handle)
{
	D3D11TextureResource *res = m_impl->findTexture(handle);
	if (!res)
	{
		return;
	}
	if (m_impl->renderPassActive &&
		(m_impl->activeTarget.colorTexture == handle || m_impl->activeTarget.depthTexture == handle))
	{
		endPass();
	}
	if (res->srv && m_impl->context)
	{
		for (size_t s = 0u; s < m_impl->boundSRVs.size(); ++s)
		{
			if (m_impl->boundSRVs[s] == res->srv)
			{
				m_impl->boundSRVs[s] = nullptr;
				ID3D11ShaderResourceView *nullSrv = nullptr;
				m_impl->context->PSSetShaderResources(static_cast<UINT>(s), 1u, &nullSrv);
			}
		}
	}
	for (ID3D11RenderTargetView *rtv : res->mipRtvs)
	{
		safeRelease(rtv);
	}
	res->mipRtvs.clear();
	safeRelease(res->dsv);
	safeRelease(res->srv);
	safeRelease(res->texture);
	res->alive = false;
	m_impl->freeTextureSlots.push_back(handle);
}

bool D3D11Backend::uploadTextureMip(
	RHI::TextureHandle handle,
	uint32_t mipLevel,
	uint32_t width,
	uint32_t height,
	const uint8_t *data,
	uint32_t rowPitch,
	uint32_t rowCount)
{
	D3D11TextureResource *res = m_impl->findTexture(handle);
	if (!res || !res->texture || !data || !width || !height || !rowCount)
	{
		return false;
	}
	if (mipLevel >= res->desc.mipLevels || res->isDepth)
	{
		return false;
	}
	(void)isCompressedFormat(res->desc.format);
	m_impl->context->UpdateSubresource(res->texture, mipLevel, nullptr, data, rowPitch, 0u);
	return true;
}

bool D3D11Backend::copyTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	RHI::TextureHandle dst,
	uint32_t dstMip,
	uint32_t dstX,
	uint32_t dstY)
{
	if (!m_impl->deviceReady)
	{
		return false;
	}

	ID3D11Texture2D *srcTex = nullptr;
	uint32_t srcW = 0u;
	uint32_t srcH = 0u;
	DXGI_FORMAT srcFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
	if (src == RHI::kInvalidTexture)
	{
		m_impl->resolveMsaaBackbufferIfNeeded();
		srcTex = m_impl->backbufferTex;
		srcW = m_impl->swapchainWidth;
		srcH = m_impl->swapchainHeight;
		srcMip = 0u;
	}
	else
	{
		const D3D11TextureResource *srcRes = m_impl->findTexture(src);
		if (!srcRes || !srcRes->texture)
		{
			return false;
		}
		srcTex = srcRes->texture;
		srcW = (std::max)(1u, srcRes->desc.width >> srcMip);
		srcH = (std::max)(1u, srcRes->desc.height >> srcMip);
		srcFmt = srcRes->dxgiFormat;
	}

	ID3D11Texture2D *dstTex = nullptr;
	DXGI_FORMAT dstFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
	if (dst == RHI::kInvalidTexture)
	{
		m_impl->resolveMsaaBackbufferIfNeeded();
		// CopySubresourceRegion requires matching sample counts; target the 1x swapchain backbuffer directly.
		dstTex = m_impl->backbufferTex;
		dstMip = 0u;
	}
	else
	{
		const D3D11TextureResource *dstRes = m_impl->findTexture(dst);
		if (!dstRes || !dstRes->texture)
		{
			return false;
		}
		dstTex = dstRes->texture;
		dstFmt = dstRes->dxgiFormat;
	}

	if (!srcTex || !dstTex || srcTex == dstTex || srcFmt != dstFmt)
	{
		return false;
	}

	const uint32_t left = srcRect ? (std::min)(srcRect->left, srcW) : 0u;
	const uint32_t top = srcRect ? (std::min)(srcRect->top, srcH) : 0u;
	const uint32_t right = srcRect ? (std::min)(srcRect->right, srcW) : srcW;
	const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, srcH) : srcH;
	if (right <= left || bottom <= top)
	{
		return true;
	}

	const D3D11_BOX box = { left, top, 0u, right, bottom, 1u };
	m_impl->context->CopySubresourceRegion(dstTex, dstMip, dstX, dstY, 0u, srcTex, srcMip, &box);
	if (dst == RHI::kInvalidTexture && m_impl->msaaActive)
	{
		m_impl->msaaNeedsResolve = false;
	}
	return true;
}

bool D3D11Backend::readbackTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	uint8_t *outBuffer,
	uint32_t outRowPitch)
{
	if (!m_impl->deviceReady || !outBuffer || !outRowPitch)
	{
		return false;
	}

	ID3D11Texture2D *srcTex = nullptr;
	uint32_t texW = 0u;
	uint32_t texH = 0u;
	DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
	if (src == RHI::kInvalidTexture)
	{
		m_impl->resolveMsaaBackbufferIfNeeded();
		srcTex = m_impl->backbufferTex;
		texW = m_impl->swapchainWidth;
		texH = m_impl->swapchainHeight;
		srcMip = 0u;
	}
	else
	{
		const D3D11TextureResource *srcRes = m_impl->findTexture(src);
		if (!srcRes || !srcRes->texture)
		{
			return false;
		}
		srcTex = srcRes->texture;
		texW = (std::max)(1u, srcRes->desc.width >> srcMip);
		texH = (std::max)(1u, srcRes->desc.height >> srcMip);
		fmt = srcRes->dxgiFormat;
	}
	if (!srcTex)
	{
		return false;
	}

	const uint32_t left = srcRect ? (std::min)(srcRect->left, texW) : 0u;
	const uint32_t top = srcRect ? (std::min)(srcRect->top, texH) : 0u;
	const uint32_t right = srcRect ? (std::min)(srcRect->right, texW) : texW;
	const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, texH) : texH;
	if (right <= left || bottom <= top)
	{
		return true;
	}
	const uint32_t copyW = right - left;
	const uint32_t copyH = bottom - top;

	ID3D11Texture2D *staging = m_impl->getOrCreateStagingTexture(copyW, copyH, fmt);
	if (!staging)
	{
		return false;
	}

	const D3D11_BOX box = { left, top, 0u, right, bottom, 1u };
	m_impl->context->CopySubresourceRegion(staging, 0u, 0u, 0u, 0u, srcTex, srcMip, &box);

	D3D11_MAPPED_SUBRESOURCE mapped = {};
	if (FAILED(m_impl->context->Map(staging, 0u, D3D11_MAP_READ, 0u, &mapped)))
	{
		return false;
	}

	const uint32_t rowBytes = copyW * 4u;
	const bool isBgra = (fmt == DXGI_FORMAT_B8G8R8A8_UNORM);
	for (uint32_t y = 0u; y < copyH; ++y)
	{
		const uint8_t *srcRow = static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
		uint8_t *dstRow = outBuffer + static_cast<size_t>(y) * outRowPitch;
		if (isBgra)
		{
			for (uint32_t x = 0u; x < copyW; ++x)
			{
				dstRow[x * 4u + 0u] = srcRow[x * 4u + 2u];
				dstRow[x * 4u + 1u] = srcRow[x * 4u + 1u];
				dstRow[x * 4u + 2u] = srcRow[x * 4u + 0u];
				dstRow[x * 4u + 3u] = srcRow[x * 4u + 3u];
			}
		}
		else
		{
			std::memcpy(dstRow, srcRow, rowBytes);
		}
	}

	m_impl->context->Unmap(staging, 0u);
	return true;
}

void D3D11Backend::setGammaRamp(const uint16_t red[256], const uint16_t green[256], const uint16_t blue[256])
{
	if (!m_impl->deviceReady || !m_impl->gammaLutTex || !red || !green || !blue)
	{
		return;
	}

	bool isIdentity = true;
	std::array<uint16_t, 256 * 4> lut = {};
	for (uint32_t i = 0u; i < 256u; ++i)
	{
		const uint16_t expected = static_cast<uint16_t>(i * 257u);
		if (red[i] != expected || green[i] != expected || blue[i] != expected)
		{
			isIdentity = false;
		}
		lut[i * 4u + 0u] = red[i];
		lut[i * 4u + 1u] = green[i];
		lut[i * 4u + 2u] = blue[i];
		lut[i * 4u + 3u] = 65535u;
	}
	m_impl->gammaEnable = !isIdentity;
	if (!isIdentity)
	{
		m_impl->context->UpdateSubresource(m_impl->gammaLutTex, 0u, nullptr, lut.data(), static_cast<UINT>(sizeof(lut)), 0u);
	}
}

RHI::BufferHandle D3D11Backend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_impl->deviceReady || desc.sizeBytes == 0u)
	{
		return RHI::kInvalidBuffer;
	}

	D3D11_BUFFER_DESC bd = {};
	bd.ByteWidth = desc.sizeBytes;
	bd.BindFlags = (desc.type == RHI::GfxBufferType::Index)
		? D3D11_BIND_INDEX_BUFFER
		: D3D11_BIND_VERTEX_BUFFER;
	if (desc.usage == RHI::GfxBufferUsage::Dynamic)
	{
		bd.Usage = D3D11_USAGE_DYNAMIC;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	}
	else
	{
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.CPUAccessFlags = 0u;
	}

	ID3D11Buffer *buf = nullptr;
	if (FAILED(m_impl->device->CreateBuffer(&bd, nullptr, &buf)) || !buf)
	{
		return RHI::kInvalidBuffer;
	}

	D3D11BufferResource res;
	res.desc = desc;
	res.buffer = buf;

	return m_impl->allocateBufferSlot(std::move(res));
}

void D3D11Backend::destroyBuffer(RHI::BufferHandle handle)
{
	D3D11BufferResource *res = m_impl->findBuffer(handle);
	if (!res)
	{
		return;
	}
	if (res->buffer)
	{
		if (m_impl->boundVb0 == res->buffer)
		{
			m_impl->boundVb0 = nullptr;
			m_impl->boundVb0Stride = 0u;
			m_impl->boundVb0Offset = 0u;
		}
		if (m_impl->boundIb == res->buffer)
		{
			m_impl->boundIb = nullptr;
			m_impl->boundIbFormat = DXGI_FORMAT_UNKNOWN;
			m_impl->boundIbOffset = 0u;
		}
		if (res->mapped && m_impl->context)
		{
			m_impl->context->Unmap(res->buffer, 0u);
			res->mapped = false;
		}
	}
	safeRelease(res->buffer);
	res->shadow.clear();
	res->shadowValid = false;
	res->alive = false;
	m_impl->freeBufferSlots.push_back(handle);
}

bool D3D11Backend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	D3D11BufferResource *resPtr = m_impl->findBuffer(handle);
	if (!resPtr || !resPtr->buffer || !data || !sizeBytes || resPtr->mapped)
	{
		return false;
	}
	D3D11BufferResource &res = *resPtr;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return false;
	}

	if (res.desc.usage == RHI::GfxBufferUsage::Dynamic)
	{
		if (mode == RHI::GfxBufferUpdateMode::NoOverwrite)
		{
			if (res.shadowValid)
			{
				std::memcpy(res.shadow.data() + offsetBytes, data, sizeBytes);
			}
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (FAILED(m_impl->context->Map(res.buffer, 0u, D3D11_MAP_WRITE_NO_OVERWRITE, 0u, &mapped)))
			{
				return false;
			}
			std::memcpy(static_cast<uint8_t *>(mapped.pData) + offsetBytes, data, sizeBytes);
			m_impl->context->Unmap(res.buffer, 0u);
			return true;
		}

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(m_impl->context->Map(res.buffer, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)))
		{
			return false;
		}
		// GeneralsX @performance Antigravity 25/12/2026 Avoid shadow heap churn and skip shadow copy on Discard
		if (mode == RHI::GfxBufferUpdateMode::Default && (offsetBytes != 0u || sizeBytes < res.desc.sizeBytes))
		{
			if (res.shadow.size() != res.desc.sizeBytes)
			{
				res.shadow.assign(res.desc.sizeBytes, 0u);
			}
			else if (!res.shadowValid)
			{
				std::memset(res.shadow.data(), 0, res.desc.sizeBytes);
			}
			std::memcpy(res.shadow.data() + offsetBytes, data, sizeBytes);
			res.shadowValid = true;
			std::memcpy(mapped.pData, res.shadow.data(), res.desc.sizeBytes);
		}
		else if (mode == RHI::GfxBufferUpdateMode::Discard)
		{
			res.shadowValid = false;
			std::memcpy(static_cast<uint8_t *>(mapped.pData) + offsetBytes, data, sizeBytes);
		}
		else
		{
			if (!res.shadow.empty())
			{
				std::memcpy(res.shadow.data() + offsetBytes, data, sizeBytes);
				res.shadowValid = true;
			}
			std::memcpy(static_cast<uint8_t *>(mapped.pData) + offsetBytes, data, sizeBytes);
		}
		m_impl->context->Unmap(res.buffer, 0u);
		return true;
	}

	if (offsetBytes == 0u && sizeBytes == res.desc.sizeBytes)
	{
		m_impl->context->UpdateSubresource(res.buffer, 0u, nullptr, data, sizeBytes, 0u);
	}
	else
	{
		const D3D11_BOX box = { offsetBytes, 0u, 0u, offsetBytes + sizeBytes, 1u, 1u };
		m_impl->context->UpdateSubresource(res.buffer, 0u, &box, data, sizeBytes, 0u);
	}
	return true;
}

void *D3D11Backend::mapBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	if (!m_impl->deviceReady)
	{
		return nullptr;
	}
	D3D11BufferResource *resPtr = m_impl->findBuffer(handle);
	if (!resPtr || !resPtr->buffer)
	{
		return nullptr;
	}
	D3D11BufferResource &res = *resPtr;
	if (res.desc.usage != RHI::GfxBufferUsage::Dynamic ||
		res.mapped ||
		(mode != RHI::GfxBufferUpdateMode::Discard && mode != RHI::GfxBufferUpdateMode::NoOverwrite) ||
		static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return nullptr;
	}

	const D3D11_MAP mapType = (mode == RHI::GfxBufferUpdateMode::NoOverwrite)
		? D3D11_MAP_WRITE_NO_OVERWRITE
		: D3D11_MAP_WRITE_DISCARD;
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	if (FAILED(m_impl->context->Map(res.buffer, 0u, mapType, 0u, &mapped)) || !mapped.pData)
	{
		return nullptr;
	}
	res.shadowValid = false;
	res.mapped = true;
	return static_cast<uint8_t *>(mapped.pData) + offsetBytes;
}

void D3D11Backend::unmapBuffer(RHI::BufferHandle handle)
{
	D3D11BufferResource *res = m_impl->findBuffer(handle);
	if (!res || !res->mapped || !res->buffer || !m_impl->context)
	{
		return;
	}
	m_impl->context->Unmap(res->buffer, 0u);
	res->mapped = false;
}

bool D3D11Backend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_impl->deviceReady || m_impl->deviceLost)
	{
		return false;
	}
	if (!m_impl->gpuTimerFrameOpen)
	{
		auto &t = m_impl->gpuTimers[m_impl->gpuTimerWriteIdx];
		if (t.disjoint && t.start && t.end && !t.active)
		{
			m_impl->context->Begin(t.disjoint);
			m_impl->context->End(t.start);
			m_impl->gpuTimerFrameOpen = true;
		}
	}

	if (m_impl->renderPassActive && clear.flags == RHI::GfxClear_None)
	{
		const bool sameTarget =
			target.colorTexture == m_impl->activeTarget.colorTexture &&
			target.colorMipLevel == m_impl->activeTarget.colorMipLevel &&
			target.depthTexture == m_impl->activeTarget.depthTexture &&
			target.depthMipLevel == m_impl->activeTarget.depthMipLevel &&
			target.useDefaultDepth == m_impl->activeTarget.useDefaultDepth;
		if (sameTarget)
		{
			setViewport(viewport);
			return true;
		}
	}

	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;
	ID3D11ShaderResourceView *colorSrv = nullptr;
	ID3D11ShaderResourceView *depthSrv = nullptr;
	uint32_t rtW = m_impl->swapchainWidth;
	uint32_t rtH = m_impl->swapchainHeight;

	if (target.colorTexture != RHI::kInvalidTexture)
	{
		const D3D11TextureResource *cRes = m_impl->findTexture(target.colorTexture);
		if (!cRes || cRes->mipRtvs.empty())
		{
			return false;
		}
		colorSrv = cRes->srv;
		const uint32_t mip = (std::min)(target.colorMipLevel, static_cast<uint32_t>(cRes->mipRtvs.size() - 1u));
		rtv = cRes->mipRtvs[mip];
		rtW = (std::max)(1u, cRes->desc.width >> mip);
		rtH = (std::max)(1u, cRes->desc.height >> mip);

		if (target.depthTexture != RHI::kInvalidTexture)
		{
			const D3D11TextureResource *dRes = m_impl->findTexture(target.depthTexture);
			if (dRes && dRes->dsv &&
				dRes->desc.width == rtW && dRes->desc.height == rtH)
			{
				dsv = dRes->dsv;
				depthSrv = dRes->srv;
			}
		}
		if (!dsv && target.useDefaultDepth)
		{
			dsv = m_impl->getOrCreateOffscreenDepth(rtW, rtH);
		}
	}
	else
	{
		rtv = m_impl->msaaActive ? m_impl->msaaColorRTV : m_impl->backbufferRTV;
		if (target.useDefaultDepth)
		{
			dsv = m_impl->defaultDSV;
		}
		else if (target.depthTexture != RHI::kInvalidTexture && !m_impl->msaaActive)
		{
			const D3D11TextureResource *dRes = m_impl->findTexture(target.depthTexture);
			if (dRes && dRes->dsv &&
				dRes->desc.width == m_impl->swapchainWidth &&
				dRes->desc.height == m_impl->swapchainHeight)
			{
				dsv = dRes->dsv;
				depthSrv = dRes->srv;
			}
		}
	}

	if (!rtv)
	{
		return false;
	}

	// GeneralsX @performance Antigravity 25/12/2026 Only unbind PS SRVs colliding with incoming RTV/DSV
	if (colorSrv || depthSrv)
	{
		bool needUnbind = false;
		for (size_t s = 0u; s < m_impl->boundSRVs.size(); ++s)
		{
			if (m_impl->boundSRVs[s] &&
				(m_impl->boundSRVs[s] == colorSrv || m_impl->boundSRVs[s] == depthSrv))
			{
				m_impl->boundSRVs[s] = nullptr;
				needUnbind = true;
			}
		}
		if (needUnbind)
		{
			m_impl->context->PSSetShaderResources(0u, 4u, m_impl->boundSRVs.data());
		}
	}

	m_impl->context->OMSetRenderTargets(1u, &rtv, dsv);

	bool fullTargetClear = (clear.rectCount == 0u);
	if (clear.rectCount == 1u)
	{
		const RHI::GfxRect &r = clear.rects[0];
		if (r.left == 0u && r.top == 0u && r.right >= rtW && r.bottom >= rtH)
		{
			fullTargetClear = true;
		}
	}

	if (fullTargetClear)
	{
		if ((clear.flags & RHI::GfxClear_Color) != 0u)
		{
			m_impl->context->ClearRenderTargetView(rtv, clear.color);
			if (target.colorTexture == RHI::kInvalidTexture && m_impl->msaaActive)
			{
				m_impl->msaaNeedsResolve = true;
			}
		}
		if (dsv && (clear.flags & (RHI::GfxClear_Depth | RHI::GfxClear_Stencil)) != 0u)
		{
			UINT clearFlags = 0u;
			if ((clear.flags & RHI::GfxClear_Depth) != 0u)   clearFlags |= D3D11_CLEAR_DEPTH;
			if ((clear.flags & RHI::GfxClear_Stencil) != 0u) clearFlags |= D3D11_CLEAR_STENCIL;
			m_impl->context->ClearDepthStencilView(dsv, clearFlags, clear.depth, static_cast<UINT8>(clear.stencil & 0xffu));
		}
	}
	else if (clear.flags != RHI::GfxClear_None)
	{
		if (!m_impl->scissorClearRS)
		{
			D3D11_RASTERIZER_DESC rsDesc = {};
			rsDesc.FillMode = D3D11_FILL_SOLID;
			rsDesc.CullMode = D3D11_CULL_NONE;
			rsDesc.FrontCounterClockwise = FALSE;
			rsDesc.DepthClipEnable = FALSE;
			rsDesc.ScissorEnable = TRUE;
			m_impl->device->CreateRasterizerState(&rsDesc, &m_impl->scissorClearRS);
		}
		const UINT rectNum = (std::min)(clear.rectCount, static_cast<uint32_t>(clear.rects.size()));
		std::array<D3D11_RECT, 8> scissorRects = {};
		for (UINT i = 0u; i < rectNum; ++i)
		{
			scissorRects[i].left = static_cast<LONG>(clear.rects[i].left);
			scissorRects[i].top = static_cast<LONG>(clear.rects[i].top);
			scissorRects[i].right = static_cast<LONG>(clear.rects[i].right);
			scissorRects[i].bottom = static_cast<LONG>(clear.rects[i].bottom);
		}
		if (m_impl->scissorClearRS && rectNum > 0u)
		{
			RHI::GfxPipelineState clearPipe;
			clearPipe.topology = RHI::GfxPrimitiveTopology::TriangleStrip;
			clearPipe.alphaBlendEnable = false;
			clearPipe.colorWriteMask = (clear.flags & RHI::GfxClear_Color) != 0u ? RHI::GfxColorWrite_All : 0u;
			clearPipe.depthTestEnable = dsv && ((clear.flags & (RHI::GfxClear_Depth | RHI::GfxClear_Stencil)) != 0u);
			clearPipe.depthWriteEnable = dsv && ((clear.flags & RHI::GfxClear_Depth) != 0u);
			clearPipe.depthFunc = RHI::GfxCompareFunc::Always;
			clearPipe.stencilEnable = dsv && ((clear.flags & RHI::GfxClear_Stencil) != 0u);
			clearPipe.stencilFunc = RHI::GfxCompareFunc::Always;
			clearPipe.stencilFail = RHI::GfxStencilOp::Keep;
			clearPipe.stencilDepthFail = RHI::GfxStencilOp::Keep;
			clearPipe.stencilPass = RHI::GfxStencilOp::Replace;
			clearPipe.stencilReadMask = 0xffu;
			clearPipe.stencilWriteMask = 0xffu;
			clearPipe.stencilRef = clear.stencil & 0xffu;

			RHI::GfxDrawBindings clearBind;
			clearBind.uniforms.colorOp0 = 2u;   // D3DTOP_SELECTARG1
			clearBind.uniforms.colorArg10 = 0u; // D3DTA_DIFFUSE
			clearBind.uniforms.alphaOp0 = 2u;
			clearBind.uniforms.alphaArg10 = 0u;
			clearBind.uniforms.colorOp1 = 1u;   // D3DTOP_DISABLE
			clearBind.uniforms.alphaOp1 = 1u;

			std::array<RHI::GfxCanonicalVertex, 4> quad = {};
			static constexpr float kCoords[4][2] = {
				{ -1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }
			};
			for (size_t v = 0u; v < 4u; ++v)
			{
				quad[v].position[0] = kCoords[v][0];
				quad[v].position[1] = kCoords[v][1];
				quad[v].position[2] = clear.depth;
				quad[v].position[3] = 1.0f;
				std::memcpy(quad[v].color, clear.color, sizeof(clear.color));
				quad[v].fog = 1.0f;
			}

			D3D11_VIEWPORT fullVp = { 0.0f, 0.0f, static_cast<FLOAT>(rtW), static_cast<FLOAT>(rtH), 0.0f, 1.0f };
			m_impl->context->RSSetViewports(1u, &fullVp);
			m_impl->hasActiveViewport = false;
			const bool savedGamma = m_impl->gammaEnable;
			m_impl->gammaEnable = false;
			const bool clearStateOk = m_impl->bindCommonState(false, clearPipe, nullptr, clearBind, nullptr);
			m_impl->gammaEnable = savedGamma;
			if (clearStateOk)
			{
				m_impl->context->RSSetState(m_impl->scissorClearRS);
				m_impl->boundRasterizerKey = UINT64_MAX;
				uint32_t vbOffset = 0u;
				if (m_impl->appendDynamicData(
						m_impl->canonicalVB,
						m_impl->canonicalVBCapacity,
						m_impl->canonicalVBOffset,
						D3D11_BIND_VERTEX_BUFFER,
						quad.data(),
						static_cast<uint32_t>(sizeof(quad)),
						16u,
						vbOffset))
				{
					const UINT stride = sizeof(RHI::GfxCanonicalVertex);
					m_impl->bindVertexBuffer0(m_impl->canonicalVB, stride, vbOffset, false);
					for (UINT i = 0u; i < rectNum; ++i)
					{
						m_impl->context->RSSetScissorRects(1u, &scissorRects[i]);
						m_impl->context->Draw(4u, 0u);
					}
					if (target.colorTexture == RHI::kInvalidTexture && m_impl->msaaActive && (clear.flags & RHI::GfxClear_Color) != 0u)
					{
						m_impl->msaaNeedsResolve = true;
					}
				}
			}
		}
	}

	m_impl->renderPassActive = true;
	m_impl->activeTarget = target;
	m_impl->hasActiveViewport = false;
	setViewport(viewport);
	return true;
}

void D3D11Backend::endPass()
{
	m_impl->renderPassActive = false;
}

void D3D11Backend::setViewport(const RHI::GfxViewport &viewport)
{
	if (!m_impl->deviceReady)
	{
		return;
	}
	if (m_impl->hasActiveViewport &&
		viewport.x == m_impl->activeViewport.x &&
		viewport.y == m_impl->activeViewport.y &&
		viewport.width == m_impl->activeViewport.width &&
		viewport.height == m_impl->activeViewport.height &&
		viewport.minZ == m_impl->activeViewport.minZ &&
		viewport.maxZ == m_impl->activeViewport.maxZ)
	{
		return;
	}

	D3D11_VIEWPORT vp = {};
	vp.TopLeftX = static_cast<FLOAT>(viewport.x);
	vp.TopLeftY = static_cast<FLOAT>(viewport.y);
	vp.Width = static_cast<FLOAT>((std::max)(1u, viewport.width));
	vp.Height = static_cast<FLOAT>((std::max)(1u, viewport.height));
	vp.MinDepth = viewport.minZ;
	vp.MaxDepth = viewport.maxZ;
	m_impl->context->RSSetViewports(1u, &vp);
	m_impl->activeViewport = viewport;
	m_impl->hasActiveViewport = true;
}

bool D3D11Backend::drawVertices(
	const RHI::GfxPipelineState &pipeline,
	const RHI::GfxDrawBindings &bindings,
	const RHI::GfxCanonicalVertex *vertices,
	uint32_t vertexCount,
	const uint32_t *indices,
	uint32_t indexCount)
{
	if (!m_impl->deviceReady || !m_impl->renderPassActive || !vertices || !vertexCount)
	{
		return false;
	}

	if (!m_impl->bindCommonState(false, pipeline, nullptr, bindings, nullptr))
	{
		return false;
	}

	const uint32_t vertexBytes = vertexCount * static_cast<uint32_t>(sizeof(RHI::GfxCanonicalVertex));
	uint32_t vbOffset = 0u;
	if (!m_impl->appendDynamicData(
			m_impl->canonicalVB,
			m_impl->canonicalVBCapacity,
			m_impl->canonicalVBOffset,
			D3D11_BIND_VERTEX_BUFFER,
			vertices,
			vertexBytes,
			16u,
			vbOffset))
	{
		return false;
	}

	const UINT stride = sizeof(RHI::GfxCanonicalVertex);
	m_impl->bindVertexBuffer0(m_impl->canonicalVB, stride, vbOffset, false);

	if (indices && indexCount > 0u)
	{
		const uint32_t indexBytes = indexCount * static_cast<uint32_t>(sizeof(uint32_t));
		uint32_t ibOffset = 0u;
		if (!m_impl->appendDynamicData(
				m_impl->canonicalIB,
				m_impl->canonicalIBCapacity,
				m_impl->canonicalIBOffset,
				D3D11_BIND_INDEX_BUFFER,
				indices,
				indexBytes,
				4u,
				ibOffset))
		{
			return false;
		}
		m_impl->bindIndexBuffer(m_impl->canonicalIB, DXGI_FORMAT_R32_UINT, ibOffset);
		m_impl->context->DrawIndexed(indexCount, 0u, 0);
	}
	else
	{
		m_impl->context->Draw(vertexCount, 0u);
	}

	if (m_impl->activeTarget.colorTexture == RHI::kInvalidTexture && m_impl->msaaActive)
	{
		m_impl->msaaNeedsResolve = true;
	}
	return true;
}

bool D3D11Backend::drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw)
{
	if (!m_impl->deviceReady || !m_impl->context || !m_impl->ffpBillboardVS || !m_impl->ffpBillboardInputLayout ||
		!draw.instances || draw.instanceCount == 0u || !draw.vertexUniforms)
	{
		return false;
	}

	RHI::GfxVertexLayout dummyLayout;
	dummyLayout.fvfKey = 0x42u;
	dummyLayout.stride = static_cast<uint32_t>(sizeof(RHI::GfxBillboardInstanceData));
	dummyLayout.attributeCount = 1u;
	dummyLayout.attributes[0].semantic = RHI::GfxVertexAttrSemantic::Diffuse;
	dummyLayout.attributes[0].format = RHI::GfxVertexAttrFormat::ColorBGRA8;
	dummyLayout.attributes[0].offset = 12u;

	if (!m_impl->bindCommonState(true, draw.pipeline, &dummyLayout, draw.bindings, draw.vertexUniforms, RHI::kInvalidVertexShader, 2u))
	{
		return false;
	}

	const uint32_t instBytes = draw.instanceCount * static_cast<uint32_t>(sizeof(RHI::GfxBillboardInstanceData));
	uint32_t instOffset = 0u;
	if (!m_impl->appendDynamicData(
			m_impl->instanceVB,
			m_impl->instanceVBCapacity,
			m_impl->instanceVBOffset,
			D3D11_BIND_VERTEX_BUFFER,
			draw.instances,
			instBytes,
			16u,
			instOffset))
	{
		return false;
	}

	m_impl->bindVertexBuffer0(m_impl->instanceVB, static_cast<UINT>(sizeof(RHI::GfxBillboardInstanceData)), instOffset, false);
	m_impl->context->DrawInstanced(6u, draw.instanceCount, 0u, 0u);

	if (m_impl->activeTarget.colorTexture == RHI::kInvalidTexture && m_impl->msaaActive)
	{
		m_impl->msaaNeedsResolve = true;
	}
	return true;
}

bool D3D11Backend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_impl->deviceReady || !m_impl->renderPassActive || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}

	const D3D11BufferResource *vbRes = m_impl->findBuffer(draw.vertexBuffer);
	if (!vbRes || !vbRes->buffer)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	ID3D11Buffer *ib = nullptr;
	if (indexed)
	{
		const D3D11BufferResource *ibRes = m_impl->findBuffer(draw.indexBuffer);
		if (!ibRes || !ibRes->buffer)
		{
			return false;
		}
		ib = ibRes->buffer;
	}

	const bool instanced = (draw.vertexShader == RHI::kInvalidVertexShader &&
		draw.instanceData != nullptr &&
		draw.instanceCount > 1u &&
		m_impl->ffpInstancedVS != nullptr);

	if (!m_impl->bindCommonState(true, draw.pipeline, &draw.vertexLayout, draw.bindings, draw.vertexUniforms, draw.vertexShader, instanced ? 1u : 0u))
	{
		return false;
	}
	if (draw.vertexShader != RHI::kInvalidVertexShader && m_impl->vsCustomConstCB)
	{
		D3D11VsCustomConstantsBlock vsBlock;
		if (draw.vertexShaderConstants)
		{
			std::memcpy(vsBlock.constants, draw.vertexShaderConstants->data(), sizeof(vsBlock.constants));
		}
		if (draw.vertexUniforms)
		{
			std::memcpy(vsBlock.viewport, draw.vertexUniforms->viewport, sizeof(vsBlock.viewport));
			vsBlock.flags[0] = draw.vertexUniforms->fogEnable;
		}
		if (!m_impl->hasLastVsCustomBlock ||
			std::memcmp(&vsBlock, &m_impl->lastVsCustomBlock, sizeof(vsBlock)) != 0)
		{
			if (!m_impl->uploadConstantBuffer(m_impl->vsCustomConstCB, vsBlock))
			{
				return false;
			}
			m_impl->lastVsCustomBlock = vsBlock;
			m_impl->hasLastVsCustomBlock = true;
		}
	}

	m_impl->bindVertexBuffer0(vbRes->buffer, draw.vertexLayout.stride, draw.vertexOffsetBytes, true);

	if (instanced)
	{
		const uint32_t instBytes = draw.instanceCount * static_cast<uint32_t>(sizeof(RHI::GfxRigidInstanceData));
		uint32_t instOffset = 0u;
		if (!m_impl->appendDynamicData(
				m_impl->instanceVB,
				m_impl->instanceVBCapacity,
				m_impl->instanceVBOffset,
				D3D11_BIND_VERTEX_BUFFER,
				draw.instanceData,
				instBytes,
				16u,
				instOffset))
		{
			return false;
		}
		const UINT instStride = static_cast<UINT>(sizeof(RHI::GfxRigidInstanceData));
		m_impl->context->IASetVertexBuffers(2u, 1u, &m_impl->instanceVB, &instStride, &instOffset);
	}

	if (indexed)
	{
		const DXGI_FORMAT idxFmt = (draw.indexFormat == RHI::GfxIndexFormat::UInt32)
			? DXGI_FORMAT_R32_UINT
			: DXGI_FORMAT_R16_UINT;
		m_impl->bindIndexBuffer(ib, idxFmt, 0u);
		if (instanced)
		{
			m_impl->context->DrawIndexedInstanced(draw.indexCount, draw.instanceCount, draw.indexStart, draw.baseVertex, 0u);
		}
		else
		{
			m_impl->context->DrawIndexed(draw.indexCount, draw.indexStart, draw.baseVertex);
		}
	}
	else if (instanced)
	{
		m_impl->context->DrawInstanced(draw.vertexCount, draw.instanceCount, 0u, 0u);
	}
	else
	{
		m_impl->context->Draw(draw.vertexCount, 0u);
	}

	if (m_impl->activeTarget.colorTexture == RHI::kInvalidTexture && m_impl->msaaActive)
	{
		m_impl->msaaNeedsResolve = true;
	}
	return true;
}

bool D3D11Backend::present()
{
	if (!m_impl->deviceReady || !m_impl->swapChain || m_impl->deviceLost)
	{
		return false;
	}

	endPass();
	m_impl->resolveMsaaBackbufferIfNeeded();

	if (m_impl->gpuTimerFrameOpen)
	{
		auto &cur = m_impl->gpuTimers[m_impl->gpuTimerWriteIdx];
		if (cur.disjoint && cur.start && cur.end)
		{
			m_impl->context->End(cur.end);
			m_impl->context->End(cur.disjoint);
			cur.seq = m_impl->nextGpuTimerSeq++;
			cur.active = true;
		}
		m_impl->gpuTimerFrameOpen = false;
		m_impl->gpuTimerWriteIdx = (m_impl->gpuTimerWriteIdx + 1u) % Impl::kGpuTimerSlots;
	}
	uint64_t newestSeq = m_impl->lastGpuFrameSeq;
	uint64_t newestNs = 0u;
	for (auto &t : m_impl->gpuTimers)
	{
		if (!t.active || !t.disjoint || !t.start || !t.end)
		{
			continue;
		}
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
		const HRESULT hrDj = m_impl->context->GetData(t.disjoint, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH);
		if (hrDj == S_OK)
		{
			UINT64 t0 = 0u, t1 = 0u;
			if (!dj.Disjoint && dj.Frequency > 0u &&
				m_impl->context->GetData(t.start, &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
				m_impl->context->GetData(t.end, &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
				t1 > t0)
			{
				const double deltaNs = static_cast<double>(t1 - t0) * 1.0e9 / static_cast<double>(dj.Frequency);
				if (deltaNs > 0.0 && deltaNs < 1.0e10 && t.seq > newestSeq)
				{
					newestSeq = t.seq;
					newestNs = static_cast<uint64_t>(deltaNs);
				}
			}
			t.active = false;
			t.seq = 0u;
		}
	}
	if (newestSeq > m_impl->lastGpuFrameSeq && newestNs > 0u)
	{
		m_impl->lastGpuFrameSeq = newestSeq;
		m_impl->lastGpuFrameTimeNs = newestNs;
	}

	const UINT syncInterval = (m_impl->swapchainDesc.presentInterval > 0u)
		? (std::min)(m_impl->swapchainDesc.presentInterval, 4u)
		: 0u;
	const UINT presentFlags = (syncInterval == 0u && m_impl->flipModelActive && m_impl->allowTearingSupported)
		? DXGI_PRESENT_ALLOW_TEARING
		: 0u;

	const HRESULT hr = m_impl->swapChain->Present(syncInterval, presentFlags);
	if (hr == DXGI_STATUS_OCCLUDED)
	{
		m_impl->swapOccluded = true;
		return true;
	}
	if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
	{
		const HRESULT reason = m_impl->device ? m_impl->device->GetDeviceRemovedReason() : hr;
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "D3D11 device lost in Present (hr=0x%08lx reason=0x%08lx)",
			static_cast<unsigned long>(hr), static_cast<unsigned long>(reason));
		m_impl->setError(errBuf);
		fprintf(stderr, "[GXGFX] %s\n", errBuf);
		fflush(stderr);
		m_impl->deviceLost = true;
		return false;
	}
	if (FAILED(hr))
	{
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "IDXGISwapChain::Present failed (hr=0x%08lx)", static_cast<unsigned long>(hr));
		m_impl->setError(errBuf);
		return false;
	}
	m_impl->swapOccluded = false;
	return true;
}

uint64_t D3D11Backend::queryLastGpuFrameTimeNs() const
{
	return m_impl ? m_impl->lastGpuFrameTimeNs : 0u;
}

uint64_t D3D11Backend::queryLastGpuFrameSample(uint64_t *outSeq) const
{
	if (!m_impl)
	{
		if (outSeq) *outSeq = 0u;
		return 0u;
	}
	if (outSeq) *outSeq = m_impl->lastGpuFrameSeq;
	return m_impl->lastGpuFrameTimeNs;
}

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
