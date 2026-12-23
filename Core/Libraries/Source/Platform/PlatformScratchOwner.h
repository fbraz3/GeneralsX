/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <cstdio>

#if defined(_WIN32)
#include <share.h>
#elif !defined(__EMSCRIPTEN__)
#include <sys/file.h>
#include <sys/stat.h>
#endif

namespace Platform {

// GeneralsX @bugfix Captain97r 20/12/2026 Hold the marker until the map is released. Process exit releases the lock too.
inline FILE *openScratchOwner(const char *path, bool create)
{
#if defined(_WIN32)
	return _fsopen(path, create ? "wbx" : "rb", _SH_DENYRW);
#elif defined(__EMSCRIPTEN__)
	// Browser filesystems do not provide cross-instance advisory locks. Never reclaim another session's files.
	return create ? std::fopen(path, "wbx") : nullptr;
#else
	FILE *file = std::fopen(path, create ? "wbx" : "rb");
	if (!file)
		return nullptr;

	// An owner may have unlinked the marker between fopen and flock.
	struct stat info;
	const int flags = create ? LOCK_EX : (LOCK_EX | LOCK_NB);
	if (flock(fileno(file), flags) != 0 || fstat(fileno(file), &info) != 0 || info.st_nlink != 1)
	{
		std::fclose(file);
		return nullptr;
	}
	return file;
#endif
}

// GeneralsX @bugfix Captain97r 20/12/2026 Only the session that removes the marker can release the directory.
inline bool releaseScratchOwner(FILE *file, const char *path)
{
#if defined(_WIN32)
	// The sharing mode blocks deletion while the marker is open.
	std::fclose(file);
	return std::remove(path) == 0;
#else
	const bool removed = std::remove(path) == 0;
	std::fclose(file);
	return removed;
#endif
}

} // namespace Platform
