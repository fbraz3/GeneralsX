// Linux screenshot via ImageMagick `import` (X11 window id) or
// `gnome-screenshot`. We do not depend on either at link time; if neither is
// available, we log a hint pointing to the engine's built-in F12 / Ctrl+F12
// screenshot hotkeys. Inside Flatpak, external capture tools and ~/Pictures
// are not available in the sandbox, so F11 reports that limitation directly.

#include "SagePatch/Features.h"
#include "SagePatch/Logger.h"

#include <SDL3/SDL.h>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <pwd.h>
#include <sys/stat.h>

namespace sagepatch {

static void ensureScreenshotDir(char* outPath, size_t outPathLen) {
    const char* home = getenv("HOME");
    if (!home || !*home) {
        const struct passwd* pw = getpwuid(getuid());
        home = pw ? pw->pw_dir : ".";
    }
    snprintf(outPath, outPathLen, "%s/Pictures/GeneralsX", home);
    mkdir(outPath, 0755);
}

static void timestampFilename(char* out, size_t outLen, const char* dir) {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;
    snprintf(out, outLen, "%s/generalsx_%04d-%02d-%02d_%02d-%02d-%02d-%03d.png",
             dir,
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec,
             static_cast<int>(ms.count()));
}

static bool tryImport(unsigned long winId, const char* path) {
    char cmd[4096];
    snprintf(cmd, sizeof(cmd),
             "command -v import >/dev/null 2>&1 && import -window 0x%lx \"%s\" 2>/dev/null",
             winId, path);
    int rc = system(cmd);
    if (rc != 0) return false;
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0;
}

static bool tryGnomeScreenshot(const char* path) {
    char cmd[4096];
    snprintf(cmd, sizeof(cmd),
             "command -v gnome-screenshot >/dev/null 2>&1 && gnome-screenshot -w -f \"%s\" 2>/dev/null",
             path);
    int rc = system(cmd);
    if (rc != 0) return false;
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0;
}

// GeneralsX @bugfix MrMeeseeks 28/12/2026 Detect Flatpak sandbox where external capture tools and ~/Pictures are unavailable
static bool isRunningInFlatpak() {
    const char* flatpakId = getenv("FLATPAK_ID");
    if (flatpakId && *flatpakId) {
        return true;
    }
    return access("/.flatpak-info", F_OK) == 0;
}

void takeScreenshot(SDL_Window* window) {
    if (!window) {
        SAGEPATCH_LOG("Screenshot: no window");
        return;
    }

    if (isRunningInFlatpak()) {
        SAGEPATCH_LOG("Screenshot: F11 external capture is unavailable in Flatpak; use F12 (JPEG) or Ctrl+F12 (PNG) for built-in screenshots saved to Screenshots/.");
        return;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    auto winIdLong = static_cast<unsigned long>(
        SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));

    char dir[1024], path[2048];
    ensureScreenshotDir(dir, sizeof(dir));
    timestampFilename(path, sizeof(path), dir);

    bool ok = false;
    if (winIdLong != 0) {
        ok = tryImport(winIdLong, path);
    }
    if (!ok) {
        ok = tryGnomeScreenshot(path);
    }

    if (ok) {
        SAGEPATCH_LOG("Screenshot saved: %s", path);
    } else {
        SAGEPATCH_LOG("Screenshot: install ImageMagick (`import`) or gnome-screenshot to enable F11, or use F12 (JPEG) / Ctrl+F12 (PNG) for built-in screenshots.");
        SAGEPATCH_LOG("Screenshot: target was %s", path);
    }
}

}
