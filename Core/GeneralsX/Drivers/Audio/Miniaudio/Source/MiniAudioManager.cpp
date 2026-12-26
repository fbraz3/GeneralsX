/*
**	Command & Conquer Generals(tm)
**	Copyright 2026 Stephan Vedder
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
//                                                                            //
//  (c) 2001-2003 Electronic Arts Inc.                                       //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////

// FILE: MiniAudioManager.cpp
/*---------------------------------------------------------------------------*/
/* Project:    RTS3                                                          */
/* File name:  MiniAudioManager.cpp                                          */
/* Created:    Stephan Vedder (feliwir), June 2026                           */
/*             Adapted for GeneralsX Core architecture                       */
/* Desc:       Implementation for the MiniAudioManager, interfacing with    */
/*             the miniaudio Sound System.                                   */
/* Reference:  https://github.com/feliwir/CnC_Generals_Zero_Hour            */
/*---------------------------------------------------------------------------*/

#include "Lib/BaseType.h"
#define MINIAUDIO_IMPLEMENTATION
#include "MiniAudioManager.h"
#include "MiniAudioStream.h"

#ifdef _WIN32
// GeneralsX @build Captain97r 02/12/2026 Include the multimedia timer declaration for queued audio requests.
#include <windows.h>
#include <mmsystem.h>
#endif

#include "Common/AudioAffect.h"
#include "Common/AudioHandleSpecialValues.h"
#include "Common/AudioRequest.h"
#include "Common/AudioSettings.h"
#include "Common/AsciiString.h"
#include "Common/AudioEventInfo.h"
#include "Common/FileSystem.h"
#include "Common/GameCommon.h"
#include "Common/GameSounds.h"
#include "Common/CRCDebug.h"
#include "Common/GlobalData.h"
#include "GeneralsX/Diagnostics/PerfStats.h"
#include "Lib/Profile.h"
#include <cctype>
#include <cstring>

#include "GameClient/DebugDisplay.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/VideoPlayer.h"
#include "GameClient/View.h"

#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
// GeneralsX @bugfix fbraz3 24/06/2026 Save and restore FPU precision mode when calling audio manager entrypoints.
#include "GameLogic/FPUControl.h"

#include "Common/file.h"
#ifdef RTS_HAS_FFMPEG
#include "FFmpegVideo/FFmpegFile.h"
#ifndef __EMSCRIPTEN__
#include "MiniAudioMusicStream.h"
#endif

extern "C" {
#include <libavcodec/avcodec.h>
}
#endif

#if defined(__EMSCRIPTEN__)
extern "C" int GeneralsXFileResident(const char *name);
#endif

namespace GeneralsX
{
namespace Audio
{
namespace Miniaudio
{

// A sound whose bytes are still crossing the network must be skipped, not decoded: the archive
// read would hand the decoder zero-filled buffers and that silent decode gets cached forever.
// Skipping leaves no cache entry, the residency probe kicks the download, and the next trigger
// of the same sound plays for real.
static File *gxOpenAudioFile(const char *name, Int access = File::NONE)
{
#if defined(__EMSCRIPTEN__)
	if (!GeneralsXFileResident(name))
	{
#if defined(_DEBUG)
		fprintf(stderr, "AUDIO_SKIP %s\n", name);
#endif
		return NULL;
	}
#endif
	File *file = TheFileSystem->openFile(name, access);
	return file;
}

#ifdef _INTERNAL
//#pragma optimize("", off)
#endif

enum { INFINITE_LOOP_COUNT = 1000000 };

// Callback functions for miniaudio's virtual file system
static ma_result vfsFileOpen(ma_vfs *pVFS, const char *filename, ma_uint32 mode, ma_vfs_file *pFile);
static ma_result vfsFileClose(ma_vfs *pVFS, ma_vfs_file file);
static ma_result vfsFileInfo(ma_vfs *pVFS, ma_vfs_file file, ma_file_info *pInfo);
static ma_result vfsFileRead(ma_vfs *pVFS, ma_vfs_file file, void *pBuffer, size_t bytesToRead, size_t *pBytesRead);
static ma_result vfsFileTell(ma_vfs *pVFS, ma_vfs_file file, ma_int64 *pCursor);
static ma_result vfsFileSeek(ma_vfs *pVFS, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin);

//-------------------------------------------------------------------------------------------------
MiniAudioManager::MiniAudioManager() :
	m_playbackDeviceCount(0),
	m_selectedPlaybackDevice(PROVIDER_ERROR),
	m_selectedSpeakerType(0),
	m_lastSelectedPlaybackDevice(PROVIDER_ERROR),
	m_binkHandle(NULL),
	m_pref3DProvider(AsciiString::TheEmptyString),
	m_prefSpeaker(AsciiString::TheEmptyString)
{
}

//-------------------------------------------------------------------------------------------------
MiniAudioManager::~MiniAudioManager()
{
	DEBUG_ASSERTCRASH(m_binkHandle == NULL, ("Leaked a Bink handle. Chuybregts"));
	releaseHandleForBink();
	closeDevice();

	DEBUG_ASSERTCRASH(this == TheAudio, ("Umm...\n"));
	TheAudio = NULL;
}

//-------------------------------------------------------------------------------------------------
#if defined(_DEBUG) || defined(_INTERNAL)
AudioHandle MiniAudioManager::addAudioEvent(const AudioEventRTS *eventToAdd)
{
	ScopedFPUGuard fpuGuard;
	if (TheGlobalData->m_preloadReport) {
		if (!eventToAdd->getEventName().isEmpty()) {
			m_allEventsLoaded.insert(eventToAdd->getEventName());
		}
	}

	return AudioManager::addAudioEvent(eventToAdd);
}
#endif

#if defined(_DEBUG) || defined(_INTERNAL)
//-------------------------------------------------------------------------------------------------
void MiniAudioManager::audioDebugDisplay(DebugDisplayInterface *dd, void *, FILE *fp)
{
	std::list<PlayingAudio *>::iterator it;

	Coord3D lookPos;
	TheTacticalView->getPosition(&lookPos);
	lookPos.z = TheTerrainLogic->getGroundHeight(lookPos.x, lookPos.y);
	const Coord3D *mikePos = TheAudio->getListenerPosition();
	Coord3D distanceVector = TheTacticalView->get3DCameraPosition();
	distanceVector.sub(mikePos);

	if (dd)
	{
		dd->printf("MiniAudio version: %s    ", ma_version_string());
		dd->printf("Sound: %s    ", (isOn(AudioAffect_Sound) ? "Yes" : "No"));
		dd->printf("3DSound: %s    ", (isOn(AudioAffect_Sound3D) ? "Yes" : "No"));
		dd->printf("Speech: %s    ", (isOn(AudioAffect_Speech) ? "Yes" : "No"));
		dd->printf("Music: %s\n", (isOn(AudioAffect_Music) ? "Yes" : "No"));
		dd->printf("Channels Available: ");
		dd->printf("%d Sounds    ", m_sound->getAvailableSamples());
		dd->printf("Volume: ");
		dd->printf("Sound: %d    ", REAL_TO_INT(m_soundVolume * 100.0f));
		dd->printf("3DSound: %d    ", REAL_TO_INT(m_sound3DVolume * 100.0f));
		dd->printf("Speech: %d    ", REAL_TO_INT(m_speechVolume * 100.0f));
		dd->printf("Music: %d\n", REAL_TO_INT(m_musicVolume * 100.0f));
		dd->printf("Current 3D Provider: %s    ", TheAudio->getProviderName(getSelectedProvider()).str());
		dd->printf("Current Speaker Type: %s\n", TheAudio->translateUnsignedIntToSpeakerType(TheAudio->getSpeakerType()).str());
		dd->printf("Looking at: (%d,%d,%d) -- Microphone at: (%d,%d,%d)\n",
			(Int)lookPos.x, (Int)lookPos.y, (Int)lookPos.z, (Int)mikePos->x, (Int)mikePos->y, (Int)mikePos->z);
		dd->printf("Camera distance from microphone: %d -- Zoom Volume: %d%%\n",
			(Int)distanceVector.length(), (Int)(TheAudio->getZoomVolume() * 100.0f));
		dd->printf("-----------------------------------------------------------\n");
		dd->printf("Playing Audio:\n");

		int i = 0;
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			PlayingAudio *playing = *it;
			if (!playing || !playing->m_audioEventRTS) continue;
			AsciiString fn = playing->m_audioEventRTS->getFilename();
			fn = fn.reverseFind('\\') + 1;
			Real volume = 100.0f * getEffectiveVolume(playing->m_audioEventRTS);
			dd->printf("%2d: %-20s - (%s) Volume: %d\n", i++,
				playing->m_audioEventRTS->getEventName().str(), fn.str(), REAL_TO_INT(volume));
		}
	}

	if (fp)
	{
		fprintf(fp, "MiniAudio version: %s\n", ma_version_string());
	}
}
#endif

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::init()
{
	ScopedFPUGuard fpuGuard;
	AudioManager::init();
#ifdef INTENSE_DEBUG
	return;
#endif
	openDevice();
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::postProcessLoad()
{
	AudioManager::postProcessLoad();
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::reset()
{
#if defined(_DEBUG) || defined(_INTERNAL)
	dumpAllAssetsUsed();
	m_allEventsLoaded.clear();
#endif

	AudioManager::reset();
	stopAllAudioImmediately();
	// GeneralsX @bugfix coolswood 18/07/2026 Restart sound groups in reset() to fix silent audio after loadGame.
	// stopAllAudioImmediately() releases individual PlayingAudio entries but does not touch the four
	// ma_sound_group nodes. pauseAudio() and stopAudio() used to stop these groups (e.g. via the ESC
	// menu used to pick "Load"), so every new sound stayed silent after loadGame() until the game was
	// paused and resumed again. They now pause or stop only the playing sounds and leave the groups
	// running; resumeAudio() still starts the groups, so this call keeps audio working after a save
	// load even if a group was stopped some other way. Guarded by the per-type *On flags: if the
	// device never opened (openDevice bailed out), the groups were never ma_sound_group_init'd, so
	// touching them would be unsafe.
	if (m_soundOn || m_sound3DOn || m_speechOn || m_musicOn) {
		resumeAudio(AudioAffect_All);
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::update()
{
	PROFILER_SECTION_NAME("MiniAudioManager::update");
	ScopedFPUGuard fpuGuard;

	AudioManager::update();
#if defined(__EMSCRIPTEN__)
	// GeneralsX @bugfix Codex 06/08/2026 No job threads in the browser: drain decode jobs on the main thread.
	// GeneralsX @performance Mr. Meeseeks 25/12/2026 Cap per-frame job draining to prevent combat frame spikes.
	constexpr int kMaxBrowserAudioJobsPerFrame = 4;
	int jobsProcessed = 0;
	while (jobsProcessed < kMaxBrowserAudioJobsPerFrame &&
		ma_resource_manager_process_next_job(&m_resourceManager) == MA_SUCCESS)
	{
		++jobsProcessed;
	}
#endif
	setDeviceListenerPosition();
	processRequestList();
	processPlayingList();
	processFadingList();
	processStoppedList();
}

//-------------------------------------------------------------------------------------------------
// GeneralsX @bugfix elmeriniemela 17/10/2026 Match playing sounds and pending play requests to the audio
// types in 'which', so that pauseAudio(), resumeAudio() and stopAudio() only affect those types.
static Bool isEventAffectedBy(AudioEventRTS *event, Bool positional, AudioAffect which)
{
	if (!event || !event->getAudioEventInfo())
		return FALSE;

	switch (event->getAudioEventInfo()->m_soundType)
	{
	case AT_Music:     return BitIsSet(which, AudioAffect_Music);
	case AT_Streaming: return BitIsSet(which, AudioAffect_Speech);
	default:
		if (positional)
			return BitIsSet(which, AudioAffect_Sound3D);
		return BitIsSet(which, AudioAffect_Sound);
	}
}

static Bool isAffectedBy(PlayingAudio *playing, AudioAffect which)
{
	if (!playing || !playing->m_audioEventRTS)
		return FALSE;
	return isEventAffectedBy(playing->m_audioEventRTS.Peek(), playing->m_type == PAT_3DSample, which);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::stopAudio(AudioAffect which)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// GeneralsX @bugfix elmeriniemela 17/10/2026 Like the Miles backend, stop the sounds that are playing now.
	// Stopping the whole sound group would also silence every sound started later.
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if (isAffectedBy(*it, which))
			(*it)->m_requestStop = true;
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::pauseAudio(AudioAffect which)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// GeneralsX @bugfix elmeriniemela 17/10/2026 Like the Miles backend, pause only the sounds that are playing
	// now. Sounds started while the game is paused (for example the buttons of the pause menu) still play.
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (!isAffectedBy(playing, which) || !playing->m_sound || playing->m_paused)
			continue;
		if (ma_sound_is_playing(playing->m_sound)) {
			ma_sound_stop(playing->m_sound);
			playing->m_paused = true;
		}
	}

	// GeneralsX @bugfix elmeriniemela 17/10/2026 Get rid of PLAY audio requests of the paused types only.
	// Requests of other types (for example speech queued in the same frame as SUSPEND_BACKGROUND_SOUNDS)
	// must still reach processRequestList().
	for (auto ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ) {
		AudioRequest *req = (*ait);
		if (req && req->m_request == AR_Play && req->m_pendingEvent
			&& isEventAffectedBy(req->m_pendingEvent.Peek(), req->m_pendingEvent->isPositionalAudio(), which)) {
			deleteInstance(req);
			ait = m_audioRequests.erase(ait);
		}
		else {
			++ait;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::resumeAudio(AudioAffect which)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// GeneralsX @bugfix elmeriniemela 17/10/2026 Restart the sounds that pauseAudio() paused.
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (!isAffectedBy(playing, which) || !playing->m_sound || !playing->m_paused)
			continue;
		ma_sound_start(playing->m_sound);
		playing->m_paused = false;
	}

	if (BitIsSet(which, AudioAffect_Sound))
		ma_sound_group_start(&m_soundGroup);
	if (BitIsSet(which, AudioAffect_Sound3D))
		ma_sound_group_start(&m_sound3DGroup);
	if (BitIsSet(which, AudioAffect_Speech))
		ma_sound_group_start(&m_speechGroup);
	if (BitIsSet(which, AudioAffect_Music))
		ma_sound_group_start(&m_musicGroup);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::pauseAmbient(Bool shouldPause)
{
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::stopAllAmbientsBy(Object *obj)
{
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::stopAllAmbientsBy(Drawable *draw)
{
}

#ifdef RTS_HAS_FFMPEG
static std::string normalizeAudioCacheKey(const char *filename)
{
	std::string key;
	if (!filename)
	{
		return key;
	}
	const size_t len = std::strlen(filename);
	key.reserve(len);
	for (size_t i = 0; i < len; ++i)
	{
		key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(filename[i]))));
	}
	return key;
}

// The decoder takes ownership of the file and closes it on all paths.
// GeneralsX @performance Mr. Meeseeks 24/12/2026 Decode into a single pre-sized PCM buffer for zero-copy LRU caching
static std::shared_ptr<CachedPcmSample> decodePcmSample(File *file, const char *filename)
{
	FFmpegFile ffmpegFile;
	if (!ffmpegFile.open(file)) {
		DEBUG_LOG(("MiniAudio: Failed to open FFmpeg file: %s\n", filename));
		return nullptr;
	}

	auto sample = std::make_shared<CachedPcmSample>();
	std::vector<uint8_t> &pcmData = sample->pcmData;
	int sampleRate = 0;
	int channels = 0;
	int bytesPerSample = 0;

	auto onFrame = [&](AVFrame *frame, int stream_idx, int stream_type, void *user_data) {
		if (stream_type != AVMEDIA_TYPE_AUDIO) return;

		sampleRate = frame->sample_rate;
		channels = frame->ch_layout.nb_channels;
		bytesPerSample = av_get_bytes_per_sample(static_cast<AVSampleFormat>(frame->format));

		const int frameSize = av_samples_get_buffer_size(NULL, channels, frame->nb_samples,
			static_cast<AVSampleFormat>(frame->format), 1);
		if (frameSize <= 0) return;

		const size_t prevSize = pcmData.size();
		pcmData.resize(prevSize + static_cast<size_t>(frameSize));
		uint8_t *dst = pcmData.data() + prevSize;

		if (av_sample_fmt_is_planar(static_cast<AVSampleFormat>(frame->format))) {
			if (bytesPerSample == 2) {
				int16_t *dst16 = reinterpret_cast<int16_t *>(dst);
				for (int s = 0; s < frame->nb_samples; ++s) {
					for (int c = 0; c < channels; ++c) {
						dst16[s * channels + c] = reinterpret_cast<const int16_t *>(frame->data[c])[s];
					}
				}
			} else if (bytesPerSample == 4) {
				uint32_t *dst32 = reinterpret_cast<uint32_t *>(dst);
				for (int s = 0; s < frame->nb_samples; ++s) {
					for (int c = 0; c < channels; ++c) {
						dst32[s * channels + c] = reinterpret_cast<const uint32_t *>(frame->data[c])[s];
					}
				}
			} else {
				for (int s = 0; s < frame->nb_samples; ++s) {
					for (int c = 0; c < channels; ++c) {
						std::memcpy(dst, frame->data[c] + s * bytesPerSample, static_cast<size_t>(bytesPerSample));
						dst += bytesPerSample;
					}
				}
			}
		} else {
			std::memcpy(dst, frame->data[0], static_cast<size_t>(frameSize));
		}
	};

	ffmpegFile.setFrameCallback(onFrame);
	ffmpegFile.setUserData(NULL);

	while (ffmpegFile.decodePacket()) {}

	ffmpegFile.close();

	if (pcmData.empty() || sampleRate == 0 || bytesPerSample == 0 || channels <= 0) {
		DEBUG_LOG(("MiniAudio: No audio data decoded from: %s\n", filename));
		return nullptr;
	}

	// Map FFmpeg bytes-per-sample to miniaudio format
	ma_format maFmt = ma_format_unknown;
	if (bytesPerSample == 1) maFmt = ma_format_u8;
	else if (bytesPerSample == 2) maFmt = ma_format_s16;
	else if (bytesPerSample == 4) maFmt = ma_format_f32;

	if (maFmt == ma_format_unknown) {
		DEBUG_LOG(("MiniAudio: Unsupported format (%d bps) for: %s\n", bytesPerSample, filename));
		return nullptr;
	}

	const ma_uint32 bytesPerFrame = ma_get_bytes_per_frame(maFmt, static_cast<ma_uint32>(channels));
	if (bytesPerFrame == 0) {
		return nullptr;
	}
	sample->format = maFmt;
	sample->channels = static_cast<ma_uint32>(channels);
	sample->sampleRate = static_cast<ma_uint32>(sampleRate);
	sample->frameCount = static_cast<ma_uint64>(pcmData.size() / bytesPerFrame);
	return sample;
}

ma_audio_buffer *MiniAudioManager::acquireAudioBuffer(
	const AsciiString &fileToPlay,
	Bool allowCache,
	std::shared_ptr<CachedPcmSample> &outSample)
{
	outSample.reset();
	if (fileToPlay.isEmpty()) {
		return nullptr;
	}

	const std::string key = allowCache ? normalizeAudioCacheKey(fileToPlay.str()) : std::string();
	if (allowCache) {
		auto it = m_pcmCacheMap.find(key);
		if (it != m_pcmCacheMap.end()) {
			m_pcmCacheLru.splice(m_pcmCacheLru.begin(), m_pcmCacheLru, it->second);
			outSample = it->second->second;
			GeneralsX::Diagnostics::PerfStats::incAudioCacheHit();
		}
	}

	if (!outSample) {
		GeneralsX::Diagnostics::PerfStats::incAudioDecode();
		File *file = gxOpenAudioFile(fileToPlay.str(), File::NONE);
		if (!file) {
			DEBUG_LOG(("MiniAudio: Failed to open file: %s\n", fileToPlay.str()));
			return nullptr;
		}
		std::shared_ptr<CachedPcmSample> decoded = decodePcmSample(file, fileToPlay.str());
		if (!decoded) {
			return nullptr;
		}
		if (allowCache && decoded->pcmData.size() <= kMaxCacheableSampleBytes) {
			m_pcmCacheLru.emplace_front(key, decoded);
			m_pcmCacheMap[key] = m_pcmCacheLru.begin();
			m_pcmCacheBytes += decoded->pcmData.size();
			while (m_pcmCacheBytes > kMaxPcmCacheBytes && m_pcmCacheLru.size() > 1u) {
				auto backIt = std::prev(m_pcmCacheLru.end());
				m_pcmCacheBytes -= backIt->second->pcmData.size();
				m_pcmCacheMap.erase(backIt->first);
				m_pcmCacheLru.pop_back();
			}
		}
		outSample = std::move(decoded);
	}

	ma_audio_buffer *audioBuffer = (ma_audio_buffer *)malloc(sizeof(ma_audio_buffer));
	if (!audioBuffer) {
		outSample.reset();
		return nullptr;
	}
	// Zero-copy: outSample->pcmData stays alive via PlayingAudio::m_cachedPcm until after uninit.
	ma_audio_buffer_config abConfig = ma_audio_buffer_config_init(
		outSample->format,
		outSample->channels,
		outSample->frameCount,
		outSample->pcmData.data(),
		NULL);

	ma_result result = ma_audio_buffer_init(&abConfig, audioBuffer);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to create audio buffer: %d for '%s'\n", result, fileToPlay.str()));
		free(audioBuffer);
		outSample.reset();
		return nullptr;
	}
	audioBuffer->ref.sampleRate = outSample->sampleRate;
	return audioBuffer;
}

void MiniAudioManager::clearPcmCache(void)
{
	m_pcmCacheMap.clear();
	m_pcmCacheLru.clear();
	m_pcmCacheBytes = 0u;
}
#endif

//-------------------------------------------------------------------------------------------------
// GeneralsX @bugfix khiziresmars 20/12/2026 File for the portion (attack, sound, decay) an event plays next, as the OpenAL and Miles caches pick it.
static AsciiString getPortionFilename(AudioEventRTS *event)
{
	switch (event->getNextPlayPortion())
	{
	case PP_Attack:
		return event->getAttackFilename();
	case PP_Decay:
		return event->getDecayFilename();
	case PP_Done:
		return AsciiString::TheEmptyString;
	default:
		return event->getFilename();
	}
}

void MiniAudioManager::playAudioEvent(AudioRequest *req)
{
	PROFILER_SECTION_NAME("MiniAudioManager::playAudioEvent");
	AudioEventRTS *event = req->m_pendingEvent.Peek();
	if (!event) {
		return;
	}

	const AudioEventInfo *info = event->getAudioEventInfo();
	if (!info) {
		return;
	}

	AsciiString fileToPlay = event->getFilename();
	// GeneralsX @bugfix khiziresmars 20/12/2026 Sound effects start with their attack portion when they have one;
	// otherwise advance to PP_Sound so completion does not replay the main sample.
	if (info->m_soundType == AT_SoundEffect && event->getNextPlayPortion() == PP_Attack) {
		if (!event->getAttackFilename().isEmpty()) {
			fileToPlay = event->getAttackFilename();
		} else {
			event->setNextPlayPortion(PP_Sound);
		}
	}
	DEBUG_LOG(("MINIAUDIO: playAudioEvent '%s' type=%d file='%s'\n",
		event->getEventName().str(), info->m_soundType, fileToPlay.str()));

	std::list<PlayingAudio *>::iterator it;

	AudioHandle handleToKill = event->getHandleToKill();
	PlayingAudio *audio = allocatePlayingAudio();
	audio->m_audioEventRTS = req->m_pendingEvent;

	// Kill existing sound if handleToKill is set
	if (handleToKill) {
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			PlayingAudio *playing = (*it);
			if (!playing) continue;
			if (playing->m_audioEventRTS && playing->m_audioEventRTS->getPlayingHandle() == handleToKill)
			{
				releasePlayingAudio(playing);
				m_playingSounds.erase(it);
				break;
			}
		}
	}

	ma_sound_group *groupToUse = NULL;
	ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH;
	switch (info->m_soundType)
	{
	case AT_Music:
		groupToUse = &m_musicGroup;
#ifndef RTS_HAS_FFMPEG
		flags |= MA_SOUND_FLAG_STREAM;
#endif
		break;
	case AT_Streaming:
		groupToUse = &m_speechGroup;
#ifndef RTS_HAS_FFMPEG
		flags |= MA_SOUND_FLAG_STREAM;
#endif
		break;
	case AT_SoundEffect:
		if (event->isPositionalAudio()) {
			groupToUse = &m_sound3DGroup;
			flags = 0; // Allow spatialization for 3D
		}
		else {
			groupToUse = &m_soundGroup;
		}
		break;
	}

#ifdef RTS_HAS_FFMPEG
	ma_data_source *source = nullptr;
#ifndef __EMSCRIPTEN__
	// GeneralsX @bugfix Codex 24/11/2026 Keep soundtrack decoding off the game thread.
	if (info->m_soundType == AT_Music) {
		File *file = gxOpenAudioFile(fileToPlay.str(), File::INDEPENDENT_STREAM);
		if (!file) {
			DEBUG_LOG(("MiniAudio: Failed to open file: %s\n", fileToPlay.str()));
			releasePlayingAudio(audio);
			return;
		}
		audio->m_musicStream = NEW MiniAudioMusicStream();
		source = audio->m_musicStream->open(file) ? audio->m_musicStream->source() : nullptr;
	} else
#endif
	{
		const Bool allowCache = (info->m_soundType == AT_SoundEffect || info->m_soundType == AT_Streaming);
		audio->m_audioBuffer = acquireAudioBuffer(fileToPlay, allowCache, audio->m_cachedPcm);
		source = audio->m_audioBuffer;
	}
	if (!source) {
		DEBUG_LOG(("MiniAudio: Failed to decode '%s'\n", fileToPlay.str()));
		releasePlayingAudio(audio);
		return;
	}

	ma_sound *sound = (ma_sound *)malloc(sizeof(ma_sound));
	ma_result result = ma_sound_init_from_data_source(&m_engine, source, flags, groupToUse, sound);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to init sound: %d for '%s'\n", result, fileToPlay.str()));
		free(sound);
		releasePlayingAudio(audio);
		return;
	}

	audio->m_sound = sound;
	audio->m_loadedFile = fileToPlay;
#else
	ma_sound *sound = (ma_sound *)malloc(sizeof(ma_sound));
	ma_result result = ma_sound_init_from_file(&m_engine, fileToPlay.str(), flags, groupToUse, NULL, sound);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to decode audio: %d for '%s'\n", result, fileToPlay.str()));
		free(sound);
		releasePlayingAudio(audio);
		return;
	}

	audio->m_sound = sound;
	audio->m_audioBuffer = NULL;
#endif

	switch (info->m_soundType)
	{
	case AT_Music:
	case AT_Streaming:
	{
		if ((info->m_soundType == AT_Streaming) && event->getUninterruptible()) {
			stopAllSpeech();
		}
		audio->m_type = PAT_Stream;
		if ((info->m_soundType == AT_Streaming) && event->getUninterruptible()) {
			setDisallowSpeech(TRUE);
		}
		// GeneralsX @bugfix elmeriniemela 17/10/2026 Like the Miles backend (INFINITE_LOOP_COUNT), music
		// tracks repeat until they are stopped.
		if (info->m_soundType == AT_Music) {
			ma_sound_set_looping(sound, MA_TRUE);
		}
		break;
	}

	case AT_SoundEffect:
	{
		if (event->isPositionalAudio()) {
			audio->m_type = PAT_3DSample;
			if (event->getAudioEventInfo()->m_type & ST_GLOBAL) {
				ma_sound_set_min_distance(sound, TheAudio->getAudioSettings()->m_globalMinRange);
				ma_sound_set_max_distance(sound, TheAudio->getAudioSettings()->m_globalMaxRange);
			}
			else {
				ma_sound_set_min_distance(sound, event->getAudioEventInfo()->m_minDistance);
				ma_sound_set_max_distance(sound, event->getAudioEventInfo()->m_maxDistance);
			}
			const Coord3D *pos = event->getCurrentPosition();
			if (pos) {
				ma_sound_set_position(sound, pos->x, pos->y, pos->z);
			}

		}
		else {
			audio->m_type = PAT_Sample;

		}
		break;
	}
	}

	// GeneralsX @bugfix Mr. Meeseeks 19/06/2026 - Initialize volume using adjustPlayingVolume
	adjustPlayingVolume(audio);

	result = ma_sound_start(sound);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to start sound: %d for '%s'\n", result, fileToPlay.str()));
		releasePlayingAudio(audio);
		return;
	}

	m_playingSounds.push_back(audio);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::stopAudioEvent(AudioHandle handle)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	std::list<PlayingAudio *>::iterator it;

	// Handle special music stop commands
	if (handle == AHSV_StopTheMusic || handle == AHSV_StopTheMusicFade) {
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			PlayingAudio *audio = (*it);
			if (!audio || !audio->m_audioEventRTS) continue;

			const AudioEventInfo *stopInfo = audio->m_audioEventRTS->getAudioEventInfo();
			if (stopInfo && stopInfo->m_soundType == AT_Music)
			{
				if (handle == AHSV_StopTheMusicFade)
					m_fadingAudio.push_back(audio);
				else
					releasePlayingAudio(audio);
				m_playingSounds.erase(it);
				break;
			}
		}
	}

	// Find and mark every playing audio entry for the handle for stopping
	// GeneralsX @bugfix fbraz3 22/12/2026 Do not stop at the first match so a loop replacement coexisting for one frame is also stopped.
	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *audio = (*it);
		if (!audio || !audio->m_audioEventRTS) continue;
		if (audio->m_audioEventRTS->getPlayingHandle() == handle) {
			audio->m_requestStop = true;
		}
	}

	// GeneralsX @bugfix fbraz3 22/12/2026 Cancel any queued delayed loop continuation for the stopped handle.
	for (auto ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ) {
		AudioRequest *req = (*ait);
		if (req && req->m_isLoopContinuation && req->m_pendingEvent &&
			req->m_pendingEvent->getPlayingHandle() == handle) {
			deleteInstance(req);
			ait = m_audioRequests.erase(ait);
			continue;
		}
		++ait;
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::killAudioEventImmediately(AudioHandle audioEvent)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// First look for it in the request list.
	std::list<AudioRequest *>::iterator ait;
	for (ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ait++)
	{
		AudioRequest *req = (*ait);
		// GeneralsX @bugfix fbraz3 22/12/2026 Match queued continuations by m_pendingEvent's playing handle as well.
		if (req && req->m_request == AR_Play &&
			(req->m_handleToInteractOn == audioEvent ||
			 (req->m_isLoopContinuation && req->m_pendingEvent && req->m_pendingEvent->getPlayingHandle() == audioEvent)))
		{
			deleteInstance(req);
			ait = m_audioRequests.erase(ait);
			return;
		}
	}

	std::list<PlayingAudio *>::iterator it;
	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); it++)
	{
		PlayingAudio *audio = (*it);
		if (!audio) continue;
		if (audio->m_audioEventRTS && audio->m_audioEventRTS->getPlayingHandle() == audioEvent)
		{
			releasePlayingAudio(audio);
			m_playingSounds.erase(it);
			return;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::pauseAudioEvent(AudioHandle handle)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// TODO: implement individual sound pause
}

//-------------------------------------------------------------------------------------------------
PlayingAudio *MiniAudioManager::allocatePlayingAudio(void)
{
	PlayingAudio *aud = NEW PlayingAudio;
	return aud;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::releaseMiniAudioHandles(PlayingAudio *release)
{
	// Uninit sound BEFORE audio buffer — sound holds reference to buffer
	if (release->m_sound) {
		ma_sound_uninit(release->m_sound);
		free(release->m_sound);
		release->m_sound = NULL;
	}
	if (release->m_audioBuffer) {
		ma_audio_buffer_uninit(release->m_audioBuffer);
		free(release->m_audioBuffer);
		release->m_audioBuffer = NULL;
	}
	// Release cached PCM shared_ptr AFTER ma_sound and ma_audio_buffer uninit.
	release->m_cachedPcm.reset();
#if defined(RTS_HAS_FFMPEG) && !defined(__EMSCRIPTEN__)
	// The mixer has detached. Let any in-flight file read finish off the game thread.
	if (release->m_musicStream) {
		release->m_musicStream->stop();
		m_retiringMusic.push_back(release->m_musicStream);
		release->m_musicStream = nullptr;
	}
#endif
	release->m_type = PAT_INVALID;
	release->m_loadedFile.clear();
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::releasePlayingAudio(PlayingAudio *release)
{
	if (!release) return;

	const AudioEventInfo *releaseInfo = release->m_audioEventRTS
		? release->m_audioEventRTS->getAudioEventInfo() : nullptr;

	// GeneralsX @bugfix elmeriniemela 17/10/2026 Allow speech again once the uninterruptible speech that
	// disallowed it is released. notifyOfAudioCompletion() is never called for finished sounds in this backend.
	if (releaseInfo && releaseInfo->m_soundType == AT_Streaming && getDisallowSpeech()
		&& release->m_audioEventRTS->getUninterruptible())
		setDisallowSpeech(FALSE);

	if (releaseInfo && releaseInfo->m_soundType == AT_SoundEffect && release->m_sound) {
		if (release->m_type == PAT_Sample) {

		}
		else if (release->m_type == PAT_3DSample) {

		}
		// PAT_Stream and PAT_INVALID don't notify
	}

	releaseMiniAudioHandles(release);
	delete release;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::stopAllAudioImmediately(void)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ) {
		playing = *it;
		it = m_playingSounds.erase(it); // advance before release
		if (playing) releasePlayingAudio(playing);
	}

	for (it = m_fadingAudio.begin(); it != m_fadingAudio.end(); ) {
		playing = *it;
		it = m_fadingAudio.erase(it);
		if (playing) releasePlayingAudio(playing);
	}

	for (it = m_stoppedAudio.begin(); it != m_stoppedAudio.end(); ) {
		playing = *it;
		it = m_stoppedAudio.erase(it);
		if (playing) releasePlayingAudio(playing);
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::freeAllMiniAudioHandles(void)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	ma_engine_stop(&m_engine);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::adjustPlayingVolume(PlayingAudio *audio)
{
	if (!audio || !audio->m_audioEventRTS || !audio->m_sound) return;

	Real desiredVolume = audio->m_audioEventRTS->getVolume() * audio->m_audioEventRTS->getVolumeShift();
	if (audio->m_type == PAT_Sample) {
		ma_sound_set_volume(audio->m_sound, m_soundVolume * desiredVolume);
	}
	else if (audio->m_type == PAT_3DSample) {
		ma_sound_set_volume(audio->m_sound, m_sound3DVolume * desiredVolume);
	}
	else if (audio->m_type == PAT_Stream) {
		const AudioEventInfo *info = audio->m_audioEventRTS->getAudioEventInfo();
		if (info && info->m_soundType == AT_Music)
			ma_sound_set_volume(audio->m_sound, m_musicVolume * desiredVolume);
		else
			ma_sound_set_volume(audio->m_sound, m_speechVolume * desiredVolume);
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::stopAllSpeech(void)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	std::list<PlayingAudio *>::iterator it;
	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ) {
		PlayingAudio *playing = (*it);
		if (!playing) { ++it; continue; }

		if (playing->m_audioEventRTS && playing->m_audioEventRTS->getAudioEventInfo() &&
			playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Streaming) {
			it = m_playingSounds.erase(it);
			releasePlayingAudio(playing);
		}
		else {
			++it;
		}
	}
}

//-------------------------------------------------------------------------------------------------
AsciiString MiniAudioManager::nextMusicTrack(void)
{
	AsciiString trackName;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getAudioEventInfo() &&
			playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
			trackName = playing->m_audioEventRTS->getEventName();
		}
	}
	TheAudio->removeAudioEvent(AHSV_StopTheMusic);
	trackName = nextTrackName(trackName);
	AudioEventRTS newTrack(trackName);
	TheAudio->addAudioEvent(&newTrack);
	return trackName;
}

//-------------------------------------------------------------------------------------------------
AsciiString MiniAudioManager::prevMusicTrack(void)
{
	AsciiString trackName;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getAudioEventInfo() &&
			playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
			trackName = playing->m_audioEventRTS->getEventName();
		}
	}
	TheAudio->removeAudioEvent(AHSV_StopTheMusic);
	trackName = prevTrackName(trackName);
	AudioEventRTS newTrack(trackName);
	TheAudio->addAudioEvent(&newTrack);
	return trackName;
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isMusicPlaying(void) const
{
	// GeneralsX @bugfix elmeriniemela 17/10/2026 The music group stays started when music is paused or
	// stopped, so check for a music track that is actually playing.
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (!playing || !playing->m_sound || playing->m_paused || playing->m_requestStop)
			continue;
		const AudioEventInfo *info = playing->m_audioEventRTS ? playing->m_audioEventRTS->getAudioEventInfo() : nullptr;
		if (info && info->m_soundType == AT_Music && ma_sound_is_playing(playing->m_sound))
			return TRUE;
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::hasMusicTrackCompleted(const AsciiString &trackName, Int numberOfTimes) const
{
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
AsciiString MiniAudioManager::getMusicTrackName(void) const
{
	for (auto ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ++ait) {
		if ((*ait)->m_request != AR_Play || !(*ait)->m_pendingEvent) continue;
		if ((*ait)->m_pendingEvent->getAudioEventInfo()->m_soundType == AT_Music)
			return (*ait)->m_pendingEvent->getEventName();
	}
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getAudioEventInfo() &&
			playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
			return playing->m_audioEventRTS->getEventName();
		}
	}
	return AsciiString::TheEmptyString;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::openDevice(void)
{
	if (!TheGlobalData->m_audioOn) {
		return;
	}

	ma_result result;
	ma_resource_manager_config resourceManagerConfig;
	ma_context_config contextConfig;
	ma_engine_config engineConfig;
	static ma_vfs_callbacks vfs = {};
	vfs.onOpen = vfsFileOpen;
	vfs.onClose = vfsFileClose;
	vfs.onInfo = vfsFileInfo;
	vfs.onRead = vfsFileRead;
	vfs.onTell = vfsFileTell;
	vfs.onSeek = vfsFileSeek;

	resourceManagerConfig = ma_resource_manager_config_init();
	resourceManagerConfig.pVFS = (ma_vfs *)&vfs;
#if defined(__EMSCRIPTEN__)
	resourceManagerConfig.jobThreadCount = 0;
	resourceManagerConfig.flags |= MA_RESOURCE_MANAGER_FLAG_NO_THREADING | MA_RESOURCE_MANAGER_FLAG_NON_BLOCKING;
#endif
	result = ma_resource_manager_init(&resourceManagerConfig, &m_resourceManager);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to initialize resource manager: %d\n", result));
		setOn(false, AudioAffect_All);
		return;
	}

	result = ma_log_init(NULL, &m_log);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to initialize log: %d\n", result));
		setOn(false, AudioAffect_All);
		return;
	}

	auto on_log = [](void *pUserData, ma_uint32 logLevel, const char *message) {
		DEBUG_LOG(("miniaudio [%s]: %s", ma_log_level_to_string(logLevel), message));
	};
	ma_log_register_callback(&m_log, ma_log_callback_init(on_log, NULL));

	contextConfig = ma_context_config_init();
	contextConfig.pLog = &m_log;

	result = ma_context_init(NULL, 0, &contextConfig, &m_context);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to initialize context: %d\n", result));
		setOn(false, AudioAffect_All);
		return;
	}

	result = ma_context_get_devices(&m_context, &m_playbackDevices, &m_playbackDeviceCount, NULL, NULL);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to enumerate devices: %d\n", result));
		ma_context_uninit(&m_context);
		setOn(false, AudioAffect_All);
		return;
	}

	engineConfig = ma_engine_config_init();
	engineConfig.pResourceManager = &m_resourceManager;

	result = ma_engine_init(&engineConfig, &m_engine);
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to initialize engine: %d\n", result));
		setOn(false, AudioAffect_All);
		return;
	}

	ma_sound_group_init(&m_engine, 0, NULL, &m_musicGroup);
	ma_sound_group_init(&m_engine, 0, NULL, &m_soundGroup);
	ma_sound_group_init(&m_engine, 0, NULL, &m_sound3DGroup);
	ma_sound_group_init(&m_engine, 0, NULL, &m_speechGroup);

	fprintf(stderr, "AUDIO: MiniAudio backend loaded - version %s, device: %s, playback devices: %d\n",
		ma_version_string(),
		m_playbackDeviceCount > 0 ? m_playbackDevices[0].name : "default",
		m_playbackDeviceCount);

	TheAudio->refreshCachedVariables();
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::closeDevice(void)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// Stop all audio first to prevent use-after-free in audio callbacks
	stopAllAudioImmediately();
#if defined(RTS_HAS_FFMPEG) && !defined(__EMSCRIPTEN__)
	for (auto *stream : m_retiringMusic) delete stream;
	m_retiringMusic.clear();
#endif
#ifdef RTS_HAS_FFMPEG
	clearPcmCache();
#endif

	ma_sound_group_uninit(&m_speechGroup);
	ma_sound_group_uninit(&m_sound3DGroup);
	ma_sound_group_uninit(&m_soundGroup);
	ma_sound_group_uninit(&m_musicGroup);
	ma_engine_uninit(&m_engine);
	ma_resource_manager_uninit(&m_resourceManager);
	ma_context_uninit(&m_context);
	ma_log_uninit(&m_log);
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isCurrentlyPlaying(AudioHandle handle)
{
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getPlayingHandle() == handle)
			return true;
	}
	for (auto ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ++ait) {
		AudioRequest *req = *ait;
		if (req && req->m_pendingEvent && req->m_pendingEvent->getPlayingHandle() == handle)
			return true;
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::notifyOfAudioCompletion(UnsignedInt audioCompleted, UnsignedInt flags)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	PlayingAudio *playing = findPlayingAudioFrom(audioCompleted, flags);
	if (!playing) return;
	// GeneralsX @bugfix khiziresmars 20/12/2026 Shared with processPlayingList, which detects finished sounds itself.
	handleSoundCompletion(playing);
}

//-------------------------------------------------------------------------------------------------
// GeneralsX @bugfix khiziresmars 20/12/2026 Port of the OpenAL/Miles completion logic: start the next loop of an AC_LOOP event, or the next
// attack/sound/decay portion. Returns TRUE when the sound is playing again and must stay in the playing list.
Bool MiniAudioManager::handleSoundCompletion(PlayingAudio *playing)
{
	if (!playing || !playing->m_audioEventRTS) return FALSE;
	const AudioEventInfo *info = playing->m_audioEventRTS->getAudioEventInfo();
	if (!info) return FALSE;

	if (getDisallowSpeech() && info->m_soundType == AT_Streaming && playing->m_audioEventRTS->getUninterruptible())
		setDisallowSpeech(FALSE);

	if (playing->m_type != PAT_Sample && playing->m_type != PAT_3DSample) return FALSE;

	if (info->m_control & AC_LOOP) {
		if (playing->m_audioEventRTS->getNextPlayPortion() == PP_Attack) {
			// GeneralsX @bugfix fbraz3 22/12/2026 Play the already-selected main portion after attack before consuming a loop count.
			playing->m_audioEventRTS->setNextPlayPortion(PP_Sound);
			return playCurrentPortion(playing);
		}
		if (playing->m_audioEventRTS->getNextPlayPortion() == PP_Sound) {
			playing->m_audioEventRTS->decreaseLoopCount();
			if (startNextLoop(playing)) return TRUE;
		}
	}

	playing->m_audioEventRTS->advanceNextPlayPortion();
	if (playing->m_audioEventRTS->getNextPlayPortion() != PP_Done) {
		return playCurrentPortion(playing);
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
PlayingAudio *MiniAudioManager::findPlayingAudioFrom(UnsignedInt audioCompleted, UnsignedInt flags)
{
	ma_sound *sound = (ma_sound *)audioCompleted;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_sound == sound)
			return playing;
	}
	return NULL;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getProviderCount(void) const
{
	return m_playbackDeviceCount;
}

//-------------------------------------------------------------------------------------------------
AsciiString MiniAudioManager::getProviderName(UnsignedInt providerNum) const
{
	if (isOn(AudioAffect_Sound3D) && providerNum < m_playbackDeviceCount)
		return m_playbackDevices[providerNum].name;
	return AsciiString::TheEmptyString;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getProviderIndex(AsciiString providerName) const
{
	for (UnsignedInt i = 0; i < m_playbackDeviceCount; ++i) {
		if (providerName == m_playbackDevices[i].name)
			return i;
	}
	return PROVIDER_ERROR;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::selectProvider(UnsignedInt providerNdx) {}
void MiniAudioManager::unselectProvider(void) {}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getSelectedProvider(void) const
{
	return m_selectedPlaybackDevice;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::setSpeakerType(UnsignedInt speakerType) {}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getSpeakerType(void)
{
	return 0;
}

//-------------------------------------------------------------------------------------------------
void *MiniAudioManager::getHandleForBink(void)
{
	if (!m_binkHandle) {
		m_binkHandle = NEW MiniAudioStream;
		// Give the stream access to the engine
		static_cast<MiniAudioStream *>(m_binkHandle)->setEngine(&m_engine);
	}
	return m_binkHandle;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::releaseHandleForBink(void)
{
	if (m_binkHandle) {
		delete (MiniAudioStream *)m_binkHandle;
		m_binkHandle = NULL;
	}
}

//-------------------------------------------------------------------------------------------------
GeneralsX::Audio::IAudioStream *MiniAudioManager::getVideoAudioStream()
{
	return static_cast<MiniAudioStream *>(getHandleForBink());
}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getNum2DSamples(void) const { return 0; }
UnsignedInt MiniAudioManager::getNum3DSamples(void) const { return 0; }
UnsignedInt MiniAudioManager::getNumStreams(void) const { return 0; }

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::doesViolateLimit(AudioEventRTS *event) const
{
	Int limit = event->getAudioEventInfo()->m_limit;
	if (limit == 0) return false;

	Int totalCount = 0;
	Int totalRequestCount = 0;

	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if (!(*it)->m_audioEventRTS) continue;
		if ((*it)->m_audioEventRTS->getEventName() == event->getEventName()) {
			if (totalCount == 0)
				event->setHandleToKill((*it)->m_audioEventRTS->getPlayingHandle());
			++totalCount;
		}
	}
	for (auto arIt = m_audioRequests.begin(); arIt != m_audioRequests.end(); ++arIt) {
		AudioRequest *req = (*arIt);
		// GeneralsX @bugfix fbraz3 22/12/2026 Avoid counting an event against itself when checking limits.
		if (req && req->m_pendingEvent &&
			req->m_pendingEvent.Peek() != event &&
			req->m_pendingEvent->getEventName() == event->getEventName()) {
			totalRequestCount++;
			totalCount++;
		}
	}

	if (event->getAudioEventInfo()->m_control & AC_INTERRUPT) {
		if (totalRequestCount < limit) {
			Int totalPlayingCount = totalCount - totalRequestCount;
			if (totalRequestCount + totalPlayingCount < limit) {
				event->setHandleToKill(0);
				return false;
			}
			return false;
		}
	}

	if (totalCount < limit) {
		event->setHandleToKill(0);
		return false;
	}
	return true;
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isPlayingAlready(AudioEventRTS *event) const
{
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if (!(*it)->m_audioEventRTS) continue;
		if ((*it)->m_audioEventRTS->getEventName() == event->getEventName())
			return true;
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isObjectPlayingVoice(UnsignedInt objID) const
{
	if (objID == 0) return false;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if (!(*it)->m_audioEventRTS) continue;
		const AudioEventInfo *info = (*it)->m_audioEventRTS->getAudioEventInfo();
		if (info && (*it)->m_audioEventRTS->getObjectID() == objID && (info->m_type & ST_VOICE))
			return true;
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
AudioEventRTS *MiniAudioManager::findLowestPrioritySound(AudioEventRTS *event)
{
	AudioPriority priority = event->getAudioEventInfo()->m_priority;
	if (priority == AP_LOWEST) return NULL;

	AudioEventRTS *lowestPriorityEvent = NULL;
	AudioPriority lowestPriority = AP_LOWEST;

	// GeneralsX @bugfix elmeriniemela 17/10/2026 m_playingSounds also holds music and speech. Like the
	// Miles backend, only replace sound effects of the same kind (2D or 3D) as the new sound.
	const PlayingAudioType wantedType = event->isPositionalAudio() ? PAT_3DSample : PAT_Sample;

	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if ((*it)->m_type != wantedType) continue;
		AudioEventRTS *itEvent = (*it)->m_audioEventRTS.Peek();
		if (!itEvent) continue;
		const AudioEventInfo *itInfo = itEvent->getAudioEventInfo();
		if (!itInfo) continue;
		AudioPriority itPriority = itInfo->m_priority;
		if (itPriority < priority) {
			if (!lowestPriorityEvent || lowestPriority > itPriority) {
				lowestPriorityEvent = itEvent;
				lowestPriority = itPriority;
				if (lowestPriority == AP_LOWEST) return lowestPriorityEvent;
			}
		}
	}
	return lowestPriorityEvent;
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isPlayingLowerPriority(AudioEventRTS *event) const
{
	AudioPriority priority = event->getAudioEventInfo()->m_priority;
	if (priority == AP_LOWEST) return false;

	// GeneralsX @bugfix elmeriniemela 17/10/2026 m_playingSounds also holds music and speech. Like the
	// Miles backend, only replace sound effects of the same kind (2D or 3D) as the new sound.
	const PlayingAudioType wantedType = event->isPositionalAudio() ? PAT_3DSample : PAT_Sample;

	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if ((*it)->m_type != wantedType) continue;
		if (!(*it)->m_audioEventRTS) continue;
		const AudioEventInfo *info = (*it)->m_audioEventRTS->getAudioEventInfo();
		if (info && info->m_priority < priority) {
			event->setHandleToKill((*it)->m_audioEventRTS->getPlayingHandle());
			return true;
		}
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::killLowestPrioritySoundImmediately(AudioEventRTS *event)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	AudioEventRTS *lowestPriorityEvent = findLowestPrioritySound(event);
	if (!lowestPriorityEvent) return FALSE;

	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = (*it);
		if (!playing) continue;
		if (playing->m_audioEventRTS && playing->m_audioEventRTS.Peek() == lowestPriorityEvent) {
			releasePlayingAudio(playing);
			m_playingSounds.erase(it);
			return TRUE;
		}
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::adjustVolumeOfPlayingAudio(AsciiString eventName, Real newVolume)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getEventName() == eventName) {
			playing->m_audioEventRTS->setVolume(newVolume);
			adjustPlayingVolume(playing);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::removePlayingAudio(AsciiString eventName)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getEventName() == eventName) {
			it = m_playingSounds.erase(it);
			releasePlayingAudio(playing);
		}
		else { ++it; }
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::removeAllDisabledAudio(void)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ) {
		PlayingAudio *playing = *it;
		if (playing && playing->m_audioEventRTS && playing->m_audioEventRTS->getVolume() == 0.0f) {
			it = m_playingSounds.erase(it);
			releasePlayingAudio(playing);
		}
		else { ++it; }
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::processRequestList(void)
{
	for (auto it = m_audioRequests.begin(); it != m_audioRequests.end(); ) {
		AudioRequest *req = (*it);
		if (req == NULL) { continue; }

		if (!req->isReadyToProcess(timeGetTime())) {
			++it;
			continue;
		}

		// GeneralsX @bugfix fbraz3 22/12/2026 Always admit explicit loop continuations even if readiness flipped m_requiresCheckForSample.
		if (req->m_isLoopContinuation || !req->m_requiresCheckForSample || checkForSample(req))
			processRequest(req);

		deleteInstance(req);
		it = m_audioRequests.erase(it);
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::processPlayingList(void)
{
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ) {
		PlayingAudio *playing = (*it);
		if (!playing) {
			it = m_playingSounds.erase(it);
			continue;
		}

		// Check if sound was explicitly marked to stop
#if defined(RTS_HAS_FFMPEG) && !defined(__EMSCRIPTEN__)
		if (playing->m_musicStream && playing->m_musicStream->failed()) playing->m_requestStop = true;
#endif
		if (playing->m_requestStop) {
			if (playing->m_sound) ma_sound_stop(playing->m_sound);
			it = m_playingSounds.erase(it);
			releasePlayingAudio(playing);
			continue;
		}

		// GeneralsX @bugfix elmeriniemela 17/10/2026 Paused sounds are stopped but not finished.
		if (playing->m_sound && !playing->m_paused && !ma_sound_is_playing(playing->m_sound)) {
			// GeneralsX @bugfix khiziresmars 20/12/2026 Loop or continue to the next portion instead of dropping the sound
			// (miniaudio has no end-of-sample callback, so completion is detected here as OpenAL does).
			if (handleSoundCompletion(playing)) {
				++it;
				continue;
			}
			it = m_playingSounds.erase(it);
			releasePlayingAudio(playing);
			continue;
		}

		if (m_volumeHasChanged) {
			adjustPlayingVolume(playing);
		}

		// Update 3D position for positional sounds
		if (playing->m_type == PAT_3DSample && playing->m_audioEventRTS) {
			const Coord3D *pos = getCurrentPositionFromEvent(playing->m_audioEventRTS.Peek());
			if (pos && playing->m_sound) {
				ma_sound_set_position(playing->m_sound, pos->x, pos->y, pos->z);
			}
		}

		++it;
	}

	if (m_volumeHasChanged) {
		m_volumeHasChanged = false;

		// GeneralsX @bugfix Push speech volume changes because movie audio bypasses the audio mixer
		if (TheVideoPlayer) {
			TheVideoPlayer->setVolume(getVolume(AudioAffect_Speech));
		}
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::processFadingList(void)
{
	for (auto it = m_fadingAudio.begin(); it != m_fadingAudio.end(); ) {
		PlayingAudio *playing = *it;
		if (!playing) {
			it = m_fadingAudio.erase(it);
			continue;
		}

		if (playing->m_framesFaded >= getAudioSettings()->m_fadeAudioFrames) {
			playing->m_requestStop = true;
			it = m_fadingAudio.erase(it);
			releasePlayingAudio(playing);
			continue;
		}

		++playing->m_framesFaded;
		Real volume = getEffectiveVolume(playing->m_audioEventRTS.Peek());
		volume *= (1.0f - 1.0f * playing->m_framesFaded / getAudioSettings()->m_fadeAudioFrames);

		if (playing->m_sound)
			ma_sound_set_volume(playing->m_sound, volume);

		++it;
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::processStoppedList(void)
{
#if defined(RTS_HAS_FFMPEG) && !defined(__EMSCRIPTEN__)
	m_retiringMusic.remove_if([](MiniAudioMusicStream *stream) {
		if (!stream->finished()) return false;
		delete stream;
		return true;
	});
#endif
	for (auto it = m_stoppedAudio.begin(); it != m_stoppedAudio.end(); ) {
		PlayingAudio *playing = *it;
		it = m_stoppedAudio.erase(it);
		if (playing) releasePlayingAudio(playing);
	}
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::checkForSample(AudioRequest *req)
{
	if (!req->m_pendingEvent) return true;
	if (req->m_pendingEvent->getAudioEventInfo() == NULL)
		getInfoForAudioEvent(req->m_pendingEvent.Peek());
	if (req->m_pendingEvent->getAudioEventInfo()->m_type != AT_SoundEffect)
		return true;
	return m_sound->canPlayNow(req->m_pendingEvent.Peek());
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::setHardwareAccelerated(Bool accel)
{
	AudioManager::setHardwareAccelerated(accel);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::setSpeakerSurround(Bool surround)
{
	AudioManager::setSpeakerSurround(surround);
}

//-------------------------------------------------------------------------------------------------
Real MiniAudioManager::getFileLengthMS(AsciiString strToLoad) const
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	if (strToLoad.isEmpty()) return 0.0f;

	static ma_vfs_callbacks vfs = {};
	vfs.onOpen = vfsFileOpen;
	vfs.onClose = vfsFileClose;
	vfs.onInfo = vfsFileInfo;
	vfs.onRead = vfsFileRead;
	vfs.onTell = vfsFileTell;
	vfs.onSeek = vfsFileSeek;

	ma_decoder decoder;
	ma_decoder_config config = ma_decoder_config_init_default();
	ma_result result = ma_decoder_init_vfs((ma_vfs *)&vfs, strToLoad.str(), &config, &decoder);
	if (result != MA_SUCCESS) return 0.0f;

	ma_uint64 lengthInFrames;
	result = ma_decoder_get_length_in_pcm_frames(&decoder, &lengthInFrames);
	if (result != MA_SUCCESS) {
		ma_decoder_uninit(&decoder);
		return 0.0f;
	}

	ma_uint32 sampleRate = decoder.outputSampleRate;
	if (sampleRate == 0) sampleRate = 44100;
	float lengthMS = (float)lengthInFrames / (float)sampleRate * 1000.0f;

	ma_decoder_uninit(&decoder);
	return lengthMS;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::closeAnySamplesUsingFile(const void *fileToClose)
{
	// GeneralsX @bugfix meerzulee 19/07/2026 FP env guard for audio entry point (see #215)
	ScopedFPUGuard fpuGuard;
	// miniaudio manages file lifecycle internally after decoding
}


//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::startNextLoop(PlayingAudio *looping)
{
	if (looping->m_requestStop) return false;
	if (!looping->m_audioEventRTS->hasMoreLoops()) return false;

	looping->m_audioEventRTS->generateFilename();

	if (AudioRequest::shouldQueueLoop(looping->m_audioEventRTS->getDelay())) {
		looping->m_requestStop = true;

		AudioRequest *req = allocateAudioRequest();
		req->m_pendingEvent = looping->m_audioEventRTS;
		// GeneralsX @bugfix fbraz3 22/12/2026 Mark loop continuations explicitly so appendAudioRequest() /
		// isReadyToProcess() flipping m_requiresCheckForSample back to true cannot drop the repeat.
		req->m_requiresCheckForSample = false;
		req->m_isLoopContinuation = true;
		appendAudioRequest(req);
		return true;
	}

	// GeneralsX @bugfix khiziresmars 20/12/2026 Re-open the next loop through the game file system (sounds live in .big archives, so
	// ma_sound_init_from_file could not find them) and replace the finished sound and its buffer.
	return playCurrentPortion(looping);
}

//-------------------------------------------------------------------------------------------------
// GeneralsX @bugfix khiziresmars 20/12/2026 Replace a finished sound effect with a new sound for the event's current portion.
Bool MiniAudioManager::playCurrentPortion(PlayingAudio *playing)
{
	if (playing->m_type != PAT_Sample && playing->m_type != PAT_3DSample) return FALSE;
	AudioEventRTS *event = playing->m_audioEventRTS.Peek();
	if (!event) return FALSE;
	AsciiString fileToPlay = getPortionFilename(event);
	if (fileToPlay.isEmpty()) return FALSE;

	// GeneralsX @bugfix khiziresmars 20/12/2026 Same file again (most loops): rewind the finished sound instead of decoding it again.
	if (playing->m_sound && fileToPlay == playing->m_loadedFile) {
		ma_sound_seek_to_pcm_frame(playing->m_sound, 0);
		adjustPlayingVolume(playing);
		// GeneralsX @bugfix fbraz3 22/12/2026 Refresh 3D position on rewind so moving emitters do not stay pinned.
		if (playing->m_type == PAT_3DSample) {
			const Coord3D *pos = getCurrentPositionFromEvent(event);
			if (pos) {
				ma_sound_set_position(playing->m_sound, pos->x, pos->y, pos->z);
			}
		}
		return ma_sound_start(playing->m_sound) == MA_SUCCESS;
	}

	const Bool is3D = (playing->m_type == PAT_3DSample);
	ma_uint32 flags = is3D ? 0 : (MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH);
	ma_sound_group *group = is3D ? &m_sound3DGroup : &m_soundGroup;
	ma_sound *sound = (ma_sound *)malloc(sizeof(ma_sound));
	if (!sound) return FALSE;
	ma_audio_buffer *buffer = NULL;
	std::shared_ptr<CachedPcmSample> cachedPcm;

#ifdef RTS_HAS_FFMPEG
	buffer = acquireAudioBuffer(fileToPlay, TRUE, cachedPcm);
	ma_result result = buffer
		? ma_sound_init_from_data_source(&m_engine, buffer, flags, group, sound)
		: MA_ERROR;
#else
	ma_result result = ma_sound_init_from_file(&m_engine, fileToPlay.str(), flags, group, NULL, sound);
#endif
	if (result != MA_SUCCESS) {
		DEBUG_LOG(("MiniAudio: Failed to play next portion '%s'\n", fileToPlay.str()));
		free(sound);
		if (buffer) {
			ma_audio_buffer_uninit(buffer);
			free(buffer);
		}
		cachedPcm.reset();
		return FALSE;
	}

	// The old sound has finished; release it (sound before its buffer) and take over the new one.
	const PlayingAudioType type = playing->m_type;
	releaseMiniAudioHandles(playing);
	playing->m_type = type;
	playing->m_sound = sound;
	playing->m_audioBuffer = buffer;
	playing->m_cachedPcm = std::move(cachedPcm);
	playing->m_loadedFile = fileToPlay;

	if (is3D) {
		const AudioEventInfo *info = event->getAudioEventInfo();
		if (info && (info->m_type & ST_GLOBAL)) {
			ma_sound_set_min_distance(sound, TheAudio->getAudioSettings()->m_globalMinRange);
			ma_sound_set_max_distance(sound, TheAudio->getAudioSettings()->m_globalMaxRange);
		}
		else if (info) {
			ma_sound_set_min_distance(sound, info->m_minDistance);
			ma_sound_set_max_distance(sound, info->m_maxDistance);
		}
		const Coord3D *pos = event->getCurrentPosition();
		if (pos) {
			ma_sound_set_position(sound, pos->x, pos->y, pos->z);
		}
	}

	// GeneralsX @bugfix Mr. Meeseeks 19/06/2026 - Initialize loop volume using adjustPlayingVolume
	adjustPlayingVolume(playing);
	return ma_sound_start(sound) == MA_SUCCESS;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::playStream(AudioEventRTS *event, ma_sound *sound)
{
	ma_sound_start(sound);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::setDeviceListenerPosition(void)
{
	ma_engine_listener_set_position(&m_engine, 0,
		m_listenerPosition.x, m_listenerPosition.y, m_listenerPosition.z);
	ma_engine_listener_set_direction(&m_engine, 0,
		m_listenerOrientation.x, m_listenerOrientation.y, m_listenerOrientation.z);
}

//-------------------------------------------------------------------------------------------------
const Coord3D *MiniAudioManager::getCurrentPositionFromEvent(AudioEventRTS *event)
{
	if (!event->isPositionalAudio()) return NULL;
	return event->getCurrentPosition();
}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isOnScreen(const Coord3D *pos) const
{
	static ICoord2D dummy;
	return TheTacticalView->worldToScreen(pos, &dummy);
}

//-------------------------------------------------------------------------------------------------
Real MiniAudioManager::getEffectiveVolume(AudioEventRTS *event) const
{
	if (!event) return 0.0f;
	Real volume = event->getVolume() * event->getVolumeShift();
	const AudioEventInfo *evInfo = event->getAudioEventInfo();
	if (evInfo && evInfo->m_soundType == AT_Music)           volume *= m_musicVolume;
	else if (evInfo && evInfo->m_soundType == AT_Streaming)  volume *= m_speechVolume;
	else if (event->isPositionalAudio())                     volume *= m_sound3DVolume;
	else                                                     volume *= m_soundVolume;
	return volume;
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::buildProviderList(void) {}
void MiniAudioManager::createListener(void) {}
void MiniAudioManager::initDelayFilter(void) {}

//-------------------------------------------------------------------------------------------------
Bool MiniAudioManager::isValidProvider(void)
{
	return (m_selectedPlaybackDevice < m_playbackDeviceCount);
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::initSamplePools(void) {}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::processRequest(AudioRequest *req)
{
	switch (req->m_request)
	{
	case AR_Play:   playAudioEvent(req); break;
	case AR_Pause:  pauseAudioEvent(req->m_handleToInteractOn); break;
	case AR_Stop:   stopAudioEvent(req->m_handleToInteractOn); break;
	}
}

//-------------------------------------------------------------------------------------------------
void MiniAudioManager::friend_forcePlayAudioEventRTS(const AudioEventRTS *eventToPlay)
{
	if (!eventToPlay->getAudioEventInfo()) {
		getInfoForAudioEvent(eventToPlay);
		if (!eventToPlay->getAudioEventInfo()) {
			DEBUG_CRASH(("MiniAudio: No info for forced audio event '%s'\n", eventToPlay->getEventName().str()));
			return;
		}
	}

	switch (eventToPlay->getAudioEventInfo()->m_soundType)
	{
	case AT_Music:     if (!isOn(AudioAffect_Music))  return; break;
	case AT_SoundEffect:
		if (!isOn(AudioAffect_Sound) || !isOn(AudioAffect_Sound3D)) return;
		break;
	case AT_Streaming: if (!isOn(AudioAffect_Speech)) return; break;
	}

	AudioRequest *req = allocateAudioRequest();
	req->m_pendingEvent.Assign_No_Add_Ref(newInstance(DynamicAudioEventRTS)(*eventToPlay));
	req->m_pendingEvent->generateFilename();
	req->m_pendingEvent->generatePlayInfo();

	for (auto it = m_adjustedVolumes.begin(); it != m_adjustedVolumes.end(); ++it) {
		if (it->first == req->m_pendingEvent->getEventName()) {
			req->m_pendingEvent->setVolume(it->second);
			break;
		}
	}

	playAudioEvent(req);
	releaseAudioRequest(req);
}

#if defined(_DEBUG) || defined(_INTERNAL)
//-------------------------------------------------------------------------------------------------
void MiniAudioManager::dumpAllAssetsUsed()
{
	if (!TheGlobalData->m_preloadReport) return;

	FILE *logfile = fopen("PreloadedAssets.txt", "a+");
	if (!logfile) return;

	fprintf(logfile, "\nAudio Asset Report - BEGIN\n");
	{
		std::list<AsciiString> missingEvents;
		std::list<AsciiString> usedFiles;

		for (auto it = m_allEventsLoaded.begin(); it != m_allEventsLoaded.end(); ++it) {
			AsciiString astr = *it;
			AudioEventInfo *aei = findAudioEventInfo(astr);
			if (!aei) { missingEvents.push_back(astr); continue; }

			for (auto asIt = aei->m_attackSounds.begin(); asIt != aei->m_attackSounds.end(); ++asIt)
				usedFiles.push_back(*asIt);
			for (auto asIt = aei->m_sounds.begin(); asIt != aei->m_sounds.end(); ++asIt)
				usedFiles.push_back(*asIt);
			for (auto asIt = aei->m_decaySounds.begin(); asIt != aei->m_decaySounds.end(); ++asIt)
				usedFiles.push_back(*asIt);
			if (!aei->m_filename.isEmpty())
				usedFiles.push_back(aei->m_filename);
		}

		fprintf(logfile, "\nMissing events - BEGIN\n");
		for (auto &s : missingEvents) fprintf(logfile, "%s\n", s.str());
		fprintf(logfile, "\nMissing events - END\n");

		fprintf(logfile, "\nFiles Used - BEGIN\n");
		for (auto &s : usedFiles) fprintf(logfile, "%s\n", s.str());
		fprintf(logfile, "\nFiles Used - END\n");
	}
	fprintf(logfile, "\nAudio Asset Report - END\n");
	fclose(logfile);
}
#endif

//-------------------------------------------------------------------------------------------------
// VFS callbacks — allow miniaudio to load files from the game's virtual file system
//-------------------------------------------------------------------------------------------------

struct VFSFileHandle { File *file; };

static ma_result vfsFileOpen(ma_vfs *pVFS, const char *filename, ma_uint32 mode, ma_vfs_file *pFile)
{
	VFSFileHandle *handle = new VFSFileHandle;
	handle->file = gxOpenAudioFile(filename);
	if (!handle->file) {
		delete handle;
		return MA_ERROR;
	}
	*pFile = (ma_vfs_file)handle;
	return MA_SUCCESS;
}

static ma_result vfsFileClose(ma_vfs *pVFS, ma_vfs_file file)
{
	VFSFileHandle *handle = (VFSFileHandle *)file;
	if (handle) {
		if (handle->file) handle->file->close();
		delete handle;
	}
	return MA_SUCCESS;
}

static ma_result vfsFileInfo(ma_vfs *pVFS, ma_vfs_file file, ma_file_info *pInfo)
{
	VFSFileHandle *handle = (VFSFileHandle *)file;
	if (!handle || !handle->file) return MA_ERROR;
	pInfo->sizeInBytes = handle->file->size();
	return MA_SUCCESS;
}

static ma_result vfsFileRead(ma_vfs *pVFS, ma_vfs_file file, void *pBuffer, size_t bytesToRead, size_t *pBytesRead)
{
	VFSFileHandle *handle = (VFSFileHandle *)file;
	if (!handle || !handle->file) return MA_ERROR;
	Int bytesRead = handle->file->read(pBuffer, (Int)bytesToRead);
	if (pBytesRead) *pBytesRead = (size_t)(bytesRead < 0 ? 0 : bytesRead);
	return MA_SUCCESS;
}

static ma_result vfsFileTell(ma_vfs *pVFS, ma_vfs_file file, ma_int64 *pCursor)
{
	VFSFileHandle *handle = (VFSFileHandle *)file;
	if (!handle || !handle->file) return MA_ERROR;
	*pCursor = (ma_int64)handle->file->position();
	return MA_SUCCESS;
}

static ma_result vfsFileSeek(ma_vfs *pVFS, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin)
{
	VFSFileHandle *handle = (VFSFileHandle *)file;
	if (!handle || !handle->file) return MA_ERROR;

	File::seekMode seekType;
	switch (origin) {
	case ma_seek_origin_start:   seekType = File::START;   break;
	case ma_seek_origin_current: seekType = File::CURRENT; break;
	case ma_seek_origin_end:     seekType = File::END;     break;
	default: return MA_ERROR;
	}

	handle->file->seek((Int)offset, seekType);
	return MA_SUCCESS;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getNumAvailable2DSamples() const
{
	// GeneralsX @bugfix Mr. Meeseeks 27/06/2026 Fix available samples calculation to prevent voicelines culling
	UnsignedInt max2D = getAudioSettings()->m_sampleCount2D;
	UnsignedInt playing = 0;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if ((*it) && (*it)->m_type == PAT_Sample) {
			playing++;
		}
	}
	return (max2D > playing) ? (max2D - playing) : 0;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt MiniAudioManager::getNumAvailable3DSamples() const
{
	// GeneralsX @bugfix Mr. Meeseeks 01/07/2026 Fix available samples calculation to only count 3D samples
	UnsignedInt max3D = getAudioSettings()->m_sampleCount3D;
	UnsignedInt playing = 0;
	for (auto it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		if ((*it) && (*it)->m_type == PAT_3DSample) {
			playing++;
		}
	}
	return (max3D > playing) ? (max3D - playing) : 0;
}

const AudioDriverDescriptor &getDriverDescriptor()
{
	constexpr AudioPlatform kSupportedPlatforms = AudioPlatform::All;
	static_assert(hasAudioPlatform(kSupportedPlatforms, getCurrentAudioPlatform()),
		"MiniAudioManager is not supported on this target platform");

	static const AudioDriverDescriptor kDescriptor = {
		"miniaudio",
		nullptr,
		"MiniAudio",
		kSupportedPlatforms,
		100,
		false,
		nullptr,
		nullptr,
		[](Bool) -> ::AudioManager * { return NEW MiniAudioManager; }
	};
	return kDescriptor;
}

} // namespace Miniaudio
} // namespace Audio
} // namespace GeneralsX
