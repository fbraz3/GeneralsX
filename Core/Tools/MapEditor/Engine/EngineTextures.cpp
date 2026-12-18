/*
**	Copyright (C) 2026 GZH Neo
**	Part of GZH Neo, a modified version of Command & Conquer Generals / Zero Hour
**	(Electronic Arts). Licensed under the GNU GPL v3 or later; see LICENSE.md and NOTICE.md.
*/

// EngineTextures.cpp -- the textures of the game data (Art\Textures) by name, and scaled pictures of
// them for the editor's pickers. The files are read through the game's file system, so textures in
// .big archives count as well; stb_image decodes TGA and a built-in decoder handles DDS (DXT1/3/5 + RGBA).

#include "Engine/EngineApi.h"
#include "Engine/EngineInternal.h"

#include "Common/FileSystem.h"
#include "Common/file.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_TGA
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{

constexpr const char *TEXTURE_FOLDER = "Art\\Textures\\";

std::vector<std::string> s_textures;
bool s_texturesRead = false;

struct RgbaImage
{
	int width = 0;
	int height = 0;
	std::vector<uint8_t> pixels;
};

std::string lower(std::string s)
{
	for (char &c : s)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

// The name a particle system or a model uses: the file name with .tga, which the renderer also
// resolves to a .dds of the same name.
std::string textureName(const std::string &path)
{
	std::string name = path;
	const size_t slash = name.find_last_of("\\/");
	if (slash != std::string::npos)
		name.erase(0, slash + 1);
	const size_t dot = name.find_last_of('.');
	if (dot != std::string::npos)
		name.erase(dot);
	return name + ".tga";
}

const std::vector<std::string> &textures()
{
	if (!s_texturesRead && TheFileSystem)
	{
		s_texturesRead = true;
		std::vector<std::string> found;
		for (const char *pattern : {"*.tga", "*.dds"})
		{
			FilenameList files;
			TheFileSystem->getFileListInDirectory(AsciiString(TEXTURE_FOLDER), AsciiString(pattern), files, FALSE);
			for (const AsciiString &f : files)
				found.push_back(textureName(f.str()));
		}
		std::sort(found.begin(), found.end(), [](const std::string &a, const std::string &b) {
			const std::string la = lower(a);
			const std::string lb = lower(b);
			return la != lb ? la < lb : a < b;
		});
		found.erase(std::unique(found.begin(), found.end(), [](const std::string &a, const std::string &b) { return lower(a) == lower(b); }), found.end());
		s_textures = std::move(found);
	}
	return s_textures;
}

bool readFile(const std::string &path, std::vector<uint8_t> &bytes)
{
	if (!TheFileSystem || !TheFileSystem->doesFileExist(path.c_str()))
		return false;
	File *file = TheFileSystem->openFile(path.c_str(), File::READ | File::BINARY);
	if (!file)
		return false;
	const Int size = file->size();
	bytes.resize(size > 0 ? static_cast<size_t>(size) : 0);
	const bool ok = size > 0 && file->read(bytes.data(), size) == size;
	file->close();
	return ok;
}

uint32_t readU32(const uint8_t *p)
{
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
		| (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readU16(const uint8_t *p)
{
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

void unpack565(uint16_t c, uint8_t &r, uint8_t &g, uint8_t &b)
{
	r = static_cast<uint8_t>(((c >> 11) & 0x1F) * 255 / 31);
	g = static_cast<uint8_t>(((c >> 5) & 0x3F) * 255 / 63);
	b = static_cast<uint8_t>((c & 0x1F) * 255 / 31);
}

void decodeDxtColorBlock(const uint8_t *block, uint8_t out[16][4], bool allowTransparent)
{
	const uint16_t c0 = readU16(block);
	const uint16_t c1 = readU16(block + 2);
	uint8_t palette[4][4]{};
	unpack565(c0, palette[0][0], palette[0][1], palette[0][2]);
	palette[0][3] = 255;
	unpack565(c1, palette[1][0], palette[1][1], palette[1][2]);
	palette[1][3] = 255;

	if (!allowTransparent || c0 > c1)
	{
		for (int i = 0; i < 3; ++i)
		{
			palette[2][i] = static_cast<uint8_t>((2 * palette[0][i] + palette[1][i] + 1) / 3);
			palette[3][i] = static_cast<uint8_t>((palette[0][i] + 2 * palette[1][i] + 1) / 3);
		}
		palette[2][3] = 255;
		palette[3][3] = 255;
	}
	else
	{
		for (int i = 0; i < 3; ++i)
			palette[2][i] = static_cast<uint8_t>((palette[0][i] + palette[1][i]) / 2);
		palette[2][3] = 255;
		palette[3][0] = palette[3][1] = palette[3][2] = palette[3][3] = 0;
	}

	const uint32_t bits = readU32(block + 4);
	for (int i = 0; i < 16; ++i)
	{
		const uint32_t idx = (bits >> (i * 2)) & 3u;
		std::memcpy(out[i], palette[idx], 4);
	}
}

bool decodeDds(const std::vector<uint8_t> &bytes, RgbaImage &out)
{
	if (bytes.size() < 128 || std::memcmp(bytes.data(), "DDS ", 4) != 0)
		return false;
	const uint8_t *hdr = bytes.data() + 4;
	const uint32_t height = readU32(hdr + 8);
	const uint32_t width = readU32(hdr + 12);
	if (width == 0 || height == 0 || width > 8192 || height > 8192)
		return false;

	const uint8_t *pf = hdr + 72;
	const uint32_t pfFlags = readU32(pf + 4);
	const uint32_t fourCC = readU32(pf + 8);
	const uint32_t rgbBitCount = readU32(pf + 12);
	const uint32_t rMask = readU32(pf + 16);
	const uint32_t aMask = readU32(pf + 28);

	const uint8_t *src = bytes.data() + 128;
	size_t remain = bytes.size() - 128;

	// Skip DX10 extended header if present (not used by Generals retail assets).
	if ((pfFlags & 0x4u) && fourCC == 0x30315844u) // "DX10"
		return false;

	out.width = static_cast<int>(width);
	out.height = static_cast<int>(height);
	out.pixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 255);

	if (pfFlags & 0x4u) // DDPF_FOURCC
	{
		const bool isDxt1 = (fourCC == 0x31545844u); // "DXT1"
		const bool isDxt3 = (fourCC == 0x33545844u); // "DXT3"
		const bool isDxt5 = (fourCC == 0x35545844u); // "DXT5"
		if (!isDxt1 && !isDxt3 && !isDxt5)
			return false;

		const size_t blockBytes = isDxt1 ? 8 : 16;
		const uint32_t bxCount = (width + 3) / 4;
		const uint32_t byCount = (height + 3) / 4;
		if (remain < static_cast<size_t>(bxCount) * byCount * blockBytes)
			return false;

		for (uint32_t by = 0; by < byCount; ++by)
		{
			for (uint32_t bx = 0; bx < bxCount; ++bx)
			{
				const uint8_t *blk = src + (static_cast<size_t>(by) * bxCount + bx) * blockBytes;
				uint8_t rgba[16][4];
				decodeDxtColorBlock(isDxt1 ? blk : blk + 8, rgba, isDxt1);

				if (isDxt3)
				{
					for (int i = 0; i < 16; ++i)
					{
						const uint8_t a4 = (blk[i / 2] >> ((i & 1) * 4)) & 0x0F;
						rgba[i][3] = static_cast<uint8_t>(a4 * 17);
					}
				}
				else if (isDxt5)
				{
					const uint8_t a0 = blk[0];
					const uint8_t a1 = blk[1];
					uint8_t apal[8]{a0, a1};
					if (a0 > a1)
					{
						for (int k = 1; k <= 6; ++k)
							apal[k + 1] = static_cast<uint8_t>(((7 - k) * a0 + k * a1 + 3) / 7);
					}
					else
					{
						for (int k = 1; k <= 4; ++k)
							apal[k + 1] = static_cast<uint8_t>(((5 - k) * a0 + k * a1 + 2) / 5);
						apal[6] = 0;
						apal[7] = 255;
					}
					uint64_t abits = 0;
					for (int k = 0; k < 6; ++k)
						abits |= static_cast<uint64_t>(blk[2 + k]) << (k * 8);
					for (int i = 0; i < 16; ++i)
						rgba[i][3] = apal[(abits >> (i * 3)) & 7u];
				}

				for (uint32_t py = 0; py < 4; ++py)
				{
					const uint32_t y = by * 4 + py;
					if (y >= height)
						continue;
					for (uint32_t px = 0; px < 4; ++px)
					{
						const uint32_t x = bx * 4 + px;
						if (x >= width)
							continue;
						std::memcpy(&out.pixels[(static_cast<size_t>(y) * width + x) * 4], rgba[py * 4 + px], 4);
					}
				}
			}
		}
		return true;
	}

	if ((pfFlags & 0x40u) && (rgbBitCount == 24 || rgbBitCount == 32)) // DDPF_RGB
	{
		const size_t bpp = rgbBitCount / 8;
		if (remain < static_cast<size_t>(width) * height * bpp)
			return false;
		const bool isRgbaOrder = (rMask == 0x000000FFu);
		const bool hasAlpha = (bpp == 4) && ((pfFlags & 0x1u) != 0 || aMask != 0);
		for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i)
		{
			const uint8_t *p = src + i * bpp;
			uint8_t *d = &out.pixels[i * 4];
			if (isRgbaOrder)
			{
				d[0] = p[0];
				d[1] = p[1];
				d[2] = p[2];
			}
			else
			{
				d[0] = p[2];
				d[1] = p[1];
				d[2] = p[0];
			}
			d[3] = hasAlpha ? p[3] : 255;
		}
		return true;
	}

	return false;
}

// The texture as 8-bit RGBA, from the .dds of that name first (as the renderer prefers it), else the .tga.
bool loadTexture(const std::string &name, RgbaImage &rgba)
{
	std::string base = name;
	const size_t dot = base.find_last_of('.');
	if (dot != std::string::npos)
		base.erase(dot);
	std::vector<uint8_t> bytes;
	if (readFile(TEXTURE_FOLDER + base + ".dds", bytes) && decodeDds(bytes, rgba))
		return true;
	if (readFile(TEXTURE_FOLDER + base + ".tga", bytes))
	{
		int w = 0, h = 0, ch = 0;
		stbi_uc *decoded = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &ch, 4);
		if (decoded && w > 0 && h > 0)
		{
			rgba.width = w;
			rgba.height = h;
			rgba.pixels.assign(decoded, decoded + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
			stbi_image_free(decoded);
			return true;
		}
		if (decoded)
			stbi_image_free(decoded);
	}
	return false;
}

void scaleBoxToSquare(const uint8_t *src, int srcW, int srcH, int srcStrideBytes, int dstSize, uint8_t *dstRgba)
{
	std::memset(dstRgba, 0, static_cast<size_t>(dstSize) * static_cast<size_t>(dstSize) * 4);
	const double scale = static_cast<double>(dstSize) / static_cast<double>(std::max(srcW, srcH));
	const int w = std::max(1, static_cast<int>(static_cast<double>(srcW) * scale + 0.5));
	const int h = std::max(1, static_cast<int>(static_cast<double>(srcH) * scale + 0.5));
	const int ox = (dstSize - w) / 2;
	const int oy = (dstSize - h) / 2;

	for (int y = 0; y < h; ++y)
	{
		const int sy0 = (y * srcH) / h;
		const int sy1 = std::max(sy0 + 1, ((y + 1) * srcH) / h);
		for (int x = 0; x < w; ++x)
		{
			const int sx0 = (x * srcW) / w;
			const int sx1 = std::max(sx0 + 1, ((x + 1) * srcW) / w);
			uint32_t sum[4] = {0, 0, 0, 0};
			uint32_t count = 0;
			for (int sy = sy0; sy < sy1 && sy < srcH; ++sy)
			{
				const uint8_t *row = src + static_cast<size_t>(sy) * static_cast<size_t>(srcStrideBytes);
				for (int sx = sx0; sx < sx1 && sx < srcW; ++sx)
				{
					const uint8_t *p = row + static_cast<size_t>(sx) * 4;
					sum[0] += p[0];
					sum[1] += p[1];
					sum[2] += p[2];
					sum[3] += p[3];
					++count;
				}
			}
			uint8_t *d = dstRgba + (static_cast<size_t>(oy + y) * static_cast<size_t>(dstSize) + static_cast<size_t>(ox + x)) * 4;
			if (count > 0)
			{
				d[0] = static_cast<uint8_t>(sum[0] / count);
				d[1] = static_cast<uint8_t>(sum[1] / count);
				d[2] = static_cast<uint8_t>(sum[2] / count);
				d[3] = static_cast<uint8_t>(sum[3] / count);
			}
		}
	}
}

} // namespace

MEAPI int32_t meTextureCount(void)
{
	if (!MapEditorEngine::engineStarted())
		return 0;
	return static_cast<int32_t>(textures().size());
}

MEAPI int32_t meTextureName(int32_t index, char *name, int32_t size)
{
	const std::vector<std::string> &list = textures();
	if (index < 0 || index >= static_cast<int32_t>(list.size()) || !name || size <= 0)
		return 0;
	std::snprintf(name, static_cast<size_t>(size), "%s", list[static_cast<size_t>(index)].c_str());
	return 1;
}

MEAPI int32_t meTextureThumbnail(const char *name, int32_t size, uint8_t *rgba)
{
	if (!MapEditorEngine::engineStarted() || !name || !name[0] || size <= 0 || size > 1024 || !rgba)
		return 0;
	RgbaImage full;
	if (!loadTexture(name, full) || full.width <= 0 || full.height <= 0)
		return 0;
	scaleBoxToSquare(full.pixels.data(), full.width, full.height, full.width * 4, size, rgba);
	return 1;
}

bool MapEditorEngine::textureCrop(const std::string &file, float u0, float v0, float u1, float v1, int size, uint8_t *rgba)
{
	if (size <= 0 || size > 1024 || !rgba)
		return false;
	// Interface pictures share a few textures: the last ones read stay decoded.
	static std::vector<std::pair<std::string, std::shared_ptr<RgbaImage>>> cache;
	const std::string key = lower(file);
	std::shared_ptr<RgbaImage> full;
	for (const auto &entry : cache)
		if (entry.first == key)
			full = entry.second;
	if (!full)
	{
		full = std::make_shared<RgbaImage>();
		if (!loadTexture(file, *full))
			return false;
		cache.emplace_back(key, full);
		if (cache.size() > 8)
			cache.erase(cache.begin());
	}
	const int x0 = static_cast<int>(std::clamp(u0, 0.0f, 1.0f) * static_cast<float>(full->width));
	const int y0 = static_cast<int>(std::clamp(v0, 0.0f, 1.0f) * static_cast<float>(full->height));
	const int x1 = static_cast<int>(std::clamp(u1, 0.0f, 1.0f) * static_cast<float>(full->width));
	const int y1 = static_cast<int>(std::clamp(v1, 0.0f, 1.0f) * static_cast<float>(full->height));
	if (x1 <= x0 || y1 <= y0)
		return false;
	const int stride = full->width * 4;
	const uint8_t *sub = full->pixels.data() + static_cast<size_t>(y0) * static_cast<size_t>(stride) + static_cast<size_t>(x0) * 4;
	scaleBoxToSquare(sub, x1 - x0, y1 - y0, stride, size, rgba);
	return true;
}
