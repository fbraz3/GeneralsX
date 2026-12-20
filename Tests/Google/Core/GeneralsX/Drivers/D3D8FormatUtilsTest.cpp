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

#include <gtest/gtest.h>

#include "GraphicsDriver/Common/D3D8FormatUtils.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{

using namespace GeneralsX::Graphics::Common;
using GeneralsX::Graphics::RHI::GfxPixelFormat;

TEST(D3D8FormatUtilsTest, PitchRowCountAndClassification)
{
	EXPECT_EQ(formatRowPitch(D3DFMT_DXT1, 1), 8U);
	EXPECT_EQ(formatRowPitch(D3DFMT_DXT1, 5), 16U);
	EXPECT_EQ(formatRowPitch(D3DFMT_DXT3, 8), 32U);
	EXPECT_EQ(formatRowPitch(D3DFMT_DXT5, 9), 48U);
	EXPECT_EQ(formatRowPitch(D3DFMT_A8R8G8B8, 16), 64U);
	EXPECT_EQ(formatRowPitch(D3DFMT_R5G6B5, 16), 32U);
	EXPECT_EQ(formatRowPitch(D3DFMT_A8, 16), 16U);

	EXPECT_EQ(formatRowCount(D3DFMT_DXT1, 1), 1U);
	EXPECT_EQ(formatRowCount(D3DFMT_DXT1, 5), 2U);
	EXPECT_EQ(formatRowCount(D3DFMT_A8R8G8B8, 5), 5U);

	EXPECT_TRUE(isCompressedFormat(D3DFMT_DXT1));
	EXPECT_TRUE(isCompressedFormat(D3DFMT_DXT3));
	EXPECT_TRUE(isCompressedFormat(D3DFMT_DXT5));
	EXPECT_FALSE(isCompressedFormat(D3DFMT_A8R8G8B8));

	EXPECT_TRUE(isDepthStencilFormat(D3DFMT_D16));
	EXPECT_TRUE(isDepthStencilFormat(D3DFMT_D24S8));
	EXPECT_FALSE(isDepthStencilFormat(D3DFMT_A8R8G8B8));

	EXPECT_EQ(toCompressedGfxFormat(D3DFMT_DXT1), GfxPixelFormat::BC1RGBAUnorm);
	EXPECT_EQ(toCompressedGfxFormat(D3DFMT_DXT3), GfxPixelFormat::BC2RGBAUnorm);
	EXPECT_EQ(toCompressedGfxFormat(D3DFMT_DXT5), GfxPixelFormat::BC3RGBAUnorm);
	EXPECT_EQ(toCompressedGfxFormat(D3DFMT_A8R8G8B8), GfxPixelFormat::Unknown);
}

TEST(D3D8FormatUtilsTest, UncompressedFormatsConvertToRGBA8)
{
	// BGRA memory order in D3DFMT_A8R8G8B8 (B, G, R, A)
	const std::array<uint8_t, 4> argb = { 0x10, 0x20, 0x30, 0x80 };
	std::vector<uint8_t> rgba;
	convertToRGBA8(argb.data(), 1, 1, D3DFMT_A8R8G8B8, rgba);
	ASSERT_EQ(rgba.size(), 4U);
	EXPECT_EQ(rgba[0], 0x30);
	EXPECT_EQ(rgba[1], 0x20);
	EXPECT_EQ(rgba[2], 0x10);
	EXPECT_EQ(rgba[3], 0x80);

	// D3DFMT_X8R8G8B8 forces opaque alpha
	convertToRGBA8(argb.data(), 1, 1, D3DFMT_X8R8G8B8, rgba);
	EXPECT_EQ(rgba[3], 255);

	// D3DFMT_R5G6B5 pure red (0xF800)
	const uint16_t red565 = 0xF800U;
	convertToRGBA8(reinterpret_cast<const uint8_t *>(&red565), 1, 1, D3DFMT_R5G6B5, rgba);
	EXPECT_EQ(rgba[0], 255);
	EXPECT_EQ(rgba[1], 0);
	EXPECT_EQ(rgba[2], 0);
	EXPECT_EQ(rgba[3], 255);

	// D3DFMT_A4R4G4B4: A=0x8, R=0xF, G=0x0, B=0x4
	const uint16_t argb4444 = 0x8F04U;
	convertToRGBA8(reinterpret_cast<const uint8_t *>(&argb4444), 1, 1, D3DFMT_A4R4G4B4, rgba);
	EXPECT_EQ(rgba[0], 255);
	EXPECT_EQ(rgba[1], 0);
	EXPECT_EQ(rgba[2], 68);
	EXPECT_EQ(rgba[3], 136);

	// D3DFMT_A1R5G5B5 transparent bit vs opaque bit
	const uint16_t argb1555Transparent = 0x7FFFU;
	convertToRGBA8(reinterpret_cast<const uint8_t *>(&argb1555Transparent), 1, 1, D3DFMT_A1R5G5B5, rgba);
	EXPECT_EQ(rgba[3], 0);

	// D3DFMT_A8 and D3DFMT_L8 and D3DFMT_A8L8
	const std::array<uint8_t, 2> al88 = { 0x42, 0x99 };
	convertToRGBA8(al88.data(), 1, 1, D3DFMT_A8L8, rgba);
	EXPECT_EQ(rgba[0], 0x42);
	EXPECT_EQ(rgba[1], 0x42);
	EXPECT_EQ(rgba[2], 0x42);
	EXPECT_EQ(rgba[3], 0x99);

	const uint8_t singleByte = 0x5A;
	convertToRGBA8(&singleByte, 1, 1, D3DFMT_A8, rgba);
	EXPECT_EQ(rgba[0], 255);
	EXPECT_EQ(rgba[3], 0x5A);
	convertToRGBA8(&singleByte, 1, 1, D3DFMT_L8, rgba);
	EXPECT_EQ(rgba[0], 0x5A);
	EXPECT_EQ(rgba[3], 255);
}

TEST(D3D8FormatUtilsTest, DecodeDXT1OpaqueAndTransparent)
{
	// DXT1 block with color0 <= color1 (0x0000 <= 0xFFFF) enables 1-bit transparent index 3
	// Pixel 0 uses index 0 (black, alpha 255), pixel 1 uses index 1 (white, alpha 255), pixel 2 uses index 3 (transparent)
	const std::array<uint8_t, 8> dxt1Block = {
		0x00, 0x00, // c0 = 0x0000 (black)
		0xFF, 0xFF, // c1 = 0xFFFF (white)
		0xC4, 0x00, 0x00, 0x00 // row 0: p0=0, p1=1, p2=0, p3=3 (0b11_00_01_00 = 0xC4)
	};
	std::vector<uint8_t> rgba;
	decodeDXT(dxt1Block.data(), 4, 4, D3DFMT_DXT1, rgba);
	ASSERT_EQ(rgba.size(), 64U);

	// Pixel 0: black, opaque
	EXPECT_EQ(rgba[0], 0);
	EXPECT_EQ(rgba[3], 255);
	// Pixel 1: white, opaque
	EXPECT_EQ(rgba[4], 255);
	EXPECT_EQ(rgba[7], 255);
	// Pixel 3: transparent black
	EXPECT_EQ(rgba[12], 0);
	EXPECT_EQ(rgba[15], 0);
}

TEST(D3D8FormatUtilsTest, DecodeDXT3AndDXT5Alpha)
{
	// DXT3: 8 bytes explicit 4-bit alpha + 8 bytes DXT1 color block
	std::array<uint8_t, 16> dxt3Block = {};
	dxt3Block[0] = 0xF5; // pixel 0 alpha = 5*17 = 85, pixel 1 alpha = 15*17 = 255
	dxt3Block[8] = 0xFF;
	dxt3Block[9] = 0xFF; // c0 = white
	dxt3Block[10] = 0x00;
	dxt3Block[11] = 0x00; // c1 = black, all color indices = 0 (white)

	std::vector<uint8_t> rgba;
	decodeDXT(dxt3Block.data(), 4, 4, D3DFMT_DXT3, rgba);
	ASSERT_EQ(rgba.size(), 64U);
	EXPECT_EQ(rgba[0], 255);
	EXPECT_EQ(rgba[3], 85);
	EXPECT_EQ(rgba[7], 255);

	// DXT5: a0=0, a1=255 -> 6-value mode where index 6 = 0 and index 7 = 255
	std::array<uint8_t, 16> dxt5Block = {};
	dxt5Block[0] = 10;   // a0
	dxt5Block[1] = 200;  // a1 (a0 <= a1 -> index 6 is 0, index 7 is 255)
	// pixel 0 index = 6 (3 bits = 110), pixel 1 index = 7 (3 bits = 111) -> low 6 bits = 0b111_110 = 0x3E
	dxt5Block[2] = 0x3E;
	dxt5Block[8] = 0xFF;
	dxt5Block[9] = 0xFF;
	dxt5Block[10] = 0x00;
	dxt5Block[11] = 0x00;

	decodeDXT(dxt5Block.data(), 4, 4, D3DFMT_DXT5, rgba);
	ASSERT_EQ(rgba.size(), 64U);
	EXPECT_EQ(rgba[3], 0);
	EXPECT_EQ(rgba[7], 255);
}

} // namespace
