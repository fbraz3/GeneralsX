#include "SagePatch/Hooks.h"
#include "SagePatch/Logger.h"

#if defined(__linux__)
#include <cstdlib>
#include <unistd.h>
#endif

namespace sagepatch {

#if defined(__APPLE__)
#  define SAGE_LOAD_MECHANISM "DYLD_INSERT_LIBRARIES"
#elif defined(__linux__)
#  define SAGE_LOAD_MECHANISM "LD_PRELOAD"
#else
#  define SAGE_LOAD_MECHANISM "preload"
#endif

__attribute__((constructor))
static void onLoad() {
    SAGEPATCH_LOG("Loaded (version %s) via %s", SAGE_PATCH_VERSION, SAGE_LOAD_MECHANISM);
    init();
}

__attribute__((destructor))
static void onUnload() {
    shutdown();
    SAGEPATCH_LOG("Unloaded");
}

void init() {
    SAGEPATCH_LOG("Hot-keys:");
// GeneralsX @bugfix MrMeeseeks 28/12/2026 Do not advertise F11 PNG capture inside Flatpak sandbox
#if defined(__linux__)
    const char* flatpakId = getenv("FLATPAK_ID");
    const bool inFlatpak = (flatpakId && *flatpakId) || (access("/.flatpak-info", F_OK) == 0);
    if (inFlatpak) {
        SAGEPATCH_LOG("  F11             unavailable in Flatpak (use F12 / Ctrl+F12 built-in screenshot)");
    } else {
        SAGEPATCH_LOG("  F11             screenshot (PNG to ~/Pictures/GeneralsX)");
    }
#else
    SAGEPATCH_LOG("  F11             screenshot (PNG to ~/Pictures/GeneralsX)");
#endif
    SAGEPATCH_LOG("  Scroll Lock     toggle cursor lock");
    SAGEPATCH_LOG("  Ctrl+PageUp/Dn  brightness +/-");
// GeneralsX @bugfix MrMeeseeks 28/12/2026 Match banner hotkey text to KeyHandler (Ctrl+Alt+1..5 / Cmd+Alt+1..5)
#ifdef __APPLE__
    SAGEPATCH_LOG("  Cmd+Alt+1..5    window position (center / TL / TR / BL / BR)");
#else
    SAGEPATCH_LOG("  Ctrl+Alt+1..5   window position (center / TL / TR / BL / BR; X11 only, unsupported on Wayland)");
#endif
}

void shutdown() {}

}
