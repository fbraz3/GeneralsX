/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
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
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "Common/BIGFileSystem.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"
#include "FileSystemTestFixture.h"

namespace
{

void appendLE32(std::string &out, uint32_t value)
{
	out.push_back(static_cast<char>(value & 0xFF));
	out.push_back(static_cast<char>((value >> 8) & 0xFF));
	out.push_back(static_cast<char>((value >> 16) & 0xFF));
	out.push_back(static_cast<char>((value >> 24) & 0xFF));
}

void appendBE32(std::string &out, uint32_t value)
{
	out.push_back(static_cast<char>((value >> 24) & 0xFF));
	out.push_back(static_cast<char>((value >> 16) & 0xFF));
	out.push_back(static_cast<char>((value >> 8) & 0xFF));
	out.push_back(static_cast<char>(value & 0xFF));
}

struct BigEntrySpec
{
	std::string path;
	std::string content;
};

// Builds a valid BIGF archive binary payload.
std::string buildBigArchiveBytes(const std::vector<BigEntrySpec> &entries)
{
	uint32_t headerAndTableSize = 16;
	for (const BigEntrySpec &entry : entries) {
		headerAndTableSize += 8 + static_cast<uint32_t>(entry.path.size()) + 1;
	}

	std::vector<uint32_t> offsets;
	offsets.reserve(entries.size());
	uint32_t currentOffset = headerAndTableSize;
	for (const BigEntrySpec &entry : entries) {
		offsets.push_back(currentOffset);
		currentOffset += static_cast<uint32_t>(entry.content.size());
	}

	std::string bytes;
	bytes.reserve(currentOffset);
	bytes.append("BIGF", 4);
	appendLE32(bytes, currentOffset);
	appendBE32(bytes, static_cast<uint32_t>(entries.size()));
	appendBE32(bytes, headerAndTableSize);

	for (size_t i = 0; i < entries.size(); ++i) {
		appendBE32(bytes, offsets[i]);
		appendBE32(bytes, static_cast<uint32_t>(entries[i].content.size()));
		bytes.append(entries[i].path);
		bytes.push_back('\0');
	}

	for (const BigEntrySpec &entry : entries) {
		bytes.append(entry.content);
	}

	return bytes;
}

class BIGFileSystemTest : public FileSystemTestFixture
{
protected:
	void SetUp() override
	{
		FileSystemTestFixture::SetUp();
		m_previousGlobalData = TheWritableGlobalData;
		if (TheWritableGlobalData == nullptr) {
			m_ownedGlobalData = new GlobalData;
			TheWritableGlobalData = m_ownedGlobalData;
		}
		m_previousModBIG = TheWritableGlobalData->m_modBIG;
		m_previousModDir = TheWritableGlobalData->m_modDir;
		TheWritableGlobalData->m_modBIG.clear();
		TheWritableGlobalData->m_modDir.clear();
	}

	void TearDown() override
	{
		TheWritableGlobalData->m_modBIG = m_previousModBIG;
		TheWritableGlobalData->m_modDir = m_previousModDir;
		if (m_ownedGlobalData != nullptr) {
			delete m_ownedGlobalData;
			m_ownedGlobalData = nullptr;
		}
		TheWritableGlobalData = m_previousGlobalData;
		FileSystemTestFixture::TearDown();
	}

	static BIGFileSystem *bigFS()
	{
		return static_cast<BIGFileSystem *>(TheArchiveFileSystem);
	}

	static void writeBigFile(const std::string &relativePath, const std::vector<BigEntrySpec> &entries)
	{
		writeLooseFile(relativePath.c_str(), buildBigArchiveBytes(entries));
	}

	static std::string readGameFile(const char *path)
	{
		File *file = TheFileSystem->openFile(path, File::READ | File::BINARY);
		return readFile(file);
	}

	GlobalData *m_previousGlobalData = nullptr;
	GlobalData *m_ownedGlobalData = nullptr;
	AsciiString m_previousModBIG;
	AsciiString m_previousModDir;
};

} // namespace

// Base directories (overwrite=FALSE) keep first-archive-wins lexicographical order.
TEST_F(BIGFileSystemTest, BaseDirectoryUsesFirstArchiveByName)
{
	writeBigFile("Base/01_First.big", {
		{ "Data\\INI\\Test.ini", "from-01" },
		{ "Data\\INI\\Only01.ini", "only-01" },
	});
	writeBigFile("Base/12_Second.big", {
		{ "Data\\INI\\Test.ini", "from-12" },
		{ "Data\\INI\\Only12.ini", "only-12" },
	});

	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Base", "*.big", FALSE, TRUE));

	EXPECT_EQ(readGameFile("Data\\INI\\Test.ini"), "from-01");
	EXPECT_EQ(readGameFile("Data\\INI\\Only01.ini"), "only-01");
	EXPECT_EQ(readGameFile("Data\\INI\\Only12.ini"), "only-12");
}

// Reproduces issue #452 (ShockWave): mod archives loaded via -mod <dir> must use first-archive-wins order.
TEST_F(BIGFileSystemTest, ModDirectoryUsesFirstArchiveByNameOverridingBase)
{
	writeBigFile("Base/INIZH.big", {
		{ "Data\\INI\\ControlBar.ini", "base-controlbar" },
		{ "Data\\INI\\BaseOnly.ini", "base-only" },
	});
	writeBigFile("Base/PatchZH.big", {
		{ "Data\\INI\\ControlBar.ini", "patch-controlbar" },
	});
	writeBigFile("Base/generalsx.big", {
		{ "Data\\INI\\ControlBar.ini", "generalsx-controlbar" },
	});

	writeBigFile("Mods/ShockWave/01_ControlBarPro_SHW.big", {
		{ "Data\\INI\\ControlBar.ini", "controlbar-pro" },
	});
	writeBigFile("Mods/ShockWave/12_Window.big", {
		{ "Data\\INI\\ControlBar.ini", "shockwave-base-controlbar" },
		{ "Data\\INI\\WindowOnly.ini", "window-only" },
	});

	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Base", "*.big", FALSE, TRUE));
	ASSERT_EQ(readGameFile("Data\\INI\\ControlBar.ini"), "generalsx-controlbar");

	TheWritableGlobalData->m_modDir = "Mods/ShockWave";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Data\\INI\\ControlBar.ini"), "controlbar-pro");
	EXPECT_EQ(readGameFile("Data\\INI\\WindowOnly.ini"), "window-only");
	EXPECT_EQ(readGameFile("Data\\INI\\BaseOnly.ini"), "base-only");
}

// Reproduces the ContraX mod scenario (08_Textures vs 50_Textures, 12_ControlBarPro vs 51_ControlBarPro).
TEST_F(BIGFileSystemTest, ModDirectoryContraXMultiplePairsFirstWins)
{
	writeBigFile("Base/INIZH.big", {
		{ "Art\\Textures\\ui.tga", "base-ui" },
		{ "Data\\INI\\ControlBar.ini", "base-cb" },
	});

	writeBigFile("Mods/ContraX/08_Textures.big", {
		{ "Art\\Textures\\ui.tga", "08-textures" },
	});
	writeBigFile("Mods/ContraX/12_ControlBarPro.big", {
		{ "Data\\INI\\ControlBar.ini", "12-controlbarpro" },
	});
	writeBigFile("Mods/ContraX/50_Textures.big", {
		{ "Art\\Textures\\ui.tga", "50-textures" },
	});
	writeBigFile("Mods/ContraX/51_ControlBarPro.big", {
		{ "Data\\INI\\ControlBar.ini", "51-controlbarpro" },
	});

	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Base", "*.big", FALSE, TRUE));
	TheWritableGlobalData->m_modDir = "Mods/ContraX";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Art\\Textures\\ui.tga"), "08-textures");
	EXPECT_EQ(readGameFile("Data\\INI\\ControlBar.ini"), "12-controlbarpro");
}

// Verifies strict precedence across four numbered mod archives while keeping unique files from lower-priority ones.
TEST_F(BIGFileSystemTest, ModDirectoryPreservesFullPrecedenceChainAcrossManyArchives)
{
	writeBigFile("Mods/Chain/00_Top.big", {
		{ "Data\\INI\\A.ini", "00" },
	});
	writeBigFile("Mods/Chain/01_High.big", {
		{ "Data\\INI\\A.ini", "01" },
		{ "Data\\INI\\B.ini", "01" },
	});
	writeBigFile("Mods/Chain/12_Mid.big", {
		{ "Data\\INI\\A.ini", "12" },
		{ "Data\\INI\\B.ini", "12" },
		{ "Data\\INI\\C.ini", "12" },
	});
	writeBigFile("Mods/Chain/99_Low.big", {
		{ "Data\\INI\\A.ini", "99" },
		{ "Data\\INI\\B.ini", "99" },
		{ "Data\\INI\\C.ini", "99" },
		{ "Data\\INI\\D.ini", "99" },
	});

	TheWritableGlobalData->m_modDir = "Mods/Chain";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Data\\INI\\A.ini"), "00");
	EXPECT_EQ(readGameFile("Data\\INI\\B.ini"), "01");
	EXPECT_EQ(readGameFile("Data\\INI\\C.ini"), "12");
	EXPECT_EQ(readGameFile("Data\\INI\\D.ini"), "99");
}

// Verifies subdirectories inside a mod folder are scanned and keep lexicographical first-wins order.
TEST_F(BIGFileSystemTest, ModDirectoryWithSubdirectoriesUsesFirstPathWins)
{
	writeBigFile("Mods/Nested/SubA/01_A.big", {
		{ "Data\\INI\\Shared.ini", "subA-01" },
	});
	writeBigFile("Mods/Nested/SubB/00_B.big", {
		{ "Data\\INI\\Shared.ini", "subB-00" },
		{ "Data\\INI\\SubBOnly.ini", "subB-only" },
	});

	TheWritableGlobalData->m_modDir = "Mods/Nested";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Data\\INI\\Shared.ini"), "subA-01");
	EXPECT_EQ(readGameFile("Data\\INI\\SubBOnly.ini"), "subB-only");
}

// Verifies Patch*.big files inside a mod folder still outrank normal mod archives and respect first-wins among patches.
TEST_F(BIGFileSystemTest, ModDirectoryPatchArchivesOutrankNormalModArchivesInNameOrder)
{
	writeBigFile("Mods/Patched/00_ModBase.big", {
		{ "Data\\INI\\Balance.ini", "mod-base" },
		{ "Data\\INI\\ModOnly.ini", "mod-only" },
	});
	writeBigFile("Mods/Patched/Patch01.big", {
		{ "Data\\INI\\Balance.ini", "patch-01" },
	});
	writeBigFile("Mods/Patched/Patch02.big", {
		{ "Data\\INI\\Balance.ini", "patch-02" },
		{ "Data\\INI\\Patch02Only.ini", "patch-02-only" },
	});

	TheWritableGlobalData->m_modDir = "Mods/Patched";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Data\\INI\\Balance.ini"), "patch-01");
	EXPECT_EQ(readGameFile("Data\\INI\\ModOnly.ini"), "mod-only");
	EXPECT_EQ(readGameFile("Data\\INI\\Patch02Only.ini"), "patch-02-only");
}

// Verifies primary scan precedence: generalsx*.big > Patch*.big (first-wins) > base archives (first-wins).
TEST_F(BIGFileSystemTest, PrimaryScanPreservesGeneralsXOverPatchOverBase)
{
	writeBigFile("Primary/01_Base.big", {
		{ "Data\\INI\\All.ini", "01-base" },
		{ "Data\\INI\\BaseShared.ini", "01-base" },
		{ "Data\\INI\\BaseOnly.ini", "01-only" },
	});
	writeBigFile("Primary/12_Base.big", {
		{ "Data\\INI\\All.ini", "12-base" },
		{ "Data\\INI\\BaseShared.ini", "12-base" },
	});
	writeBigFile("Primary/Patch01.big", {
		{ "Data\\INI\\All.ini", "patch-01" },
		{ "Data\\INI\\PatchShared.ini", "patch-01" },
	});
	writeBigFile("Primary/Patch02.big", {
		{ "Data\\INI\\All.ini", "patch-02" },
		{ "Data\\INI\\PatchShared.ini", "patch-02" },
	});
	writeBigFile("Primary/generalsx.big", {
		{ "Data\\INI\\All.ini", "generalsx" },
	});

	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Primary", "*.big", FALSE, TRUE));

	EXPECT_EQ(readGameFile("Data\\INI\\All.ini"), "generalsx");
	EXPECT_EQ(readGameFile("Data\\INI\\PatchShared.ini"), "patch-01");
	EXPECT_EQ(readGameFile("Data\\INI\\BaseShared.ini"), "01-base");
	EXPECT_EQ(readGameFile("Data\\INI\\BaseOnly.ini"), "01-only");
}

// Verifies fallback scan (allowPatchPrecedence=FALSE, overwrite=FALSE) never overrides primary assets, even with Patch*.big.
TEST_F(BIGFileSystemTest, FallbackScanDoesNotOverridePrimaryRoot)
{
	writeBigFile("Primary/INIZH.big", {
		{ "Data\\INI\\Shared.ini", "primary" },
	});
	writeBigFile("Fallback/PatchGenerals.big", {
		{ "Data\\INI\\Shared.ini", "fallback-patch" },
		{ "Data\\INI\\FallbackPatchOnly.ini", "fallback-patch-only" },
	});
	writeBigFile("Fallback/01_Base.big", {
		{ "Data\\INI\\Shared.ini", "fallback-base" },
		{ "Data\\INI\\FallbackBaseOnly.ini", "fallback-base-only" },
	});

	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Primary", "*.big", FALSE, TRUE));
	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Fallback", "*.big", FALSE, FALSE));

	EXPECT_EQ(readGameFile("Data\\INI\\Shared.ini"), "primary");
	EXPECT_EQ(readGameFile("Data\\INI\\FallbackPatchOnly.ini"), "fallback-patch-only");
	EXPECT_EQ(readGameFile("Data\\INI\\FallbackBaseOnly.ini"), "fallback-base-only");
}

// Verifies uppercase .BIG extensions in a mod directory are discovered and ordered identically.
TEST_F(BIGFileSystemTest, ModDirectoryHandlesUppercaseBigExtension)
{
	writeBigFile("Mods/Upper/01_FIRST.BIG", {
		{ "Data\\INI\\Ext.ini", "first-upper" },
	});
	writeBigFile("Mods/Upper/12_SECOND.big", {
		{ "Data\\INI\\Ext.ini", "second-lower" },
	});

	TheWritableGlobalData->m_modDir = "Mods/Upper";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Data\\INI\\Ext.ini"), "first-upper");
}

// Verifies -mod <file.big> combined with -mod <dir> mounts both and lets -mod <dir> override in first-wins order.
TEST_F(BIGFileSystemTest, SingleModBigAndModDirectoryCombined)
{
	writeBigFile("Base/INIZH.big", {
		{ "Data\\INI\\Target.ini", "base" },
	});
	writeBigFile("SingleMod.big", {
		{ "Data\\INI\\Target.ini", "single-mod" },
		{ "Data\\INI\\SingleOnly.ini", "single-only" },
	});
	writeBigFile("Mods/Dir/01_Override.big", {
		{ "Data\\INI\\Target.ini", "dir-01" },
	});
	writeBigFile("Mods/Dir/12_Fallback.big", {
		{ "Data\\INI\\Target.ini", "dir-12" },
	});

	ASSERT_TRUE(bigFS()->loadBigFilesFromDirectory("Base", "*.big", FALSE, TRUE));
	TheWritableGlobalData->m_modBIG = "SingleMod.big";
	TheWritableGlobalData->m_modDir = "Mods/Dir";
	bigFS()->loadMods();

	EXPECT_EQ(readGameFile("Data\\INI\\Target.ini"), "dir-01");
	EXPECT_EQ(readGameFile("Data\\INI\\SingleOnly.ini"), "single-only");
}
