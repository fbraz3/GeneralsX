// GLM_ENABLE_EXPERIMENTAL is passed via target_compile_definitions in CMakeLists.txt.
// Do NOT redefine it here -- that causes -Wmacro-redefined with Clang.

#include "d3dx8core.h"
#include "d3dx8_boxfilter.h"
#include "d3dx8_surface.h"

namespace
{
d3dx8surface::Format mapD3DFormat(D3DFORMAT fmt)
{
	switch (fmt)
	{
		case D3DFMT_A8R8G8B8: return d3dx8surface::FMT_A8R8G8B8;
		case D3DFMT_X8R8G8B8: return d3dx8surface::FMT_X8R8G8B8;
		case D3DFMT_R8G8B8:   return d3dx8surface::FMT_R8G8B8;
		case D3DFMT_R5G6B5:   return d3dx8surface::FMT_R5G6B5;
		case D3DFMT_A1R5G5B5: return d3dx8surface::FMT_A1R5G5B5;
		case D3DFMT_X1R5G5B5: return d3dx8surface::FMT_X1R5G5B5;
		case D3DFMT_A4R4G4B4: return d3dx8surface::FMT_A4R4G4B4;
		case D3DFMT_X4R4G4B4: return d3dx8surface::FMT_X4R4G4B4;
		case D3DFMT_A8:       return d3dx8surface::FMT_A8;
		case D3DFMT_L8:       return d3dx8surface::FMT_L8;
		case D3DFMT_A8L8:     return d3dx8surface::FMT_A8L8;
		case D3DFMT_DXT1:     return d3dx8surface::FMT_DXT1;
		case D3DFMT_DXT2:     return d3dx8surface::FMT_DXT2;
		case D3DFMT_DXT3:     return d3dx8surface::FMT_DXT3;
		case D3DFMT_DXT4:     return d3dx8surface::FMT_DXT4;
		case D3DFMT_DXT5:     return d3dx8surface::FMT_DXT5;
		default:              return d3dx8surface::FMT_UNKNOWN;
	}
}
} // namespace

HRESULT WINAPID3DXGetErrorStringA(HRESULT hr, LPSTR pBuffer, UINT BufferLen)
{
	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI
D3DXCreateTexture(LPDIRECT3DDEVICE8 pDevice,
	UINT Width,
	UINT Height,
	UINT MipLevels,
	DWORD Usage,
	D3DFORMAT Format,
	D3DPOOL Pool,
	LPDIRECT3DTEXTURE8 *ppTexture)
{
	// GeneralsX @bugfix fbraz 04/05/2026 Headless replay can request texture creation before DX8 device initialization.
	if (ppTexture == nullptr || pDevice == nullptr)
	{
		if (ppTexture != nullptr)
		{
			*ppTexture = nullptr;
		}

		return D3DERR_INVALIDCALL;
	}

	return pDevice->CreateTexture(Width, Height, MipLevels, Usage, Format, Pool, ppTexture);
}

#include <iostream>

HRESULT WINAPI
D3DXCreateTextureFromFileExA(
	LPDIRECT3DDEVICE8 pDevice,
	LPCSTR pSrcFile,
	UINT Width,
	UINT Height,
	UINT MipLevels,
	DWORD Usage,
	D3DFORMAT Format,
	D3DPOOL Pool,

	DWORD Filter,
	DWORD MipFilter,
	D3DCOLOR ColorKey,
	D3DXIMAGE_INFO *pSrcInfo,
	PALETTEENTRY *pPalette,

	LPDIRECT3DTEXTURE8 *ppTexture)
{
	HRESULT hr;

	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI
D3DXLoadSurfaceFromSurface(
	LPDIRECT3DSURFACE8 pDestSurface,
	CONST PALETTEENTRY *pDestPalette,
	CONST RECT *pDestRect,
	LPDIRECT3DSURFACE8 pSrcSurface,
	CONST PALETTEENTRY *pSrcPalette,
	CONST RECT *pSrcRect,
	DWORD Filter,
	D3DCOLOR ColorKey)
{
	(void)pDestPalette;
	(void)pSrcPalette;
	(void)Filter;
	(void)ColorKey;

	if (pSrcSurface == NULL || pDestSurface == NULL)
	{
		return D3DERR_INVALIDCALL;
	}

	D3DSURFACE_DESC descSrc;
	D3DSURFACE_DESC descDest;

	HRESULT hr = pSrcSurface->GetDesc(&descSrc);
	if (FAILED(hr))
	{
		return hr;
	}
	hr = pDestSurface->GetDesc(&descDest);
	if (FAILED(hr))
	{
		return hr;
	}

	// GeneralsX @bugfix Meeseeks 04/12/2026 Support sub-rects, DXT/16-bit format conversion, and sub-rect scaling in D3DXLoadSurfaceFromSurface (required by TextureAtlasClass particle atlasing).
	RECT srcRegion = { 0, 0, static_cast<LONG>(descSrc.Width), static_cast<LONG>(descSrc.Height) };
	if (pSrcRect != NULL)
	{
		srcRegion = *pSrcRect;
	}
	RECT destRegion = { 0, 0, static_cast<LONG>(descDest.Width), static_cast<LONG>(descDest.Height) };
	if (pDestRect != NULL)
	{
		destRegion = *pDestRect;
	}

	if (srcRegion.left < 0 || srcRegion.top < 0 || srcRegion.right <= srcRegion.left || srcRegion.bottom <= srcRegion.top ||
	    static_cast<UINT>(srcRegion.right) > descSrc.Width || static_cast<UINT>(srcRegion.bottom) > descSrc.Height)
	{
		return D3DERR_INVALIDCALL;
	}
	if (destRegion.left < 0 || destRegion.top < 0 || destRegion.right <= destRegion.left || destRegion.bottom <= destRegion.top ||
	    static_cast<UINT>(destRegion.right) > descDest.Width || static_cast<UINT>(destRegion.bottom) > descDest.Height)
	{
		return D3DERR_INVALIDCALL;
	}

	const d3dx8surface::Format srcFmt = mapD3DFormat(descSrc.Format);
	const d3dx8surface::Format dstFmt = mapD3DFormat(descDest.Format);
	if (srcFmt == d3dx8surface::FMT_UNKNOWN || dstFmt == d3dx8surface::FMT_UNKNOWN)
	{
		return D3DERR_INVALIDCALL;
	}
	if (d3dx8surface::isCompressed(dstFmt) && srcFmt != dstFmt)
	{
		return D3DERR_INVALIDCALL;
	}

	// Always lock the full source surface read-only so compressed (DXT) and WebGPU surfaces remain safely readable.
	D3DLOCKED_RECT srcLocked;
	hr = pSrcSurface->LockRect(&srcLocked, NULL, D3DLOCK_READONLY);
	if (FAILED(hr))
	{
		return hr;
	}

	const bool lockDestSubRect = (!d3dx8surface::isCompressed(dstFmt) && pDestRect != NULL);
	D3DLOCKED_RECT destLocked;
	hr = pDestSurface->LockRect(&destLocked, lockDestSubRect ? &destRegion : NULL, 0);
	if (FAILED(hr))
	{
		pSrcSurface->UnlockRect();
		return hr;
	}

	const d3dx8surface::Rect srcRect = {
		static_cast<uint32_t>(srcRegion.left),
		static_cast<uint32_t>(srcRegion.top),
		static_cast<uint32_t>(srcRegion.right),
		static_cast<uint32_t>(srcRegion.bottom),
	};
	const d3dx8surface::Rect dstRect = {
		static_cast<uint32_t>(destRegion.left),
		static_cast<uint32_t>(destRegion.top),
		static_cast<uint32_t>(destRegion.right),
		static_cast<uint32_t>(destRegion.bottom),
	};

	const bool ok = d3dx8surface::blitSurface(
		srcFmt, srcLocked.pBits, static_cast<uint32_t>(srcLocked.Pitch), srcRect,
		dstFmt, destLocked.pBits, static_cast<uint32_t>(destLocked.Pitch), dstRect,
		lockDestSubRect);

	pDestSurface->UnlockRect();
	pSrcSurface->UnlockRect();
	return ok ? D3D_OK : D3DERR_INVALIDCALL;
}

HRESULT WINAPI
D3DXGetErrorStringA(
	HRESULT hr,
	LPSTR pBuffer,
	UINT BufferLen)
{
	return D3DERR_INVALIDCALL;
}

// Taken and adopted from Wine 3.21
HRESULT WINAPI
D3DXFilterTexture(
	LPDIRECT3DBASETEXTURE8 pBaseTexture,
	CONST PALETTEENTRY *pPalette,
	UINT SrcLevel,
	DWORD Filter)
{
	HRESULT hr = D3DERR_INVALIDCALL;
	if (SrcLevel == D3DX_DEFAULT)
	{
		SrcLevel = 0;
	}
	else if (SrcLevel >= pBaseTexture->GetLevelCount())
	{
		return D3DERR_INVALIDCALL;
	}

	D3DRESOURCETYPE type;
	switch (type = pBaseTexture->GetType())
	{
		case D3DRTYPE_TEXTURE:
		{
			IDirect3DTexture8 *tex = (IDirect3DTexture8 *)pBaseTexture;
			IDirect3DSurface8 *topsurf, *mipsurf;
			D3DSURFACE_DESC desc;
			int i;

			tex->GetLevelDesc(SrcLevel, &desc);
			if (Filter == D3DX_DEFAULT)
			{
				Filter = D3DX_FILTER_BOX;
			}

			int Level = SrcLevel + 1;
			hr = tex->GetSurfaceLevel(SrcLevel, &topsurf);
			if (FAILED(hr))
			{
				return hr;
			}

			while (tex->GetSurfaceLevel(Level, &mipsurf) == D3D_OK)
			{
				hr = D3DXLoadSurfaceFromSurface(mipsurf, NULL, NULL, topsurf, NULL, NULL, Filter, 0);

				topsurf->Release();
				topsurf = mipsurf;
				if (FAILED(hr))
				{
					break;
				}

				Level++;
			}

			topsurf->Release();
			if (FAILED(hr))
			{
				return hr;
			}
		}
		return D3D_OK;
	}

	return D3D_OK;
}

HRESULT WINAPI
D3DXCreateCubeTexture(
	LPDIRECT3DDEVICE8 pDevice,
	UINT Size,
	UINT MipLevels,
	DWORD Usage,
	D3DFORMAT Format,
	D3DPOOL Pool,
	LPDIRECT3DCUBETEXTURE8 *ppCubeTexture)
{
	// Also unused by the game
	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI
D3DXCreateVolumeTexture(
	LPDIRECT3DDEVICE8 pDevice,
	UINT Width,
	UINT Height,
	UINT Depth,
	UINT MipLevels,
	DWORD Usage,
	D3DFORMAT Format,
	D3DPOOL Pool,
	LPDIRECT3DVOLUMETEXTURE8 *ppVolumeTexture)
{
	// Used to create volume textures by the texture loader
	// Actually not used in the game
	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI
D3DXAssembleShader(
	LPCVOID pSrcData,
	UINT SrcDataLen,
	DWORD Flags,
	LPD3DXBUFFER *ppConstants,
	LPD3DXBUFFER *ppCompiledShader,
	LPD3DXBUFFER *ppCompilationErrors)
{
	// Called to create water shader amongst other things
	// Code seems to be handle assembly failing
	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI
D3DXAssembleShaderFromFileA(
	LPCSTR pSrcFile,
	DWORD Flags,
	LPD3DXBUFFER *ppConstants,
	LPD3DXBUFFER *ppCompiledShader,
	LPD3DXBUFFER *ppCompilationErrors)
{
	// Not required by the game
	return D3DERR_INVALIDCALL;
}

// Taken from Wine at ca46949
static UINT Get_TexCoord_Size_From_FVF(DWORD FVF, int tex_num)
{
    return (((((FVF) >> (16 + (2 * (tex_num)))) + 1) & 0x03) + 1);
}

UINT WINAPI D3DXGetFVFVertexSize(DWORD FVF)
{
    DWORD size = 0;
    UINT i;
    UINT numTextures = (FVF & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;

    if (FVF & D3DFVF_NORMAL) size += sizeof(D3DVECTOR);
    if (FVF & D3DFVF_DIFFUSE) size += sizeof(DWORD);
    if (FVF & D3DFVF_SPECULAR) size += sizeof(DWORD);
    if (FVF & D3DFVF_PSIZE) size += sizeof(DWORD);

    switch (FVF & D3DFVF_POSITION_MASK)
    {
        case D3DFVF_XYZ:    size += sizeof(D3DVECTOR); break;
        case D3DFVF_XYZRHW: size += 4 * sizeof(FLOAT); break;
        case D3DFVF_XYZB1:  size += 4 * sizeof(FLOAT); break;
        case D3DFVF_XYZB2:  size += 5 * sizeof(FLOAT); break;
        case D3DFVF_XYZB3:  size += 6 * sizeof(FLOAT); break;
        case D3DFVF_XYZB4:  size += 7 * sizeof(FLOAT); break;
        case D3DFVF_XYZB5:  size += 8 * sizeof(FLOAT); break;
		// Not present in D3D8, thus uncommented
        //case D3DFVF_XYZW:   size += 4 * sizeof(FLOAT); break;
    }

    for (i = 0; i < numTextures; i++)
    {
        size += Get_TexCoord_Size_From_FVF(FVF, i) * sizeof(FLOAT);
    }

    return size;
}
