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
//  SDL3Window.cpp
//  Canonical SDL3 window lifecycle, splash screen, and display helpers
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Consolidate SDL3 windowing from W3DDisplay, GXD3DWin32, and SDL3Main
//
////////////////////////////////////////////////////////////////////////////////

#if defined(SAGE_USE_SDL3) || !defined(_WIN32)

#include "Platform/PlatformWindow.h"
#include "SDL3Platform/SDL3SplashScreen.h"
#include "AudioDriver/AudioDriver.h"
#include "GraphicsDriver/GraphicsDriver.h"

#include <SDL3/SDL.h>
#include <cstdio>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// Single canonical global SDL3 window handle shared across engine, graphics drivers,
// CompatLib, and MapEditorEngine.
SDL_Window *TheSDL3Window = nullptr;

namespace
{

#ifdef _WIN32
void attachWindowIcon(HWND hWnd, HINSTANCE hInstance, WORD iconResourceId)
{
	if (!hWnd || !hInstance || iconResourceId == 0)
	{
		return;
	}
	HICON appIcon = LoadIcon(hInstance, MAKEINTRESOURCE(iconResourceId));
	if (appIcon)
	{
		SendMessage(hWnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIcon));
		SendMessage(hWnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(appIcon));
	}
}
#endif

// GeneralsX @bugfix GitHub Copilot 28/04/2026 Ensure SDL3 fullscreen transition actually lands in native fullscreen and foreground.
void ensureNativeFullscreen(SDL_Window *window)
{
	if (!window)
	{
		return;
	}

	for (int attempt = 0; attempt < 3; ++attempt)
	{
		SDL_PumpEvents();
		if ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0)
		{
			break;
		}
		if (!SDL_SetWindowFullscreen(window, true))
		{
			fprintf(stderr, "WARNING: SDL_SetWindowFullscreen(retry) failed: %s\n", SDL_GetError());
			break;
		}
	}

	SDL_RaiseWindow(window);
}

// GeneralsX @bugfix Claude 11/08/2026 Re-center the window after a resolution change. SDL keeps the
// window's top-left anchor across SDL_SetWindowSize(), so growing from the 1024x768 bootstrap size to
// the configured resolution expanded the window down and to the right, pushing it partly off-screen.
// Center on the window's current display, clamped to the usable bounds so it stays clear of the macOS
// menu bar / Linux panels.
//
// width/height MUST be logical points, not physical pixels — SDL_GetDisplayUsableBounds() reports
// logical coordinates, so mixing units here places the window by a factor of the display density.
void centerWindowOnCurrentDisplay(SDL_Window *window, int width, int height)
{
	if (!window)
	{
		return;
	}

	const SDL_DisplayID displayId = SDL_GetDisplayForWindow(window);
	SDL_Rect usable{};
	if (displayId == 0 || !SDL_GetDisplayUsableBounds(displayId, &usable))
	{
		fprintf(stderr, "WARNING: cannot resolve usable bounds for window display: %s\n", SDL_GetError());
		return;
	}

	int x = usable.x + (usable.w - width) / 2;
	int y = usable.y + (usable.h - height) / 2;

	// A window larger than the usable area must still anchor to that area's top-left corner, otherwise
	// the title bar ends up off-screen and the user cannot drag the window back into view.
	if (x < usable.x) x = usable.x;
	if (y < usable.y) y = usable.y;

	if (!SDL_SetWindowPosition(window, x, y))
	{
		fprintf(stderr, "WARNING: SDL_SetWindowPosition(%d,%d) failed: %s\n", x, y, SDL_GetError());
	}
}

} // anonymous namespace

namespace GeneralsX
{
namespace Platform
{

bool initializeWindow(const WindowInitConfig &config, void **outNativeWindowHandle)
{
	const Uint32 initFlags = config.initAudioSubsystem ? (SDL_INIT_VIDEO | SDL_INIT_AUDIO) : SDL_INIT_VIDEO;
	if (config.initAudioSubsystem)
	{
		fprintf(stderr, "INFO: Initializing SDL3 video subsystem...\n");
	}
	if (!SDL_InitSubSystem(initFlags))
	{
		fprintf(stderr, "FATAL: Failed to initialize SDL3: %s\n", SDL_GetError());
		return false;
	}

	if (config.preInitDrivers)
	{
		GeneralsX::Graphics::preInitGraphicsDriver();
		GeneralsX::Audio::preInitAudioDriver();
	}

	const char *title = config.title ? config.title : "Command & Conquer Generals";
	fprintf(stderr, "INFO: Creating SDL3 window (graphics driver: %s)...\n",
		GeneralsX::Graphics::getActiveGraphicsDriverName());
	Uint32 windowFlags = GeneralsX::Graphics::getActiveGraphicsWindowFlags();
	if (windowFlags == 0u)
	{
		windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN;
	}
	const GeneralsX::Graphics::GraphicsDriverCaps &gfxCaps = GeneralsX::Graphics::getActiveGraphicsDriverCaps();

	TheSDL3Window = SDL_CreateWindow(title, config.width, config.height, windowFlags);
	if (!TheSDL3Window)
	{
		fprintf(stderr, "FATAL: Failed to create SDL3 window: %s\n", SDL_GetError());
		SDL_Quit();
		return false;
	}

	// Pin initial placement to the OS primary display while the window is still hidden.
#ifdef _WIN32
	{
		const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
		if (primaryDisplay != 0)
		{
			const int centered = SDL_WINDOWPOS_CENTERED_DISPLAY(primaryDisplay);
			if (!SDL_SetWindowPosition(TheSDL3Window, centered, centered))
			{
				fprintf(stderr, "WARNING: SDL_SetWindowPosition(primary display) failed: %s\n", SDL_GetError());
			}
		}
	}
#else
	if (gfxCaps.supportsWindowPositioning)
	{
		const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
		if (primaryDisplay != 0)
		{
			const int centered = SDL_WINDOWPOS_CENTERED_DISPLAY(primaryDisplay);
			if (!SDL_SetWindowPosition(TheSDL3Window, centered, centered))
			{
				// Wayland refuses programmatic positioning and lets the compositor place the window.
				fprintf(stderr, "WARNING: SDL_SetWindowPosition(primary display) failed: %s\n", SDL_GetError());
			}
		}
		else
		{
			fprintf(stderr, "WARNING: SDL_GetPrimaryDisplay failed: %s\n", SDL_GetError());
		}
	}
#endif

#ifdef _WIN32
	HWND nativeHwnd = static_cast<HWND>(SDL_GetPointerProperty(
		SDL_GetWindowProperties(TheSDL3Window),
		SDL_PROP_WINDOW_WIN32_HWND_POINTER,
		nullptr));
	if (!nativeHwnd)
	{
		fprintf(stderr, "FATAL: Failed to extract Win32 HWND from SDL3 window\n");
		SDL_DestroyWindow(TheSDL3Window);
		TheSDL3Window = nullptr;
		SDL_Quit();
		return false;
	}

	attachWindowIcon(nativeHwnd, static_cast<HINSTANCE>(config.win32Instance), static_cast<WORD>(config.win32IconResourceId));
	GeneralsX::Graphics::setSDLWindow(TheSDL3Window);
	if (outNativeWindowHandle)
	{
		*outNativeWindowHandle = static_cast<void *>(nativeHwnd);
	}
	fprintf(stderr, "INFO: SDL3 window initialized cleanly (SDL_Window=%p, HWND=%p)\n",
		static_cast<void *>(TheSDL3Window), static_cast<void *>(nativeHwnd));
#else
	GeneralsX::Graphics::setSDLWindow(TheSDL3Window);
	if (outNativeWindowHandle)
	{
		*outNativeWindowHandle = static_cast<void *>(TheSDL3Window);
	}
	fprintf(stderr, "INFO: SDL3 window created successfully\n");
#endif

	if (config.showSplashOnInit && gfxCaps.supportsSplashScreen)
	{
		gx::SDL3SplashScreen::show(title);
	}

	return true;
}

void shutdownWindow(void **inOutNativeWindowHandle)
{
	gx::SDL3SplashScreen::dismiss();
	GeneralsX::Graphics::setSDLWindow(nullptr);
	if (TheSDL3Window)
	{
		SDL_DestroyWindow(TheSDL3Window);
		TheSDL3Window = nullptr;
	}
	if (inOutNativeWindowHandle)
	{
		*inOutNativeWindowHandle = nullptr;
	}
	SDL_Quit();
}

void showSplashScreen(const char *title, const char *bmpPath)
{
	gx::SDL3SplashScreen::show(title, bmpPath);
}

void dismissSplashScreen()
{
	gx::SDL3SplashScreen::dismiss();
}

void showWindowAndDismissSplash()
{
	if (TheSDL3Window)
	{
		fprintf(stderr, "DEBUG: Showing SDL3 window after WW3D init...\n");
		SDL_ShowWindow(TheSDL3Window);
	}
	gx::SDL3SplashScreen::dismiss();
}

bool getNativeDisplaySize(int &outW, int &outH, float &outDensity)
{
	if (!TheSDL3Window) return false;
	SDL_DisplayID displayId = SDL_GetDisplayForWindow(TheSDL3Window);
	const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(displayId);
	if (!mode || mode->w <= 0 || mode->h <= 0) return false;
	outDensity = mode->pixel_density > 0 ? mode->pixel_density : 1.0f;
	outW = static_cast<int>(mode->w * outDensity);
	outH = static_cast<int>(mode->h * outDensity);
	return true;
}

bool getWindowSizeInPixels(int &outW, int &outH, float &outDensity)
{
	if (!TheSDL3Window) return false;
	int logW = 0, logH = 0, physW = 0, physH = 0;
	SDL_GetWindowSize(TheSDL3Window, &logW, &logH);
	SDL_GetWindowSizeInPixels(TheSDL3Window, &physW, &physH);
	if (physW <= 0 || physH <= 0) return false;
	outW = physW;
	outH = physH;
	outDensity = (logW > 0) ? static_cast<float>(physW) / static_cast<float>(logW) : 1.0f;
	return true;
}

// GeneralsX @bugfix GitHub Copilot 27/04/2026 Apply SDL3 window sizing/fullscreen only after the final render resolution is known.
void applyWindowMode(bool windowed, int renderWidth, int renderHeight)
{
	if (!TheSDL3Window)
	{
		return;
	}

#if defined(__EMSCRIPTEN__)
	if (!SDL_SetWindowSize(TheSDL3Window, renderWidth, renderHeight))
	{
		fprintf(stderr, "WARNING: SDL_SetWindowSize(%d,%d) failed: %s\n", renderWidth, renderHeight, SDL_GetError());
	}
	return;
#endif

	if (!windowed)
	{
		if (!SDL_SetWindowFullscreen(TheSDL3Window, false))
		{
			fprintf(stderr, "WARNING: SDL_SetWindowFullscreen(false) failed: %s\n", SDL_GetError());
		}

		SDL_DisplayID displayId = SDL_GetDisplayForWindow(TheSDL3Window);
		const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(displayId);
		if (mode)
		{
			// GeneralsX @bugfix MrMeeseeks 02/07/2026 Pass nullptr to request Desktop Fullscreen (Spaces) instead of Exclusive mode.
			if (!SDL_SetWindowFullscreenMode(TheSDL3Window, nullptr))
			{
				fprintf(stderr, "WARNING: SDL_SetWindowFullscreenMode(nullptr) failed: %s\n", SDL_GetError());
			}
		}
		else
		{
			fprintf(stderr, "WARNING: SDL_GetCurrentDisplayMode failed for fullscreen transition\n");
		}
	}
	else
	{
		// GeneralsX @bugfix Claude 11/08/2026 Convert the render resolution to logical points before
		// sizing the window. renderWidth/Height are PHYSICAL pixels — buildFilteredResolutions() clamps
		// against getNativeDisplaySize(), which returns mode->w * pixel_density — but
		// SDL_SetWindowSize() takes LOGICAL points. On a 2x Retina display that made the window twice as
		// wide as intended (a 3840px render size produced a 7680px-wide window), which spilled across
		// onto the adjacent monitor and dragged the whole window there, since SDL resolves a window's
		// display by its center point.
		//
		// Derive the ratio from the window itself rather than the display's pixel_density: the drawable
		// is only scaled when the window carries SDL_WINDOW_HIGH_PIXEL_DENSITY (set on macOS only), so
		// this correctly collapses to 1.0 elsewhere and leaves non-HiDPI platforms untouched.
		int logicalWidth = renderWidth;
		int logicalHeight = renderHeight;
		{
			int logW = 0, logH = 0, pixW = 0, pixH = 0;
			SDL_GetWindowSize(TheSDL3Window, &logW, &logH);
			SDL_GetWindowSizeInPixels(TheSDL3Window, &pixW, &pixH);
			if (logW > 0 && logH > 0 && pixW > 0 && pixH > 0)
			{
				const float scaleX = static_cast<float>(pixW) / static_cast<float>(logW);
				const float scaleY = static_cast<float>(pixH) / static_cast<float>(logH);
				if (scaleX > 0.0f) logicalWidth = static_cast<int>(renderWidth / scaleX);
				if (scaleY > 0.0f) logicalHeight = static_cast<int>(renderHeight / scaleY);
			}
		}

		if (!SDL_SetWindowSize(TheSDL3Window, logicalWidth, logicalHeight))
		{
			fprintf(stderr, "WARNING: SDL_SetWindowSize(%d,%d) failed: %s\n", logicalWidth, logicalHeight, SDL_GetError());
		}
		centerWindowOnCurrentDisplay(TheSDL3Window, logicalWidth, logicalHeight);
	}

	if (!windowed)
	{
		if (!SDL_SetWindowFullscreen(TheSDL3Window, true))
		{
			fprintf(stderr, "WARNING: SDL_SetWindowFullscreen(true) failed: %s\n", SDL_GetError());
		}
		ensureNativeFullscreen(TheSDL3Window);
	}
}

// GeneralsX @bugfix fbraz3 22/12/2026 Expose SDL3 visibility flags via PlatformWindow facade.
bool isWindowVisible()
{
	if (!TheSDL3Window)
	{
		return true;
	}
	return (SDL_GetWindowFlags(TheSDL3Window) &
		(SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED)) == 0;
}

} // namespace Platform
} // namespace GeneralsX

#endif // defined(SAGE_USE_SDL3) || !defined(_WIN32)
