/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "PreRTS.h"
#include "Common/ScratchMapFile.h"
#include "PlatformScratchOwner.h"

#include <cerrno>
#include <filesystem>

namespace {
namespace fs = std::filesystem;
constexpr char ownerName[] = ".gx-owner";
constexpr size_t maxLeafSize = 1024;

bool isMapLeaf(const std::string &name)
{
	return name.size() < maxLeafSize && name.find_first_of("/\\:") == std::string::npos
		&& name.find('\0') == std::string::npos && AsciiString(name.c_str()).endsWithNoCase(".map");
}

// GeneralsX @bugfix Captain97r 20/12/2026 Remove only the map named by the owner, never a directory of user maps.
void releaseSlot(const fs::path &dir, FILE *owner)
{
	// GeneralsX @bugfix Captain97r 20/12/2026 Another session may have reclaimed this slot while the marker was closing.
	if (!Platform::releaseScratchOwner(owner, (dir / ownerName).string().c_str()))
		return;

	std::error_code ec;
	fs::remove(dir, ec); // Succeeds only for an empty directory.
}

void recoverSlot(const fs::path &dir)
{
	std::error_code ec;
	const auto marker = dir / ownerName;
	if (!fs::is_directory(fs::symlink_status(dir, ec)) || !fs::is_regular_file(fs::symlink_status(marker, ec)))
		return;

	FILE *owner = Platform::openScratchOwner(marker.string().c_str(), false);
	if (!owner)
		return;

	char name[maxLeafSize];
	const size_t length = std::fread(name, 1, sizeof(name), owner);
	const std::string leaf(name, length);
	if (std::feof(owner) && !std::ferror(owner) && isMapLeaf(leaf))
	{
		const auto map = dir / leaf;
		const auto status = fs::symlink_status(map, ec);
		if (status.type() == fs::file_type::not_found || (fs::is_regular_file(status) && fs::remove(map, ec)))
		{
			releaseSlot(dir, owner);
			return;
		}
	}
	std::fclose(owner);
}
} // namespace

// GeneralsX @bugfix Captain97r 20/12/2026 Keep the original map filename for mission-specific terrain and water settings.
Bool ScratchMapFile::write(AsciiString &mapPath, const AsciiString &saveDirectory, const void *data, size_t size)
{
	const auto leaf = fs::path(mapPath.str()).filename().string();
	if (m_owner || !isMapLeaf(leaf))
		return FALSE;

	const fs::path root(saveDirectory.str());
	fs::path dir;
	for (UnsignedInt i = 1; ; ++i)
	{
		dir = root / (".gx-map-" + std::to_string(i));
		recoverSlot(dir);
		std::error_code ec;
		if (fs::create_directory(dir, ec))
			break;
		if (ec && ec != std::errc::file_exists)
			return FALSE;
	}

	FILE *owner = Platform::openScratchOwner((dir / ownerName).string().c_str(), true);
	if (!owner)
	{
		std::error_code ec;
		fs::remove(dir, ec);
		return FALSE;
	}

	const auto path = (dir / leaf).string();
	FILE *fp = std::fopen(path.c_str(), "wbx");
	if (!fp)
	{
		releaseSlot(dir, owner);
		return FALSE;
	}

	m_owner = owner;
	m_path = path.c_str();
	// Publish ownership before writing the map, so an interrupted write can be reclaimed as well.
	const Bool written = std::fwrite(leaf.data(), leaf.size(), 1, owner) == 1 && std::fflush(owner) == 0
		&& std::fwrite(data, size, 1, fp) == 1;
	if (std::fclose(fp) != 0 || !written)
	{
		clear();
		return FALSE;
	}
	mapPath = m_path;
	return TRUE;
}

void ScratchMapFile::clear()
{
	if (!m_owner)
		return;

	if (std::remove(m_path.str()) == 0 || errno == ENOENT)
		releaseSlot(fs::path(m_path.str()).parent_path(), m_owner);
	else
		std::fclose(m_owner); // Leave the marker so a later load can retry cleanup.
	m_owner = nullptr;
	m_path.clear();
}
