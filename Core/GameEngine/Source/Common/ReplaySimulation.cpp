/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 TheSuperHackers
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

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/ReplaySimulation.h"

#include "Common/CRCDebug.h"
#include "Common/GameEngine.h"
#include "Common/LocalFileSystem.h"
#include "Common/Recorder.h"
#include "Common/WorkerProcess.h"
#include "GameLogic/GameLogic.h"
#include "GameClient/GameClient.h"

// GeneralsX @build BenderAI 12/02/2026 Cross-platform executable path retrieval
#ifndef _WIN32
#ifdef __linux__
#include <unistd.h>  // readlink
#include <limits.h>  // PATH_MAX
#elif defined(__APPLE__)
#include <mach-o/dyld.h>  // _NSGetExecutablePath
#endif
#endif


Bool ReplaySimulation::s_isRunning = false;
UnsignedInt ReplaySimulation::s_replayIndex = 0;
UnsignedInt ReplaySimulation::s_replayCount = 0;

namespace
{
int countProcessesRunning(const std::vector<WorkerProcess>& processes)
{
	int numProcessesRunning = 0;
	size_t i = 0;
	for (; i < processes.size(); ++i)
	{
		if (processes[i].isRunning())
			++numProcessesRunning;
	}
	return numProcessesRunning;
}
} // namespace

int ReplaySimulation::simulateReplaysInThisProcess(const std::vector<AsciiString> &filenames)
{
	int numErrors = 0;

	if (!TheGlobalData->m_headless)
	{
		s_isRunning = true;
		s_replayIndex = 0;
		s_replayCount = static_cast<UnsignedInt>(filenames.size());

		// If we are not in headless mode, we need to run the replay in the engine.
		for (; s_replayIndex < s_replayCount; ++s_replayIndex)
		{
			// GeneralsX @bugfix fbraz3 31/10/2026 Don't execute engine if replay playback failed to initialize (prevents black screen hang)
			if (!TheRecorder->playbackFile(filenames[s_replayIndex]))
			{
				numErrors++;
				continue;
			}
			TheGameEngine->execute();
			if (TheRecorder->sawCRCMismatch())
				numErrors++;
			if (!s_isRunning)
				break;
			TheGameEngine->setQuitting(FALSE);
		}
		s_isRunning = false;
		s_replayIndex = 0;
		s_replayCount = 0;
		return numErrors != 0 ? 1 : 0;
	}
	// Note that we use printf here because this is run from cmd.
	DWORD totalStartTimeMillis = GetTickCount();
	for (size_t i = 0; i < filenames.size(); i++)
	{
		const AsciiString &filename = filenames[i];
		printf("Simulating Replay \"%s\"\n", filename.str());
		fflush(stdout);
		DWORD startTimeMillis = GetTickCount();
		if (TheRecorder->simulateReplay(filename))
		{
			UnsignedInt totalTimeSec = TheRecorder->getPlaybackFrameCount() / TheRecorder->getPlaybackSimulationRate();
			while (TheRecorder->isPlaybackInProgress())
			{
				TheGameClient->updateHeadless();

				const int progressFrameInterval = 10*60*LOGICFRAMES_PER_SECOND;
				if (TheGameLogic->getFrame() != 0 && TheGameLogic->getFrame() % progressFrameInterval == 0)
				{
					// Print progress report
					UnsignedInt gameTimeSec = TheGameLogic->getFrame() / LOGICFRAMES_PER_SECOND;
					UnsignedInt realTimeSec = (GetTickCount()-startTimeMillis) / 1000;
					printf("Elapsed Time: %02d:%02d Game Time: %02d:%02d/%02d:%02d\n",
							realTimeSec/60, realTimeSec%60, gameTimeSec/60, gameTimeSec%60, totalTimeSec/60, totalTimeSec%60);
					fflush(stdout);
				}
				TheGameLogic->UPDATE();
				if (TheRecorder->sawCRCMismatch())
				{
					numErrors++;
					break;
				}
			}
			// GeneralsX @bugfix fbraz3 28/11/2026 Fail headless replay simulation if no CRC was ever compared (#455).
			if (!TheRecorder->sawCRCMismatch())
			{
				const UnsignedInt crcCompareCount = TheRecorder->getCRCCompareCount();
				// GeneralsX @bugfix Captain97r 01/12/2026 Validate against the interval stored in this replay.
				const UnsignedInt minFramesForCRC = static_cast<UnsignedInt>(TheRecorder->getGameInfo()->getCRCInterval());
				if (TheRecorder->getPlaybackFrameCount() >= minFramesForCRC && crcCompareCount == 0)
				{
					fprintf(stderr, "[GeneralsX] REPLAY_CRC_NOT_VERIFIED frameCount=%u crcInterval=%u comparisons=0\n",
						TheRecorder->getPlaybackFrameCount(), minFramesForCRC);
					fflush(stderr);
					printf("Error: Replay finished without comparing any CRC\n");
					fflush(stdout);
					numErrors++;
				}
				else if (crcCompareCount > 0)
				{
					fprintf(stderr, "[GeneralsX] REPLAY_CRC_VERIFIED comparisons=%u\n", crcCompareCount);
					fflush(stderr);
				}
			}
			UnsignedInt gameTimeSec = TheGameLogic->getFrame() / LOGICFRAMES_PER_SECOND;
			UnsignedInt realTimeSec = (GetTickCount()-startTimeMillis) / 1000;
			printf("Elapsed Time: %02d:%02d Game Time: %02d:%02d/%02d:%02d\n",
					realTimeSec/60, realTimeSec%60, gameTimeSec/60, gameTimeSec%60, totalTimeSec/60, totalTimeSec%60);
			fflush(stdout);
		}
		else
		{
			printf("Cannot open replay\n");
			numErrors++;
		}
	}
	if (filenames.size() > 1)
	{
		printf("Simulation of all replays completed. Errors occurred: %d\n", numErrors);

		UnsignedInt realTime = (GetTickCount()-totalStartTimeMillis) / 1000;
		printf("Total Time: %d:%02d:%02d\n", realTime/60/60, realTime/60%60, realTime%60);
		fflush(stdout);
	}

	return numErrors != 0 ? 1 : 0;
}

int ReplaySimulation::simulateReplaysInWorkerProcesses(const std::vector<AsciiString> &filenames, int maxProcesses)
{
	DWORD totalStartTimeMillis = GetTickCount();

	// GeneralsX @build BenderAI 12/02/2026 Cross-platform executable path retrieval
#ifdef _WIN32
	WideChar exePath[1024];
	GetModuleFileNameW(nullptr, exePath, ARRAY_SIZE(exePath));
#else
	char exePathNarrow[1024];
#ifdef __linux__
	ssize_t len = readlink("/proc/self/exe", exePathNarrow, sizeof(exePathNarrow) - 1);
	if (len != -1) {
		exePathNarrow[len] = '\0';
	} else {
		exePathNarrow[0] = '\0';
	}
#elif defined(__APPLE__)
	uint32_t size = sizeof(exePathNarrow);
	if (_NSGetExecutablePath(exePathNarrow, &size) != 0) {
		exePathNarrow[0] = '\0';
	}
#else
	exePathNarrow[0] = '\0';
#endif
	WideChar exePath[1024];
	// Convert narrow char to WideChar for command formatting
	for (size_t i = 0; i < sizeof(exePathNarrow) && exePathNarrow[i] != '\0'; ++i) {
		exePath[i] = static_cast<WideChar>(exePathNarrow[i]);
	}
	exePath[sizeof(exePathNarrow) - 1] = L'\0';
#endif

	// Pass the -dataDir folders, so that the workers load the same archives.
	UnicodeString dataDirArgs;
	const std::vector<AsciiString>& dataDirs = TheGlobalData->m_dataDirs;
	for (std::vector<AsciiString>::const_iterator it = dataDirs.begin(); it != dataDirs.end(); ++it)
	{
		UnicodeString dataDir;
		dataDir.translate(*it);
		dataDirArgs.concat(L" -dataDir \"");
		dataDirArgs.concat(dataDir);
		// The folder ends with a separator. Backslashes before the closing quote must be doubled, or they escape it.
		for (int i = dataDir.getLength() - 1; i >= 0 && dataDir.getCharAt(i) == L'\\'; --i)
		{
			dataDirArgs.concat(L'\\');
		}

		dataDirArgs.concat(L'"');
	}

	std::vector<WorkerProcess> processes;
	int filenamePositionStarted = 0;
	int filenamePositionDone = 0;
	int numErrors = 0;

	while (true)
	{
		int i;
		for (i = 0; i < processes.size(); i++)
			processes[i].update();

		// Get result of finished processes and print output in order
		while (!processes.empty())
		{
			if (!processes[0].isDone())
				break;
			AsciiString stdOutput = processes[0].getStdOutput();
			printf("%d/%d %s", filenamePositionDone+1, (int)filenames.size(), stdOutput.str());
			DWORD exitcode = processes[0].getExitCode();
			if (exitcode != 0)
				printf("Error!\n");
			fflush(stdout);
			numErrors += exitcode == 0 ? 0 : 1;
			processes.erase(processes.begin());
			filenamePositionDone++;
		}

		int numProcessesRunning = countProcessesRunning(processes);

		// Add new processes when we are below the limit and there are replays left
		while (numProcessesRunning < maxProcesses && filenamePositionStarted < filenames.size())
		{
			UnicodeString filenameWide;
			filenameWide.translate(filenames[filenamePositionStarted]);
			UnicodeString command;
			// Pass -useCwd, so that the worker keeps the working directory that it inherits from this process.
			command.format(L"\"%s\"%s%s%s -useCwd -replay \"%s\"",
				exePath,
				TheGlobalData->m_windowed ? L" -win" : L"",
				TheGlobalData->m_headless ? L" -headless" : L"",
				TheDebugIgnoreReplaySyncErrors ? L" -ignoreReplaySyncErrors" : L"",
				filenameWide.str());
			command.concat(dataDirArgs);

			processes.push_back(WorkerProcess());
			processes.back().startProcess(command);

			filenamePositionStarted++;
			numProcessesRunning++;
		}

		if (processes.empty())
			break;

		// Don't waste CPU here, our workers need every bit of CPU time they can get
		Sleep(100);
	}

	DEBUG_ASSERTCRASH(filenamePositionStarted == filenames.size(), ("inconsistent file position 1"));
	DEBUG_ASSERTCRASH(filenamePositionDone == filenames.size(), ("inconsistent file position 2"));

	printf("Simulation of all replays completed. Errors occurred: %d\n", numErrors);

	UnsignedInt realTime = (GetTickCount()-totalStartTimeMillis) / 1000;
	printf("Total Wall Time: %d:%02d:%02d\n", realTime/60/60, realTime/60%60, realTime%60);
	fflush(stdout);

	return numErrors != 0 ? 1 : 0;
}

std::vector<AsciiString> ReplaySimulation::resolveFilenameWildcards(const std::vector<AsciiString> &filenames)
{
	// If some filename contains wildcards, search for actual filenames.
	// Note that we cannot do this in parseReplay because we require TheLocalFileSystem initialized.
	std::vector<AsciiString> filenamesResolved;
	for (std::vector<AsciiString>::const_iterator filename = filenames.begin(); filename != filenames.end(); ++filename)
	{
		if (filename->find('*') || filename->find('?'))
		{
			// An absolute path is searched as is, a relative path is searched in the replay directory.
			AsciiString dir1 = isAbsolutePath(filename->str()) ? AsciiString::TheEmptyString : TheRecorder->getReplayDir();
			AsciiString dir2 = *filename;
			AsciiString wildcard = *filename;
			{
				int len = dir2.getLength();
				while (len)
				{
					char c = dir2.getCharAt(len-1);
					if (isPathSeparator(c))
					{
						wildcard.set(wildcard.str()+dir2.getLength());
						break;
					}
					dir2.removeLastChar();
					len--;
				}
			}

			FilenameList files;
			TheLocalFileSystem->getFileListInDirectory(dir2.str(), dir1.str(), wildcard, files, FALSE);
			// GeneralsX @feature Captain97r 05/12/2026 Resolve bare replay patterns in both recording directories.
			if (dir2.isEmpty() && !dir1.isEmpty())
			{
				const AsciiString other = TheRecorder->getReplayDir(DefaultSimulationRate == BaseFps ? 60 : BaseFps);
				TheLocalFileSystem->getFileListInDirectory(dir2.str(), other.str(), wildcard, files, FALSE);
			}
			filenamesResolved.insert(filenamesResolved.end(), files.begin(), files.end());
		}
		else
			filenamesResolved.push_back(*filename);
	}
	return filenamesResolved;
}

int ReplaySimulation::simulateReplays(const std::vector<AsciiString> &filenames, int maxProcesses)
{
	std::vector<AsciiString> filenamesResolved = resolveFilenameWildcards(filenames);
	if (maxProcesses == SIMULATE_REPLAYS_SEQUENTIAL)
		return simulateReplaysInThisProcess(filenamesResolved);
	else
		return simulateReplaysInWorkerProcesses(filenamesResolved, maxProcesses);
}
