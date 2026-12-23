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
//  PlatformWindow.h
//  Public windowing, display metrics, and splash screen facade (no SDL3 headers)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate SDL3 windowing in Core/GeneralsX/Platform
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>

namespace GeneralsX
{
namespace Platform
{

struct WindowInitConfig
{
	const char *title = nullptr;
	int width = 1024;
	int height = 768;
	bool initAudioSubsystem = false;
	bool preInitDrivers = false;
	bool showSplashOnInit = false;
	void *win32Instance = nullptr;
	uint16_t win32IconResourceId = 0;
};

/**
 * Initialize the SDL3 window subsystem, create the application window, and optionally
 * pre-initialize graphics/audio drivers and display the startup splash screen.
 */
bool initializeWindow(const WindowInitConfig &config, void **outNativeWindowHandle);

/**
 * Dismiss any splash screen, detach the window from graphics drivers, destroy the window,
 * and shut down SDL3.
 */
void shutdownWindow(void **inOutNativeWindowHandle = nullptr);

/**
 * Display the startup splash screen image in a borderless window.
 */
void showSplashScreen(const char *title, const char *bmpPath = "Install_Final.bmp");

/**
 * Dismiss the startup splash screen if currently shown.
 */
void dismissSplashScreen();

/**
 * Show the main application window and dismiss the startup splash screen.
 */
void showWindowAndDismissSplash();

/**
 * Query the current display's native pixel dimensions and pixel density factor.
 */
bool getNativeDisplaySize(int &outW, int &outH, float &outDensity);

/**
 * Query the main window's drawable pixel dimensions and logical-to-pixel density factor.
 */
bool getWindowSizeInPixels(int &outW, int &outH, float &outDensity);

/**
 * Apply windowed/fullscreen mode and logical window sizing for the given render resolution.
 */
void applyWindowMode(bool windowed, int renderWidth, int renderHeight);

/**
 * Return false if the main SDL3 window is minimized, hidden, or fully occluded.
 */
// GeneralsX @bugfix fbraz3 22/12/2026 Expose window visibility through PlatformWindow facade so W3DDisplay needs no SDL3 headers.
bool isWindowVisible();

} // namespace Platform
} // namespace GeneralsX
