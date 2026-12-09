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
//  D3D8FormatUtils.cpp
//  Shared Direct3D 8 surface format, pitch, DXT decompression, and RGBA8 helpers
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Extract format logic from WebGPUD3D8 into Common
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/Common/D3D8FormatUtils.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{
namespace
{

void decodeColorBlock(const uint8_t *block, bool allowTransparent, uint8_t colors[4][4])
{
	const uint16_t first = static_cast<uint16_t>(block[0] | (block[1] << 8));
	const uint16_t second = static_cast<uint16_t>(block[2] | (block[3] << 8));
	decode565(first, colors[0]);
	decode565(second, colors[1]);
	if (first > second || !allowTransparent)
	{
		for (int channel = 0; channel < 3; ++channel)
		{
			colors[2][channel] = static_cast<uint8_t>((2 * colors[0][channel] + colors[1][channel]) / 3);
			colors[3][channel] = static_cast<uint8_t>((colors[0][channel] + 2 * colors[1][channel]) / 3);
		}
		colors[2][3] = 255;
		colors[3][3] = 255;
	}
	else
	{
		for (int channel = 0; channel < 3; ++channel)
		{
			colors[2][channel] = static_cast<uint8_t>((colors[0][channel] + colors[1][channel]) / 2);
			colors[3][channel] = 0;
		}
		colors[2][3] = 255;
		colors[3][3] = 0;
	}
}

void storeBlockPixel(std::vector<uint8_t> &rgba, uint32_t width, uint32_t height, uint32_t x, uint32_t y, const uint8_t *color)
{
	if (x >= width || y >= height)
	{
		return;
	}
	std::memcpy(rgba.data() + (static_cast<size_t>(y) * width + x) * 4, color, 4);
}

} // namespace

uint32_t formatRowPitch(D3DFORMAT format, uint32_t width)
{
	switch (format)
	{
		case D3DFMT_DXT1:
			return (std::max)(1U, (width + 3U) / 4U) * 8U;
		case D3DFMT_DXT2:
		case D3DFMT_DXT3:
		case D3DFMT_DXT4:
		case D3DFMT_DXT5:
			return (std::max)(1U, (width + 3U) / 4U) * 16U;
		case D3DFMT_A8R8G8B8:
		case D3DFMT_X8R8G8B8:
		case D3DFMT_R8G8B8:
			return width * 4U;
		case D3DFMT_R5G6B5:
		case D3DFMT_A4R4G4B4:
		case D3DFMT_X4R4G4B4:
		case D3DFMT_A1R5G5B5:
		case D3DFMT_X1R5G5B5:
		case D3DFMT_A8L8:
			return width * 2U;
		default:
			return width;
	}
}

uint32_t formatRowCount(D3DFORMAT format, uint32_t height)
{
	if (isCompressedFormat(format))
	{
		return (std::max)(1U, (height + 3U) / 4U);
	}
	return height;
}

bool isCompressedFormat(D3DFORMAT format)
{
	return format == D3DFMT_DXT1 || format == D3DFMT_DXT2 || format == D3DFMT_DXT3 ||
		format == D3DFMT_DXT4 || format == D3DFMT_DXT5;
}

bool isDepthStencilFormat(D3DFORMAT format)
{
	return format == D3DFMT_D16 ||
		format == D3DFMT_D15S1 ||
		format == D3DFMT_D24S8 ||
		format == D3DFMT_D24X8 ||
		format == D3DFMT_D24X4S4 ||
		format == D3DFMT_D32;
}

RHI::GfxPixelFormat toCompressedGfxFormat(D3DFORMAT format)
{
	switch (format)
	{
		case D3DFMT_DXT1: return RHI::GfxPixelFormat::BC1RGBAUnorm;
		case D3DFMT_DXT2:
		case D3DFMT_DXT3: return RHI::GfxPixelFormat::BC2RGBAUnorm;
		case D3DFMT_DXT4:
		case D3DFMT_DXT5: return RHI::GfxPixelFormat::BC3RGBAUnorm;
		default: return RHI::GfxPixelFormat::Unknown;
	}
}

void decode565(uint16_t value, uint8_t rgba[4])
{
	rgba[0] = static_cast<uint8_t>(((value >> 11) & 31) * 255 / 31);
	rgba[1] = static_cast<uint8_t>(((value >> 5) & 63) * 255 / 63);
	rgba[2] = static_cast<uint8_t>((value & 31) * 255 / 31);
	rgba[3] = 255;
}

void decodeDXT(const uint8_t *source, uint32_t width, uint32_t height, D3DFORMAT format, std::vector<uint8_t> &rgba)
{
	if (!source || !width || !height || !isCompressedFormat(format))
	{
		rgba.clear();
		return;
	}
	rgba.assign(static_cast<size_t>(width) * height * 4, 255);
	const bool dxt1 = format == D3DFMT_DXT1;
	const uint32_t blockBytes = dxt1 ? 8U : 16U;
	const uint32_t blocksWide = (std::max)(1U, (width + 3U) / 4U);
	const uint32_t blocksHigh = (std::max)(1U, (height + 3U) / 4U);
	for (uint32_t blockY = 0; blockY < blocksHigh; ++blockY)
	{
		for (uint32_t blockX = 0; blockX < blocksWide; ++blockX)
		{
			const uint8_t *block = source + (static_cast<size_t>(blockY) * blocksWide + blockX) * blockBytes;
			const uint8_t *colorBlock = dxt1 ? block : block + 8;
			uint8_t colors[4][4] = {};
			decodeColorBlock(colorBlock, dxt1, colors);
			const uint32_t colorIndices = static_cast<uint32_t>(colorBlock[4]) |
				(static_cast<uint32_t>(colorBlock[5]) << 8) |
				(static_cast<uint32_t>(colorBlock[6]) << 16) |
				(static_cast<uint32_t>(colorBlock[7]) << 24);

			uint8_t alpha[16] = {};
			if (dxt1)
			{
				std::fill(std::begin(alpha), std::end(alpha), uint8_t{ 255 });
			}
			else if (format == D3DFMT_DXT2 || format == D3DFMT_DXT3)
			{
				for (uint32_t pixel = 0; pixel < 16; ++pixel)
				{
					alpha[pixel] = static_cast<uint8_t>(((block[pixel / 2] >> ((pixel & 1) * 4)) & 15) * 17);
				}
			}
			else
			{
				uint8_t values[8] = { block[0], block[1] };
				if (values[0] > values[1])
				{
					for (int i = 1; i <= 6; ++i)
					{
						values[i + 1] = static_cast<uint8_t>(((7 - i) * values[0] + i * values[1]) / 7);
					}
				}
				else
				{
					for (int i = 1; i <= 4; ++i)
					{
						values[i + 1] = static_cast<uint8_t>(((5 - i) * values[0] + i * values[1]) / 5);
					}
					values[6] = 0;
					values[7] = 255;
				}
				uint64_t indices = 0;
				for (int i = 0; i < 6; ++i)
				{
					indices |= static_cast<uint64_t>(block[2 + i]) << (i * 8);
				}
				for (uint32_t pixel = 0; pixel < 16; ++pixel)
				{
					alpha[pixel] = values[(indices >> (pixel * 3)) & 7];
				}
			}

			for (uint32_t y = 0; y < 4; ++y)
			{
				for (uint32_t x = 0; x < 4; ++x)
				{
					const uint32_t pixel = y * 4 + x;
					uint8_t decoded[4];
					std::memcpy(decoded, colors[(colorIndices >> (pixel * 2)) & 3], 4);
					decoded[3] = static_cast<uint8_t>((static_cast<uint32_t>(decoded[3]) * alpha[pixel]) / 255U);
					storeBlockPixel(rgba, width, height, blockX * 4 + x, blockY * 4 + y, decoded);
				}
			}
		}
	}
}

void convertToRGBA8(const uint8_t *source, uint32_t width, uint32_t height, D3DFORMAT format, std::vector<uint8_t> &rgba)
{
	if (!source || !width || !height)
	{
		rgba.clear();
		return;
	}
	if (isCompressedFormat(format))
	{
		decodeDXT(source, width, height, format, rgba);
		return;
	}

	rgba.assign(static_cast<size_t>(width) * height * 4, 255);
	for (uint32_t y = 0; y < height; ++y)
	{
		for (uint32_t x = 0; x < width; ++x)
		{
			uint8_t *out = rgba.data() + (static_cast<size_t>(y) * width + x) * 4;
			switch (format)
			{
				case D3DFMT_A8R8G8B8:
				case D3DFMT_X8R8G8B8:
				{
					const uint8_t *in = source + (static_cast<size_t>(y) * width + x) * 4;
					out[0] = in[2];
					out[1] = in[1];
					out[2] = in[0];
					out[3] = format == D3DFMT_A8R8G8B8 ? in[3] : 255;
					break;
				}
				case D3DFMT_R5G6B5:
				{
					const uint16_t value = reinterpret_cast<const uint16_t *>(source)[static_cast<size_t>(y) * width + x];
					decode565(value, out);
					break;
				}
				case D3DFMT_A4R4G4B4:
				case D3DFMT_X4R4G4B4:
				{
					const uint16_t value = reinterpret_cast<const uint16_t *>(source)[static_cast<size_t>(y) * width + x];
					out[0] = static_cast<uint8_t>(((value >> 8) & 15) * 17);
					out[1] = static_cast<uint8_t>(((value >> 4) & 15) * 17);
					out[2] = static_cast<uint8_t>((value & 15) * 17);
					out[3] = format == D3DFMT_A4R4G4B4 ? static_cast<uint8_t>(((value >> 12) & 15) * 17) : 255;
					break;
				}
				case D3DFMT_A1R5G5B5:
				case D3DFMT_X1R5G5B5:
				{
					const uint16_t value = reinterpret_cast<const uint16_t *>(source)[static_cast<size_t>(y) * width + x];
					out[0] = static_cast<uint8_t>(((value >> 10) & 31) * 255 / 31);
					out[1] = static_cast<uint8_t>(((value >> 5) & 31) * 255 / 31);
					out[2] = static_cast<uint8_t>((value & 31) * 255 / 31);
					out[3] = format == D3DFMT_A1R5G5B5 && !(value & 0x8000) ? 0 : 255;
					break;
				}
				case D3DFMT_A8L8:
				{
					const uint8_t *in = source + (static_cast<size_t>(y) * width + x) * 2;
					out[0] = out[1] = out[2] = in[0];
					out[3] = in[1];
					break;
				}
				case D3DFMT_A8:
					out[0] = out[1] = out[2] = 255;
					out[3] = source[static_cast<size_t>(y) * width + x];
					break;
				case D3DFMT_L8:
				default:
					out[0] = out[1] = out[2] = source[static_cast<size_t>(y) * width + x];
					out[3] = 255;
					break;
			}
		}
	}
}

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
