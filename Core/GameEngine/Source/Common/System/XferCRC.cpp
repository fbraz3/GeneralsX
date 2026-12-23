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

// FILE: XferCRC.cpp //////////////////////////////////////////////////////////////////////////////
// Author: Matt Campbell, February 2002
// Desc:   Xfer CRC implementation
///////////////////////////////////////////////////////////////////////////////////////////////////

// USER INCLUDES //////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/XferCRC.h"
#include "Common/crc.h"
#include "Common/Snapshot.h"
#if RETAIL_COMPATIBLE_CRC
#include "Utility/endian_compat.h"
#endif


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
XferCRC::XferCRC()
{

	m_xferMode = XFER_CRC;
	m_crc = 0;
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
XferCRC::~XferCRC()
{

}

//-------------------------------------------------------------------------------------------------
/** Open file 'identifier' for writing */
//-------------------------------------------------------------------------------------------------
void XferCRC::open( AsciiString identifier )
{

	// call base class
	Xfer::open( identifier );

	// initialize CRC to brand new one at zero
	m_crc = 0;

}

//-------------------------------------------------------------------------------------------------
/** Close our current file */
//-------------------------------------------------------------------------------------------------
void XferCRC::close()
{

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Int XferCRC::beginBlock()
{

	return 0;

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void XferCRC::endBlock()
{

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void XferCRC::addCRC( UnsignedInt val )
{

#if RETAIL_COMPATIBLE_CRC
	m_crc = (m_crc << 1) + htobe(val) + ((m_crc >> 31) & 0x01);
#else
	m_crc = (m_crc << 1) + val + ((m_crc >> 31) & 0x01);
#endif

}

// ------------------------------------------------------------------------------------------------
/** Entry point for xfering a snapshot */
// ------------------------------------------------------------------------------------------------
void XferCRC::xferSnapshot( Snapshot *snapshot )
{

	if( snapshot == nullptr )
	{

		return;

	}

	// run the crc function of the snapshot
	snapshot->crc( this );

}

//-------------------------------------------------------------------------------------------------
// GeneralsX @bugfix khiziresmars 20/12/2026 x86 SSE produces the default NaN 0xFFC00000 while arm64 produces 0x7FC00000, so the
// same invalid operation (for example 0/0) on a Windows and a macOS client hashed different bits and
// reported a mismatch although both games agree the value is NaN. Hash every NaN as the x86 default
// NaN so Windows CRCs are unchanged.
//-------------------------------------------------------------------------------------------------
void XferCRC::xferReal( Real *realData )
{
	if (realData != nullptr && *realData != *realData)
	{
		const UnsignedInt canonicalNaNBits = 0xFFC00000u;
		Real canonicalNaN;
		memcpy(&canonicalNaN, &canonicalNaNBits, sizeof(canonicalNaN));
		xferImplementation( &canonicalNaN, sizeof( Real ) );
		return;
	}

	xferImplementation( realData, sizeof( Real ) );
}

//-------------------------------------------------------------------------------------------------
/** Perform a single CRC operation on the data passed in */
//-------------------------------------------------------------------------------------------------
void XferCRC::xferImplementation( void *data, Int dataSize )
{
	const UnsignedInt *uintPtr = (const UnsignedInt *) (data);
	dataSize *= (data != nullptr);

	int dataBytes = (dataSize / 4);

	for (Int i=0 ; i<dataBytes; ++i)
	{
		addCRC (*uintPtr++);
	}

	UnsignedInt val = 0;
	const unsigned char *c = (const unsigned char *)uintPtr;

	switch(dataSize & 3)
	{
	case 3:
		val += (c[2] << 16);
		FALLTHROUGH;
	case 2:
		val += (c[1] << 8);
		FALLTHROUGH;
	case 1:
		val += c[0];
		m_crc = (m_crc << 1) + val + ((m_crc >> 31) & 0x01);
		FALLTHROUGH;
	default:
		break;
	}

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void XferCRC::skip( Int dataSize )
{

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
UnsignedInt XferCRC::getCRC()
{

#if RETAIL_COMPATIBLE_CRC
	return htobe(m_crc);
#else
	return m_crc;
#endif

}


