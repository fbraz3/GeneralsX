/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: MapUtil.cpp //////////////////////////////////////////////////////////////////////////////
// Author: Matt Campbell, December 2001
// Description: Map utility/convenience routines
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include <cstdint>
#include <set>

#include "PlatformPaths.h"
#include "Lib/PathUtil.h"

static std::set<std::string> s_failedMapLookups;

#include "Common/crc.h"
#include "Common/FileSystem.h"
#include "Common/LocalFileSystem.h"
#include "Common/file.h"
#include "Common/GlobalData.h"
#include "Common/GameState.h"
#include "Common/GameEngine.h"
#include "Common/NameKeyGenerator.h"
#include "Common/DataChunk.h"
#include "Common/MapReaderWriterInfo.h"
#include "Common/MessageStream.h"
#include "Common/WellKnownKeys.h"
#include "Common/INI.h"
#include "Common/QuotedPrintable.h"
#include "Common/SkirmishBattleHonors.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/MapObject.h"
#include "GameClient/GameText.h"
#include "GameClient/WindowLayout.h"
#include "GameClient/Gadget.h"
#include "GameClient/Image.h"
#include "GameClient/Shell.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/MapUtil.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/FPUControl.h"
#include "GameNetwork/GameInfo.h"
#include "GameNetwork/NetworkDefs.h"

#include <Utility/algorithm_adapter.h>


//-------------------------------------------------------------------------------
// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////
static const char *mapExtension = ".map";

static Int m_width = 0;						///< Height map width.
static Int m_height = 0;					///< Height map height (y size of array).
static Int m_borderSize = 0;			///< Non-playable border area.
static std::vector<ICoord2D> m_boundaries;	///< All the boundaries we use for the map
static Int m_dataSize = 0;				///< size of m_data.
static UnsignedByte *m_data = nullptr;	///< array of z(height) values in the height map.
static Dict worldDict = 0;

static WaypointMap *m_waypoints = nullptr;
static Coord3DList	m_supplyPositions;
static Coord3DList	m_techPositions;

static Int m_mapDX = 0;
static Int m_mapDY = 0;

static UnsignedInt calcCRC( AsciiString fname )
{
	CRC theCRC;
	theCRC.clear();

	File *fp = TheFileSystem->openFile(fname.str(), File::READ);
	if( !fp )
	{
		DEBUG_CRASH(("Couldn't open '%s'", fname.str()));
		return 0;
	}

	UnsignedByte buf[4096];
	Int num;
	while ( (num=fp->read(buf, 4096)) > 0 )
	{
		theCRC.computeCRC(buf, num);
	}

	fp->close();
	fp = nullptr;

	return theCRC.get();
}

// GeneralsX @bugfix khiziresmars 21/12/2026 Passed to map parsers so each chunk can be bounded by the bytes
// actually left in the file: a chunk's declared size is not checked against the stream before its parser runs.
struct MapLoadStreamInfo
{
	ChunkInputStream *stream;
	UnsignedInt size;
	Bool hasHeightMapData;
};

static void requireChunkFitsInStream(const DataChunkInfo *info, const void *userData)
{
	const MapLoadStreamInfo *streamInfo = static_cast<const MapLoadStreamInfo *>(userData);
	if (streamInfo != nullptr && streamInfo->stream != nullptr) {
		const UnsignedInt pos = streamInfo->stream->tell();
		const UnsignedInt bytesLeft = pos < streamInfo->size ? streamInfo->size - pos : 0;
		if (info->dataSize < 0 || (UnsignedInt)info->dataSize > bytesLeft) {
			throw ERROR_CORRUPT_FILE_FORMAT;
		}
	}
}

static Bool ParseObjectDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData)
{
	requireChunkFitsInStream(info, userData);
	Bool readDict = info->version >= K_OBJECTS_VERSION_2;

	Coord3D loc;
	loc.x = file.readReal();
	loc.y = file.readReal();
	loc.z = file.readReal();
	if (info->version <= K_OBJECTS_VERSION_2)
	{
		loc.z = 0;
	}

	Real angle = file.readReal();
	Int flags = file.readInt();
	AsciiString name = file.readAsciiString();
	Dict d;
	if (readDict)
	{
		d = file.readDict();
	}
	MapObject *pThisOne;

	// create the map object
	pThisOne = newInstance( MapObject )( loc, name, angle, flags, &d,
														TheThingFactory->findTemplate( name, FALSE ) );

//DEBUG_LOG(("obj %s owner %s",name.str(),d.getAsciiString(TheKey_originalOwner).str()));

	if (pThisOne->getProperties()->getType(TheKey_waypointID) == Dict::DICT_INT)
	{
		pThisOne->setIsWaypoint();

		// grab useful info
		(*m_waypoints)[pThisOne->getWaypointName()] = loc;
	}
	else if (pThisOne->getThingTemplate() && pThisOne->getThingTemplate()->isKindOf(KINDOF_TECH_BUILDING))
	{
		m_techPositions.push_back(loc);
	}
	else if (pThisOne->getThingTemplate() && pThisOne->getThingTemplate()->isKindOf(KINDOF_SUPPLY_SOURCE_ON_PREVIEW))
	{
		m_supplyPositions.push_back(loc);
	}

	deleteInstance(pThisOne);
	return TRUE;
}

static Bool ParseObjectsDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData)
{
	requireChunkFitsInStream(info, userData);
	file.m_currentObject = nullptr;
	file.registerParser( "Object", info->label, ParseObjectDataChunk );
	return (file.parse(userData));
}

static Bool ParseWorldDictDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData)
{
	requireChunkFitsInStream(info, userData);
	worldDict = file.readDict();
	return true;
}

static Bool ParseSizeOnly(DataChunkInput &file, DataChunkInfo *info, void *userData)
{
	// GeneralsX @bugfix khiziresmars 21/12/2026 Reject a truncated chunk whose declared size runs past the end of
	// the file: reads past the end return short counts that readInt() ignores, leaving indeterminate values.
	requireChunkFitsInStream(info, userData);
	MapLoadStreamInfo *streamInfo = static_cast<MapLoadStreamInfo *>(userData);
	// GeneralsX @bugfix khiziresmars 20/12/2026 Reject a chunk too short for its fixed header before reading it:
	// release builds do not bound readInt() by the chunk, so a short chunk read past it and left a bogus
	// (unsigned-wrapped) remaining size for the border-count check below.
	Int headerInts = 2;
	if (info->version >= K_HEIGHT_MAP_VERSION_3) ++headerInts;
	if (info->version >= K_HEIGHT_MAP_VERSION_4) ++headerInts;
	if (info->dataSize < 0 || info->dataSize < headerInts * (Int)sizeof(Int)) {
		throw ERROR_CORRUPT_FILE_FORMAT;
	}
	m_width = file.readInt();
	m_height = file.readInt();
	if (info->version >= K_HEIGHT_MAP_VERSION_3) {
		m_borderSize = file.readInt();
	} else {
		m_borderSize = 0;
	}

	if (info->version >= K_HEIGHT_MAP_VERSION_4) {
		Int numBorders = file.readInt();
		// GeneralsX @bugfix khiziresmars 20/12/2026 Reject a corrupt border count before resizing: a negative
		// value threw std::length_error (not an ErrorCode) and a huge one could exhaust memory, so the map
		// cache scan still aborted instead of skipping the bad map. Each border is two Ints in this chunk.
		if (numBorders < 0 || (unsigned int)numBorders > file.getChunkDataSizeLeft() / (2 * sizeof(Int))) {
			throw ERROR_CORRUPT_FILE_FORMAT;
		}
		m_boundaries.resize(numBorders);
		for (int i = 0; i < numBorders; ++i) {
			m_boundaries[i].x = file.readInt();
			m_boundaries[i].y = file.readInt();
		}
	}
	if (streamInfo != nullptr) {
		streamInfo->hasHeightMapData = true;
	}
	return true;

	m_dataSize = file.readInt();
	m_data = NEW UnsignedByte[m_dataSize];	// pool[]ify
	if (m_dataSize <= 0 || (m_dataSize != (m_width*m_height))) {
		throw ERROR_CORRUPT_FILE_FORMAT	;
	}
	file.readArrayOfBytes((char *)m_data, m_dataSize);
	// Resize me.
	if (info->version == K_HEIGHT_MAP_VERSION_1) {
		Int newWidth = (m_width+1)/2;
		Int newHeight = (m_height+1)/2;
		Int i, j;
		for (i=0; i<newHeight; i++) {
			for (j=0; j<newWidth; j++) {
				m_data[i*newWidth+j] = m_data[2*i*m_width+2*j];
			}
		}
		m_width = newWidth;
		m_height = newHeight;
	}
	return true;
}

static Bool ParseSizeOnlyInChunk(DataChunkInput &file, DataChunkInfo *info, void *userData)
{
	return ParseSizeOnly(file, info, userData);
}

static Bool loadMap( AsciiString filename )
{
	CachedFileInputStream fileStrm;

	if( !fileStrm.open(filename) )
	{
		return FALSE;
	}

	ChunkInputStream *pStrm = &fileStrm;

	DataChunkInput file( pStrm );

	m_waypoints = NEW WaypointMap;

	file.registerParser( "HeightMapData", AsciiString::TheEmptyString, ParseSizeOnlyInChunk );
	file.registerParser( "WorldInfo", AsciiString::TheEmptyString, ParseWorldDictDataChunk );
	file.registerParser( "ObjectsList", AsciiString::TheEmptyString, ParseObjectsDataChunk );
	// GeneralsX @bugfix khiziresmars 21/12/2026 Measure the stream (absoluteSeek clamps to its end) so the
	// height-map parser can reject chunks that claim more bytes than the file holds.
	MapLoadStreamInfo streamInfo;
	streamInfo.stream = pStrm;
	streamInfo.hasHeightMapData = false;
	const UnsignedInt startPos = pStrm->tell();
	pStrm->absoluteSeek(0xFFFFFFFFu);
	streamInfo.size = pStrm->tell();
	pStrm->absoluteSeek(startPos);
	if (!file.parse(&streamInfo) || !streamInfo.hasHeightMapData) {
		throw(ERROR_CORRUPT_FILE_FORMAT);
	}

	m_mapDX = m_width  - 2*m_borderSize;
	m_mapDY = m_height - 2*m_borderSize;

	return TRUE;
}

static void resetMap()
{
	delete[] m_data;
	m_data = nullptr;

	delete m_waypoints;
	m_waypoints = nullptr;

	m_techPositions.clear();
	m_supplyPositions.clear();
	// GeneralsX @bugfix fbraz3 22/12/2026 Clear dimensions and boundaries so failed/partial loads never leak stale state
	m_width = 0;
	m_height = 0;
	m_borderSize = 0;
	m_mapDX = 0;
	m_mapDY = 0;
	m_boundaries.clear();
}

static void getExtent( Region3D *extent )
{
	extent->lo.x = 0.0f;

	extent->lo.y = 0.0f;

	// Note - m_mapDX & Y are the number of height map grids wide, so we have to
	// multiply by the grid width.
	extent->hi.x = m_mapDX*MAP_XY_FACTOR;
	extent->hi.y = m_mapDY*MAP_XY_FACTOR;

	extent->lo.z = 0;
	extent->hi.z = 0;
}

//-------------------------------------------------------------------------------

void WaypointMap::update()
{
	if (!m_waypoints)
	{
		m_numStartSpots = 1;
		return;
	}

	this->clear();

	AsciiString startingCamName = TheNameKeyGenerator->keyToName(TheKey_InitialCameraPosition);
	WaypointMap::const_iterator it;

	it = m_waypoints->find(startingCamName);
	if (it != m_waypoints->end())
	{
		(*this)[startingCamName] = it->second;
	}

	m_numStartSpots = 0;
	for (Int i=0; i<MAX_SLOTS; ++i)
	{
		startingCamName.format("Player_%d_Start", i+1); // start pos waypoints are 1-based
		it = m_waypoints->find(startingCamName);
		if (it != m_waypoints->end())
		{
			(*this)[startingCamName] = it->second;
			++m_numStartSpots;
		}
		else
		{
			break;
		}
	}

	m_numStartSpots = std::max(m_numStartSpots, 1);
}

const char *const MapCache::m_mapCacheName = "MapCache.ini";

AsciiString MapCache::getMapDir() const
{
	return "Maps";
}

AsciiString MapCache::getUserMapDir() const
{
	AsciiString tmp = TheGlobalData->getPath_UserData();
	tmp.concat(getMapDir());
	return tmp;
}

AsciiString MapCache::getMapExtension() const
{
	return "map";
}

AsciiString MapCache::getCachePath( const AsciiString &mapDir )
{
	AsciiString path = mapDir;
	FileSystem::ensureTrailingPathSeparatorInPath(path);
	path.concat(m_mapCacheName);
	return path;
}

void MapCache::writeCacheINI( const AsciiString &mapDir )
{
	AsciiString filepath = getCachePath(mapDir);

	TheFileSystem->createDirectory(mapDir);

	FILE *fp = fopen(filepath.str(), "w");
	DEBUG_ASSERTCRASH(fp != nullptr, ("Failed to create %s", filepath.str()));
	if (fp == nullptr) {
		return;
	}

	fprintf(fp, "; FILE: %s /////////////////////////////////////////////////////////////\n", filepath.str());
	fprintf(fp, "; This INI file is auto-generated - do not modify\n");
	fprintf(fp, "; /////////////////////////////////////////////////////////////////////////////\n");

	MapCache::iterator it = begin();
	for (; it != end(); ++it)
	{
		if (it->first.startsWithNoCase(mapDir.str()))
		{
			const MapMetaData &md = it->second;
			fprintf(fp, "\nMapCache %s\n", AsciiStringToQuotedPrintable(it->first.str()).str());
			fprintf(fp, "  fileSize = %u\n", md.m_filesize);
			fprintf(fp, "  fileCRC = %u\n", md.m_CRC);
			fprintf(fp, "  timestampLo = %d\n", md.m_timestamp.m_lowTimeStamp);
			fprintf(fp, "  timestampHi = %d\n", md.m_timestamp.m_highTimeStamp);
			fprintf(fp, "  isOfficial = %s\n", (md.m_isOfficial)?"yes":"no");

			fprintf(fp, "  isMultiplayer = %s\n", (md.m_isMultiplayer)?"yes":"no");
			fprintf(fp, "  numPlayers = %d\n", md.m_numPlayers);

			fprintf(fp, "  extentMin = X:%2.2f Y:%2.2f Z:%2.2f\n", md.m_extent.lo.x, md.m_extent.lo.y, md.m_extent.lo.z);
			fprintf(fp, "  extentMax = X:%2.2f Y:%2.2f Z:%2.2f\n", md.m_extent.hi.x, md.m_extent.hi.y, md.m_extent.hi.z);

// BAD AND NOW UNUSED:  the mapcache.ini should not contain localized data... using the lookup tag instead
#if RTS_GENERALS
			fprintf(fp, "  displayName = %s\n", UnicodeStringToQuotedPrintable(md.m_displayName).str());
#else
			fprintf(fp, "  nameLookupTag = %s\n", md.m_nameLookupTag.str());
#endif

			Coord3D pos;
			WaypointMap::const_iterator itw = md.m_waypoints.begin();
			for (; itw != md.m_waypoints.end(); ++itw)
			{
				pos = itw->second;
				fprintf(fp, "  %s = X:%2.2f Y:%2.2f Z:%2.2f\n", itw->first.str(), pos.x, pos.y, pos.z);
			}
			Coord3DList::const_iterator itc3d = md.m_techPositions.begin();
			for (; itc3d != md.m_techPositions.end(); ++itc3d)
			{
				pos = *itc3d;
				fprintf(fp, "  techPosition = X:%2.2f Y:%2.2f Z:%2.2f\n", pos.x, pos.y, pos.z);
			}

			itc3d = md.m_supplyPositions.begin();
			for (; itc3d != md.m_supplyPositions.end(); ++itc3d)
			{
				pos = *itc3d;
				fprintf(fp, "  supplyPosition = X:%2.2f Y:%2.2f Z:%2.2f\n", pos.x, pos.y, pos.z);
			}
			fprintf(fp, "END\n\n");
		}
		else
		{
			//DEBUG_LOG(("%s does not start %s", mapDir.str(), it->first.str()));
		}
	}

	fclose(fp);
}

void MapCache::updateCache()
{
	setFPMode();

	const AsciiString mapDir = getMapDir();
	const AsciiString userMapDir = getUserMapDir();

	// Create the standard map cache if required. Is only relevant for Mod developers.
	// TheSuperHackers @tweak This step is done before loading any other map caches to not poison the cached state.
	if (m_doCreateStandardMapCacheINI)
	{
#if defined(RTS_DEBUG)
		// only create the map cache file if "Maps" folder exists
		const Bool buildMapCache = TheLocalFileSystem->doesFileExist(mapDir.str());
#else
		const Bool buildMapCache = TheGlobalData->m_buildMapCache;
#endif
		if (buildMapCache)
		{
			const Bool isOfficial = TRUE;
			const Bool filterByAllowedMaps = !m_allowedMaps.empty();

			if (loadMapsFromDisk(mapDir, isOfficial, filterByAllowedMaps))
			{
				writeCacheINI(mapDir);
			}
		}
		m_doCreateStandardMapCacheINI = FALSE;
	}

	// Load user map cache first.
	if (m_doLoadUserMapCacheINI)
	{
		loadMapsFromMapCacheINI(userMapDir);
		m_doLoadUserMapCacheINI = FALSE;
	}

	// Load user maps from disk and update any discrepancies from the map cache.
	if (loadMapsFromDisk(userMapDir, FALSE))
	{
		writeCacheINI(userMapDir);
		m_doLoadStandardMapCacheINI = TRUE;
	}

	s_failedMapLookups.clear();
	// GeneralsX @feature fbraz3 03/09/2026 Check extra platform user map directories (e.g. Documents on macOS/Linux)
	for (const auto& extraDir : Platform::GetExtraUserMapDirectories(false))
	{
		AsciiString docMaps(extraDir.c_str());
		loadMapsFromDisk(docMaps, FALSE);
	}

	// Load standard maps from map cache last.
	// This overwrites matching user maps to prevent munkees getting rowdy :)
	if (m_doLoadStandardMapCacheINI)
	{
		loadMapsFromMapCacheINI(mapDir);
		m_doLoadStandardMapCacheINI = FALSE;
	}
}

void MapCache::prepareUnseenMaps( const AsciiString &mapDir )
{
	MapCache::iterator it = begin();
	for (; it != end(); ++it)
	{
		const AsciiString &mapName = it->first;

		if (mapName.startsWithNoCase(mapDir.str()))
		{
			it->second.m_doesExist = FALSE;
		}
	}
}

Bool MapCache::clearUnseenMaps( const AsciiString &mapDir )
{
	Bool erasedSomething = FALSE;

	MapCache::iterator it = begin();
	while (it != end())
	{
		MapCache::iterator next = it;
		++next;

		const AsciiString &mapName = it->first;
		const MapMetaData &mapData = it->second;

		if (mapName.startsWithNoCase(mapDir.str()) && !mapData.m_doesExist)
		{
			erase(it);
			erasedSomething = TRUE;
		}

		it = next;
	}

	return erasedSomething;
}

void MapCache::loadMapsFromMapCacheINI( const AsciiString &mapDir )
{
	INI ini;
	AsciiString fname = getCachePath(mapDir);

	if (TheFileSystem->doesFileExist(fname.str()))
	{
		ini.load( fname, INI_LOAD_OVERWRITE, nullptr );
	}
}

Bool MapCache::loadMapsFromDisk( const AsciiString &mapDir, Bool isOfficial, Bool filterByAllowedMaps )
{
	prepareUnseenMaps(mapDir);

	FilenameList filepathList;
	FilenameListIter filepathIt;
	AsciiString toplevelPattern;
	toplevelPattern.format("%s%c", mapDir.str(), getNativePathSeparator());
	Bool mapListChanged = FALSE;
	AsciiString filenamepattern;
	filenamepattern.format("*.%s", getMapExtension().str());

	TheFileSystem->getFileListInDirectory(toplevelPattern, filenamepattern, filepathList, TRUE);

	filepathIt = filepathList.begin();

	for (; filepathIt != filepathList.end(); ++filepathIt)
	{
		FileInfo fileInfo;
		AsciiString filepathLower = *filepathIt;
		filepathLower.toLower();

		const char *szFilenameLower = getLastPathSeparator(filepathLower.str());
		if (!szFilenameLower)
		{
			DEBUG_CRASH(("Couldn't find / or \\ in map name!"));
			continue;
		}

		AsciiString filenameLower = szFilenameLower+1;
		filenameLower.truncateBy(strlen(mapExtension));

		if (filterByAllowedMaps && m_allowedMaps.find(filenameLower) == m_allowedMaps.end())
		{
			DEBUG_CRASH(("Map '%s' has been filtered out", filenameLower.str()));
			continue;
		}

		// The map must sit in a folder of the same name
		const AsciiString fullMapFolderLower(filepathLower.str(), szFilenameLower - filepathLower.str());
		const char* lastMapFolderLower = getFileName(fullMapFolderLower.str());

		if (strcmp(lastMapFolderLower, filenameLower.str()) != 0)
		{
			DEBUG_CRASH(("Found map '%s' in wrong spot (%s)", filenameLower.str(), filepathLower.str()));
			continue;
		}

		if (!TheFileSystem->getFileInfo(*filepathIt, &fileInfo))
		{
			DEBUG_CRASH(("Could not get file info for map %s", filepathIt->str()));
			continue;
		}

		mapListChanged |= addMap(mapDir, *filepathIt, FileSystem::normalizePathSeparators(filepathLower), fileInfo, isOfficial);
	}

	if (clearUnseenMaps(mapDir))
	{
		mapListChanged = TRUE;
	}

	return mapListChanged;
}

static AsciiString buildMapStringFilePath(const AsciiString &fname)
{
	const char *stringFileSeparator = getLastPathSeparator(fname.str());
	if (stringFileSeparator != nullptr)
	{
		AsciiString stringFileName;
		stringFileName.set(fname.str(), static_cast<Int>(stringFileSeparator - fname.str()));
		stringFileName.concat(*stringFileSeparator == '/' ? "/map.str" : "\\map.str");
		return stringFileName;
	}
	return AsciiString("map.str");
}

Bool MapCache::addMap(
	const AsciiString &/*mapDir*/,
	const AsciiString &fname,
	const AsciiString &lowerFname,
	FileInfo &fileInfo,
	Bool isOfficial)
{
	MapCache::iterator it = find(lowerFname);
	if (it != end())
	{
		// Found the map in our cache. Check to see if it has changed.
		const MapMetaData& md = it->second;

		if (md.m_filesize == fileInfo.sizeLow && md.m_CRC != 0)
		{
			// Force a lookup so that we don't display the English localization in all builds.
			if (md.m_nameLookupTag.isEmpty())
			{
				// unofficial maps or maps without names
				AsciiString tempdisplayname;
				tempdisplayname = getFileName(fname.str());
				(*this)[lowerFname].m_displayName.translate(tempdisplayname);
				if (md.m_numPlayers >= 2)
				{
					UnicodeString extension;
					extension.format(L" (%d)", md.m_numPlayers);
					(*this)[lowerFname].m_displayName.concat(extension);
				}
			}
			else
			{
				// official maps with name tags
				// GeneralsX @bugfix fbraz3 23/11/2026 Load map-local map.str before fetching cached name tag, then reset
				TheGameText->initMapStringFile(buildMapStringFilePath(fname));
				(*this)[lowerFname].m_displayName = TheGameText->fetch(md.m_nameLookupTag);
				if (md.m_numPlayers >= 2)
				{
					UnicodeString extension;
					extension.format(L" (%d)", md.m_numPlayers);
					(*this)[lowerFname].m_displayName.concat(extension);
				}
				TheGameText->reset();
			}

			it->second.m_doesExist = TRUE;

//			DEBUG_LOG(("MapCache::addMap - found match for map %s", lowerFname.str()));
			return FALSE;	// OK, it checks out.
		}
		DEBUG_LOG(("%s didn't match file in MapCache", fname.str()));
		DEBUG_LOG(("size: %d / %d", fileInfo.sizeLow, md.m_filesize));
		DEBUG_LOG(("time1: %d / %d", fileInfo.timestampHigh, md.m_timestamp.m_highTimeStamp));
		DEBUG_LOG(("time2: %d / %d", fileInfo.timestampLow, md.m_timestamp.m_lowTimeStamp));
	}

	DEBUG_LOG(("MapCache::addMap(): caching '%s' because '%s' was not found", fname.str(), lowerFname.str()));

	// GeneralsX @bugfix khiziresmars 20/12/2026 Skip a map file that cannot be parsed instead of letting the
	// exception escape: one corrupt download in the user Maps folder aborted the cache scan (and its
	// MapCache.ini write) at startup and crashed the game from GameEngine::update on the main menu.
	Bool mapLoaded = FALSE;
	try
	{
		mapLoaded = loadMap(fname); // Just load for querying the data, since we aren't playing this map.
	}
	catch (ErrorCode errorCode)
	{
		// Only a corrupt file is skipped; other engine errors (e.g. ERROR_OUT_OF_MEMORY) keep propagating.
		if (errorCode != ERROR_CORRUPT_FILE_FORMAT)
		{
			resetMap();
			throw;
		}
		mapLoaded = FALSE;
	}
	if (!mapLoaded)
	{
		DEBUG_LOG(("MapCache::addMap(): skipping unreadable map '%s'", fname.str()));
		fprintf(stderr, "[MapCache] Skipping unreadable map '%s'\n", fname.str());
		fflush(stderr);
		resetMap();
		return FALSE;
	}

	// The map is now loaded.  Pick out what we need.
	MapMetaData md;
	md.m_fileName = lowerFname;
	md.m_filesize = fileInfo.sizeLow;
	md.m_isOfficial = isOfficial;
	md.m_doesExist = TRUE;
	md.m_waypoints.update();
	md.m_numPlayers = md.m_waypoints.m_numStartSpots;
	md.m_isMultiplayer = (md.m_numPlayers >= 2);
	md.m_timestamp.m_highTimeStamp = fileInfo.timestampHigh;
	md.m_timestamp.m_lowTimeStamp = fileInfo.timestampLow;
	md.m_supplyPositions = m_supplyPositions;
	md.m_techPositions = m_techPositions;
	md.m_CRC = calcCRC(fname);

	Bool exists = false;
	AsciiString nameLookupTag = worldDict.getAsciiString(TheKey_mapName, &exists);
	md.m_nameLookupTag = nameLookupTag;

	if (!exists || nameLookupTag.isEmpty())
	{
		DEBUG_LOG(("Missing TheKey_mapName!"));
		AsciiString tempdisplayname;
		tempdisplayname = getFileName(fname.str());
		md.m_displayName.translate(tempdisplayname);
		if (md.m_numPlayers >= 2)
		{
			UnicodeString extension;
			extension.format(L" (%d)", md.m_numPlayers);
			md.m_displayName.concat(extension);
		}
		TheGameText->reset();
	}
	else
	{
		// GeneralsX @bugfix fbraz3 23/11/2026 Build map.str from the map's parent directory while preserving separator style
		TheGameText->initMapStringFile(buildMapStringFilePath(fname));
		md.m_displayName = TheGameText->fetch(nameLookupTag);
		if (md.m_numPlayers >= 2)
		{
			UnicodeString extension;
			extension.format(L" (%d)", md.m_numPlayers);
			md.m_displayName.concat(extension);
		}
		DEBUG_LOG(("Map name is now '%ls'", md.m_displayName.str()));
		TheGameText->reset();
	}

	getExtent(&(md.m_extent));

	(*this)[lowerFname] = md;

	DEBUG_LOG(("  filesize = %d bytes", md.m_filesize));
	DEBUG_LOG(("  displayName = %ls", md.m_displayName.str()));
	DEBUG_LOG(("  CRC = %X", md.m_CRC));
	DEBUG_LOG(("  timestamp = %d", md.m_timestamp));
	DEBUG_LOG(("  isOfficial = %s", (md.m_isOfficial)?"yes":"no"));

	DEBUG_LOG(("  isMultiplayer = %s", (md.m_isMultiplayer)?"yes":"no"));
	DEBUG_LOG(("  numPlayers = %d", md.m_numPlayers));

	DEBUG_LOG(("  extent = (%2.2f,%2.2f) -> (%2.2f,%2.2f)",
		md.m_extent.lo.x, md.m_extent.lo.y,
		md.m_extent.hi.x, md.m_extent.hi.y));

	Coord3D pos;
	WaypointMap::iterator itw = md.m_waypoints.begin();
	for (; itw != md.m_waypoints.end(); ++itw)
	{
		pos = itw->second;
		DEBUG_LOG(("    waypoint %s: (%2.2f,%2.2f)", itw->first.str(), pos.x, pos.y));
	}

	resetMap();

	return TRUE;
}

MapCache *TheMapCache = nullptr;

// PUBLIC FUNCTIONS //////////////////////////////////////////////////////////////////////////////

Bool WouldMapTransfer( const AsciiString& mapName )
{
	return mapName.startsWithNoCase(TheMapCache->getUserMapDir());
}

//-------------------------------------------------------------------------------------------------
typedef std::set<UnicodeString, rts::less_than_nocase<UnicodeString>/**/> MapNameList;
typedef std::map<UnicodeString, AsciiString> MapDisplayToFileNameList;

static void buildMapListForNumPlayers(MapNameList &outMapNames, MapDisplayToFileNameList &outFileNames, Int numPlayers)
{
	MapCache::iterator it = TheMapCache->begin();

	for (; it != TheMapCache->end(); ++it)
	{
		const MapMetaData &mapData = it->second;
		if (mapData.m_numPlayers == numPlayers)
		{
			outMapNames.insert(it->second.m_displayName);
			outFileNames[it->second.m_displayName] = it->first;
		}
	}
}

//-------------------------------------------------------------------------------------------------
struct MapListBoxData
{
	MapListBoxData()
		: listbox(nullptr)
		, numLength(0)
		, numColumns(0)
		, w(10)
		, h(10)
		, color(GameMakeColor(255, 255, 255, 255))
		, battleHonors(nullptr)
		, easyImage(nullptr)
		, mediumImage(nullptr)
		, brutalImage(nullptr)
		, maxBrutalImage(nullptr)
		, mapToSelect()
		, selectionIndex(0) // always select *something*
		, isMultiplayer(false)
	{
	}

	GameWindow *listbox;
	Int numLength;
	Int numColumns;
	Int w;
	Int h;
	Color color;
	const SkirmishBattleHonors *battleHonors;
	const Image *easyImage;
	const Image *mediumImage;
	const Image *brutalImage;
	const Image *maxBrutalImage;
	AsciiString mapToSelect;
	Int selectionIndex;
	Bool isMultiplayer;
	std::vector<AsciiString> extraMapDirs;
};

//-------------------------------------------------------------------------------------------------
static Bool addMapToMapListbox(
	MapListBoxData& lbData,
	const AsciiString& mapDir,
	const AsciiString& mapName,
	const MapMetaData& mapMetaData)
{
	// GeneralsX @bugfix fbraz3 23/11/2026 Include extra platform user map directories (e.g. Documents/Maps) in custom-map filtering
	Bool matchesDir = mapName.startsWithNoCase(mapDir.str());
	if (!matchesDir)
	{
		for (const auto& extraDir : lbData.extraMapDirs)
		{
			if (mapName.startsWithNoCase(extraDir.str()))
			{
				matchesDir = TRUE;
				break;
			}
		}
	}
	const Bool mapOk = matchesDir && lbData.isMultiplayer == mapMetaData.m_isMultiplayer && !mapMetaData.m_displayName.isEmpty();

	if (mapOk)
	{
		UnicodeString mapDisplayName;
		/// @todo: mapDisplayName = TheGameText->fetch(mapMetaData.m_displayName.str());
		mapDisplayName = mapMetaData.m_displayName;

		Int index = -1;
		Int imageItemData = -1;
		if (lbData.numColumns > 1 && mapMetaData.m_isMultiplayer)
		{
			const Int numEasy = lbData.battleHonors->getEnduranceMedal(mapName.str(), SLOT_EASY_AI);
			const Int numMedium = lbData.battleHonors->getEnduranceMedal(mapName.str(), SLOT_MED_AI);
			const Int numBrutal = lbData.battleHonors->getEnduranceMedal(mapName.str(), SLOT_BRUTAL_AI);
			if (numBrutal)
			{
				const Int maxBrutalSlots = mapMetaData.m_numPlayers - 1;
				if (lbData.maxBrutalImage != nullptr && numBrutal == maxBrutalSlots)
				{
					index = GadgetListBoxAddEntryImage( lbData.listbox, lbData.maxBrutalImage, index, 0, lbData.w, lbData.h, TRUE);
					imageItemData = 4;
				}
				else
				{
					index = GadgetListBoxAddEntryImage( lbData.listbox, lbData.brutalImage, index, 0, lbData.w, lbData.h, TRUE);
					imageItemData = 3;
				}
			}
			else if (numMedium)
			{
				imageItemData = 2;
				index = GadgetListBoxAddEntryImage( lbData.listbox, lbData.mediumImage, index, 0, lbData.w, lbData.h, TRUE);
			}
			else if (numEasy)
			{
				imageItemData = 1;
				index = GadgetListBoxAddEntryImage( lbData.listbox, lbData.easyImage, index, 0, lbData.w, lbData.h, TRUE);
			}
			else
			{
				imageItemData = 0;
				index = GadgetListBoxAddEntryImage( lbData.listbox, nullptr, index, 0, lbData.w, lbData.h, TRUE);
			}
		}

		index = GadgetListBoxAddEntryText( lbData.listbox, mapDisplayName, lbData.color, index, lbData.numColumns-1 );
		DEBUG_ASSERTCRASH(index >= 0, ("Expects valid index"));

		if (mapName == lbData.mapToSelect)
		{
			lbData.selectionIndex = index;
		}

		// now set the char* as the item data.  this works because the map cache isn't being
		// modified while a map listbox is up.
		GadgetListBoxSetItemData( lbData.listbox, (void *)(mapName.str()), index );

		if (lbData.numColumns > 1)
		{
			GadgetListBoxSetItemData( lbData.listbox, reinterpret_cast<void*>(std::uintptr_t(imageItemData)), index, 1 );
		}

		// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Grow the listbox instead of truncating the custom map list when it fills up.
		// >= instead of == guards against future refactors that add entries in batches or non-sequential order.
		if (index >= lbData.numLength - 1)
		{
			const Int newLength = lbData.numLength * 2;
			GadgetListBoxSetListLength( lbData.listbox, newLength );

			// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Bail out if the resize failed (e.g. allocation failure) instead of assuming growth succeeded.
			if (GadgetListBoxGetListLength( lbData.listbox ) != newLength)
			{
				return false;
			}

			lbData.numLength = newLength;
		}
	}

	return true;
}

//-------------------------------------------------------------------------------------------------
static Bool addMapCollectionToMapListbox(
	MapListBoxData& lbData,
	const AsciiString& mapDir,
	const MapNameList& mapNames,
	const MapDisplayToFileNameList& fileNames)
{
	MapNameList::const_iterator mapNameIt = mapNames.begin();

	for (; mapNameIt != mapNames.end(); ++mapNameIt)
	{
		MapDisplayToFileNameList::const_iterator fileNameIt = fileNames.find(*mapNameIt);
		DEBUG_ASSERTCRASH(fileNameIt != fileNames.end(), ("Map '%s' not found in file names map", mapNameIt->str()));

		const AsciiString& asciiMapName = fileNameIt->second;

#if RTS_ZEROHOUR
		//Patch 1.03 -- Purposely filter out these broken maps that exist in Generals.
		if( !asciiMapName.compare( FileSystem::normalizePathSeparators("maps\\armored fury\\armored fury.map") ) ||
			!asciiMapName.compare( FileSystem::normalizePathSeparators("maps\\scorched earth\\scorched earth.map") ) )
		{
			continue;
		}
#endif

		MapCache::iterator mapCacheIt = TheMapCache->find(asciiMapName);
		DEBUG_ASSERTCRASH(mapCacheIt != TheMapCache->end(), ("Map '%s' not found in map cache.", mapNameIt->str()));
		/*
		if (it != TheMapCache->end())
		{
			DEBUG_LOG(("populateMapListbox(): looking at %s (displayName = %ls), mp = %d (== %d?) mapDir=%s (ok=%d)",
				it->first.str(), it->second.m_displayName.str(), it->second.m_isMultiplayer, isMultiplayer,
				mapDir.str(), it->first.startsWith(mapDir.str())));
		}
		*/

		const Bool ok = addMapToMapListbox(lbData, mapDir, mapCacheIt->first, mapCacheIt->second);

		if (!ok)
			return false;
	}

	return true;
}

//-------------------------------------------------------------------------------------------------
/** Load the listbox with all the map files available to play */
//-------------------------------------------------------------------------------------------------
Int populateMapListboxNoReset( GameWindow *listbox, Bool useSystemMaps, Bool isMultiplayer, AsciiString mapToSelect )
{
	if(!TheMapCache)
		return -1;

	if (!listbox)
		return -1;

	MapListBoxData lbData;
	lbData.listbox = listbox;
	lbData.numLength = GadgetListBoxGetListLength( listbox );
	lbData.numColumns = GadgetListBoxGetNumColumns( listbox );
	lbData.mapToSelect = mapToSelect;
	lbData.isMultiplayer = isMultiplayer;

	if (lbData.numColumns > 1)
	{
		lbData.easyImage = TheMappedImageCollection->findImageByName("Star-Bronze");
		lbData.mediumImage = TheMappedImageCollection->findImageByName("Star-Silver");
		lbData.brutalImage = TheMappedImageCollection->findImageByName("Star-Gold");
		lbData.maxBrutalImage = TheMappedImageCollection->findImageByName("RedYell_Star");
		lbData.battleHonors = new SkirmishBattleHonors;

		lbData.w = lbData.brutalImage ? lbData.brutalImage->getImageWidth() : 10;
		lbData.w = std::min(lbData.w, GadgetListBoxGetColumnWidth(listbox, 0));
		lbData.h = lbData.w;
	}

	AsciiString mapDir;
	if (useSystemMaps)
	{
		mapDir = TheMapCache->getMapDir();
	}
	else
	{
		mapDir = TheGlobalData->getPath_UserData();
		mapDir.concat(TheMapCache->getMapDir());
		for (const auto& dir : Platform::GetExtraUserMapDirectories(false))
		{
			AsciiString extraDir(dir.c_str());
			FileSystem::ensureTrailingPathSeparatorInPath(extraDir);
			extraDir.toLower();
			lbData.extraMapDirs.push_back(extraDir);
		}
	}
	mapDir.toLower();

	MapNameList mapNames;
	MapDisplayToFileNameList fileNames;
	Int curNumPlayersInMap = 1;

	for (; curNumPlayersInMap <= MAX_SLOTS; ++curNumPlayersInMap)
	{
		buildMapListForNumPlayers(mapNames, fileNames, curNumPlayersInMap);

		const Bool ok = addMapCollectionToMapListbox(lbData, mapDir, mapNames, fileNames);

		mapNames.clear();
		fileNames.clear();

		if (!ok)
			break;
	}

	delete lbData.battleHonors;
	lbData.battleHonors = nullptr;

	GadgetListBoxSetSelected(listbox, &lbData.selectionIndex, 1);

	if (lbData.selectionIndex >= 0)
	{
		Int topIndex = GadgetListBoxGetTopVisibleEntry(listbox);
		Int bottomIndex = GadgetListBoxGetBottomVisibleEntry(listbox);
		Int rowsOnScreen = bottomIndex - topIndex;

		if (lbData.selectionIndex >= bottomIndex)
		{
			Int newTop = std::max( lbData.selectionIndex - std::max( rowsOnScreen / 2, 1 ), 0 );
			//The trouble is that rowsOnScreen/2 can be zero if bottom is 1 and top is zero
			GadgetListBoxSetTopVisibleEntry( listbox, newTop );
		}
	}

	return lbData.selectionIndex;
}

//-------------------------------------------------------------------------------------------------
/** Load the listbox with all the map files available to play */
//-------------------------------------------------------------------------------------------------
Int populateMapListbox( GameWindow *listbox, Bool useSystemMaps, Bool isMultiplayer, AsciiString mapToSelect )
{
	if(!TheMapCache)
		return -1;

	if (!listbox)
		return -1;

	// reset the listbox content
	GadgetListBoxReset( listbox );

	return populateMapListboxNoReset( listbox, useSystemMaps, isMultiplayer, mapToSelect );
}



//-------------------------------------------------------------------------------------------------
/** Validate a map */
//-------------------------------------------------------------------------------------------------
Bool isValidMap( AsciiString mapName, Bool isMultiplayer )
{
	if(!TheMapCache || mapName.isEmpty())
		return FALSE;
	TheMapCache->updateCache();

	const MapMetaData *mapData = TheMapCache->findMap(mapName);
	return mapData != nullptr && isMultiplayer == mapData->m_isMultiplayer;
}

//-------------------------------------------------------------------------------------------------
/** Find a valid map */
//-------------------------------------------------------------------------------------------------
AsciiString getDefaultMap( Bool isMultiplayer )
{
	if(!TheMapCache)
		return AsciiString::TheEmptyString;
	TheMapCache->updateCache();

	MapCache::iterator it = TheMapCache->begin();
	for (; it != TheMapCache->end(); ++it)
	{
		if (isMultiplayer == it->second.m_isMultiplayer)
		{
			return it->first;
		}
	}

	return AsciiString::TheEmptyString;
}


AsciiString getDefaultOfficialMap()
{
	if(!TheMapCache)
		return AsciiString::TheEmptyString;
	TheMapCache->updateCache();

	MapCache::iterator it = TheMapCache->begin();
	for (; it != TheMapCache->end(); ++it)
	{
		if (it->second.m_isMultiplayer && it->second.m_isOfficial)
		{
			return it->first;
		}
	}
	return AsciiString::TheEmptyString;
}


Bool isOfficialMap( AsciiString mapName )
{
	if(!TheMapCache || mapName.isEmpty())
		return FALSE;
	TheMapCache->updateCache();
	const MapMetaData *mapData = TheMapCache->findMap(mapName);
	return mapData != nullptr && mapData->m_isOfficial;
}


const MapMetaData *MapCache::findMap(AsciiString mapName)
{
	// GeneralsX @bugfix fbraz3 22/11/2026 Normalize map cache keys and fallback to POSIX custom map folders (restored after 1.0.8 upstream merge)
	if (mapName.isEmpty())
		return nullptr;

	auto normalizePath = [](const std::string& input) -> std::string {
		std::string s = input;
		std::transform(s.begin(), s.end(), s.begin(), ::tolower);
		for (char &c : s) {
			if (c == '\\') c = '/';
		}
		while (s.length() > 1 && s.back() == '/') s.pop_back();
		return s;
	};

	auto extractBaseLeaf = [](const std::string& normalized) -> std::string {
		size_t lastSlash = normalized.find_last_of('/');
		std::string base = (lastSlash != std::string::npos) ? normalized.substr(lastSlash + 1) : normalized;
		if (base.length() > 4 && base.substr(base.length() - 4) == ".map") {
			base = base.substr(0, base.length() - 4);
		}
		return base;
	};

	std::string normQuery = normalizePath(mapName.str());
	std::string baseQuery = extractBaseLeaf(normQuery);

	// Direct lookup with exact key or normalized keys
	MapCache::iterator it = find(mapName);
	if (it != end()) return &(it->second);

	it = find(AsciiString(normQuery.c_str()));
	if (it != end()) return &(it->second);

	std::string normBackslash = normQuery;
	for (char &c : normBackslash) { if (c == '/') c = '\\'; }
	it = find(AsciiString(normBackslash.c_str()));
	if (it != end()) return &(it->second);

	// Comprehensive iterate fallback matching
	const bool isUnqualifiedQuery = (normQuery.find('/') == std::string::npos);
	const MapRootType queryRoot = getMapRootType(normQuery);
	auto hasCompatibleRoot = [&](const std::string& candidateNorm) -> bool {
		const MapRootType candidateRoot = getMapRootType(candidateNorm);
		return !((queryRoot == MapRootType::STOCK && candidateRoot == MapRootType::USER) ||
		         (queryRoot == MapRootType::USER && candidateRoot == MapRootType::STOCK));
	};
	auto endsWithPathComponent = [](const std::string& full, const std::string& suffix) -> bool {
		if (suffix.empty() || full.length() < suffix.length())
			return false;
		const size_t offset = full.length() - suffix.length();
		if (full.compare(offset, suffix.length(), suffix) != 0)
			return false;
		return offset == 0 || full[offset - 1] == '/';
	};

	for (it = begin(); it != end(); ++it)
	{
		AsciiString asciiDisplay;
		asciiDisplay.translate(it->second.m_displayName);
		std::string normDisplay = normalizePath(asciiDisplay.str());
		if (normDisplay == normQuery || (isUnqualifiedQuery && !baseQuery.empty() && normDisplay == baseQuery))
			return &(it->second);

		std::string normKey = normalizePath(it->first.str());
		std::string baseKey = extractBaseLeaf(normKey);
		if (hasCompatibleRoot(normKey) && (
			normKey == normQuery ||
			endsWithPathComponent(normKey, normQuery) ||
			endsWithPathComponent(normQuery, normKey)))
		{
			return &(it->second);
		}

		std::string normFn = normalizePath(it->second.m_fileName.str());
		std::string baseFn = extractBaseLeaf(normFn);
		if (!normFn.empty() && hasCompatibleRoot(normFn) && (
			normFn == normQuery ||
			endsWithPathComponent(normFn, normQuery) ||
			endsWithPathComponent(normQuery, normFn)))
		{
			return &(it->second);
		}

		if (isUnqualifiedQuery && !baseQuery.empty() && (baseKey == baseQuery || baseFn == baseQuery))
		{
			return &(it->second);
		}
	}

	// Fallback 2: Check platform extra custom map folders if not in cache
	if (!baseQuery.empty() && s_failedMapLookups.find(normQuery) == s_failedMapLookups.end())
	{
		std::string matchedDir;
		const std::string foundPath = Platform::FindCustomMapByStem(
			baseQuery,
			matchedDir,
			[&](const std::string& candidatePath) -> bool {
				const std::string normCandidate = normalizePath(candidatePath);
				if (!hasCompatibleRoot(normCandidate))
					return false;
				if (isUnqualifiedQuery)
					return true;
				return normCandidate == normQuery ||
					endsWithPathComponent(normCandidate, normQuery) ||
					endsWithPathComponent(normQuery, normCandidate);
			});
		if (!foundPath.empty())
		{
			FileInfo fileInfo;
			AsciiString fullPath(foundPath.c_str());
			AsciiString fullPathLower = FileSystem::normalizePathSeparators(fullPath);
			fullPathLower.toLower();
			if (TheFileSystem->getFileInfo(fullPath, &fileInfo))
			{
				AsciiString mapDir(matchedDir.c_str());
				addMap(mapDir, fullPath, fullPathLower, fileInfo, FALSE);
				MapCache::iterator foundIt = find(fullPathLower);
				if (foundIt != end()) return &(foundIt->second);
				for (MapCache::iterator fit = begin(); fit != end(); ++fit) {
					if (fit->second.m_fileName == fullPath) return &(fit->second);
				}
			}
		}

		s_failedMapLookups.insert(normQuery);
	}

	return nullptr;
}

// ------------------------------------------------------------------------------------------------
/** Embed the pristine map into the xfer stream */
// ------------------------------------------------------------------------------------------------
static Bool copyFromBigToDir( const AsciiString& infile, const AsciiString& outfile )
{
	File *file = TheFileSystem->openFile( infile.str(), File::READ | File::BINARY );
	if( file == nullptr )
	{
		DEBUG_CRASH(( "copyFromBigToDir - Error opening source file '%s'", infile.str() ));
		return FALSE;
	}

	const Int fileSize = file->seek( 0, File::END );
	file->seek( 0, File::START );

	char *buffer = NEW char[ fileSize ];
	const Bool readOk = file->read( buffer, fileSize ) == fileSize;
	file->close();
	DEBUG_ASSERTCRASH( readOk, ( "copyFromBigToDir - Error reading from file '%s'", infile.str() ) );

	Bool writeOk = FALSE;
	if( readOk )
	{
		File *filenew = TheFileSystem->openFile( outfile.str(), File::WRITE | File::CREATE | File::BINARY );
		if( filenew != nullptr )
		{
			writeOk = filenew->write( buffer, fileSize ) == fileSize;
			filenew->close();
		}
		DEBUG_ASSERTCRASH( writeOk, ( "copyFromBigToDir - Error writing to file '%s'", outfile.str() ) );
	}

	delete [] buffer;

	return writeOk;
}

Image *getMapPreviewImage( AsciiString mapName )
{
	if(!TheGlobalData)
		return nullptr;
	DEBUG_LOG(("%s Map Name", mapName.str()));
	AsciiString tgaName = mapName;
	AsciiString name;
	AsciiString tempName;
	tgaName.truncateBy(4); // ".map"
	name = tgaName;
	tgaName.concat(".tga");

	// GeneralsX @bugfix fbraz3 24/11/2026 Key preview images by normalized physical path so maps with identical names in different roots do not collide
	AsciiString physicalKey = name;
	physicalKey.toLower();
	tempName.set(AsciiString::TheEmptyString);
	for(Int i = 0; i < physicalKey.getLength(); ++i)
	{
		char c = physicalKey.getCharAt(i);
		if (isPathSeparator(c) || c == ':')
			tempName.concat('_');
		else
			tempName.concat(c);
	}

	name = tempName;
	name.concat(".tga");


	// copy file over
	// copy source tgaName, to name

	Image *image = (Image *)TheMappedImageCollection->findImageByName(tempName);
	if(!image)
	{

		if(!TheFileSystem->doesFileExist(tgaName.str()))
			return nullptr;
		AsciiString mapPreviewDir;
		mapPreviewDir.format(MAP_PREVIEW_DIR_PATH, TheGlobalData->getPath_UserData().str());
		TheFileSystem->createDirectory(mapPreviewDir);

		mapPreviewDir.concat(name);

		const Bool success = copyFromBigToDir(tgaName, mapPreviewDir);

		if (success)
		{
    	image = newInstance(Image);
			image->setName(tempName);
			//image->setFullPath("mission.tga");
			image->setFilename(name);
			image->setStatus(IMAGE_STATUS_NONE);
			Region2D uv;
			uv.hi.x = 1.0f;
			uv.hi.y = 1.0f;
			uv.lo.x	= 0.0f;
			uv.lo.y = 0.0f;
			image->setUV(&uv);
			image->setTextureHeight(128);
			image->setTextureWidth(128);
			TheMappedImageCollection->addImage(image);
		}
		else
		{
			image = nullptr;
		}
	}

	return image;



/*
	// sanity
	if( mapName.isEmpty() )
		return nullptr;
	Region2D uv;
	mapPreviewImage = TheMappedImageCollection->findImageByName("MapPreview");
	if(mapPreviewImage)
		deleteInstance(mapPreviewImage);

	mapPreviewImage = TheMappedImageCollection->newImage();
	mapPreviewImage->setName("MapPreview");
	mapPreviewImage->setStatus(IMAGE_STATUS_RAW_TEXTURE);
// allocate our terrain texture
	TextureClass * texture = new TextureClass( size.x, size.y,
																			 WW3D_FORMAT_X8R8G8B8, MIP_LEVELS_1 );
	uv.lo.x = 0.0f;
	uv.lo.y = 1.0f;
	uv.hi.x = 1.0f;
	uv.hi.y = 0.0f;
	mapPreviewImage->setStatus( IMAGE_STATUS_RAW_TEXTURE );
	mapPreviewImage->setRawTextureData( texture );
	mapPreviewImage->setUV( &uv );
	mapPreviewImage->setTextureWidth( size.x );
	mapPreviewImage->setTextureHeight( size.y );
	mapPreviewImage->setImageSize( &size );


	CachedFileInputStream theInputStream;
	if (theInputStream.open(AsciiString(mapName.str())))
	{
		ChunkInputStream *pStrm = &theInputStream;
		pStrm->absoluteSeek(0);
		DataChunkInput file( pStrm );
		if (file.isValidFileType()) {
			// Backwards compatible files aren't valid data chunk files.
			// Read the waypoints.
			file.registerParser( "MapPreview", AsciiString::TheEmptyString, parseMapPreviewChunk );
			if (!file.parse(nullptr)) {
				DEBUG_CRASH(("Unable to read MapPreview info."));
				deleteInstance(mapPreviewImage);
				return nullptr;
			}
		}
		theInputStream.close();
	}
	else
	{
		deleteInstance(mapPreviewImage);
		return nullptr;
	}


	return mapPreviewImage;

*/
	return nullptr;
}

Bool parseMapPreviewChunk(DataChunkInput &file, DataChunkInfo *info, void *userData)
{
/*
	ICoord2D size;

	SurfaceClass *surface;
	size.x = file.readInt();
	size.y = file.readInt();


	surface = (TextureClass *)mapPreviewImage->getRawTextureData()->Get_Surface_Level();
	//texture->Get_Surface_Level();

	DEBUG_LOG(("BeginMapPreviewInfo"));
	int pitch;
	void *pBits = surface->Lock(&pitch);
	const unsigned int bytesPerPixel = surface->Get_Bytes_Per_Pixel();
	UnsignedInt *buffer = new UnsignedInt[size.x * size.y];
	Int x,y;
	for (y=0; y<size.y; y++) {
		for(x = 0; x< size.x; x++)
		{
			surface->Draw_Pixel( x, y, file.readInt(), bytesPerPixel, pBits, pitch );
			buffer[y + x] = file.readInt();
			DEBUG_LOG(("x:%d, y:%d, %X", x, y, buffer[y + x]));
		}
	}
	mapPreviewImage->setRawTextureData(buffer);
	DEBUG_ASSERTCRASH(file.atEndOfChunk(), ("Unexpected data left over."));
	DEBUG_LOG(("EndMapPreviewInfo"));
	surface->Unlock();
	REF_PTR_RELEASE(surface);
	return true;
*/
	return FALSE;
}

void findDrawPositions( Int startX, Int startY, Int width, Int height, Region3D extent,
															 ICoord2D *ul, ICoord2D *lr )
{

	Real ratioWidth;
	Real ratioHeight;
	Coord2D radar;
	ratioWidth = extent.width()/(width * 1.0f);
	ratioHeight = extent.height()/(height* 1.0f);

	if( ratioWidth >= ratioHeight)
	{
		radar.x = extent.width() / ratioWidth;
		radar.y = extent.height()/ ratioWidth;
		ul->x = 0;
		ul->y = (height - radar.y) / 2.0f;
		lr->x = radar.x;
		lr->y = height - ul->y;
	}
	else
	{
		radar.x = extent.width() / ratioHeight;
		radar.y = extent.height()/ ratioHeight;
		ul->x = (width - radar.x ) / 2.0f;
		ul->y = 0;
		lr->x = width - ul->x;
		lr->y = radar.y;
	}

	// make them pixel positions
	ul->x += startX;
	ul->y += startY;
	lr->x += startX;
	lr->y += startY;

}

