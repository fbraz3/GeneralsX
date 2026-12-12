/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <cerrno>
#include <cstdio>

#include "Common/AsciiString.h"

// GeneralsX @bugfix Captain97r 12/12/2026 Own only the extracted map, even if the active save directory changes.
class ScratchMapFile
{
public:
	ScratchMapFile() = default;
	ScratchMapFile(const ScratchMapFile &) = delete;
	ScratchMapFile &operator=(const ScratchMapFile &) = delete;
	~ScratchMapFile() { clear(); }

	Bool write(AsciiString &mapPath, const AsciiString &saveDirectory, const void *data, size_t size)
	{
		if (m_path.isNotEmpty())
			return FALSE;

		// Another instance may still be using the original filename.
		AsciiString path = mapPath;
		FILE *fp = std::fopen(path.str(), "wbx");
		for (UnsignedInt i = 1; !fp && errno == EEXIST && i <= 1024; ++i)
		{
			path.format("%s_gx_scratch_%u.map", saveDirectory.str(), i);
			fp = std::fopen(path.str(), "wbx");
		}
		if (!fp)
			return FALSE;

		m_path = path;
		const Bool written = std::fwrite(data, size, 1, fp) == 1;
		if (std::fclose(fp) != 0 || !written)
		{
			clear();
			return FALSE;
		}
		mapPath = path;
		return TRUE;
	}

	void clear()
	{
		if (m_path.isEmpty())
			return;

		if (std::remove(m_path.str()) == 0 || errno == ENOENT)
			m_path.clear();
		else
			DEBUG_LOG(("Failed to remove scratch map '%s'", m_path.str()));
	}

private:
	AsciiString m_path;
};
