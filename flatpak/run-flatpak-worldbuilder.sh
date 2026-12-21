#!/usr/bin/env bash
# GeneralsX @feature Mr. Meeseeks 18/12/2026 Flatpak launcher wrapper for WorldBuilderX.
set -euo pipefail

export LD_LIBRARY_PATH="/app/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export DXVK_WSI_DRIVER="SDL3"
export DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-info}"
export DXVK_HUD="${DXVK_HUD:-0}"

if [[ -f /app/share/worldbuilderx/dxvk.conf && -z "${DXVK_CONFIG_FILE:-}" ]]; then
  export DXVK_CONFIG_FILE="/app/share/worldbuilderx/dxvk.conf"
fi

if [[ -n "${DISPLAY:-}" ]]; then
  if [[ -z "${QT_QPA_PLATFORM:-}" ]]; then
    export QT_QPA_PLATFORM="xcb"
  fi
  if [[ -z "${SDL_VIDEODRIVER:-}" && "${QT_QPA_PLATFORM}" == xcb* ]]; then
    export SDL_VIDEODRIVER="x11"
  fi
fi

# Warn if host NVIDIA GPU is present but matching Flatpak GL extension is missing.
if [[ -e /dev/nvidiactl || -e /dev/nvidia0 ]]; then
  icd_roots=()
  for root in /usr/lib* /usr/share/vulkan/icd.d /etc/vulkan/icd.d; do
    if [[ -d "$root" ]]; then
      icd_roots+=("$root")
    fi
  done
  if (( ${#icd_roots[@]} == 0 )) || [[ -z "$(find "${icd_roots[@]}" -name "*nvidia*.json" -print -quit 2>/dev/null)" ]]; then
    echo "WARNING: NVIDIA GPU detected on host, but matching Flatpak GL nvidia extension was not found inside the sandbox." >&2
    echo "WARNING: If startup aborts or crashes in Vulkan initialization, run 'flatpak update' on your host." >&2
  fi
fi

exec /app/bin/WorldBuilderX "$@"
