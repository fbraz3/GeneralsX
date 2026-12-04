/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 GeneralsX contributors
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

#pragma once

// Pure C++ surface conversion, S3TC/DXT decompression, and sub-rect blit/scale helpers
// for D3DXLoadSurfaceFromSurface. Uses no D3D types so it can be unit-tested offline.

#include "d3dx8_boxfilter.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace d3dx8surface
{

enum Format
{
	FMT_UNKNOWN,
	FMT_A8R8G8B8,
	FMT_X8R8G8B8,
	FMT_R8G8B8,
	FMT_R5G6B5,
	FMT_A1R5G5B5,
	FMT_X1R5G5B5,
	FMT_A4R4G4B4,
	FMT_X4R4G4B4,
	FMT_A8,
	FMT_L8,
	FMT_A8L8,
	FMT_DXT1,
	FMT_DXT2,
	FMT_DXT3,
	FMT_DXT4,
	FMT_DXT5,
};

struct Rect
{
	uint32_t left;
	uint32_t top;
	uint32_t right;
	uint32_t bottom;
};

inline bool isCompressed(Format fmt)
{
	return fmt == FMT_DXT1 || fmt == FMT_DXT2 || fmt == FMT_DXT3 ||
	       fmt == FMT_DXT4 || fmt == FMT_DXT5;
}

inline uint32_t bytesPerPixel(Format fmt)
{
	switch (fmt)
	{
		case FMT_A8R8G8B8:
		case FMT_X8R8G8B8:
			return 4;
		case FMT_R8G8B8:
			return 3;
		case FMT_R5G6B5:
		case FMT_A1R5G5B5:
		case FMT_X1R5G5B5:
		case FMT_A4R4G4B4:
		case FMT_X4R4G4B4:
		case FMT_A8L8:
			return 2;
		case FMT_A8:
		case FMT_L8:
			return 1;
		default:
			return 0;
	}
}

inline uint32_t dxtBlockBytes(Format fmt)
{
	switch (fmt)
	{
		case FMT_DXT1:
			return 8;
		case FMT_DXT2:
		case FMT_DXT3:
		case FMT_DXT4:
		case FMT_DXT5:
			return 16;
		default:
			return 0;
	}
}

inline d3dx8box::Layout toBoxLayout(Format fmt)
{
	switch (fmt)
	{
		case FMT_A8R8G8B8:
		case FMT_X8R8G8B8:
			return d3dx8box::LAYOUT_8888;
		case FMT_A1R5G5B5:
		case FMT_X1R5G5B5:
			return d3dx8box::LAYOUT_1555;
		case FMT_R5G6B5:
			return d3dx8box::LAYOUT_565;
		case FMT_A4R4G4B4:
		case FMT_X4R4G4B4:
			return d3dx8box::LAYOUT_4444;
		default:
			return d3dx8box::LAYOUT_UNSUPPORTED;
	}
}

namespace detail
{

inline uint32_t minU32(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

inline uint32_t maxU32(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

inline uint32_t expand4(uint32_t v)
{
	return (v << 4) | v;
}

inline uint32_t expand5(uint32_t v)
{
	return (v << 3) | (v >> 2);
}

inline uint32_t expand6(uint32_t v)
{
	return (v << 2) | (v >> 4);
}

inline uint16_t readU16LE(const uint8_t *p)
{
	return static_cast<uint16_t>(static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8));
}

inline uint32_t readU32LE(const uint8_t *p)
{
	return static_cast<uint32_t>(p[0]) |
	       (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) |
	       (static_cast<uint32_t>(p[3]) << 24);
}

inline void writeU16LE(uint8_t *p, uint16_t v)
{
	p[0] = static_cast<uint8_t>(v & 0xFFu);
	p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void writeU32LE(uint8_t *p, uint32_t v)
{
	p[0] = static_cast<uint8_t>(v & 0xFFu);
	p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
	p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
	p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline uint32_t packArgb(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
	return ((a & 0xFFu) << 24) | ((r & 0xFFu) << 16) | ((g & 0xFFu) << 8) | (b & 0xFFu);
}

inline uint32_t lerpChannel(uint32_t a, uint32_t b, uint32_t c, uint32_t d,
	uint32_t wx, uint32_t wy, uint32_t shift)
{
	const uint32_t va = (a >> shift) & 0xFFu;
	const uint32_t vb = (b >> shift) & 0xFFu;
	const uint32_t vc = (c >> shift) & 0xFFu;
	const uint32_t vd = (d >> shift) & 0xFFu;

	const uint32_t iwx = 256u - wx;
	const uint32_t iwy = 256u - wy;

	const uint32_t top = va * iwx + vb * wx;
	const uint32_t bot = vc * iwx + vd * wx;
	const uint32_t val = (top * iwy + bot * wy + 32768u) >> 16;
	return minU32(val, 255u);
}

} // namespace detail

inline void decodeDxtBlockToArgb(const uint8_t *block, Format fmt, uint32_t out[16])
{
	const uint8_t *colorBlock = (fmt == FMT_DXT1) ? block : (block + 8);
	const uint16_t c0 = detail::readU16LE(colorBlock);
	const uint16_t c1 = detail::readU16LE(colorBlock + 2);

	const uint32_t r0 = detail::expand5((c0 >> 11) & 0x1Fu);
	const uint32_t g0 = detail::expand6((c0 >> 5) & 0x3Fu);
	const uint32_t b0 = detail::expand5(c0 & 0x1Fu);

	const uint32_t r1 = detail::expand5((c1 >> 11) & 0x1Fu);
	const uint32_t g1 = detail::expand6((c1 >> 5) & 0x3Fu);
	const uint32_t b1 = detail::expand5(c1 & 0x1Fu);

	uint32_t rTable[4] = { r0, r1, 0, 0 };
	uint32_t gTable[4] = { g0, g1, 0, 0 };
	uint32_t bTable[4] = { b0, b1, 0, 0 };
	uint32_t colorAlpha[4] = { 255, 255, 255, 255 };

	// Only DXT1 uses 3-color + 1-bit transparent mode when c0 <= c1; DXT2..5 always use 4-color mode.
	if (fmt != FMT_DXT1 || c0 > c1)
	{
		rTable[2] = (2u * r0 + r1 + 1u) / 3u;
		gTable[2] = (2u * g0 + g1 + 1u) / 3u;
		bTable[2] = (2u * b0 + b1 + 1u) / 3u;

		rTable[3] = (r0 + 2u * r1 + 1u) / 3u;
		gTable[3] = (g0 + 2u * g1 + 1u) / 3u;
		bTable[3] = (b0 + 2u * b1 + 1u) / 3u;
	}
	else
	{
		rTable[2] = (r0 + r1) >> 1;
		gTable[2] = (g0 + g1) >> 1;
		bTable[2] = (b0 + b1) >> 1;

		rTable[3] = 0;
		gTable[3] = 0;
		bTable[3] = 0;
		colorAlpha[3] = 0;
	}

	const uint32_t colorIndices = detail::readU32LE(colorBlock + 4);

	uint32_t alphas[16];
	if (fmt == FMT_DXT1)
	{
		for (uint32_t i = 0; i < 16; ++i)
		{
			alphas[i] = colorAlpha[(colorIndices >> (i * 2u)) & 3u];
		}
	}
	else if (fmt == FMT_DXT2 || fmt == FMT_DXT3)
	{
		for (uint32_t i = 0; i < 16; ++i)
		{
			const uint32_t nibble = (block[i >> 1] >> ((i & 1u) * 4u)) & 0x0Fu;
			alphas[i] = detail::expand4(nibble);
		}
	}
	else
	{
		const uint32_t a0 = block[0];
		const uint32_t a1 = block[1];
		uint32_t aTable[8];
		aTable[0] = a0;
		aTable[1] = a1;
		if (a0 > a1)
		{
			for (uint32_t k = 1; k <= 6; ++k)
			{
				aTable[k + 1] = ((7u - k) * a0 + k * a1 + 3u) / 7u;
			}
		}
		else
		{
			for (uint32_t k = 1; k <= 4; ++k)
			{
				aTable[k + 1] = ((5u - k) * a0 + k * a1 + 2u) / 5u;
			}
			aTable[6] = 0;
			aTable[7] = 255;
		}

		uint64_t alphaIndices = 0;
		for (uint32_t i = 0; i < 6; ++i)
		{
			alphaIndices |= static_cast<uint64_t>(block[2 + i]) << (i * 8u);
		}
		for (uint32_t i = 0; i < 16; ++i)
		{
			alphas[i] = aTable[static_cast<uint32_t>((alphaIndices >> (i * 3u)) & 7u)];
		}
	}

	const bool premultiplied = (fmt == FMT_DXT2 || fmt == FMT_DXT4);
	for (uint32_t i = 0; i < 16; ++i)
	{
		const uint32_t ci = (colorIndices >> (i * 2u)) & 3u;
		uint32_t r = rTable[ci];
		uint32_t g = gTable[ci];
		uint32_t b = bTable[ci];
		const uint32_t a = alphas[i];
		if (premultiplied && a > 0 && a < 255)
		{
			const uint32_t halfA = a >> 1;
			r = detail::minU32(255u, (r * 255u + halfA) / a);
			g = detail::minU32(255u, (g * 255u + halfA) / a);
			b = detail::minU32(255u, (b * 255u + halfA) / a);
		}
		out[i] = detail::packArgb(a, r, g, b);
	}
}

inline bool decodeRegionToArgb(Format srcFmt, const void *srcBits, uint32_t srcPitch,
	const Rect &srcRect, uint8_t *dstArgb, uint32_t dstPitchBytes)
{
	if (!srcBits || !dstArgb || srcRect.right <= srcRect.left || srcRect.bottom <= srcRect.top)
	{
		return false;
	}

	const uint8_t *srcBase = static_cast<const uint8_t *>(srcBits);

	if (isCompressed(srcFmt))
	{
		const uint32_t blockBytes = dxtBlockBytes(srcFmt);
		const uint32_t bxStart = srcRect.left >> 2;
		const uint32_t bxEnd = (srcRect.right - 1u) >> 2;
		const uint32_t byStart = srcRect.top >> 2;
		const uint32_t byEnd = (srcRect.bottom - 1u) >> 2;

		for (uint32_t by = byStart; by <= byEnd; ++by)
		{
			const uint8_t *blockRow = srcBase + static_cast<size_t>(by) * srcPitch;
			for (uint32_t bx = bxStart; bx <= bxEnd; ++bx)
			{
				uint32_t blockPixels[16];
				decodeDxtBlockToArgb(blockRow + static_cast<size_t>(bx) * blockBytes, srcFmt, blockPixels);

				const uint32_t pxBase = bx * 4u;
				const uint32_t pyBase = by * 4u;
				const uint32_t lxStart = detail::maxU32(srcRect.left, pxBase) - pxBase;
				const uint32_t lxEnd = detail::minU32(srcRect.right, pxBase + 4u) - pxBase;
				const uint32_t lyStart = detail::maxU32(srcRect.top, pyBase) - pyBase;
				const uint32_t lyEnd = detail::minU32(srcRect.bottom, pyBase + 4u) - pyBase;

				for (uint32_t ly = lyStart; ly < lyEnd; ++ly)
				{
					const uint32_t dy = (pyBase + ly) - srcRect.top;
					uint8_t *dstRow = dstArgb + static_cast<size_t>(dy) * dstPitchBytes;
					for (uint32_t lx = lxStart; lx < lxEnd; ++lx)
					{
						const uint32_t dx = (pxBase + lx) - srcRect.left;
						detail::writeU32LE(dstRow + static_cast<size_t>(dx) * 4u, blockPixels[ly * 4u + lx]);
					}
				}
			}
		}
		return true;
	}

	const uint32_t bpp = bytesPerPixel(srcFmt);
	if (bpp == 0)
	{
		return false;
	}

	const uint32_t width = srcRect.right - srcRect.left;
	const uint32_t height = srcRect.bottom - srcRect.top;

	for (uint32_t y = 0; y < height; ++y)
	{
		const uint8_t *srcRow = srcBase + static_cast<size_t>(srcRect.top + y) * srcPitch +
		                        static_cast<size_t>(srcRect.left) * bpp;
		uint8_t *dstRow = dstArgb + static_cast<size_t>(y) * dstPitchBytes;

		switch (srcFmt)
		{
			case FMT_A8R8G8B8:
				std::memmove(dstRow, srcRow, static_cast<size_t>(width) * 4u);
				break;

			case FMT_X8R8G8B8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t px = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, px | 0xFF000000u);
				}
				break;

			case FMT_R8G8B8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint8_t *p = srcRow + static_cast<size_t>(x) * 3u;
					const uint32_t argb = detail::packArgb(255u, p[2], p[1], p[0]);
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_R5G6B5:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint16_t v = detail::readU16LE(srcRow + static_cast<size_t>(x) * 2u);
					const uint32_t argb = detail::packArgb(255u,
						detail::expand5((v >> 11) & 0x1Fu),
						detail::expand6((v >> 5) & 0x3Fu),
						detail::expand5(v & 0x1Fu));
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_A1R5G5B5:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint16_t v = detail::readU16LE(srcRow + static_cast<size_t>(x) * 2u);
					const uint32_t argb = detail::packArgb((v & 0x8000u) ? 255u : 0u,
						detail::expand5((v >> 10) & 0x1Fu),
						detail::expand5((v >> 5) & 0x1Fu),
						detail::expand5(v & 0x1Fu));
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_X1R5G5B5:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint16_t v = detail::readU16LE(srcRow + static_cast<size_t>(x) * 2u);
					const uint32_t argb = detail::packArgb(255u,
						detail::expand5((v >> 10) & 0x1Fu),
						detail::expand5((v >> 5) & 0x1Fu),
						detail::expand5(v & 0x1Fu));
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_A4R4G4B4:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint16_t v = detail::readU16LE(srcRow + static_cast<size_t>(x) * 2u);
					const uint32_t argb = detail::packArgb(
						detail::expand4((v >> 12) & 0x0Fu),
						detail::expand4((v >> 8) & 0x0Fu),
						detail::expand4((v >> 4) & 0x0Fu),
						detail::expand4(v & 0x0Fu));
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_X4R4G4B4:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint16_t v = detail::readU16LE(srcRow + static_cast<size_t>(x) * 2u);
					const uint32_t argb = detail::packArgb(255u,
						detail::expand4((v >> 8) & 0x0Fu),
						detail::expand4((v >> 4) & 0x0Fu),
						detail::expand4(v & 0x0Fu));
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_A8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::packArgb(srcRow[x], 0u, 0u, 0u);
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_L8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t l = srcRow[x];
					const uint32_t argb = detail::packArgb(255u, l, l, l);
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			case FMT_A8L8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint8_t *p = srcRow + static_cast<size_t>(x) * 2u;
					const uint32_t argb = detail::packArgb(p[1], p[0], p[0], p[0]);
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb);
				}
				break;

			default:
				return false;
		}
	}

	return true;
}

inline bool encodeRegionFromArgb(const uint8_t *srcArgb, uint32_t srcPitchBytes,
	uint32_t width, uint32_t height, Format dstFmt, uint8_t *dstBits, uint32_t dstPitch)
{
	if (!srcArgb || !dstBits || isCompressed(dstFmt) || bytesPerPixel(dstFmt) == 0)
	{
		return false;
	}

	for (uint32_t y = 0; y < height; ++y)
	{
		const uint8_t *srcRow = srcArgb + static_cast<size_t>(y) * srcPitchBytes;
		uint8_t *dstRow = dstBits + static_cast<size_t>(y) * dstPitch;

		switch (dstFmt)
		{
			case FMT_A8R8G8B8:
				std::memmove(dstRow, srcRow, static_cast<size_t>(width) * 4u);
				break;

			case FMT_X8R8G8B8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					detail::writeU32LE(dstRow + static_cast<size_t>(x) * 4u, argb | 0xFF000000u);
				}
				break;

			case FMT_R8G8B8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					uint8_t *p = dstRow + static_cast<size_t>(x) * 3u;
					p[0] = static_cast<uint8_t>(argb & 0xFFu);
					p[1] = static_cast<uint8_t>((argb >> 8) & 0xFFu);
					p[2] = static_cast<uint8_t>((argb >> 16) & 0xFFu);
				}
				break;

			case FMT_R5G6B5:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint16_t v = static_cast<uint16_t>(
						(((argb >> 19) & 0x1Fu) << 11) |
						(((argb >> 10) & 0x3Fu) << 5) |
						((argb >> 3) & 0x1Fu));
					detail::writeU16LE(dstRow + static_cast<size_t>(x) * 2u, v);
				}
				break;

			case FMT_A1R5G5B5:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint16_t a = ((argb >> 24) & 0x80u) ? 0x8000u : 0u;
					const uint16_t v = static_cast<uint16_t>(
						a |
						(((argb >> 19) & 0x1Fu) << 10) |
						(((argb >> 11) & 0x1Fu) << 5) |
						((argb >> 3) & 0x1Fu));
					detail::writeU16LE(dstRow + static_cast<size_t>(x) * 2u, v);
				}
				break;

			case FMT_X1R5G5B5:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint16_t v = static_cast<uint16_t>(
						0x8000u |
						(((argb >> 19) & 0x1Fu) << 10) |
						(((argb >> 11) & 0x1Fu) << 5) |
						((argb >> 3) & 0x1Fu));
					detail::writeU16LE(dstRow + static_cast<size_t>(x) * 2u, v);
				}
				break;

			case FMT_A4R4G4B4:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint16_t v = static_cast<uint16_t>(
						(((argb >> 28) & 0x0Fu) << 12) |
						(((argb >> 20) & 0x0Fu) << 8) |
						(((argb >> 12) & 0x0Fu) << 4) |
						((argb >> 4) & 0x0Fu));
					detail::writeU16LE(dstRow + static_cast<size_t>(x) * 2u, v);
				}
				break;

			case FMT_X4R4G4B4:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint16_t v = static_cast<uint16_t>(
						0xF000u |
						(((argb >> 20) & 0x0Fu) << 8) |
						(((argb >> 12) & 0x0Fu) << 4) |
						((argb >> 4) & 0x0Fu));
					detail::writeU16LE(dstRow + static_cast<size_t>(x) * 2u, v);
				}
				break;

			case FMT_A8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					dstRow[x] = static_cast<uint8_t>((argb >> 24) & 0xFFu);
				}
				break;

			case FMT_L8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint32_t r = (argb >> 16) & 0xFFu;
					const uint32_t g = (argb >> 8) & 0xFFu;
					const uint32_t b = argb & 0xFFu;
					dstRow[x] = static_cast<uint8_t>((77u * r + 150u * g + 29u * b + 128u) >> 8);
				}
				break;

			case FMT_A8L8:
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t argb = detail::readU32LE(srcRow + static_cast<size_t>(x) * 4u);
					const uint32_t r = (argb >> 16) & 0xFFu;
					const uint32_t g = (argb >> 8) & 0xFFu;
					const uint32_t b = argb & 0xFFu;
					dstRow[static_cast<size_t>(x) * 2u] = static_cast<uint8_t>((77u * r + 150u * g + 29u * b + 128u) >> 8);
					dstRow[static_cast<size_t>(x) * 2u + 1u] = static_cast<uint8_t>((argb >> 24) & 0xFFu);
				}
				break;

			default:
				return false;
		}
	}

	return true;
}

inline void scaleBilinearArgb(const uint8_t *src, uint32_t srcW, uint32_t srcH,
	uint8_t *dst, uint32_t dstW, uint32_t dstH)
{
	const uint32_t srcPitch = srcW * 4u;
	const uint32_t dstPitch = dstW * 4u;

	for (uint32_t dy = 0; dy < dstH; ++dy)
	{
		// Pixel-center mapping in 16.8 fixed point
		int32_t syFixed = 0;
		if (srcH > 1)
		{
			syFixed = static_cast<int32_t>(((static_cast<uint64_t>(dy) * 2u + 1u) * srcH * 256u) / (dstH * 2u)) - 128;
		}
		if (syFixed < 0)
		{
			syFixed = 0;
		}
		const uint32_t sy0 = detail::minU32(static_cast<uint32_t>(syFixed >> 8), srcH - 1u);
		const uint32_t sy1 = detail::minU32(sy0 + 1u, srcH - 1u);
		const uint32_t wy = (sy0 == sy1) ? 0u : static_cast<uint32_t>(syFixed & 0xFF);

		const uint8_t *row0 = src + static_cast<size_t>(sy0) * srcPitch;
		const uint8_t *row1 = src + static_cast<size_t>(sy1) * srcPitch;
		uint8_t *outRow = dst + static_cast<size_t>(dy) * dstPitch;

		for (uint32_t dx = 0; dx < dstW; ++dx)
		{
			int32_t sxFixed = 0;
			if (srcW > 1)
			{
				sxFixed = static_cast<int32_t>(((static_cast<uint64_t>(dx) * 2u + 1u) * srcW * 256u) / (dstW * 2u)) - 128;
			}
			if (sxFixed < 0)
			{
				sxFixed = 0;
			}
			const uint32_t sx0 = detail::minU32(static_cast<uint32_t>(sxFixed >> 8), srcW - 1u);
			const uint32_t sx1 = detail::minU32(sx0 + 1u, srcW - 1u);
			const uint32_t wx = (sx0 == sx1) ? 0u : static_cast<uint32_t>(sxFixed & 0xFF);

			const uint32_t p00 = detail::readU32LE(row0 + static_cast<size_t>(sx0) * 4u);
			const uint32_t p10 = detail::readU32LE(row0 + static_cast<size_t>(sx1) * 4u);
			const uint32_t p01 = detail::readU32LE(row1 + static_cast<size_t>(sx0) * 4u);
			const uint32_t p11 = detail::readU32LE(row1 + static_cast<size_t>(sx1) * 4u);

			const uint32_t a = detail::lerpChannel(p00, p10, p01, p11, wx, wy, 24u);
			const uint32_t r = detail::lerpChannel(p00, p10, p01, p11, wx, wy, 16u);
			const uint32_t g = detail::lerpChannel(p00, p10, p01, p11, wx, wy, 8u);
			const uint32_t b = detail::lerpChannel(p00, p10, p01, p11, wx, wy, 0u);

			detail::writeU32LE(outRow + static_cast<size_t>(dx) * 4u, detail::packArgb(a, r, g, b));
		}
	}
}

inline bool blitSurface(Format srcFmt, const void *srcBits, uint32_t srcPitch, const Rect &srcRect,
	Format dstFmt, void *dstBits, uint32_t dstPitch, const Rect &dstRect, bool dstPtrIsSubRectOrigin)
{
	if (!srcBits || !dstBits || srcFmt == FMT_UNKNOWN || dstFmt == FMT_UNKNOWN)
	{
		return false;
	}
	if (srcRect.right <= srcRect.left || srcRect.bottom <= srcRect.top ||
	    dstRect.right <= dstRect.left || dstRect.bottom <= dstRect.top)
	{
		return false;
	}

	const uint32_t srcW = srcRect.right - srcRect.left;
	const uint32_t srcH = srcRect.bottom - srcRect.top;
	const uint32_t dstW = dstRect.right - dstRect.left;
	const uint32_t dstH = dstRect.bottom - dstRect.top;
	const bool sameSize = (srcW == dstW && srcH == dstH);

	const uint8_t *srcBase = static_cast<const uint8_t *>(srcBits);
	uint8_t *dstSubBase = static_cast<uint8_t *>(dstBits);
	if (!dstPtrIsSubRectOrigin && !isCompressed(dstFmt))
	{
		const uint32_t dstBpp = bytesPerPixel(dstFmt);
		if (dstBpp == 0)
		{
			return false;
		}
		dstSubBase += static_cast<size_t>(dstRect.top) * dstPitch + static_cast<size_t>(dstRect.left) * dstBpp;
	}

	// Fast path 1: Same uncompressed format, exact sub-rect copy (row-by-row to respect pitch and sub-rects).
	if (srcFmt == dstFmt && !isCompressed(srcFmt) && sameSize)
	{
		const uint32_t bpp = bytesPerPixel(srcFmt);
		const size_t rowBytes = static_cast<size_t>(dstW) * bpp;
		const uint8_t *srcSubBase = srcBase + static_cast<size_t>(srcRect.top) * srcPitch +
		                            static_cast<size_t>(srcRect.left) * bpp;
		for (uint32_t y = 0; y < dstH; ++y)
		{
			std::memmove(dstSubBase + static_cast<size_t>(y) * dstPitch,
				srcSubBase + static_cast<size_t>(y) * srcPitch, rowBytes);
		}
		return true;
	}

	// Fast path 2: Same uncompressed format with 2:1 box reduction on sub-rects (zero allocations).
	if (srcFmt == dstFmt && !isCompressed(srcFmt))
	{
		const d3dx8box::Layout boxLayout = toBoxLayout(srcFmt);
		if (boxLayout != d3dx8box::LAYOUT_UNSUPPORTED)
		{
			const uint32_t bpp = bytesPerPixel(srcFmt);
			const uint8_t *srcSubBase = srcBase + static_cast<size_t>(srcRect.top) * srcPitch +
			                            static_cast<size_t>(srcRect.left) * bpp;
			if (d3dx8box::reduceLevel(boxLayout, srcSubBase, srcPitch, srcW, srcH,
			                          dstSubBase, dstPitch, dstW, dstH))
			{
				return true;
			}
		}
	}

	// Fast path 3: Same DXT compressed format with block-aligned 1:1 sub-rect copy.
	if (srcFmt == dstFmt && isCompressed(srcFmt))
	{
		if (!sameSize || (srcRect.left & 3u) != 0 || (srcRect.top & 3u) != 0 ||
		    (dstRect.left & 3u) != 0 || (dstRect.top & 3u) != 0)
		{
			return false;
		}
		const uint32_t blockBytes = dxtBlockBytes(srcFmt);
		const uint32_t blocksWide = (dstW + 3u) >> 2;
		const uint32_t blocksHigh = (dstH + 3u) >> 2;
		const uint32_t srcBx = srcRect.left >> 2;
		const uint32_t srcBy = srcRect.top >> 2;
		const uint32_t dstBx = dstRect.left >> 2;
		const uint32_t dstBy = dstRect.top >> 2;
		const size_t copyBytes = static_cast<size_t>(blocksWide) * blockBytes;

		uint8_t *dstBlockBase = static_cast<uint8_t *>(dstBits);
		if (!dstPtrIsSubRectOrigin)
		{
			dstBlockBase += static_cast<size_t>(dstBy) * dstPitch + static_cast<size_t>(dstBx) * blockBytes;
		}
		const uint8_t *srcBlockBase = srcBase + static_cast<size_t>(srcBy) * srcPitch +
		                              static_cast<size_t>(srcBx) * blockBytes;
		for (uint32_t by = 0; by < blocksHigh; ++by)
		{
			std::memmove(dstBlockBase + static_cast<size_t>(by) * dstPitch,
				srcBlockBase + static_cast<size_t>(by) * srcPitch, copyBytes);
		}
		return true;
	}

	// Cannot re-encode into a compressed destination surface.
	if (isCompressed(dstFmt))
	{
		return false;
	}

	// Fast path 4: Decode / convert directly into A8R8G8B8 destination sub-rect when 1:1 size (hot path for TextureAtlas).
	if (dstFmt == FMT_A8R8G8B8 && sameSize)
	{
		return decodeRegionToArgb(srcFmt, srcBits, srcPitch, srcRect, dstSubBase, dstPitch);
	}

	// General path: decode source sub-rect to temporary ARGB8888 buffer, scale if needed, then encode to dstFmt.
	const uint32_t tmpSrcPitch = srcW * 4u;
	std::vector<uint8_t> decoded(static_cast<size_t>(tmpSrcPitch) * srcH);
	if (!decodeRegionToArgb(srcFmt, srcBits, srcPitch, srcRect, decoded.data(), tmpSrcPitch))
	{
		return false;
	}

	if (sameSize)
	{
		return encodeRegionFromArgb(decoded.data(), tmpSrcPitch, dstW, dstH, dstFmt, dstSubBase, dstPitch);
	}

	const uint32_t tmpDstPitch = dstW * 4u;
	std::vector<uint8_t> scaled(static_cast<size_t>(tmpDstPitch) * dstH);
	if (!d3dx8box::reduceLevel(d3dx8box::LAYOUT_8888, decoded.data(), tmpSrcPitch, srcW, srcH,
	                           scaled.data(), tmpDstPitch, dstW, dstH))
	{
		scaleBilinearArgb(decoded.data(), srcW, srcH, scaled.data(), dstW, dstH);
	}

	return encodeRegionFromArgb(scaled.data(), tmpDstPitch, dstW, dstH, dstFmt, dstSubBase, dstPitch);
}

} // namespace d3dx8surface
