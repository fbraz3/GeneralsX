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

////////////////////////////////////////////////////////////////////////////////
//
//  DeepCRCDumper.cpp
//  Cross-platform DeepCRC ring buffer dump writer (format VERSION 1.0.0)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Extract DeepCRC dumper from GameLogic
//
////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"

#if DEEP_CRC_TO_MEMORY

#include "GeneralsX/Diagnostics/DeepCRC.h"
#include "Common/AsciiString.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"

#include <cstdio>
#include <ctime>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/utsname.h>
#include "Platform/PlatformOS.h"
#endif

namespace GeneralsX
{
namespace Diagnostics
{

void writeCRCBuffersToDisk(
	UnsignedInt frame,
	const std::vector<UnsignedByte> *buffers,
	size_t bufferCount,
	size_t bufferIndex)
{
	if (!buffers || bufferCount == 0)
	{
		return;
	}

	AsciiString str;
	// GeneralsX @feature Meeseeks 28/08/2026 Generate OS/Arch header with Windows support
	AsciiString headerStr;
#ifdef _WIN32
	SYSTEM_INFO sysInfo;
	typedef VOID (WINAPI *PFN_GetNativeSystemInfo)(LPSYSTEM_INFO);
	HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
	PFN_GetNativeSystemInfo pGetNativeSystemInfo = kernel32 ? (PFN_GetNativeSystemInfo)GetProcAddress(kernel32, "GetNativeSystemInfo") : nullptr;
	if (pGetNativeSystemInfo)
	{
		pGetNativeSystemInfo(&sysInfo);
	}
	else
	{
		GetSystemInfo(&sysInfo);
	}

	MEMORYSTATUSEX memStatus;
	memStatus.dwLength = sizeof(memStatus);
	BOOL memOk = GlobalMemoryStatusEx(&memStatus);
	int totalRamMB = memOk ? (int)(memStatus.ullTotalPhys / (1024 * 1024)) : 0;
	const char* archName = (sysInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) ? "x86_64" :
	                       (sysInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) ? "arm64" : "x86";
	headerStr.format("GeneralsX: Windows\nArch: %s\nCPU Cores: %u\nRAM: %d MB\n\n",
	                 archName, (unsigned int)sysInfo.dwNumberOfProcessors, totalRamMB);
#else
	struct utsname sysInfo;
	if (uname(&sysInfo) == 0) {
		headerStr.format("GeneralsX: %s %s (%s)\nArch: %s\nCPU Cores: %d\nRAM: %d MB\n\n",
						 sysInfo.sysname, sysInfo.release, sysInfo.version, sysInfo.machine,
						 GeneralsX::Platform::getLogicalCPUCores(), GeneralsX::Platform::getSystemRAMMB());
	} else {
		headerStr = "GeneralsX: Unknown OS/Arch\n\n";
	}
#endif

	// Format filename as deep_crc_YYYY-MM-DD-HH-MM-SS_f<frame>.bin inside user data Debug dir
	time_t t = time(nullptr);
	struct tm *tm_info = localtime(&t);
	char timebuf[32];
	strftime(timebuf, 32, "%Y-%m-%d-%H-%M-%S", tm_info);

	AsciiString logDir;
	logDir.format("%sDebug", TheGlobalData->getPath_UserData().str());
	TheFileSystem->createDirectory(logDir);

#ifdef _WIN32
	str.format("%s\\deep_crc_%s_f%u.bin", logDir.str(), timebuf, frame);
#else
	str.format("%s/deep_crc_%s_f%u.bin", logDir.str(), timebuf, frame);
#endif

	FILE* fp = fopen(str.str(), "wb");
	if (fp)
	{
		constexpr const char version[] = "[ DEEP CRC DATA (VERSION 1.0.0) ]\n";

		if (fwrite(&version[0], ARRAY_SIZE(version) - 1, 1, fp) != 1)
		{
			fclose(fp);
			return;
		}

		if (fwrite(headerStr.str(), headerStr.getLength(), 1, fp) != 1)
		{
			fclose(fp);
			return;
		}

		// GeneralsX @tweak Meeseeks 28/08/2026 Count and report actual serialized non-empty frames written
		size_t framesWritten = 0;
		size_t oldest = (bufferIndex >= bufferCount) ? bufferIndex % bufferCount : 0;
		for (size_t i = 0; i < bufferCount; ++i)
		{
			size_t readIndex = (oldest + i) % bufferCount;
			const std::vector<UnsignedByte>& vec = buffers[readIndex];

			if (vec.size() > 0)
			{
				if (fwrite(vec.data(), vec.size(), 1, fp) != 1)
				{
					fclose(fp);
					return;
				}
				++framesWritten;
			}
		}

		if (fclose(fp) == 0)
		{
			fprintf(stderr, "[DeepCRC] Desync detected! Wrote %zu frames of state telemetry to %s\n", framesWritten, str.str());
			fflush(stderr);
		}
		else
		{
			fprintf(stderr, "[DeepCRC] Failed to flush and close %s\n", str.str());
			fflush(stderr);
		}
	}
	else
	{
		fprintf(stderr, "[DeepCRC] Failed to open %s for writing desync memory dump\n", str.str());
		fflush(stderr);
	}
}

} // namespace Diagnostics
} // namespace GeneralsX

#endif // DEEP_CRC_TO_MEMORY
