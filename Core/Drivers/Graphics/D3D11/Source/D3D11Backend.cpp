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
#include <dxgi.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <array>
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

template <typename T>
void safeRelease(T *&ptr)
{
	if (ptr)
	{
		ptr->Release();
		ptr = nullptr;
	}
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
	if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u)
	{
		return GpuDeviceKind::Cpu;
	}
	// Intel integrated GPUs typically report small dedicated VRAM (<= 256 MB) and share system RAM.
	if (desc.VendorId == 0x8086u && desc.DedicatedVideoMemory <= (256ull * 1024ull * 1024ull))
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
		case RHI::GfxPixelFormat::RGBA8Unorm:    return DXGI_FORMAT_R8G8B8A8_UNORM;
		case RHI::GfxPixelFormat::BGRA8Unorm:    return DXGI_FORMAT_B8G8R8A8_UNORM;
		case RHI::GfxPixelFormat::BC1RGBAUnorm:  return DXGI_FORMAT_BC1_UNORM;
		case RHI::GfxPixelFormat::BC2RGBAUnorm:  return DXGI_FORMAT_BC2_UNORM;
		case RHI::GfxPixelFormat::BC3RGBAUnorm:  return DXGI_FORMAT_BC3_UNORM;
		case RHI::GfxPixelFormat::Depth24Stencil8: return DXGI_FORMAT_D24_UNORM_S8_UINT;
		default:                                 return DXGI_FORMAT_UNKNOWN;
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
	uint32_t flags = layout.preTransformed ? kD3D11FvfFlag_PreTransformed : 0u;
	for (uint32_t i = 0u; i < layout.attributeCount; ++i)
	{
		switch (layout.attributes[i].semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kD3D11FvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kD3D11FvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kD3D11FvfFlag_HasSpecular; break;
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
		((pipeline.colorWriteMask & 0x0fu) << 11u);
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

uint64_t samplerKeyFromState(const RHI::GfxSamplerState &state)
{
	uint64_t key = 0u;
	key |= (static_cast<uint64_t>(state.addressU) & 0x3ull);
	key |= (static_cast<uint64_t>(state.addressV) & 0x3ull) << 2u;
	key |= (static_cast<uint64_t>(state.magFilter) & 0x3ull) << 4u;
	key |= (static_cast<uint64_t>(state.minFilter) & 0x3ull) << 6u;
	key |= (static_cast<uint64_t>(state.mipFilter) & 0x3ull) << 8u;
	key |= (state.mipDisable ? 1ull : 0ull) << 10u;
	key |= (state.anisotropic ? 1ull : 0ull) << 11u;
	key |= (static_cast<uint64_t>(state.maxMipLevel) & 0xffull) << 12u;
	key |= (static_cast<uint64_t>(state.maxAnisotropy) & 0xffull) << 20u;
	return key;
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

struct D3D11TextureResource
{
	RHI::GfxTextureDesc desc = {};
	DXGI_FORMAT dxgiFormat = DXGI_FORMAT_UNKNOWN;
	bool isDepth = false;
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
};

} // namespace

struct D3D11Backend::Impl
{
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

	ID3D11Texture2D *backbufferTex = nullptr;
	ID3D11RenderTargetView *backbufferRTV = nullptr;
	ID3D11Texture2D *defaultDepthTex = nullptr;
	ID3D11DepthStencilView *defaultDSV = nullptr;

	ID3D11Texture2D *offscreenDepthTex = nullptr;
	ID3D11DepthStencilView *offscreenDepthDSV = nullptr;
	uint32_t offscreenDepthW = 0u;
	uint32_t offscreenDepthH = 0u;

	ID3D11VertexShader *canonicalVS = nullptr;
	ID3D11VertexShader *ffpVS = nullptr;
	ID3D11PixelShader *combinerPS = nullptr;
	ID3DBlob *ffpVSBytecode = nullptr;
	ID3D11InputLayout *canonicalInputLayout = nullptr;
	ID3D11Buffer *dummyAttrVB = nullptr;
	ID3D11Buffer *vsCB = nullptr;
	ID3D11Buffer *psCB = nullptr;

	ID3D11Texture2D *fallbackTexture = nullptr;
	ID3D11ShaderResourceView *fallbackSRV = nullptr;

	ID3D11Buffer *canonicalVB = nullptr;
	uint32_t canonicalVBCapacity = 0u;
	uint32_t canonicalVBOffset = 0u;

	ID3D11Buffer *canonicalIB = nullptr;
	uint32_t canonicalIBCapacity = 0u;
	uint32_t canonicalIBOffset = 0u;

	std::unordered_map<uint32_t, ID3D11BlendState *> blendCache;
	std::unordered_map<uint64_t, ID3D11DepthStencilState *> depthStencilCache;
	std::unordered_map<uint32_t, ID3D11RasterizerState *> rasterizerCache;
	std::unordered_map<uint64_t, ID3D11SamplerState *> samplerCache;
	std::unordered_map<uint32_t, ID3D11InputLayout *> ffpInputLayoutCache;

	std::unordered_map<RHI::TextureHandle, D3D11TextureResource> textures;
	std::unordered_map<RHI::BufferHandle, D3D11BufferResource> buffers;
	RHI::TextureHandle nextTextureHandle = 1u;
	RHI::BufferHandle nextBufferHandle = 1u;

	RHI::GfxAdapterInfo adapterInfo = {};
	RHI::GfxSwapchainDesc swapchainDesc = {};
	uint32_t swapchainWidth = 1024u;
	uint32_t swapchainHeight = 768u;
	bool adapterInitialized = false;
	bool deviceReady = false;
	bool renderPassActive = false;
	RHI::GfxRenderTargetBinding activeTarget = {};
	RHI::GfxViewport activeViewport = {};
	bool hasActiveViewport = false;

	D3D11VertexUniformBlock lastVsBlock = {};
	bool hasLastVsBlock = false;
	RHI::GfxCombinerUniforms lastPsUniforms = {};
	bool hasLastPsUniforms = false;
	uint32_t boundBlendKey = UINT32_MAX;
	uint64_t boundDepthStencilKey = UINT64_MAX;
	uint32_t boundStencilRef = UINT32_MAX;
	uint32_t boundCullKey = UINT32_MAX;
	ID3D11InputLayout *boundInputLayout = nullptr;
	ID3D11VertexShader *boundVS = nullptr;
	ID3D11PixelShader *boundPS = nullptr;
	D3D11_PRIMITIVE_TOPOLOGY boundTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
	std::array<ID3D11ShaderResourceView *, 4> boundSRVs = {};
	std::array<ID3D11SamplerState *, 4> boundSamplers = {};

	std::string lastError;

	bool loadModules()
	{
		if (!dxgiLib)
		{
			dxgiLib = loadSystemDll(L"dxgi.dll", &loadedDxgiPath);
			if (!dxgiLib)
			{
				lastError = "Failed to load System32\\dxgi.dll";
				return false;
			}
			createDXGIFactory1 = reinterpret_cast<PfnCreateDXGIFactory1>(
				GetProcAddress(dxgiLib, "CreateDXGIFactory1"));
			if (!createDXGIFactory1)
			{
				lastError = "Failed to resolve CreateDXGIFactory1 in dxgi.dll";
				return false;
			}
		}

		if (!d3d11Lib)
		{
			d3d11Lib = loadSystemDll(L"d3d11.dll", &loadedD3D11Path);
			if (!d3d11Lib)
			{
				lastError = "Failed to load System32\\d3d11.dll";
				return false;
			}
			d3d11CreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
				GetProcAddress(d3d11Lib, "D3D11CreateDevice"));
			if (!d3d11CreateDevice)
			{
				lastError = "Failed to resolve D3D11CreateDevice in d3d11.dll";
				return false;
			}
		}

		if (!d3dCompilerLib)
		{
			d3dCompilerLib = loadD3DCompilerModule(d3dCompile);
			if (!d3dCompilerLib || !d3dCompile)
			{
				lastError = "Failed to load d3dcompiler_47.dll (D3DCompile)";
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
		hasLastVsBlock = false;
		hasLastPsUniforms = false;
		boundBlendKey = UINT32_MAX;
		boundDepthStencilKey = UINT64_MAX;
		boundStencilRef = UINT32_MAX;
		boundCullKey = UINT32_MAX;
		boundInputLayout = nullptr;
		boundVS = nullptr;
		boundPS = nullptr;
		boundTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
		boundSRVs.fill(nullptr);
		boundSamplers.fill(nullptr);
		hasActiveViewport = false;
	}

	bool compileShader(const char *source, const char *target, ID3DBlob **outBlob)
	{
		if (!d3dCompile || !source || !target || !outBlob)
		{
			return false;
		}
		ID3DBlob *errBlob = nullptr;
		const HRESULT hr = d3dCompile(
			source,
			std::strlen(source),
			nullptr,
			nullptr,
			nullptr,
			"main",
			target,
			D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
			0u,
			outBlob,
			&errBlob);
		if (FAILED(hr))
		{
			if (errBlob && errBlob->GetBufferPointer())
			{
				lastError = static_cast<const char *>(errBlob->GetBufferPointer());
				fprintf(stderr, "ERROR: D3D11 shader compile (%s) failed: %s\n", target, lastError.c_str());
			}
			else
			{
				lastError = "D3DCompile failed";
			}
			safeRelease(errBlob);
			return false;
		}
		safeRelease(errBlob);
		return true;
	}

	bool createShadersAndSharedResources()
	{
		ID3DBlob *canonBlob = nullptr;
		ID3DBlob *psBlob = nullptr;
		if (!compileShader(getCanonicalVertexShaderHlsl(), "vs_4_0", &canonBlob))
		{
			return false;
		}
		if (!compileShader(getFfpVertexShaderHlsl(), "vs_4_0", &ffpVSBytecode))
		{
			safeRelease(canonBlob);
			return false;
		}
		if (!compileShader(getCombinerPixelShaderHlsl(), "ps_4_0", &psBlob))
		{
			safeRelease(canonBlob);
			return false;
		}

		if (FAILED(device->CreateVertexShader(canonBlob->GetBufferPointer(), canonBlob->GetBufferSize(), nullptr, &canonicalVS)) ||
			FAILED(device->CreateVertexShader(ffpVSBytecode->GetBufferPointer(), ffpVSBytecode->GetBufferSize(), nullptr, &ffpVS)) ||
			FAILED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &combinerPS)))
		{
			safeRelease(canonBlob);
			safeRelease(psBlob);
			lastError = "Failed to create D3D11 shader objects";
			return false;
		}
		safeRelease(psBlob);

		static constexpr D3D11_INPUT_ELEMENT_DESC kCanonicalElements[] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(RHI::GfxCanonicalVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(RHI::GfxCanonicalVertex, color),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[0]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[1]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[2]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(RHI::GfxCanonicalVertex, uv[3]),    D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 4, DXGI_FORMAT_R32_FLOAT,          0, offsetof(RHI::GfxCanonicalVertex, fog),      D3D11_INPUT_PER_VERTEX_DATA, 0 },
		};
		const HRESULT ilHr = device->CreateInputLayout(
			kCanonicalElements,
			static_cast<UINT>(std::size(kCanonicalElements)),
			canonBlob->GetBufferPointer(),
			canonBlob->GetBufferSize(),
			&canonicalInputLayout);
		safeRelease(canonBlob);
		if (FAILED(ilHr))
		{
			lastError = "Failed to create canonical D3D11 input layout";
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
			lastError = "Failed to create dummy vertex buffer";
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
			!createDynamicCB(sizeof(RHI::GfxCombinerUniforms), &psCB))
		{
			lastError = "Failed to create D3D11 constant buffers";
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
			lastError = "Failed to create fallback 1x1 texture";
			return false;
		}

		return true;
	}

	bool createBackbufferResources(uint32_t width, uint32_t height)
	{
		if (FAILED(swapChain->GetBuffer(0u, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&backbufferTex))) ||
			FAILED(device->CreateRenderTargetView(backbufferTex, nullptr, &backbufferRTV)))
		{
			lastError = "Failed to create D3D11 backbuffer render target view";
			return false;
		}

		D3D11_TEXTURE2D_DESC depthDesc = {};
		depthDesc.Width = (std::max)(1u, width);
		depthDesc.Height = (std::max)(1u, height);
		depthDesc.MipLevels = 1u;
		depthDesc.ArraySize = 1u;
		depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		depthDesc.SampleDesc.Count = 1u;
		depthDesc.Usage = D3D11_USAGE_DEFAULT;
		depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		if (FAILED(device->CreateTexture2D(&depthDesc, nullptr, &defaultDepthTex)) ||
			FAILED(device->CreateDepthStencilView(defaultDepthTex, nullptr, &defaultDSV)))
		{
			lastError = "Failed to create D3D11 default depth-stencil buffer";
			return false;
		}

		swapchainWidth = (std::max)(1u, width);
		swapchainHeight = (std::max)(1u, height);
		return true;
	}

	void releaseBackbufferResources()
	{
		safeRelease(backbufferRTV);
		safeRelease(backbufferTex);
		safeRelease(defaultDSV);
		safeRelease(defaultDepthTex);
		safeRelease(offscreenDepthDSV);
		safeRelease(offscreenDepthTex);
		offscreenDepthW = 0u;
		offscreenDepthH = 0u;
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

	bool ensureDynamicBuffer(ID3D11Buffer *&buf, uint32_t &capacity, uint32_t &offset, UINT bindFlag, uint32_t requiredBytes)
	{
		if (!buf || requiredBytes > capacity)
		{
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
			return it->second;
		}
		D3D11_BLEND_DESC desc = {};
		desc.RenderTarget[0].BlendEnable = pipeline.alphaBlendEnable ? TRUE : FALSE;
		desc.RenderTarget[0].SrcBlend = toD3D11Blend(pipeline.srcBlend);
		desc.RenderTarget[0].DestBlend = toD3D11Blend(pipeline.dstBlend);
		desc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		desc.RenderTarget[0].SrcBlendAlpha = toD3D11AlphaBlend(pipeline.srcBlend);
		desc.RenderTarget[0].DestBlendAlpha = toD3D11AlphaBlend(pipeline.dstBlend);
		desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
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
			fprintf(stderr, "[GXGFX] CreateBlendState failed hr=0x%08lx enable=%d src=%d dst=%d srcA=%d dstA=%d\n",
				static_cast<unsigned long>(hr),
				static_cast<int>(desc.RenderTarget[0].BlendEnable),
				static_cast<int>(desc.RenderTarget[0].SrcBlend),
				static_cast<int>(desc.RenderTarget[0].DestBlend),
				static_cast<int>(desc.RenderTarget[0].SrcBlendAlpha),
				static_cast<int>(desc.RenderTarget[0].DestBlendAlpha));
			fflush(stderr);
			return nullptr;
		}
		blendCache.emplace(key, state);
		return state;
	}

	ID3D11DepthStencilState *getOrCreateDepthStencilState(const RHI::GfxPipelineState &pipeline, uint64_t key)
	{
		const auto it = depthStencilCache.find(key);
		if (it != depthStencilCache.end())
		{
			return it->second;
		}
		D3D11_DEPTH_STENCIL_DESC desc = {};
		desc.DepthEnable = pipeline.depthTestEnable ? TRUE : FALSE;
		desc.DepthWriteMask = pipeline.depthWriteEnable ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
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
		depthStencilCache.emplace(key, state);
		return state;
	}

	ID3D11RasterizerState *getOrCreateRasterizerState(RHI::GfxCullMode cullMode)
	{
		const uint32_t key = static_cast<uint32_t>(cullMode);
		const auto it = rasterizerCache.find(key);
		if (it != rasterizerCache.end())
		{
			return it->second;
		}
		D3D11_RASTERIZER_DESC desc = {};
		desc.FillMode = D3D11_FILL_SOLID;
		desc.CullMode = toD3D11CullMode(cullMode);
		desc.FrontCounterClockwise = FALSE; // D3D8 clockwise front faces
		desc.DepthClipEnable = TRUE;

		ID3D11RasterizerState *state = nullptr;
		if (FAILED(device->CreateRasterizerState(&desc, &state)))
		{
			return nullptr;
		}
		rasterizerCache.emplace(key, state);
		return state;
	}

	ID3D11SamplerState *getOrCreateSamplerState(const RHI::GfxSamplerState &state)
	{
		const uint64_t key = samplerKeyFromState(state);
		const auto it = samplerCache.find(key);
		if (it != samplerCache.end())
		{
			return it->second;
		}
		D3D11_SAMPLER_DESC desc = {};
		desc.Filter = toD3D11Filter(state);
		desc.AddressU = toD3D11AddressMode(state.addressU);
		desc.AddressV = toD3D11AddressMode(state.addressV);
		desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		desc.MaxAnisotropy = state.anisotropic ? (std::max)(1u, (std::min)(state.maxAnisotropy, 16u)) : 1u;
		desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		desc.MinLOD = 0.0f;
		desc.MaxLOD = state.mipDisable ? 0.0f : D3D11_FLOAT32_MAX;

		ID3D11SamplerState *sampler = nullptr;
		if (FAILED(device->CreateSamplerState(&desc, &sampler)))
		{
			return nullptr;
		}
		samplerCache.emplace(key, sampler);
		return sampler;
	}

	ID3D11InputLayout *getOrCreateFfpInputLayout(const RHI::GfxVertexLayout &layout)
	{
		const auto it = ffpInputLayoutCache.find(layout.fvfKey);
		if (it != ffpInputLayoutCache.end())
		{
			return it->second;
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

		std::array<D3D11_INPUT_ELEMENT_DESC, 8> elements = {};
		for (size_t i = 0u; i < elements.size(); ++i)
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

		ID3D11InputLayout *il = nullptr;
		if (FAILED(device->CreateInputLayout(
				elements.data(),
				static_cast<UINT>(elements.size()),
				ffpVSBytecode->GetBufferPointer(),
				ffpVSBytecode->GetBufferSize(),
				&il)))
		{
			return nullptr;
		}
		ffpInputLayoutCache.emplace(layout.fvfKey, il);
		return il;
	}

	bool bindCommonState(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxVertexLayout *vertexLayout,
		const RHI::GfxDrawBindings &bindings,
		const RHI::GfxVertexUniforms *vertexUniforms)
	{
		ID3D11InputLayout *inputLayout = isFfp
			? (vertexLayout ? getOrCreateFfpInputLayout(*vertexLayout) : nullptr)
			: canonicalInputLayout;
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

		ID3D11VertexShader *vs = isFfp ? ffpVS : canonicalVS;
		if (boundVS != vs)
		{
			context->VSSetShader(vs, nullptr, 0u);
			boundVS = vs;
		}
		if (boundPS != combinerPS)
		{
			context->PSSetShader(combinerPS, nullptr, 0u);
			boundPS = combinerPS;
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

		const uint32_t cullKey = static_cast<uint32_t>(pipeline.cullMode);
		if (boundCullKey != cullKey)
		{
			ID3D11RasterizerState *rs = getOrCreateRasterizerState(pipeline.cullMode);
			if (!rs)
			{
				return false;
			}
			context->RSSetState(rs);
			boundCullKey = cullKey;
		}

		if (isFfp && vertexUniforms && vertexLayout)
		{
			const uint32_t fvfFlags = fvfFlagsFromLayout(*vertexLayout);
			const D3D11VertexUniformBlock vsBlock = packD3D11VertexUniformBlock(*vertexUniforms, fvfFlags);
			if (!hasLastVsBlock || std::memcmp(&vsBlock, &lastVsBlock, sizeof(vsBlock)) != 0)
			{
				if (!uploadConstantBuffer(vsCB, vsBlock))
				{
					return false;
				}
				context->VSSetConstantBuffers(0u, 1u, &vsCB);
				lastVsBlock = vsBlock;
				hasLastVsBlock = true;
			}
		}

		if (!hasLastPsUniforms ||
			std::memcmp(&bindings.uniforms, &lastPsUniforms, sizeof(bindings.uniforms)) != 0)
		{
			if (!uploadConstantBuffer(psCB, bindings.uniforms))
			{
				return false;
			}
			context->PSSetConstantBuffers(0u, 1u, &psCB);
			lastPsUniforms = bindings.uniforms;
			hasLastPsUniforms = true;
		}

		std::array<ID3D11ShaderResourceView *, 4> srvs = {};
		std::array<ID3D11SamplerState *, 4> samplers = {};
		for (size_t s = 0u; s < 4u; ++s)
		{
			ID3D11ShaderResourceView *srv = fallbackSRV;
			if (bindings.textures[s] != RHI::kInvalidTexture)
			{
				const auto texIt = textures.find(bindings.textures[s]);
				if (texIt != textures.end() && texIt->second.srv)
				{
					srv = texIt->second.srv;
				}
			}
			srvs[s] = srv;
			samplers[s] = getOrCreateSamplerState(bindings.samplers[s]);
			if (!samplers[s])
			{
				return false;
			}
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
		if (SUCCEEDED(factory->EnumAdapters1(0u, &adapter)) && adapter)
		{
			hasAdapter = true;
			adapter->Release();
		}
		factory->Release();
	}

	FreeLibrary(d3dCompiler);
	FreeLibrary(d3d11);
	FreeLibrary(dxgi);

	if (!hasAdapter)
	{
		writeReason(reasonBuffer, reasonSize, "No DXGI graphics adapter available");
		return false;
	}
	writeReason(reasonBuffer, reasonSize, "");
	return true;
}

D3D11Backend::D3D11Backend() :
	m_impl(std::make_unique<Impl>())
{
}

D3D11Backend::~D3D11Backend()
{
	destroyDevice();
}

const std::string &D3D11Backend::lastError() const
{
	return m_impl->lastError;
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
		m_impl->lastError = "CreateDXGIFactory1 failed";
		m_impl->unloadModules();
		return false;
	}

	std::vector<IDXGIAdapter1 *> adapters;
	std::vector<DXGI_ADAPTER_DESC1> descs;
	std::vector<GpuCandidate> candidates;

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

	const int chosenIdx = chooseBestGpu(candidates.data(), candidates.size());
	if (adapters.empty() || chosenIdx < 0)
	{
		for (IDXGIAdapter1 *ad : adapters)
		{
			ad->Release();
		}
		safeRelease(m_impl->factory);
		m_impl->unloadModules();
		m_impl->lastError = "No usable DXGI adapters enumerated";
		return false;
	}

	const size_t chosen = static_cast<size_t>(chosenIdx);
	m_impl->adapter = adapters[chosen];
	m_impl->adapter->AddRef();
	for (IDXGIAdapter1 *ad : adapters)
	{
		ad->Release();
	}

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
	info.supportsMSAA4x = false;
	info.supportsGpuFixedFunction = true;

	IDXGIOutput *output = nullptr;
	if (SUCCEEDED(m_impl->adapter->EnumOutputs(0u, &output)) && output)
	{
		UINT modeCount = 0u;
		if (SUCCEEDED(output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0u, &modeCount, nullptr)) && modeCount > 0u)
		{
			std::vector<DXGI_MODE_DESC> dxgiModes(modeCount);
			if (SUCCEEDED(output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0u, &modeCount, dxgiModes.data())))
			{
				for (UINT m = 0u; m < modeCount; ++m)
				{
					const uint32_t w = dxgiModes[m].Width;
					const uint32_t h = dxgiModes[m].Height;
					const uint32_t hz = dxgiModes[m].RefreshRate.Denominator > 0u
						? (dxgiModes[m].RefreshRate.Numerator / dxgiModes[m].RefreshRate.Denominator)
						: 60u;
					if (w < 640u || h < 480u)
					{
						continue;
					}
					const bool duplicate = std::any_of(
						info.displayModes.begin(),
						info.displayModes.end(),
						[w, h, hz](const RHI::GfxDisplayMode &existing) {
							return existing.width == w && existing.height == h && existing.refreshRate == hz;
						});
					if (!duplicate)
					{
						info.displayModes.push_back({ w, h, hz ? hz : 60u });
					}
				}
			}
		}
		output->Release();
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
	info.defaultDisplayMode = { 1024u, 768u, 60u };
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
	destroyDevice();

	if (!m_impl->adapterInitialized && !initializeAdapter())
	{
		return false;
	}

	HWND hwnd = resolveTargetWindow(desc.nativeWindow);
	if (!hwnd)
	{
		m_impl->lastError = "No valid HWND provided for Direct3D 11 swapchain";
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
		// Retry without debug layer if Graphics Tools optional feature is not installed.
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
		m_impl->lastError = errBuf;
		fprintf(stderr, "[GXGFX] d3d11=%ls dxgi=%ls FAILED: %s\n",
			m_impl->loadedD3D11Path.c_str(), m_impl->loadedDxgiPath.c_str(), errBuf);
		fflush(stderr);
		destroyDevice();
		return false;
	}

	const uint32_t width = (std::max)(1u, desc.width);
	const uint32_t height = (std::max)(1u, desc.height);

	DXGI_SWAP_CHAIN_DESC scDesc = {};
	scDesc.BufferDesc.Width = width;
	scDesc.BufferDesc.Height = height;
	scDesc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	scDesc.SampleDesc.Count = 1u;
	scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	scDesc.BufferCount = 2u;
	scDesc.OutputWindow = hwnd;
	scDesc.Windowed = TRUE;
	scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	scDesc.Flags = 0u;

	hr = m_impl->factory->CreateSwapChain(m_impl->device, &scDesc, &m_impl->swapChain);
	if (FAILED(hr) || !m_impl->swapChain)
	{
		// Fallback for Windows 7 / older DXGI runtimes without FLIP_DISCARD.
		scDesc.BufferCount = 1u;
		scDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
		hr = m_impl->factory->CreateSwapChain(m_impl->device, &scDesc, &m_impl->swapChain);
	}
	if (FAILED(hr) || !m_impl->swapChain)
	{
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "IDXGIFactory1::CreateSwapChain failed (hr=0x%08lx)", static_cast<unsigned long>(hr));
		m_impl->lastError = errBuf;
		fprintf(stderr, "[GXGFX] d3d11=%ls dxgi=%ls FAILED: %s\n",
			m_impl->loadedD3D11Path.c_str(), m_impl->loadedDxgiPath.c_str(), errBuf);
		fflush(stderr);
		destroyDevice();
		return false;
	}

	m_impl->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

	if (!m_impl->createBackbufferResources(width, height) ||
		!m_impl->createShadersAndSharedResources())
	{
		destroyDevice();
		return false;
	}

	m_impl->swapchainDesc = desc;
	m_impl->swapchainDesc.width = width;
	m_impl->swapchainDesc.height = height;
	m_impl->deviceReady = true;
	m_impl->resetCachedState();

	fprintf(stderr, "[GXGFX] d3d11=%ls dxgi=%ls\n",
		m_impl->loadedD3D11Path.c_str(),
		m_impl->loadedDxgiPath.c_str());
	fprintf(stderr, "[GXGFX] backend=d3d11 adapter=\"%s\" feature_level=0x%x\n",
		m_impl->adapterInfo.description.c_str(),
		static_cast<unsigned>(achievedLevel));
	fflush(stderr);
	return true;
}

void D3D11Backend::destroyDevice()
{
	if (m_impl->context)
	{
		m_impl->context->ClearState();
		m_impl->context->Flush();
	}

	for (auto &kv : m_impl->textures)
	{
		for (ID3D11RenderTargetView *rtv : kv.second.mipRtvs)
		{
			safeRelease(rtv);
		}
		safeRelease(kv.second.dsv);
		safeRelease(kv.second.srv);
		safeRelease(kv.second.texture);
	}
	m_impl->textures.clear();

	for (auto &kv : m_impl->buffers)
	{
		safeRelease(kv.second.buffer);
	}
	m_impl->buffers.clear();

	for (auto &kv : m_impl->blendCache)        { safeRelease(kv.second); }
	for (auto &kv : m_impl->depthStencilCache) { safeRelease(kv.second); }
	for (auto &kv : m_impl->rasterizerCache)   { safeRelease(kv.second); }
	for (auto &kv : m_impl->samplerCache)      { safeRelease(kv.second); }
	for (auto &kv : m_impl->ffpInputLayoutCache) { safeRelease(kv.second); }
	m_impl->blendCache.clear();
	m_impl->depthStencilCache.clear();
	m_impl->rasterizerCache.clear();
	m_impl->samplerCache.clear();
	m_impl->ffpInputLayoutCache.clear();

	safeRelease(m_impl->canonicalVB);
	safeRelease(m_impl->canonicalIB);
	m_impl->canonicalVBCapacity = 0u;
	m_impl->canonicalVBOffset = 0u;
	m_impl->canonicalIBCapacity = 0u;
	m_impl->canonicalIBOffset = 0u;

	safeRelease(m_impl->fallbackSRV);
	safeRelease(m_impl->fallbackTexture);
	safeRelease(m_impl->vsCB);
	safeRelease(m_impl->psCB);
	safeRelease(m_impl->dummyAttrVB);
	safeRelease(m_impl->canonicalInputLayout);
	safeRelease(m_impl->ffpVSBytecode);
	safeRelease(m_impl->combinerPS);
	safeRelease(m_impl->ffpVS);
	safeRelease(m_impl->canonicalVS);

	m_impl->releaseBackbufferResources();

	safeRelease(m_impl->swapChain);
	safeRelease(m_impl->context);
	safeRelease(m_impl->device);
	safeRelease(m_impl->adapter);
	safeRelease(m_impl->factory);
	m_impl->unloadModules();

	m_impl->adapterInitialized = false;
	m_impl->deviceReady = false;
	m_impl->renderPassActive = false;
	m_impl->resetCachedState();
}

bool D3D11Backend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	if (!m_impl->deviceReady || !m_impl->swapChain)
	{
		return createDevice(desc);
	}

	endPass();
	m_impl->context->OMSetRenderTargets(0u, nullptr, nullptr);
	m_impl->releaseBackbufferResources();
	m_impl->context->Flush();

	const uint32_t width = (std::max)(1u, desc.width);
	const uint32_t height = (std::max)(1u, desc.height);
	const HRESULT hr = m_impl->swapChain->ResizeBuffers(0u, width, height, DXGI_FORMAT_UNKNOWN, 0u);
	if (FAILED(hr))
	{
		char errBuf[128] = "";
		std::snprintf(errBuf, sizeof(errBuf), "IDXGISwapChain::ResizeBuffers failed (hr=0x%08lx)", static_cast<unsigned long>(hr));
		m_impl->lastError = errBuf;
		fprintf(stderr, "[GXGFX] %s\n", errBuf);
		fflush(stderr);
		return false;
	}

	if (!m_impl->createBackbufferResources(width, height))
	{
		return false;
	}

	m_impl->swapchainDesc = desc;
	m_impl->swapchainDesc.width = width;
	m_impl->swapchainDesc.height = height;
	m_impl->resetCachedState();
	return true;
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
	const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);

	D3D11_TEXTURE2D_DESC texDesc = {};
	texDesc.Width = desc.width;
	texDesc.Height = desc.height;
	texDesc.MipLevels = mipLevels;
	texDesc.ArraySize = 1u;
	texDesc.Format = dxgiFmt;
	texDesc.SampleDesc.Count = 1u;
	texDesc.Usage = D3D11_USAGE_DEFAULT;
	if (isDepth)
	{
		texDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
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
		if (FAILED(m_impl->device->CreateDepthStencilView(tex, nullptr, &res.dsv)))
		{
			safeRelease(tex);
			return RHI::kInvalidTexture;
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

	const RHI::TextureHandle handle = m_impl->nextTextureHandle++;
	m_impl->textures.emplace(handle, std::move(res));
	return handle;
}

void D3D11Backend::destroyTexture(RHI::TextureHandle handle)
{
	const auto it = m_impl->textures.find(handle);
	if (it == m_impl->textures.end())
	{
		return;
	}
	if (m_impl->renderPassActive &&
		(m_impl->activeTarget.colorTexture == handle || m_impl->activeTarget.depthTexture == handle))
	{
		endPass();
	}
	if (it->second.srv)
	{
		for (size_t s = 0u; s < m_impl->boundSRVs.size(); ++s)
		{
			if (m_impl->boundSRVs[s] == it->second.srv)
			{
				m_impl->boundSRVs[s] = nullptr;
				ID3D11ShaderResourceView *nullSrv = nullptr;
				m_impl->context->PSSetShaderResources(static_cast<UINT>(s), 1u, &nullSrv);
			}
		}
	}
	for (ID3D11RenderTargetView *rtv : it->second.mipRtvs)
	{
		safeRelease(rtv);
	}
	safeRelease(it->second.dsv);
	safeRelease(it->second.srv);
	safeRelease(it->second.texture);
	m_impl->textures.erase(it);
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
	const auto it = m_impl->textures.find(handle);
	if (it == m_impl->textures.end() || !it->second.texture || !data || !width || !height || !rowCount)
	{
		return false;
	}
	D3D11TextureResource &res = it->second;
	if (mipLevel >= res.desc.mipLevels || res.isDepth)
	{
		return false;
	}
	(void)isCompressedFormat(res.desc.format);
	m_impl->context->UpdateSubresource(res.texture, mipLevel, nullptr, data, rowPitch, 0u);
	return true;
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
	if (desc.usage == RHI::GfxBufferUsage::Dynamic)
	{
		res.shadow.resize(desc.sizeBytes, 0u);
	}

	const RHI::BufferHandle handle = m_impl->nextBufferHandle++;
	m_impl->buffers.emplace(handle, std::move(res));
	return handle;
}

void D3D11Backend::destroyBuffer(RHI::BufferHandle handle)
{
	const auto it = m_impl->buffers.find(handle);
	if (it == m_impl->buffers.end())
	{
		return;
	}
	safeRelease(it->second.buffer);
	m_impl->buffers.erase(it);
}

bool D3D11Backend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	const auto it = m_impl->buffers.find(handle);
	if (it == m_impl->buffers.end() || !it->second.buffer || !data || !sizeBytes)
	{
		return false;
	}
	D3D11BufferResource &res = it->second;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return false;
	}

	if (res.desc.usage == RHI::GfxBufferUsage::Dynamic)
	{
		std::memcpy(res.shadow.data() + offsetBytes, data, sizeBytes);

		if (mode == RHI::GfxBufferUpdateMode::NoOverwrite)
		{
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (FAILED(m_impl->context->Map(res.buffer, 0u, D3D11_MAP_WRITE_NO_OVERWRITE, 0u, &mapped)))
			{
				return false;
			}
			std::memcpy(static_cast<uint8_t *>(mapped.pData) + offsetBytes, data, sizeBytes);
			m_impl->context->Unmap(res.buffer, 0u);
			return true;
		}

		// D3D11 DISCARD invalidates the entire dynamic buffer; upload full shadow if partial Default update.
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(m_impl->context->Map(res.buffer, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)))
		{
			return false;
		}
		if (mode == RHI::GfxBufferUpdateMode::Default && (offsetBytes != 0u || sizeBytes < res.desc.sizeBytes))
		{
			std::memcpy(mapped.pData, res.shadow.data(), res.desc.sizeBytes);
		}
		else
		{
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

bool D3D11Backend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_impl->deviceReady)
	{
		return false;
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

	// Unbind PS SRVs before binding an offscreen texture as an RTV to prevent D3D11 hazard unbinding.
	ID3D11ShaderResourceView *nullSrvs[4] = {};
	m_impl->context->PSSetShaderResources(0u, 4u, nullSrvs);
	m_impl->boundSRVs.fill(nullptr);

	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;

	if (target.colorTexture != RHI::kInvalidTexture)
	{
		const auto colorIt = m_impl->textures.find(target.colorTexture);
		if (colorIt == m_impl->textures.end() || colorIt->second.mipRtvs.empty())
		{
			return false;
		}
		const D3D11TextureResource &cRes = colorIt->second;
		const uint32_t mip = (std::min)(target.colorMipLevel, static_cast<uint32_t>(cRes.mipRtvs.size() - 1u));
		rtv = cRes.mipRtvs[mip];
		const uint32_t fbW = (std::max)(1u, cRes.desc.width >> mip);
		const uint32_t fbH = (std::max)(1u, cRes.desc.height >> mip);

		if (target.depthTexture != RHI::kInvalidTexture)
		{
			const auto depthIt = m_impl->textures.find(target.depthTexture);
			if (depthIt != m_impl->textures.end() && depthIt->second.dsv &&
				depthIt->second.desc.width == fbW && depthIt->second.desc.height == fbH)
			{
				dsv = depthIt->second.dsv;
			}
		}
		if (!dsv && target.useDefaultDepth)
		{
			dsv = m_impl->getOrCreateOffscreenDepth(fbW, fbH);
		}
	}
	else
	{
		rtv = m_impl->backbufferRTV;
		dsv = target.useDefaultDepth ? m_impl->defaultDSV : nullptr;
	}

	if (!rtv)
	{
		return false;
	}

	m_impl->context->OMSetRenderTargets(1u, &rtv, dsv);

	if ((clear.flags & RHI::GfxClear_Color) != 0u)
	{
		m_impl->context->ClearRenderTargetView(rtv, clear.color);
	}
	if (dsv && (clear.flags & (RHI::GfxClear_Depth | RHI::GfxClear_Stencil)) != 0u)
	{
		UINT clearFlags = 0u;
		if ((clear.flags & RHI::GfxClear_Depth) != 0u)   clearFlags |= D3D11_CLEAR_DEPTH;
		if ((clear.flags & RHI::GfxClear_Stencil) != 0u) clearFlags |= D3D11_CLEAR_STENCIL;
		m_impl->context->ClearDepthStencilView(dsv, clearFlags, clear.depth, static_cast<UINT8>(clear.stencil & 0xffu));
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
	const UINT offset = vbOffset;
	m_impl->context->IASetVertexBuffers(0u, 1u, &m_impl->canonicalVB, &stride, &offset);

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
		m_impl->context->IASetIndexBuffer(m_impl->canonicalIB, DXGI_FORMAT_R32_UINT, ibOffset);
		m_impl->context->DrawIndexed(indexCount, 0u, 0);
	}
	else
	{
		m_impl->context->Draw(vertexCount, 0u);
	}
	return true;
}

bool D3D11Backend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_impl->deviceReady || !m_impl->renderPassActive || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}

	const auto vbIt = m_impl->buffers.find(draw.vertexBuffer);
	if (vbIt == m_impl->buffers.end() || !vbIt->second.buffer)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	ID3D11Buffer *ib = nullptr;
	if (indexed)
	{
		const auto ibIt = m_impl->buffers.find(draw.indexBuffer);
		if (ibIt == m_impl->buffers.end() || !ibIt->second.buffer)
		{
			return false;
		}
		ib = ibIt->second.buffer;
	}

	if (!m_impl->bindCommonState(true, draw.pipeline, &draw.vertexLayout, draw.bindings, &draw.vertexUniforms))
	{
		return false;
	}

	ID3D11Buffer *vbs[2] = { vbIt->second.buffer, m_impl->dummyAttrVB };
	const UINT strides[2] = { draw.vertexLayout.stride, 16u };
	const UINT offsets[2] = { draw.vertexOffsetBytes, 0u };
	m_impl->context->IASetVertexBuffers(0u, 2u, vbs, strides, offsets);

	if (indexed)
	{
		const DXGI_FORMAT idxFmt = (draw.indexFormat == RHI::GfxIndexFormat::UInt32)
			? DXGI_FORMAT_R32_UINT
			: DXGI_FORMAT_R16_UINT;
		m_impl->context->IASetIndexBuffer(ib, idxFmt, 0u);
		m_impl->context->DrawIndexed(draw.indexCount, draw.indexStart, draw.baseVertex);
	}
	else
	{
		m_impl->context->Draw(draw.vertexCount, 0u);
	}
	return true;
}

bool D3D11Backend::present()
{
	if (!m_impl->deviceReady || !m_impl->swapChain)
	{
		return false;
	}

	endPass();
	const HRESULT hr = m_impl->swapChain->Present(0u, 0u);
	if (FAILED(hr))
	{
		m_impl->lastError = "IDXGISwapChain::Present failed";
		return false;
	}
	return true;
}

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
