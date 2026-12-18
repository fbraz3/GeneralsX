/*
**	Command & Conquer Generals(tm) / Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
**	Modified by GZH Neo, Copyright (C) 2026 GZH Neo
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

// EngineStart.cpp -- engine start and shutdown for the map editor, in the order of the old
// WorldBuilder (CWorldBuilderApp::InitInstance), without dialogs.
//
// The working directory becomes the data folder of the game, as the game and its tools expect it
// (relative paths to Data\ and the archives; Zero Hour finds the Generals base archives in
// ZH_Generals\). Optional INI files that are missing are skipped, so a reduced data set starts too
// (tools/mapeditor/testdaten.py); the report says what was skipped. Differences to the WorldBuilder:
// a silent audio manager (EditorAudio.h) and no video player.

#include "Engine/EngineApi.h"
#include "Engine/EditorAudio.h"
#include "Engine/EngineInternal.h"

#include "Common/ArchiveFileSystem.h"
#include "Common/BIGFileSystem.h"
#include "Common/FileSystem.h"
#include "Common/FramePacer.h"
#include "Common/GameMemory.h"
#include "Common/GlobalData.h"
#include "Common/INI.h"
#include "Common/LocalFileSystem.h"
#include "Common/NameKeyGenerator.h"
#include "Common/SubsystemInterface.h"
#include "Common/DamageFX.h"
#include "Common/ModuleFactory.h"
#include "Common/MultiplayerSettings.h"
#include "Common/PlayerTemplate.h"
#include "Common/Science.h"
#include "Common/SpecialPower.h"
#include "Common/TerrainTypes.h"
#include "Common/ThingFactory.h"
#include "Common/Upgrade.h"
#include "GameClient/Anim2D.h"
#include "GameClient/FXList.h"
#include "GameClient/GameText.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/TerrainRoads.h"
#include "GameClient/Water.h"
#include "GameLogic/Armor.h"
#include "GameLogic/CaveSystem.h"
#include "GameLogic/CrateSystem.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/ObjectCreationList.h"
#include "GameLogic/RankInfo.h"
#include "GameLogic/ScriptEngine.h"
#include "GameLogic/SidesList.h"
#include "GameLogic/Weapon.h"
#include "W3DDevice/Common/W3DModuleFactory.h"
#include "W3DDevice/GameClient/W3DFileSystem.h"
#include "W3DDevice/GameClient/W3DParticleSys.h"
#ifdef _WIN32
#include "Win32Device/Common/Win32LocalFileSystem.h"
#else
#include "StdDevice/Common/StdLocalFileSystem.h"
using Win32LocalFileSystem = StdLocalFileSystem;
#endif

#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

// Globals that the game's WinMain.cpp / SDL3Main.cpp defines and the engine libraries use.
HWND ApplicationHWnd = nullptr;
HINSTANCE ApplicationHInstance = nullptr;
#ifdef SAGE_USE_SDL3
struct SDL_Window;
SDL_Window *TheSDL3Window = nullptr;
#endif
#ifndef _WIN32
int __argc = 0;
char **__argv = nullptr;
#endif
const char *gAppPrefix = "me_";
const Char *g_strFile = "data\\Generals.str";
const Char *g_csfFile = "data\\%s\\Generals.csf";

// The crash log of StackDump.cpp prints the address of WinMain; this library has no program entry.
#ifdef _WIN32
int APIENTRY WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
	return 0;
}
#endif

namespace
{

bool s_started = false;
bool s_failedOnce = false;
std::string s_report;
FILE *s_log = nullptr;
std::wstring s_shaderFolder;
std::string s_shaderFolderAnsi;		// with a trailing backslash; the engine's file API is ANSI
// Last step or INI file of the start, for the error message: INI errors are thrown as plain codes.
std::string s_step;
SubsystemInterfaceList *s_subsystems = nullptr;

std::string narrow(const wchar_t *text)
{
	if (!text)
		return std::string();
#ifdef _WIN32
	const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
	std::string out(n > 0 ? static_cast<size_t>(n - 1) : 0u, '\0');
	if (n > 1)
		WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), n, nullptr, nullptr);
	return out;
#else
	std::string out;
	for (const wchar_t *p = text; *p; ++p)
	{
		const uint32_t cp = static_cast<uint32_t>(*p);
		if (cp < 0x80)
		{
			out.push_back(static_cast<char>(cp));
		}
		else if (cp < 0x800)
		{
			out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
			out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
		}
		else if (cp < 0x10000)
		{
			out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
			out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
		}
		else
		{
			out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
			out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
		}
	}
	return out;
#endif
}

// The shaders are not game data: paths below shaders\ go to the Shaders folder next to the editor,
// everything else to the data folder (the working directory). Both the renderer (through the W3D
// file factory) and the shader manager (directly) read them through this file system.
class EditorLocalFileSystem : public Win32LocalFileSystem
{
public:
	// GeneralsX @bugfix Meeseeks 15/12/2026 Win32LocalFileSystem and StdLocalFileSystem share the 3-arg openFile signature.
	virtual File *openFile(const Char *filename, Int access = File::NONE, size_t bufferSize = File::BUFFERSIZE) override
	{
		std::string buffer;
		return Win32LocalFileSystem::openFile(redirect(filename, buffer), access, bufferSize);
	}
	virtual Bool doesFileExist(const Char *filename) const override
	{
		std::string buffer;
		return Win32LocalFileSystem::doesFileExist(redirect(filename, buffer));
	}
	virtual Bool getFileInfo(const AsciiString &filename, FileInfo *fileInfo) const override
	{
		std::string buffer;
		return Win32LocalFileSystem::getFileInfo(AsciiString(redirect(filename.str(), buffer)), fileInfo);
	}

private:
	static const Char *redirect(const Char *filename, std::string &buffer)
	{
		static const char PREFIX[] = "shaders\\";
		if (!filename || s_shaderFolderAnsi.empty() || _strnicmp(filename, PREFIX, sizeof(PREFIX) - 1) != 0)
			return filename;
		buffer = s_shaderFolderAnsi + (filename + sizeof(PREFIX) - 1);
		return buffer.c_str();
	}
};

template <class SUBSYSTEM>
void initSubsystem(SUBSYSTEM *&ref, SUBSYSTEM *sys, const char *path1 = nullptr, const char *path2 = nullptr)
{
	// Only files or directories that exist: a reduced data set has no Default\ folder and fewer INI files.
	// GeneralsX @bugfix Meeseeks 17/12/2026 Match INI::loadFileDirectory lookup so INI stems and directories (e.g. Data\INI\Object) inside .big archives are not skipped.
	auto exists = [](const char *p) {
		if (!p || !p[0])
			return false;
		if (TheFileSystem->doesFileExist(p))
			return true;
		AsciiString iniDir(p);
		AsciiString iniFile(p);
		const char ext[] = ".ini";
		if (iniDir.endsWithNoCase(ext))
			iniDir.truncateBy(static_cast<Int>(sizeof(ext) - 1));
		if (!iniFile.endsWithNoCase(ext))
			iniFile.concat(ext);
		if (TheFileSystem->doesFileExist(iniFile.str()))
			return true;
		if (!iniDir.endsWith("\\") && !iniDir.endsWith("/"))
			iniDir.concat('\\');
		FilenameList files;
		TheFileSystem->getFileListInDirectory(iniDir, "*.ini", files, TRUE);
		return !files.empty();
	};
	const bool has1 = exists(path1);
	const bool has2 = exists(path2);
	if (path1 && !has1)
		MapEditorEngine::report(std::string("skipped (missing): ") + path1);
	if (path2 && !has2)
		MapEditorEngine::report(std::string("skipped (missing): ") + path2);
	s_step = std::string(path1 ? path1 : path2 ? path2 : "subsystem init");
	ref = sys;
	s_subsystems->initSubsystem(sys, has1 ? path1 : nullptr, has2 ? path2 : nullptr, nullptr, AsciiString::TheEmptyString);
}

class StepTimer
{
public:
	explicit StepTimer(const char *name) : m_name(name), m_start(std::chrono::steady_clock::now()) { s_step = name; }
	~StepTimer()
	{
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_start).count();
		char line[160];
		std::snprintf(line, sizeof(line), "%-28s %8.1f ms", m_name, ms);
		MapEditorEngine::report(line);
	}

private:
	const char *m_name;
	std::chrono::steady_clock::time_point m_start;
};

void startSubsystems(bool windowsOnly)
{
	{
		StepTimer t("file system");
		// GeneralsX @bugfix fbraz 14/12/2026 Initialize TheFramePacer for WaterRenderObjClass::update() and other rendering systems.
		if (TheFramePacer == nullptr)
			TheFramePacer = new FramePacer();
		TheNameKeyGenerator = new NameKeyGenerator;
		TheNameKeyGenerator->init();
		TheFileSystem = new FileSystem;
		initSubsystem(TheLocalFileSystem, static_cast<LocalFileSystem *>(new EditorLocalFileSystem));
		initSubsystem(TheArchiveFileSystem, static_cast<ArchiveFileSystem *>(new BIGFileSystem));
	}
	{
		StepTimer t("GameData.ini");
		initSubsystem(TheWritableGlobalData, new GlobalData(), "Data\\INI\\Default\\GameData.ini", "Data\\INI\\GameData.ini");
		TheWritableGlobalData->m_isWorldBuilder = TRUE;
		TheWritableGlobalData->m_useHalfHeightMap = false;
		TheWritableGlobalData->m_enableBehindBuildingMarkers = false;
		// Terrain and shroud divide by the cell size; incomplete data must not end in a division by zero.
		if (TheWritableGlobalData->m_partitionCellSize <= 0.0f)
		{
			TheWritableGlobalData->m_partitionCellSize = 40.0f;
			MapEditorEngine::report("PartitionCellSize missing, using 40");
		}
	}
	{
		StepTimer t("Water.ini");
		INI ini;
		for (const char *p : {"Data\\INI\\Default\\Water.ini", "Data\\INI\\Water.ini"})
		{
			if (TheFileSystem->doesFileExist(p))
				ini.load(AsciiString(p), INILoadType::INI_LOAD_OVERWRITE, nullptr);
		}
		// Begin_Render reads the water opacity; a data set without Water.ini gets the defaults.
		if (TheWaterTransparency == nullptr)
			TheWaterTransparency = newInstance(WaterTransparencySetting);
	}
	if (!windowsOnly)
	{
		StepTimer t("Terrain.ini, Roads.ini");
		initSubsystem(TheTerrainTypes, new TerrainTypeCollection(), "Data\\INI\\Default\\Terrain.ini", "Data\\INI\\Terrain.ini");
		initSubsystem(TheTerrainRoads, new TerrainRoadCollection(), "Data\\INI\\Default\\Roads.ini", "Data\\INI\\Roads.ini");
	}
	{
		StepTimer t(windowsOnly ? "texts" : "texts, science, scripts");
		initSubsystem(TheGameText, CreateGameTextInterface());
	}
	if (!windowsOnly)
	{
		StepTimer t("science, scripts");
		initSubsystem(TheScienceStore, new ScienceStore(), "Data\\INI\\Default\\Science.ini", "Data\\INI\\Science.ini");
		initSubsystem(TheMultiplayerSettings, new MultiplayerSettings(), "Data\\INI\\Default\\Multiplayer.ini", "Data\\INI\\Multiplayer.ini");
		initSubsystem(TheScriptEngine, static_cast<ScriptEngine *>(new ScriptEngine()));
		TheScriptEngine->turnBreezeOff();
		// Only the Zero Hour data has the script names file.
		if (TheFileSystem->doesFileExist("Data\\Scripts\\Scripts.ini"))
		{
			INI ini;
			ini.load(AsciiString("Data\\Scripts\\Scripts.ini"), INILoadType::INI_LOAD_OVERWRITE, nullptr);
		}
	}
	{
		StepTimer t("sound definitions");
		initSubsystem(TheAudio, static_cast<AudioManager *>(new MapEditorEngine::EditorAudioManager()));
	}
	if (!windowsOnly)
	{
		StepTimer t("object catalog");
		initSubsystem(TheModuleFactory, static_cast<ModuleFactory *>(new W3DModuleFactory()));
		initSubsystem(TheSidesList, new SidesList());
		initSubsystem(TheCaveSystem, new CaveSystem());
		initSubsystem(TheRankInfoStore, new RankInfoStore(), nullptr, "Data\\INI\\Rank.ini");
		initSubsystem(ThePlayerTemplateStore, new PlayerTemplateStore(), "Data\\INI\\Default\\PlayerTemplate.ini", "Data\\INI\\PlayerTemplate.ini");
		initSubsystem(TheSpecialPowerStore, new SpecialPowerStore(), "Data\\INI\\Default\\SpecialPower.ini", "Data\\INI\\SpecialPower.ini");
		initSubsystem(TheParticleSystemManager, static_cast<ParticleSystemManager *>(new W3DParticleSystemManager()));
		initSubsystem(TheFXListStore, new FXListStore(), "Data\\INI\\Default\\FXList.ini", "Data\\INI\\FXList.ini");
		initSubsystem(TheWeaponStore, new WeaponStore(), nullptr, "Data\\INI\\Weapon.ini");
		initSubsystem(TheObjectCreationListStore, new ObjectCreationListStore(), "Data\\INI\\Default\\ObjectCreationList.ini", "Data\\INI\\ObjectCreationList.ini");
		initSubsystem(TheLocomotorStore, new LocomotorStore(), nullptr, "Data\\INI\\Locomotor.ini");
		initSubsystem(TheDamageFXStore, new DamageFXStore(), nullptr, "Data\\INI\\DamageFX.ini");
		initSubsystem(TheArmorStore, new ArmorStore(), nullptr, "Data\\INI\\Armor.ini");
		initSubsystem(TheThingFactory, new ThingFactory(), "Data\\INI\\Default\\Object", "Data\\INI\\Object");
		initSubsystem(TheCrateSystem, new CrateSystem(), "Data\\INI\\Default\\Crate.ini", "Data\\INI\\Crate.ini");
		initSubsystem(TheUpgradeCenter, new UpgradeCenter, "Data\\INI\\Default\\Upgrade.ini", "Data\\INI\\Upgrade.ini");
		initSubsystem(TheAnim2DCollection, new Anim2DCollection);
	}
	{
		StepTimer t("post-processing");
		s_subsystems->postProcessLoadAll();
	}
	TheW3DFileSystem = new W3DFileSystem;
}

// Lighting of GameData.ini, kept before a map changes the global data.
struct DefaultLighting
{
	TimeOfDay timeOfDay = TIME_OF_DAY_AFTERNOON;
	GlobalData::TerrainLighting terrain[TIME_OF_DAY_COUNT][MAX_GLOBAL_LIGHTS] = {};
	GlobalData::TerrainLighting objects[TIME_OF_DAY_COUNT][MAX_GLOBAL_LIGHTS] = {};
	Real waterHeight = 0.0f;
};
DefaultLighting s_defaultLighting;

void keepDefaultLighting()
{
	const GlobalData &gd = *TheGlobalData;
	s_defaultLighting.timeOfDay = gd.m_timeOfDay;
	s_defaultLighting.waterHeight = gd.m_waterPositionZ;
	for (Int t = 0; t < TIME_OF_DAY_COUNT; t++)
	{
		for (Int i = 0; i < MAX_GLOBAL_LIGHTS; i++)
		{
			s_defaultLighting.terrain[t][i] = gd.m_terrainLighting[t][i];
			s_defaultLighting.objects[t][i] = gd.m_terrainObjectsLighting[t][i];
		}
	}
}

void copyLight(const GlobalData::TerrainLighting &from, MeLight &to)
{
	to.ambient[0] = from.ambient.red;
	to.ambient[1] = from.ambient.green;
	to.ambient[2] = from.ambient.blue;
	to.diffuse[0] = from.diffuse.red;
	to.diffuse[1] = from.diffuse.green;
	to.diffuse[2] = from.diffuse.blue;
	to.position[0] = from.lightPos.x;
	to.position[1] = from.lightPos.y;
	to.position[2] = from.lightPos.z;
}

} // namespace

namespace MapEditorEngine
{

void report(const std::string &line)
{
	s_report += line;
	s_report += '\n';
	if (s_log)
	{
		std::fprintf(s_log, "%s\n", line.c_str());
		std::fflush(s_log);
	}
}

bool engineStarted()
{
	return s_started;
}

void restoreDefaultLighting()
{
	if (!s_started)
		return;
	GlobalData &gd = *TheWritableGlobalData;
	gd.m_timeOfDay = s_defaultLighting.timeOfDay;
	for (Int t = 0; t < TIME_OF_DAY_COUNT; t++)
	{
		for (Int i = 0; i < MAX_GLOBAL_LIGHTS; i++)
		{
			gd.m_terrainLighting[t][i] = s_defaultLighting.terrain[t][i];
			gd.m_terrainObjectsLighting[t][i] = s_defaultLighting.objects[t][i];
		}
	}
}

void setError(char *error, int32_t size, const std::string &text)
{
	report("error: " + text);
	if (error && size > 0)
	{
		const size_t n = text.size() < static_cast<size_t>(size - 1) ? text.size() : static_cast<size_t>(size - 1);
		std::memcpy(error, text.data(), n);
		error[n] = '\0';
	}
}

} // namespace MapEditorEngine

MEAPI int32_t meApiVersion(void)
{
	return ME_API_VERSION;
}

MEAPI int32_t meEngineStart(const MeEngineSettings *settings, char *error, int32_t errorSize)
{
	using MapEditorEngine::setError;
	// GeneralsX @bugfix fbraz 14/12/2026 Ensure C decimal-point parsing for INI files even when the host UI framework sets a localized LC_NUMERIC.
	std::setlocale(LC_NUMERIC, "C");
	if (s_started)
		return 1;
	if (s_failedOnce)
	{
		setError(error, errorSize, "the engine failed to start before; restart the editor");
		return 0;
	}
	if (!settings || !settings->dataFolder || !settings->dataFolder[0])
	{
		setError(error, errorSize, "no data folder");
		return 0;
	}
	if (settings->logFile && settings->logFile[0])
		s_log = std::fopen(narrow(settings->logFile).c_str(), "w");
	s_shaderFolder = settings->shaderFolder ? settings->shaderFolder : L"";
	if (!s_shaderFolder.empty())
	{
		s_shaderFolderAnsi = narrow(s_shaderFolder.c_str());
		if (!s_shaderFolderAnsi.empty() && s_shaderFolderAnsi.back() != '\\' && s_shaderFolderAnsi.back() != '/')
			s_shaderFolderAnsi += '\\';
	}
	MapEditorEngine::report(std::string("game: ") + (settings->game == ME_GAME_GENERALS ? "Generals" : "Zero Hour"));
	const std::string dataFolderUtf8 = narrow(settings->dataFolder);
	MapEditorEngine::report("data: " + dataFolderUtf8);
	MapEditorEngine::report("shaders: " + narrow(s_shaderFolder.c_str()));

	std::error_code ec;
	std::filesystem::current_path(std::filesystem::path(dataFolderUtf8), ec);
	if (ec)
	{
		setError(error, errorSize, "data folder not found: " + dataFolderUtf8);
		return 0;
	}

	const auto start = std::chrono::steady_clock::now();
	try
	{
		initMemoryManager();
		s_subsystems = new SubsystemInterfaceList;
		startSubsystems(settings->windowsOnly != 0);
		keepDefaultLighting();
	}
	catch (const std::exception &e)
	{
		s_failedOnce = true;
		setError(error, errorSize, std::string("engine start failed: ") + e.what());
		return 0;
	}
	catch (...)
	{
		s_failedOnce = true;
		setError(error, errorSize, "engine start failed while reading the game data, at: " + s_step);
		return 0;
	}
	char line[96];
	std::snprintf(line, sizeof(line), "engine started in %.0f ms",
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
	MapEditorEngine::report(line);
	s_started = true;
	return 1;
}

MEAPI int32_t meMapDefaults(MeMapDefaults *defaults)
{
	if (!s_started || !defaults)
		return 0;
	*defaults = MeMapDefaults{};
	defaults->timeOfDay = s_defaultLighting.timeOfDay;
	for (Int t = 0; t < 4; t++)
	{
		for (Int i = 0; i < MAX_GLOBAL_LIGHTS && i < 3; i++)
		{
			copyLight(s_defaultLighting.terrain[t + TIME_OF_DAY_FIRST][i], defaults->terrain[t][i]);
			copyLight(s_defaultLighting.objects[t + TIME_OF_DAY_FIRST][i], defaults->objects[t][i]);
		}
	}
	defaults->waterHeight = s_defaultLighting.waterHeight;
	return 1;
}

MEAPI void meEngineStop(void)
{
	MapEditorEngine::shutdownView();
	MapEditorEngine::clearCatalog();
	MapEditorEngine::clearTerrains();
	MapEditorEngine::clearMolds();
	MapEditorEngine::clearScriptValues();
	if (s_subsystems)
	{
		s_subsystems->shutdownAll();
		delete s_subsystems;
		s_subsystems = nullptr;
	}
	delete TheFileSystem;
	TheFileSystem = nullptr;
	delete TheW3DFileSystem;
	TheW3DFileSystem = nullptr;
	delete TheNameKeyGenerator;
	TheNameKeyGenerator = nullptr;
	delete TheFramePacer;
	TheFramePacer = nullptr;
	s_started = false;
	if (s_log)
	{
		std::fclose(s_log);
		s_log = nullptr;
	}
}

MEAPI int32_t meEngineReport(char *text, int32_t size)
{
	if (text && size > 0)
	{
		const size_t n = s_report.size() < static_cast<size_t>(size - 1) ? s_report.size() : static_cast<size_t>(size - 1);
		std::memcpy(text, s_report.data(), n);
		text[n] = '\0';
	}
	return static_cast<int32_t>(s_report.size());
}
