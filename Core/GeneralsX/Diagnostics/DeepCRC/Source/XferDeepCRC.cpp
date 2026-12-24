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

// FILE: XferDeepCRC.cpp //////////////////////////////////////////////////////////////////////////
// GeneralsX @refactor Mr. Meeseeks 21/12/2026 Extracted verbatim from XferCRC.cpp
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"

#include "Common/XferCRC.h"
#include "Common/XferDeepCRC.h"
#include "Common/crc.h"
#include "Common/Snapshot.h"
#if RETAIL_COMPATIBLE_CRC
#include "Utility/endian_compat.h"
#endif

#if DEEP_CRC_TO_MEMORY
#include "GameLogic/GameLogic.h"

namespace
{
inline void ensureBufferCapacity(std::vector<UnsignedByte> *buffer, UnsignedInt currentIndex, size_t extraBytes)
{
	if (buffer->empty())
	{
		buffer->resize(1024u * 1024u);
	}
	const size_t needed = static_cast<size_t>(currentIndex) + extraBytes;
	while (needed >= buffer->size())
	{
		buffer->resize(buffer->size() * 2u);
	}
}
}
#endif

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
#if DEEP_CRC_TO_MEMORY
// GeneralsX @bugfix Mr. Meeseeks 24/12/2026 Support CRC-only mode with identical length-prefixed string hashing
XferDeepCRC::XferDeepCRC(Bool recordToMemory)
{
	m_xferMode = XFER_CRC;
	m_buffer = nullptr;
	m_bufferIndex = 0;
	m_recordToMemory = recordToMemory;
	m_fileFP = nullptr;
}
#else
XferDeepCRC::XferDeepCRC()
{
	m_xferMode = XFER_SAVE;
	m_fileFP = nullptr;
}
#endif

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
XferDeepCRC::~XferDeepCRC()
{

	// warn the user if a file was left open
	if( m_fileFP != nullptr )
	{

		DEBUG_CRASH(( "Warning: Xfer file '%s' was left open", m_identifier.str() ));
		close();

	}

}

//-------------------------------------------------------------------------------------------------
/** Open file 'identifier' for writing */
//-------------------------------------------------------------------------------------------------
void XferDeepCRC::open( AsciiString identifier )
{

#if DEEP_CRC_TO_MEMORY
	m_xferMode = XFER_CRC;
#else
	m_xferMode = XFER_SAVE;
#endif

#if !DEEP_CRC_TO_MEMORY
	// sanity, check to see if we're already open
	if( m_fileFP != nullptr )
	{

		DEBUG_CRASH(( "Cannot open file '%s' cause we've already got '%s' open",
									identifier.str(), m_identifier.str() ));
		throw XFER_FILE_ALREADY_OPEN;

	}
#endif

	// call base class
	Xfer::open( identifier );

#if DEEP_CRC_TO_MEMORY
	m_buffer = nullptr;
	m_bufferIndex = 0;
	if (m_recordToMemory)
	{
		m_buffer = &TheGameLogic->getCRCBuffer();

		AsciiString str;
		str.format("[ START OF DEEP CRC FRAME %d ]", TheGameLogic->getFrame());
		const UnsignedInt length = str.getLength();

		ensureBufferCapacity(m_buffer, m_bufferIndex, length);

		memcpy(&(*m_buffer)[m_bufferIndex], str.str(), length);
		m_bufferIndex += length;
	}
#else
	// open the file
	m_fileFP = fopen( identifier.str(), "w+b" );
	if( m_fileFP == nullptr )
	{

		DEBUG_CRASH(( "File '%s' not found", identifier.str() ));
		throw XFER_FILE_NOT_FOUND;

	}
#endif

	// initialize CRC to brand new one at zero
	m_crc = 0;

}

//-------------------------------------------------------------------------------------------------
/** Close our current file */
//-------------------------------------------------------------------------------------------------
void XferDeepCRC::close()
{

#if DEEP_CRC_TO_MEMORY
	if (m_recordToMemory && m_buffer != nullptr)
	{
		AsciiString str;
		str.format("[ END OF DEEP CRC FRAME %d ]", TheGameLogic->getFrame());
		const UnsignedInt length = str.getLength();

		ensureBufferCapacity(m_buffer, m_bufferIndex, length);

		memcpy(&(*m_buffer)[m_bufferIndex], str.str(), length);
		m_bufferIndex += length;

		TheGameLogic->storeCRCBuffer(m_bufferIndex);
	}
#else
	// sanity, if we don't have an open file we can do nothing
	if( m_fileFP == nullptr )
	{

		DEBUG_CRASH(( "Xfer close called, but no file was open" ));
		throw XFER_FILE_NOT_OPEN;

	}

	// close the file
	fclose( m_fileFP );
	m_fileFP = nullptr;
#endif

#if DEEP_CRC_TO_MEMORY
	m_buffer = nullptr;
#endif

	// erase the filename
	m_identifier.clear();

}

//-------------------------------------------------------------------------------------------------
/** Perform a single CRC operation on the data passed in */
//-------------------------------------------------------------------------------------------------
void XferDeepCRC::xferImplementation( void *data, Int dataSize )
{

	if (!data || dataSize < 1)
	{
		return;
	}

#if DEEP_CRC_TO_MEMORY
	if (m_recordToMemory && m_buffer != nullptr)
	{
		ensureBufferCapacity(m_buffer, m_bufferIndex, static_cast<size_t>(dataSize));

		memcpy(&(*m_buffer)[m_bufferIndex], data, dataSize);
		m_bufferIndex += dataSize;
	}
#else
	// sanity
	DEBUG_ASSERTCRASH( m_fileFP != nullptr, ("XferSave - file pointer for '%s' is null",
										 m_identifier.str()) );

	// write data to file
	if( fwrite( data, dataSize, 1, m_fileFP ) != 1 )
	{

		DEBUG_CRASH(( "XferSave - Error writing to file '%s'", m_identifier.str() ));
		throw XFER_WRITE_ERROR;

	}
#endif

	XferCRC::xferImplementation( data, dataSize );

}

// ------------------------------------------------------------------------------------------------
/** Save ascii string */
// ------------------------------------------------------------------------------------------------
void XferDeepCRC::xferMarkerLabel( AsciiString asciiStringData )
{

}

// ------------------------------------------------------------------------------------------------
/** Save ascii string */
// ------------------------------------------------------------------------------------------------
void XferDeepCRC::xferAsciiString( AsciiString *asciiStringData )
{

	// sanity
	if( asciiStringData->getLength() > 16385 )
	{

		DEBUG_CRASH(( "XferSave cannot save this ascii string because it's too long.  Change the size of the length header (but be sure to preserve save file compatability" ));
		throw XFER_STRING_ERROR;

	}

	// save length of string to follow
	UnsignedShort len = asciiStringData->getLength();
	xferUnsignedShort( &len );

	// save string data
	if( len > 0 )
		xferUser( (void *)asciiStringData->str(), sizeof( Byte ) * len );

}

// ------------------------------------------------------------------------------------------------
/** Save unicodee string */
// ------------------------------------------------------------------------------------------------
void XferDeepCRC::xferUnicodeString( UnicodeString *unicodeStringData )
{

	// sanity
	if( unicodeStringData->getLength() > 255 )
	{

		DEBUG_CRASH(( "XferSave cannot save this unicode string because it's too long.  Change the size of the length header (but be sure to preserve save file compatability" ));
		throw XFER_STRING_ERROR;

	}

	// save length of string to follow
	Byte len = unicodeStringData->getLength();
	xferByte( &len );

	// save string data
	if( len > 0 )
		xferUser( (void *)unicodeStringData->str(), sizeof( WideChar ) * len );

}

#if DEEP_CRC_TO_MEMORY
void XferDeepCRC::changeXferMode(XferMode xferMode)
{
	m_xferMode = xferMode;
}

void XferDeepCRC::xferLogString(const AsciiString& str)
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Append log text without computing wasted CRC32
	if (m_buffer)
	{
		const UnsignedInt length = str.getLength();
		if (length > 0)
		{
			ensureBufferCapacity(m_buffer, m_bufferIndex, length);
			memcpy(&(*m_buffer)[m_bufferIndex], str.str(), length);
			m_bufferIndex += length;
		}
	}
}
#endif
