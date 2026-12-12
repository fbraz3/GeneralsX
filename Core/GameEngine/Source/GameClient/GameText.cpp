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

//----------------------------------------------------------------------------
//
//                       Westwood Studios Pacific.
//
//                       Confidential Information
//                Copyright(C) 2001 - All Rights Reserved
//
//----------------------------------------------------------------------------
//
// Project:   RTS3
//
// File name: GameText.cpp
//
// Created:   11/07/01
//
//----------------------------------------------------------------------------

//----------------------------------------------------------------------------
//         Includes
//----------------------------------------------------------------------------

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/GameText.h"
#include "Common/Language.h"
#include "Common/Registry.h"
#include "GameClient/LanguageFilter.h"
#include "Common/Debug.h"
#include "Common/UnicodeString.h"
#include "Common/AsciiString.h"
#include "Common/GlobalData.h"
#include "Common/file.h"
#include "Common/FileSystem.h"
#include "Common/version.h"




//----------------------------------------------------------------------------
//         Externals
//----------------------------------------------------------------------------

#if defined(RTS_DEBUG)
Bool g_useStringFile = TRUE;
#endif


//----------------------------------------------------------------------------
//         Defines
//----------------------------------------------------------------------------

#define CSF_ID ( ('C'<<24) | ('S'<<16) | ('F'<<8) | (' ') )
#define CSF_LABEL ( ('L'<<24) | ('B'<<16) | ('L'<<8) | (' ') )
#define CSF_STRING ( ('S'<<24) | ('T'<<16) | ('R'<<8) | (' ') )
#define CSF_STRINGWITHWAVE ( ('S'<<24) | ('T'<<16) | ('R'<<8) | ('W') )
#define CSF_VERSION 3

#define STRING_FILE 0
#define CSF_FILE 1
#define MAX_UITEXT_LENGTH (10*1024)
//----------------------------------------------------------------------------
//         Private Types
//----------------------------------------------------------------------------

//===============================
// StringInfo
//===============================

struct StringInfo
{
	AsciiString			label;
	UnicodeString		text;
	AsciiString			speech;
};

struct StringLookUp
{
	AsciiString		*label;
	StringInfo		*info;
};

//===============================
// CSFHeader
//===============================

struct CSFHeader
{
	Int id;
	Int version;
	Int num_labels;
	Int num_strings;
	Int skip;
	Int langid;

};

//===============================
// struct NoString
//===============================

struct NoString
{
	struct NoString *next;
	UnicodeString text;
};


//===============================
// GameTextManager
//===============================

class GameTextManager : public GameTextInterface
{
	public:

		GameTextManager();
		virtual ~GameTextManager() override;

		virtual void					init() override;						///< Initializes the text system
		virtual void					deinit();					///< Shuts down the text system
		virtual void					update() override {};			///< update text manager
		virtual void					reset() override;					///< Resets the text system

		virtual UnicodeString fetch( const Char *label, Bool *exists = nullptr ) override;		///< Returns the associated labeled unicode text
		virtual UnicodeString fetch( AsciiString label, Bool *exists = nullptr ) override;		///< Returns the associated labeled unicode text
		virtual UnicodeString fetchFormat( const Char *label, ... ) override;
		virtual UnicodeString fetchOrSubstitute( const Char *label, const WideChar *substituteText ) override;
		virtual UnicodeString fetchOrSubstituteFormat( const Char *label, const WideChar *substituteFormat, ... ) override;
		virtual UnicodeString fetchOrSubstituteFormatVA( const Char *label, const WideChar *substituteFormat, va_list args ) override;

		virtual AsciiStringVec& getStringsWithLabelPrefix(AsciiString label) override;

		virtual void					initMapStringFile( const AsciiString& filename ) override;

	protected:

		Int							m_textCount;
		Int							m_maxLabelLen;
		Char						m_buffer[MAX_UITEXT_LENGTH];
		Char						m_buffer2[MAX_UITEXT_LENGTH];
		Char						m_buffer3[MAX_UITEXT_LENGTH];
		WideChar				m_tbuffer[MAX_UITEXT_LENGTH*2];

		StringInfo			*m_stringInfo;
		StringLookUp		*m_stringLUT;
		StringInfo			*m_fallbackStringInfo;
		StringLookUp		*m_fallbackStringLUT;
		Int						m_fallbackTextCount;
		// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Overlay strings shipped by the official retail patch (Data\Patch.str) that the base CSF never got updated with.
		StringInfo			*m_patchStringInfo;
		StringLookUp		*m_patchStringLUT;
		Int						m_patchTextCount;
		Bool						m_initialized;
#if defined(RTS_DEBUG)
		Bool						m_jabberWockie;
		Bool						m_munkee;
#endif
		NoString				*m_noStringList;
		Int							m_useStringFile;
		LanguageID			m_language;
		UnicodeString		m_failed;

		StringInfo			*m_mapStringInfo;
		StringLookUp		*m_mapStringLUT;
		Int							m_mapTextCount;

		/// m_asciiStringVec will be altered every time that getStringsWithLabelPrefix is called,
		/// so don't simply store a pointer to it.
		AsciiStringVec			m_asciiStringVec;

		void						stripSpaces ( WideChar *string );
		void						removeLeadingAndTrailing ( Char *m_buffer );
		void						readToEndOfQuote( File *file, Char *in, Char *out, Char *wavefile, Int maxBufLen );
		void						reverseWord ( Char *file, Char *lp );
		void						translateCopy( WideChar *outbuf, Char *inbuf );
		Bool						getStringCount( const Char *filename, Int& textCount );
		Bool						getCSFInfo ( const Char *filename, Int& textCount, LanguageID& language, FileInstance instance = 0 );
		Bool						parseCSF(  const Char *filename, StringInfo *stringInfo, Int textCount, Int& maxLabelLen, FileInstance instance = 0 );
		Bool						parseStringFile( const char *filename, StringInfo *outStringInfo = nullptr, Int *outTextCount = nullptr );
		Bool						parseMapStringFile( const char *filename );
		Bool						readLine( char *buffer, Int max, File *file );
		Char						readChar( File *file );
};

static int __cdecl			compareLUT ( const void *,  const void*);

// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Builds a sorted StringLookUp[] over a StringInfo[].
static StringLookUp*		buildSortedLUT( StringInfo *info, Int count );

// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 True if a sorted StringLookUp[] has an exact-match label.
static Bool						lutContainsLabel( StringLookUp *lut, Int count, const AsciiString &label );
//----------------------------------------------------------------------------
//         Private Data
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Public Data
//----------------------------------------------------------------------------

GameTextInterface *TheGameText = nullptr;

//----------------------------------------------------------------------------
//         Private Prototypes
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Private Functions
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Public Functions
//----------------------------------------------------------------------------

//============================================================================
// CreateGameTextInterface
//============================================================================

GameTextInterface* CreateGameTextInterface()
{
	return NEW GameTextManager;
}


//============================================================================
// GameTextManager::GameTextManager
//============================================================================

GameTextManager::GameTextManager()
:	m_textCount(0),
	m_maxLabelLen(0),
	m_stringInfo(nullptr),
	m_stringLUT(nullptr),
	m_fallbackStringInfo(nullptr),
	m_fallbackStringLUT(nullptr),
	m_fallbackTextCount(0),
	m_patchStringInfo(nullptr),
	m_patchStringLUT(nullptr),
	m_patchTextCount(0),
	m_initialized(FALSE),
	m_noStringList(nullptr),
#if defined(RTS_DEBUG)
	m_jabberWockie(FALSE),
	m_munkee(FALSE),
	m_useStringFile(g_useStringFile),
#else
	m_useStringFile(TRUE),
#endif
	m_mapStringInfo(nullptr),
	m_mapStringLUT(nullptr),
	m_failed(L"***FATAL*** String Manager failed to initialize properly")
{
	for(Int i=0; i < MAX_UITEXT_LENGTH; i++)
	{
		m_buffer[i] = 0;
		m_buffer2[i] = 0;
		m_buffer3[i] = 0;
	}
}

//============================================================================
// GameTextManager::~GameTextManager
//============================================================================

GameTextManager::~GameTextManager()
{
	deinit();
}

//============================================================================
// GameTextManager::init
//============================================================================

extern const Char *g_strFile;
extern const Char *g_csfFile;

void GameTextManager::init()
{
	AsciiString csfFile;
	csfFile.format(g_csfFile, GetRegistryLanguage().str());
	Int format;

	// GeneralsX @bugfix BenderAI 16/02/2026 - Debug CSF init
	fprintf(stderr, "[CSF] init() - START\n");

	if ( m_initialized )
	{
		return;
	}

	m_initialized = TRUE;

	m_maxLabelLen = 0;
#if defined(RTS_DEBUG)
	if(TheGlobalData)
	{
		m_jabberWockie = TheGlobalData->m_jabberOn;
		m_munkee = 	TheGlobalData->m_munkeeOn;
	}
#endif

	if ( m_useStringFile && getStringCount( g_strFile, m_textCount ) )
	{
		format = STRING_FILE;
	}
	else if ( getCSFInfo ( csfFile.str(), m_textCount, m_language ) )
	{
		fprintf(stderr, "[CSF] init() - getCSFInfo OK, textCount=%d\n", m_textCount);
		format = CSF_FILE;
	}
	else
	{
		fprintf(stderr, "[CSF] init() - getCSFInfo FAILED\n");
		return;
	}

	if( m_textCount == 0 )
	{
		return;
	}

	//Allocate StringInfo Array

	m_stringInfo = NEW StringInfo[m_textCount];

	if( m_stringInfo == nullptr )
	{
		deinit();
		return;
	}

	if ( format == STRING_FILE )
	{
		if( parseStringFile( g_strFile ) == FALSE )
		{
			deinit();
			return;
		}
	}
	else
	{
		fprintf(stderr, "[CSF] init() - Calling parseCSF()...\n");
		if ( !parseCSF ( csfFile.str(), m_stringInfo, m_textCount, m_maxLabelLen ) )
		{
			fprintf(stderr, "[CSF] init() - parseCSF FAILED\n");
			deinit();
			return;
		}
		fprintf(stderr, "[CSF] init() - parseCSF SUCCESS\n");
	}

	m_stringLUT = NEW StringLookUp[m_textCount];

	StringLookUp *lut = m_stringLUT;
	StringInfo *info = m_stringInfo;

	for ( Int i = 0; i < m_textCount; i++ )
	{
		lut->info = info;
		lut->label = &info->label;
		lut++;
		info++;
	}

	qsort( m_stringLUT, m_textCount, sizeof(StringLookUp), compareLUT  );

	// GeneralsX @bugfix BenderAI 22/05/2026 Load fallback CSF instance when a mod provides an incomplete table.
	if ( format == CSF_FILE )
	{
		Int fallbackCount = 0;
		LanguageID originalLanguage = m_language;

		if ( getCSFInfo(csfFile.str(), fallbackCount, m_language, 1) && fallbackCount > 0 )
		{
			m_fallbackStringInfo = NEW StringInfo[fallbackCount];

			if ( m_fallbackStringInfo != nullptr )
			{
				Int fallbackMaxLabelLen = m_maxLabelLen;
				if ( parseCSF(csfFile.str(), m_fallbackStringInfo, fallbackCount, fallbackMaxLabelLen, 1) )
				{
					m_fallbackTextCount = fallbackCount;
					m_maxLabelLen = std::max(m_maxLabelLen, fallbackMaxLabelLen);

					m_fallbackStringLUT = NEW StringLookUp[m_fallbackTextCount];

					if ( m_fallbackStringLUT != nullptr )
					{
						StringLookUp *fallbackLut = m_fallbackStringLUT;
						StringInfo *fallbackInfo = m_fallbackStringInfo;

						for ( Int i = 0; i < m_fallbackTextCount; i++ )
						{
							fallbackLut->info = fallbackInfo;
							fallbackLut->label = &fallbackInfo->label;
							fallbackLut++;
							fallbackInfo++;
						}

						qsort( m_fallbackStringLUT, m_fallbackTextCount, sizeof(StringLookUp), compareLUT );
					}
					else
					{
						delete [] m_fallbackStringInfo;
						m_fallbackStringInfo = nullptr;
						m_fallbackTextCount = 0;
					}
				}
				else
				{
					delete [] m_fallbackStringInfo;
					m_fallbackStringInfo = nullptr;
				}
			}
		}

		m_language = originalLanguage;
	}

	// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Merge data/patch.str, the retail patch's plain-text
	// string overlay (e.g. Custom Missions, v1.05) that never got folded into generals.csf. Missing on
	// unpatched installs, and expected to be absent then.
	{
		const Char *PATCH_STR_FILE = "data/patch.str";

		// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 getStringCount() pads by 500; actualPatchCount below is the real check.
		Int patchCount = 0;
		if ( getStringCount( PATCH_STR_FILE, patchCount ) )
		{
			m_patchStringInfo = NEW StringInfo[patchCount];

			if ( m_patchStringInfo != nullptr )
			{
				Int actualPatchCount = 0;
				if ( parseStringFile( PATCH_STR_FILE, m_patchStringInfo, &actualPatchCount ) && actualPatchCount > 0 )
				{
					m_patchTextCount = actualPatchCount;
					m_patchStringLUT = buildSortedLUT( m_patchStringInfo, m_patchTextCount );

					if ( m_patchStringLUT == nullptr )
					{
						delete [] m_patchStringInfo;
						m_patchStringInfo = nullptr;
						m_patchTextCount = 0;
					}
				}
				else
				{
					delete [] m_patchStringInfo;
					m_patchStringInfo = nullptr;
				}
			}
		}
	}

}

//============================================================================
// GameTextManager::deinit
//============================================================================

void GameTextManager::deinit()
{

	delete [] m_stringInfo;
	m_stringInfo = nullptr;

	delete [] m_stringLUT;
	m_stringLUT = nullptr;

	delete [] m_fallbackStringInfo;
	m_fallbackStringInfo = nullptr;

	delete [] m_fallbackStringLUT;
	m_fallbackStringLUT = nullptr;

	delete [] m_patchStringInfo;
	m_patchStringInfo = nullptr;

	delete [] m_patchStringLUT;
	m_patchStringLUT = nullptr;

	m_textCount = 0;
	m_fallbackTextCount = 0;
	m_patchTextCount = 0;

	NoString *noString = m_noStringList;

	DEBUG_LOG_RAW(("\n"));
	DEBUG_LOG(("*** Missing strings ***"));
	while ( noString )
	{
		DEBUG_LOG(("*** %ls ***", noString->text.str()));
		NoString *next = noString->next;
		delete noString;
		noString = next;
	}
	DEBUG_LOG(("*** End missing strings ***"));
	DEBUG_LOG_RAW(("\n"));

	m_noStringList = nullptr;

	m_initialized = FALSE;
}

//============================================================================
// GameTextManager::reset
//============================================================================

void GameTextManager::reset()
{
	delete [] m_mapStringInfo;
	m_mapStringInfo = nullptr;

	delete [] m_mapStringLUT;
	m_mapStringLUT = nullptr;
}


//============================================================================
// GameTextManager::stripSpaces
//============================================================================

void GameTextManager::stripSpaces ( WideChar *string )
{
	WideChar *str, *ptr;
	WideChar ch, last = 0;
	Int skipall = TRUE;

	str = ptr = string;

	while ( (ch = *ptr++) != 0 )
	{
		if ( ch == ' '  )
		{
			if ( last == ' ' || skipall )
			{
				continue;
			}
		}

		if ( ch == '\n' || ch == '\t' )
		{
				// remove last space
				if ( last == ' ' )
				{
					str--;
				}

				skipall = TRUE;		// skip all spaces
				last = *str++ = ch;
				continue;
		}

		last = *str++ = ch;
		skipall = FALSE;
	}

	if ( last == ' ' )
	{
		str--;
	}

	*str = 0;
}

//============================================================================
// GameTextManager::removeLeadingAndTrailing
//============================================================================

void GameTextManager::removeLeadingAndTrailing ( Char *buffer )
{
	Char *first, *ptr;
	Char ch;

	ptr = first = buffer;

	while ( (ch = *first) != 0 && iswspace ( ch ))
	{
			first++;
	}

	while ( (*ptr++ = *first++) != 0 );

	ptr -= 2;

	while ( (ptr > buffer) && (ch = *ptr) != 0 && iswspace ( ch ) )
	{
		ptr--;
	}

	ptr++;
	*ptr = 0;
}

//============================================================================
// GameTextManager::readToEndOfQuote
//============================================================================

void GameTextManager::readToEndOfQuote( File *file, Char *in, Char *out, Char *wavefile, Int maxBufLen )
{
	Int slash = FALSE;
	Int state = 0;
	Int line_start = FALSE;
	Char ch;
	Int ccount = 0;
	Int len = 0;
	Int done = FALSE;

	while ( maxBufLen )
	{
		// get next Char

		if ( in )
		{
			if ( (ch = *in++) == 0 )
			{
				in = nullptr; // have exhausted the input m_buffer
				ch = readChar ( file );
			}
		}
		else
		{
			ch = readChar ( file );
		}

		if ( ch == EOF )
		{
			return ;
		}

		if ( ch == '\n' )
		{
			line_start = TRUE;
			slash = FALSE;
			ccount = 0;
			ch = ' ';
		}
		else if ( ch == '\\' && !slash)
		{
			slash = TRUE;
		}
		else if ( ch == '\\' && slash)
		{
			slash = FALSE;
		}
		else if ( ch == '"' && !slash )
		{
			break; // done
		}
		else
		{
			slash = FALSE;
		}

		if ( iswspace ( ch ))
		{
			ch = ' ';
		}

		*out++ = ch;
		maxBufLen--;
	}

	*out = 0;

	while ( !done )
	{
		// get next Char

		if ( in )
		{
			if ( (ch = *in++) == 0 )
			{
				in = nullptr; // have exhausted the input m_buffer
				ch = readChar ( file );
			}
		}
		else
		{
			ch = readChar ( file );
		}

		if ( ch == '\n' || ch == EOF )
		{
			break;
		}

		switch ( state )
		{

			case 0:
				if ( iswspace ( ch ) || ch == '=' )
				{
					break;
				}

				state = 1;
				FALLTHROUGH;
			case 1:
				if ( ( ch >= 'a' && ch <= 'z') || ( ch >= 'A' && ch <='Z') || (ch >= '0' && ch <= '9') || ch == '_' )
				{
					*wavefile++ = ch;
					len++;
					break;
				}
				state = 2;
				FALLTHROUGH;
			case 2:
				break;
		}
	}

	*wavefile = 0;

	if ( len )
	{
		if ( ( ch = *(wavefile-1)) >= '0' && ch <= '9' )
		{
			*wavefile++ = 'e';
			*wavefile = 0;
		}
	}

}


//============================================================================
// GameTextManager::reverseWord
//============================================================================

void GameTextManager::reverseWord ( Char *file, Char *lp )
{
	Int first = TRUE;
	Char f, l;
	Bool ok = TRUE;

	while ( ok )
	{
		if ( file >= lp )
		{
			return;
		}

		f = *file;
		l = *lp;

		if ( first )
		{
			if ( f >= 'A' && f <= 'Z' )
			{
				if ( l >= 'a' && l <= 'z' )
				{
					f = (f - 'A') + 'a';
					l = (l - 'a') + 'A';
				}
			}

			first = FALSE;
		}

		*lp-- = f;
		*file++ = l;

	}

}

//============================================================================
// GameTextManager::translateCopy
//============================================================================

void GameTextManager::translateCopy( WideChar *outbuf, Char *inbuf )
{
	Int slash = FALSE;

#if defined(RTS_DEBUG)
	if ( m_jabberWockie )
	{
		static Char buffer[MAX_UITEXT_LENGTH*2];
		Char *firstLetter = nullptr, *lastLetter;
		Char *b = buffer;
		Int formatWord = FALSE;
		Char ch;

		while ( (ch = *inbuf++) != 0 )
		{
			if ( ! (( ch >= 'a' && ch <= 'z') || ( ch >= 'A' && ch <= 'Z' )))
			{
				if ( firstLetter )
				{
					if ( !formatWord )
					{
						lastLetter = b-1;
						reverseWord ( firstLetter, lastLetter );
					}
					firstLetter = nullptr;
					formatWord = FALSE;
				}
				*b++ = ch;
				if ( ch == '\\' )
				{
					*b++ = *inbuf++;
				}
				if ( ch == '%' )
				{
					while ( (ch = *inbuf++) != 0 && !( (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')))
					{
						*b++ = ch;
					}
					*b++ = ch;
				}
			}
			else
			{
				if ( !firstLetter )
				{
					firstLetter = b;
				}

				*b++ = ch;

			}
		}

		if ( firstLetter )
		{
			lastLetter = b-1;
			reverseWord ( firstLetter, lastLetter );
		}

		*b++ = 0;
		inbuf = buffer;
	}
	else if( m_munkee )
	{
		wcscpy(outbuf, L"Munkee");
		return;
	}
#endif

	while( *inbuf != '\0' )
	{
		if( slash == TRUE )
		{
			slash = FALSE;

			switch( *inbuf )
			{
				// in case end of string is reached
				// should never happen!!!
				case '\0':
					return;

				case '\\':
					*outbuf++ = '\\';
					break;

				case '\'':
					*outbuf++ = '\'';
					break;

				case '\"':
					*outbuf++ = '\"';
					break;

				case '\?':
					*outbuf++ = '\?';
					break;

				case 't':
					*outbuf++ = '\t';
					break;

				case 'n':
					*outbuf++ = '\n';
					break;

				default:
					*outbuf++ = *inbuf & 0x00FF;
					break;
			}
		}
		else if( *inbuf != '\\' )
		{
			*outbuf++ = *inbuf & 0x00FF;
		}
		else
			slash = TRUE;

		inbuf++;
	}
	*outbuf= 0;
}

//============================================================================
// GameTextManager::getStringCount
//============================================================================

Bool GameTextManager::getStringCount( const char *filename, Int& textCount )
{
	Bool ok = TRUE;

	textCount = 0;

	File *file;
	file = TheFileSystem->openFile(filename, File::READ | File::TEXT);
	DEBUG_LOG(("Looking in %s for string file", filename));

	if ( file == nullptr )
	{
		return FALSE;
	}

	while(ok)
	{
		if( !readLine( m_buffer, sizeof( m_buffer) -1, file ) )
			break;
		removeLeadingAndTrailing ( m_buffer );

		if( m_buffer[0] == '"' )
		{
				Int len = strlen(m_buffer);
				m_buffer[ len ] = '\n';
				m_buffer[ len+1] = 0;
			readToEndOfQuote( file, &m_buffer[1], m_buffer2, m_buffer3, MAX_UITEXT_LENGTH );
		}
		else if( stricmp( m_buffer, "END") == 0 )
		{
			textCount++;
		}
	}

	textCount += 500;
	file->close();
	file = nullptr;
	return TRUE;
}

//============================================================================
// GameTextManager::getCSFInfo
//============================================================================

Bool GameTextManager::getCSFInfo ( const Char *filename, Int& textCount, LanguageID& language, FileInstance instance )
{
	CSFHeader header;
	Bool ok = FALSE;
	File *file = TheFileSystem->openFile(filename, File::READ | File::BINARY, File::BUFFERSIZE, instance);
	DEBUG_LOG(("Looking in %s for compiled string file", filename));

	if ( file != nullptr )
	{
		if ( file->read( &header, sizeof ( header )) == sizeof ( header ) )
		{
			if ( header.id == CSF_ID )
			{
				textCount = header.num_labels;

				if ( header.version >= 2 )
				{
					language = (LanguageID) header.langid;
				}
				else
				{
					language = LANGUAGE_ID_US;
				}

				ok = TRUE;
			}
		}

		file->close();
		file = nullptr;
	}

	return ok;
}

//============================================================================
// GameTextManager::parseCSF
//============================================================================

Bool GameTextManager::parseCSF( const Char *filename, StringInfo *stringInfo, Int textCount, Int& maxLabelLen, FileInstance instance )
{
	File *file;
	Int id;
	Int len;
	Int listCount = 0;
	Bool ok = FALSE;
	CSFHeader header;

	// GeneralsX @bugfix BenderAI 16/02/2026 - Debug parseCSF
	fprintf(stderr, "[CSF] parseCSF() - START filename='%s'\n", filename);

	file = TheFileSystem->openFile(filename, File::READ | File::BINARY, File::BUFFERSIZE, instance);

	if ( file == nullptr )
	{
		fprintf(stderr, "[CSF] parseCSF() - openFile FAILED\n");
		return FALSE;
	}

	fprintf(stderr, "[CSF] parseCSF() - File opened\n");

	if (  file->read ( &header, sizeof ( CSFHeader)) != sizeof ( CSFHeader) )
	{
		fprintf(stderr, "[CSF] parseCSF() - read header FAILED\n");
		return FALSE;
	}

	// GeneralsX @bugfix BenderAI 17/02/2026 - Log header for debugging
	fprintf(stderr, "[CSF] parseCSF() - Header: id=%#x version=%d num_labels=%d num_strings=%d skip=%d langid=%d\n",
		header.id, header.version, header.num_labels, header.num_strings, header.skip, header.langid);

	// GeneralsX @bugfix BenderAI 17/02/2026 - Skip extra bytes after header
	// The 'skip' field indicates how many bytes to advance before reading first label
	if (header.skip > 0) {
		fprintf(stderr, "[CSF] parseCSF() - Skipping %d bytes as indicated by header.skip\n", header.skip);
		file->seek(header.skip, File::CURRENT);
	}

	fprintf(stderr, "[CSF] parseCSF() - Starting main loop (textCount=%d)...\n", textCount);

	while( file->read ( &id, sizeof (id)) == sizeof ( id) )
	{
		Int num;
		Int num_strings;

		if ( id != CSF_LABEL )
		{
			fprintf(stderr, "[CSF] parseCSF() - ERROR: Expected CSF_LABEL (%#x), got %#x at label %d\n", CSF_LABEL, id, listCount);
			goto quit;
		}

		file->read ( &num_strings, sizeof ( Int ));

		file->read ( &len, sizeof ( Int ) );

		if ( len )
		{
			file->read ( m_buffer, len );
		}

		m_buffer[len] = 0;

		stringInfo[listCount].label = m_buffer;


		if ( len > maxLabelLen )
		{
			maxLabelLen = len;
		}

		num = 0;

		while ( num < num_strings )
		{
		 	file->read ( &id, sizeof ( Int ) );

			if ( id != CSF_STRING && id != CSF_STRINGWITHWAVE )
			{
				fprintf(stderr, "[CSF] parseCSF() - ERROR: Expected CSF_STRING (%#x) or CSF_STRINGWITHWAVE (%#x), got %#x at label %d, string %d\n", 
					CSF_STRING, CSF_STRINGWITHWAVE, id, listCount, num);
				goto quit;
			}

		 	file->read ( &len, sizeof ( Int ) );

			if ( len )
			{
				// GeneralsX @bugfix BenderAI 17/02/2026 Linux wchar_t compatibility
				// CSF files store 16-bit wide chars (UCS-2), but Linux wchar_t is 32-bit (UCS-4)
#ifdef _WIN32
				file->read ( m_tbuffer, len*sizeof(WideChar) );
#else
				uint16_t convert_buffer[MAX_UITEXT_LENGTH*2];
				file->read ( convert_buffer, len*sizeof(uint16_t) );
				for (int i = 0; i < len; i++)
				{
					m_tbuffer[i] = convert_buffer[i];
				}
#endif
			}

			if ( num == 0 )
			{
				// only use the first string found
				m_tbuffer[len] = 0;

				{
					WideChar *ptr;

					ptr = m_tbuffer;

					while ( *ptr )
					{
						// GeneralsX @bugfix BenderAI 17/02/2026 Bitwise NOT for 16-bit values only
#ifdef _WIN32
						*ptr = ~*ptr;
#else
						// only negate the lower 16 bits (32-bit widechar on Linux)
						*ptr = ~*ptr & 0x0000FFFF;
#endif
						ptr++;
					}
				}

				stripSpaces ( m_tbuffer );
				stringInfo[listCount].text = m_tbuffer;
			}

			if ( id == CSF_STRINGWITHWAVE )
			{
			 	file->read ( &len, sizeof ( Int ) );
				if ( len )
				{
					file->read ( m_buffer, len );
				}
				m_buffer[len] = 0;

				if ( num == 0 && len )
				{
					// only use the first string found
					stringInfo[listCount].speech = m_buffer;
				}

			}

			num++;
		}

		listCount++;
		
		// GeneralsX @bugfix BenderAI 17/02/2026 Progress logging every 500 labels
		if (listCount % 500 == 0) {
			fprintf(stderr, "[CSF] parseCSF() - Progress: %d/%d labels processed\n", listCount, textCount);
		}
	}

	fprintf(stderr, "[CSF] parseCSF() - Main loop complete! Processed %d/%d labels\n", listCount, textCount);
	ok = TRUE;

quit:

	fprintf(stderr, "[CSF] parseCSF() - Reached quit label: ok=%s, listCount=%d/%d\n", 
		ok ? "TRUE" : "FALSE", listCount, textCount);

	file->close();
	file = nullptr;

	return ok;
}


//============================================================================
// GameTextManager::parseStringFile
//============================================================================

Bool GameTextManager::parseStringFile( const char *filename, StringInfo *outStringInfo, Int *outTextCount )
{
	// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Allow parsing into a caller-supplied array (e.g. the Data\Patch.str overlay) instead of always writing to m_stringInfo.
	StringInfo *dest = outStringInfo ? outStringInfo : m_stringInfo;

	Int listCount = 0;
	Bool ok = TRUE;

	File *file = TheFileSystem->openFile(filename, File::READ | File::TEXT);

	if ( file == nullptr )
	{
		return FALSE;
	}

	while( ok )
	{
		Int len;
		if( !readLine( m_buffer, MAX_UITEXT_LENGTH, file ))
		{
			break;
		}

		removeLeadingAndTrailing ( m_buffer );

		if( ( *(unsigned short *)m_buffer == 0x2F2F) || !m_buffer[0])			//	0x2F2F is Hex for //
			continue;

		// make sure label is unique

		for ( Int i = 0; i < listCount; i++ )
		{
			if ( stricmp ( dest[i].label.str(), m_buffer ) == 0)
			{
				DEBUG_CRASH ( ("String label '%s' multiply defined!", m_buffer ));
			}
		}

		dest[listCount].label = m_buffer;
		len = strlen ( m_buffer );


		if ( len > m_maxLabelLen )
		{
			m_maxLabelLen = len;
		}

		Bool readString = FALSE;
		while( ok )
		{
			if (!readLine ( m_buffer, sizeof(m_buffer)-1, file ))
			{
				DEBUG_CRASH (("Unexpected end of string file"));
				ok = FALSE;
				goto quit;
			}

			removeLeadingAndTrailing ( m_buffer );

			if( m_buffer[0] == '"' )
			{
				len = strlen(m_buffer);
				m_buffer[ len ] = '\n';
				m_buffer[ len+1] = 0;
				readToEndOfQuote( file, &m_buffer[1], m_buffer2, m_buffer3, MAX_UITEXT_LENGTH );


				if ( readString )
				{
					// only one string per label allows
						DEBUG_CRASH ( ("String label '%s' has more than one string defined!", dest[listCount].label.str()));
				}
				else
				{
					// Copy string into new home
					translateCopy( m_tbuffer, m_buffer2 );
					stripSpaces ( m_tbuffer );

					dest[listCount].text = m_tbuffer ;
					dest[listCount].speech = m_buffer3;
					readString = TRUE;
				}
			}
			else if ( stricmp ( m_buffer, "END" ) == 0)
			{
				break;
			}
		}

		listCount++;
	}

quit:

	if ( outTextCount )
	{
		*outTextCount = listCount;
	}

	file->close();
	file = nullptr;

	return ok;
}

//============================================================================
// GameTextManager::initMapStringFile
//============================================================================

void GameTextManager::initMapStringFile( const AsciiString& filename )
{
	m_mapTextCount = 0;
	getStringCount( filename.str(), m_mapTextCount );

	m_mapStringInfo = NEW StringInfo[m_mapTextCount];

	parseMapStringFile( filename.str() );

	m_mapStringLUT = NEW StringLookUp[m_mapTextCount];

	StringLookUp *lut = m_mapStringLUT;
	StringInfo *info = m_mapStringInfo;

	for ( Int i = 0; i < m_mapTextCount; i++ )
	{
		lut->info = info;
		lut->label = &info->label;
		lut++;
		info++;
	}

	qsort( m_mapStringLUT, m_mapTextCount, sizeof(StringLookUp), compareLUT  );
}

//============================================================================
// GameTextManager::parseMapStringFile
//============================================================================

Bool GameTextManager::parseMapStringFile( const char *filename )
{
	Int listCount = 0;
	Bool ok = TRUE;

	File *file;

	file = TheFileSystem->openFile(filename, File::READ | File::TEXT);
	if ( file == nullptr )
	{
		return FALSE;
	}

	while( ok )
	{
		Int len;
		if( !readLine( m_buffer, MAX_UITEXT_LENGTH, file ))
		{
			break;
		}

		removeLeadingAndTrailing ( m_buffer );

		if( ( *(unsigned short *)m_buffer == 0x2F2F) || !m_buffer[0])			//	0x2F2F is Hex for //
			continue;

		// make sure label is unique

		for ( Int i = 0; i < listCount; i++ )
		{
			if ( stricmp ( m_mapStringInfo[i].label.str(), m_buffer ) == 0)
			{
				DEBUG_CRASH ( ("String label '%s' multiply defined!", m_buffer ));
			}
		}

		m_mapStringInfo[listCount].label = m_buffer;
		len = strlen ( m_buffer );


		if ( len > m_maxLabelLen )
		{
			m_maxLabelLen = len;
		}

		Bool readString = FALSE;
		while( ok )
		{
			if (!readLine ( m_buffer, sizeof(m_buffer)-1, file ))
			{
				DEBUG_CRASH (("Unexpected end of string file"));
				ok = FALSE;
				goto quit;
			}

			removeLeadingAndTrailing ( m_buffer );

			if( m_buffer[0] == '"' )
			{
				len = strlen(m_buffer);
				m_buffer[ len ] = '\n';
				m_buffer[ len+1] = 0;
				readToEndOfQuote( file, &m_buffer[1], m_buffer2, m_buffer3, MAX_UITEXT_LENGTH );


				if ( readString )
				{
					// only one string per label allowed
						DEBUG_CRASH ( ("String label '%s' has more than one string defined!", m_stringInfo[listCount].label.str()));
				}
				else
				{
					// Copy string into new home
					translateCopy( m_tbuffer, m_buffer2 );
					stripSpaces ( m_tbuffer );

					UnicodeString text = UnicodeString(m_tbuffer);
					if (TheLanguageFilter)
						TheLanguageFilter->filterLine(text);

					m_mapStringInfo[listCount].text = text;
					m_mapStringInfo[listCount].speech = m_buffer3;
					readString = TRUE;
				}
			}
			else if ( stricmp ( m_buffer, "END" ) == 0)
			{
				break;
			}
		}

		listCount++;
	}

quit:

	file->close();
	file = nullptr;

	return ok;
}

//============================================================================
// *GameTextManager::fetch
//============================================================================

UnicodeString GameTextManager::fetch( const Char *label, Bool *exists )
{
	DEBUG_ASSERTCRASH ( m_initialized, ("String Manager has not been m_initialized") );

	if( m_stringInfo == nullptr )
	{
		if( exists )
			*exists = FALSE;
		return m_failed;
	}

	StringLookUp *lookUp;
	StringLookUp key;
	AsciiString lb;
	lb = label;
	key.info = nullptr;
	key.label = &lb;

	// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Data\Patch.str is an override patch: it must win over the base
	// CSF for any key it redefines, not just fill in keys the CSF is missing. Check it before the base table.
	if ( m_patchStringLUT && m_patchTextCount )
	{
		lookUp = (StringLookUp *) bsearch( &key, (void*) m_patchStringLUT, m_patchTextCount, sizeof(StringLookUp), compareLUT );
	}
	else
	{
		lookUp = nullptr;
	}

	if ( lookUp == nullptr )
	{
		lookUp = (StringLookUp *) bsearch( &key, (void*) m_stringLUT, m_textCount, sizeof(StringLookUp), compareLUT );
	}

	if ( lookUp == nullptr && m_mapStringLUT && m_mapTextCount )
	{
		lookUp = (StringLookUp *) bsearch( &key, (void*) m_mapStringLUT, m_mapTextCount, sizeof(StringLookUp), compareLUT );
	}

	// GeneralsX @bugfix BenderAI 22/05/2026 Fallback to lower-priority CSF when override tables are incomplete.
	if ( lookUp == nullptr && m_fallbackStringLUT && m_fallbackTextCount )
	{
		lookUp = (StringLookUp *) bsearch( &key, (void*) m_fallbackStringLUT, m_fallbackTextCount, sizeof(StringLookUp), compareLUT );
	}

	if( lookUp == nullptr )
	{
		// GeneralsX @feature fbraz3 14/10/2026 Fallback strings for GeneralsX GUI
		if ( stricmp(label, "GUI:GeneralsXOptions") == 0 ||
		     stricmp(label, "GUI:GeneralsX") == 0 ||
		     stricmp(label, "GeneralsX Options") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_gxOptions(L"GENERALSX");
			return s_gxOptions;
		}

		if ( stricmp(label, "GUI:GeneralsXTitle") == 0 ||
		     stricmp(label, "GeneralsX Title") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_gxTitle(L"GENERALSX OPTIONS");
			return s_gxTitle;
		}

		if ( stricmp(label, "GUI:SagePatchOptions") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_spTitle(L"CAMERA & VISION OPTIONS");
			return s_spTitle;
		}

		if ( stricmp(label, "GUI:DrawDistance") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_drawDist(L"TERRAIN DRAW DISTANCE");
			return s_drawDist;
		}

		if ( stricmp(label, "GUI:MaxCameraHeight") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_zoomOut(L"MAXIMUM CAMERA HEIGHT (ZOOM OUT)");
			return s_zoomOut;
		}

		if ( stricmp(label, "GUI:EnhancedGraphics") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_gfxTitle(L"LIGHTING & GRAPHICS OPTIONS");
			return s_gfxTitle;
		}

		if ( stricmp(label, "GUI:AdvancedShadows") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_advShadows(L"Advanced Shadows (Skins, Projectiles, Props, Bridges)");
			return s_advShadows;
		}

		if ( stricmp(label, "GUI:AdvancedLighting") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_advLighting(L"Dynamic Lighting (Explosions, Vehicle Headlights)");
			return s_advLighting;
		}

		if ( stricmp(label, "GUI:EnablePostProcessing") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_postProc(L"Post-Processing (Bloom & HDR Effects)");
			return s_postProc;
		}

		if ( stricmp(label, "GUI:ShowFPS") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_showFps(L"Show FPS & Performance Overlay");
			return s_showFps;
		}

		if ( stricmp(label, "GUI:PerformancePreset") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_perfPreset(L"Low-End Hardware Preset");
			return s_perfPreset;
		}

		// GeneralsX @feature fbraz3 20/11/2026 Label for Command+Left-Click-Drag map panning option
		if ( stricmp(label, "GUI:CommandDragScroll") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_cmdDragScroll(L"Command + Left-Click Drag to Pan Map (macOS)");
			return s_cmdDragScroll;
		}

		// GeneralsX @feature ClaudeCode 22/11/2026 Labels for the ultrawide options in the GeneralsX menu
		if ( stricmp(label, "GUI:UltrawideHorPlus") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_ultrawideHorPlus(L"Ultrawide Hor+ Camera");
			return s_ultrawideHorPlus;
		}

		if ( stricmp(label, "GUI:UltrawideMaxFOV") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_ultrawideMaxFOV(L"HOR+ MAX HORIZONTAL FOV");
			return s_ultrawideMaxFOV;
		}

		if ( stricmp(label, "GUI:UltrawideUI") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_ultrawideUI(L"Centered 16:9 Menus and HUD on Ultrawide (Requires Restart)");
			return s_ultrawideUI;
		}

		// GeneralsX @feature Mr. Meeseeks 12/06/2026 Tabbed GeneralsX menu & Audio Driver selector labels
		if ( stricmp(label, "GUI:GeneralsXTabCamera") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_tabCamera(L"CAMERA");
			return s_tabCamera;
		}

		if ( stricmp(label, "GUI:GeneralsXTabGraphics") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_tabGraphics(L"GRAPHICS");
			return s_tabGraphics;
		}

		if ( stricmp(label, "GUI:GeneralsXTabAudio") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_tabAudio(L"AUDIO");
			return s_tabAudio;
		}

		if ( stricmp(label, "GUI:GeneralsXTabControls") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_tabControls(L"CONTROLS");
			return s_tabControls;
		}

		if ( stricmp(label, "GUI:AudioDriverOptions") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_audioDriverOptions(L"AUDIO BACKEND OPTIONS");
			return s_audioDriverOptions;
		}

		if ( stricmp(label, "GUI:AudioDriverLabel") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_audioDriverLabel(L"AUDIO DRIVER");
			return s_audioDriverLabel;
		}

		if ( stricmp(label, "GUI:AudioDriverActive") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_audioDriverActive(L"Active Driver");
			return s_audioDriverActive;
		}

		if ( stricmp(label, "GUI:AudioDriverRestartNote") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_audioDriverNote(L"Changing the audio driver requires restarting the game.");
			return s_audioDriverNote;
		}

		if ( stricmp(label, "GUI:GraphicsDriverLabel") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_graphicsDriverLabel(L"GRAPHICS DRIVER");
			return s_graphicsDriverLabel;
		}

		if ( stricmp(label, "GUI:GraphicsDriverActive") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_graphicsDriverActive(L"Active Driver");
			return s_graphicsDriverActive;
		}

		if ( stricmp(label, "GUI:GraphicsDriverRestartNote") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_graphicsDriverNote(L"Changing the graphics driver requires restarting the game.");
			return s_graphicsDriverNote;
		}

		if ( stricmp(label, "GUI:ControlsOptions") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_controlsOptions(L"CONTROLS & INPUT OPTIONS");
			return s_controlsOptions;
		}

		if ( stricmp(label, "GUI:ControlsNoPlatformOptions") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_controlsEmpty(L"No platform-specific control options are available on this OS.");
			return s_controlsEmpty;
		}

		// GeneralsX @feature Captain97r 12/12/2026 Supply labels for the single-player simulation rate selector.
		if ( stricmp(label, "GUI:GeneralsXTabGameplay") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_tabGameplay(L"GAMEPLAY");
			return s_tabGameplay;
		}

		if ( stricmp(label, "GUI:SimulationSettings") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_simulationSettings(L"SIMULATION SETTINGS");
			return s_simulationSettings;
		}

		if ( stricmp(label, "GUI:SimulationRate") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_simulationRate(L"SIMULATION RATE");
			return s_simulationRate;
		}

		// GeneralsX @bugfix Captain97r 20/12/2026 Explain why the selected rate could not be saved.
		if ( stricmp(label, "GUI:ErrorSavingSettings") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_errorSavingSettings(L"Could not save your settings. Check that the game can write to Options.ini and try again.");
			return s_errorSavingSettings;
		}

		if ( stricmp(label, "GUI:SimulationRateNote") == 0 )
		{
			if ( exists )
				*exists = TRUE;
			static UnicodeString s_simulationRateNote(L"Applies to new single-player games and LAN games you host.");
			return s_simulationRateNote;
		}

		// string not found
		if( exists )
			*exists = FALSE;

		// See if we already have the missing string
		AsciiString missingLabel;
		missingLabel.format("MISSING: '%s'", label);
		UnicodeString missingString;
		missingString.translate(missingLabel);

		NoString *noString = m_noStringList;

		while ( noString )
		{
			if (noString->text == missingString)
				return missingString;

			noString = noString->next;
		}

		//DEBUG_LOG(("*** MISSING:'%s' ***", label));
		// Remember file could have been altered at this point.
		noString = NEW NoString;
		noString->text = missingString;
		noString->next = m_noStringList;
		m_noStringList = noString;
		return noString->text;
	}
	if( exists )
		*exists = TRUE;
	return lookUp->info->text;
}

//============================================================================
// *GameTextManager::fetch
//============================================================================

UnicodeString GameTextManager::fetch( AsciiString label, Bool *exists )
{
	return fetch(label.str(), exists);
}

//============================================================================
// *GameTextManager::fetchFormat
//============================================================================

UnicodeString GameTextManager::fetchFormat( const Char *label, ... )
{
	Bool exists;
	UnicodeString str = fetch(label, &exists);
	if (exists)
	{
		UnicodeString strFormat;

		va_list args;
		va_start(args, label);
		strFormat.format_va(str.str(), args);
		va_end(args);

		str = strFormat;
	}
	return str;
}

//============================================================================
// GameTextManager::fetchOrSubstitute
//============================================================================

UnicodeString GameTextManager::fetchOrSubstitute( const Char *label, const WideChar *substituteText )
{
	Bool exists;
	UnicodeString str = fetch(label, &exists);
	if (!exists)
		str = substituteText;
	return str;
}

//============================================================================
// GameTextManager::fetchOrSubstituteFormat
//============================================================================

UnicodeString GameTextManager::fetchOrSubstituteFormat( const Char *label, const WideChar *substituteFormat, ... )
{
	va_list args;
	va_start(args, substituteFormat);
	UnicodeString str = fetchOrSubstituteFormatVA(label, substituteFormat, args);
	va_end(args);

	return str;
}

//============================================================================
// GameTextManager::fetchOrSubstituteFormatVA
//============================================================================

UnicodeString GameTextManager::fetchOrSubstituteFormatVA( const Char *label, const WideChar *substituteFormat, va_list args )
{
	Bool exists;
	UnicodeString str = fetch(label, &exists);
	if (exists)
	{
		UnicodeString strFormat;
		strFormat.format_va(strFormat.str(), args);
		str = strFormat;
	}
	else
	{
		str.format_va(substituteFormat, args);
	}

	return str;
}

//============================================================================
// GameTextManager::getStringsWithLabelPrefix
//============================================================================

AsciiStringVec& GameTextManager::getStringsWithLabelPrefix(AsciiString label)
{
	m_asciiStringVec.clear();
	if (m_stringLUT) {
		for (int i = 0; i < m_textCount; ++i) {
			if (strstr(m_stringLUT[i].label->str(), label.str()) == m_stringLUT[i].label->str()) {
				// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Skip labels the patch overrides; the patch loop below adds them instead, so each label is returned once.
				if (lutContainsLabel(m_patchStringLUT, m_patchTextCount, *m_stringLUT[i].label)) {
					continue;
				}
				m_asciiStringVec.push_back(*m_stringLUT[i].label);
			}
		}
	}
	if (m_mapStringLUT) {
		for (int i = 0; i < m_mapTextCount; ++i) {
			if (strstr(m_mapStringLUT[i].label->str(), label.str()) == m_mapStringLUT[i].label->str()) {
				m_asciiStringVec.push_back(*m_mapStringLUT[i].label);
			}
		}
	}
	// GeneralsX @bugfix UnicodeApocalypse 10/09/2026 Include patch-only labels so consumers like WorldBuilder can discover them.
	if (m_patchStringLUT) {
		for (int i = 0; i < m_patchTextCount; ++i) {
			if (strstr(m_patchStringLUT[i].label->str(), label.str()) == m_patchStringLUT[i].label->str()) {
				m_asciiStringVec.push_back(*m_patchStringLUT[i].label);
			}
		}
	}
	return m_asciiStringVec;
}

//============================================================================
// GameTextManager::readLine
//============================================================================

Bool	GameTextManager::readLine( char *buffer, Int max, File *file )
{
	Bool ok = FALSE;

	while ( max && file->read( buffer, 1 ) == 1 )
	{
		ok = TRUE;

		if ( *buffer == '\n' )
		{
			break;
		}

		buffer++;
		max--;
	}

	*buffer = 0;

	return ok;
}

//============================================================================
// GameTextManager::readChar
//============================================================================

Char	GameTextManager::readChar( File *file )
{
	Char ch;

	if ( file->read( &ch, 1 ) == 1 )
	{
		return ch;
	}

	return 0;
}

//============================================================================
// compareLUT
//============================================================================

static int __cdecl compareLUT ( const void *i1,  const void*i2)
{
	StringLookUp *lut1 = (StringLookUp*) i1;
	StringLookUp *lut2 = (StringLookUp*) i2;

	return stricmp( lut1->label->str(), lut2->label->str());
}

//============================================================================
// buildSortedLUT
//============================================================================

static StringLookUp* buildSortedLUT( StringInfo *info, Int count )
{
	if ( count <= 0 )
	{
		return nullptr;
	}

	StringLookUp *lut = NEW StringLookUp[count];

	if ( lut == nullptr )
	{
		return nullptr;
	}

	for ( Int i = 0; i < count; i++ )
	{
		lut[i].info = &info[i];
		lut[i].label = &info[i].label;
	}

	qsort( lut, count, sizeof(StringLookUp), compareLUT );

	return lut;
}

//============================================================================
// lutContainsLabel
//============================================================================

static Bool lutContainsLabel( StringLookUp *lut, Int count, const AsciiString &label )
{
	if ( !lut || count <= 0 )
	{
		return FALSE;
	}

	StringLookUp key;
	AsciiString lb = label;
	key.info = nullptr;
	key.label = &lb;

	return bsearch( &key, (void*) lut, count, sizeof(StringLookUp), compareLUT ) != nullptr;
}
