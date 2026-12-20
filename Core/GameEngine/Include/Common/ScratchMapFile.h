/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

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

	Bool write(AsciiString &mapPath, const AsciiString &saveDirectory, const void *data, size_t size);
	void clear();

private:
	AsciiString m_path;
	FILE *m_owner = nullptr;
};
