#!/usr/bin/env bash
# GeneralsX @build GitHubCopilot 13/04/2026 Build Flatpak bundles by compiling inside org.freedesktop.Sdk.
# Usage:
#   ./scripts/build/linux/build-linux-flatpak.sh [preset] [game]
#   game: GeneralsMD (default), Generals, or WorldBuilderX (alias: WorldBuilder)
set -euo pipefail

# GeneralsX @build GitHubCopilot 14/04/2026 Timestamp helper for progress tracking.
ts() { date '+%H:%M:%S'; }
elapsed() {
    local start="$1"
    local end
    end=$(date +%s)
    local diff=$(( end - start ))
    printf '%dm%02ds' $(( diff / 60 )) $(( diff % 60 ))
}

PRESET="${1:-linux64-deploy}"
GAME="${2:-GeneralsMD}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
FLATPAK_DIR="${PROJECT_ROOT}/flatpak"
FLATPAK_BUILD_PARENT="$(readlink -f "${PROJECT_ROOT}/build" 2>/dev/null || echo "${PROJECT_ROOT}/build")"
mkdir -p "${FLATPAK_BUILD_PARENT}"
FLATPAK_BUILD_DIR="${FLATPAK_BUILD_PARENT}/flatpak-builddir"
FLATPAK_REPO_DIR="${FLATPAK_BUILD_PARENT}/flatpak-repo"
if [[ -z "${FLATPAK_STATE_DIR:-}" ]]; then
    if [[ "$(stat -c '%d' "${PROJECT_ROOT}")" != "$(stat -c '%d' "${FLATPAK_BUILD_PARENT}")" ]]; then
        FLATPAK_STATE_DIR="${FLATPAK_BUILD_PARENT}/.flatpak-builder"
    else
        FLATPAK_STATE_DIR="${PROJECT_ROOT}/.flatpak-builder"
    fi
fi
RUNTIME_REPO_URL="${RUNTIME_REPO_URL:-https://flathub.org/repo/flathub.flatpakrepo}"
# GeneralsX @build GitHubCopilot 13/04/2026 Optional hard purge for troubleshooting (drops flatpak-builder cache + workdirs).
GENERALSX_FLATPAK_PURGE_CACHE="${GENERALSX_FLATPAK_PURGE_CACHE:-0}"
# GeneralsX @build GitHubCopilot 14/04/2026 Enable flatpak-builder ccache by default for cross-session object reuse.
GENERALSX_FLATPAK_USE_CCACHE="${GENERALSX_FLATPAK_USE_CCACHE:-1}"
GENERALSX_FLATPAK_DISABLE_ROFILES_FUSE="${GENERALSX_FLATPAK_DISABLE_ROFILES_FUSE:-0}"

case "${GAME}" in
    GeneralsMD)
        MANIFEST="${FLATPAK_DIR}/com.fbraz3.GeneralsXZH.yml"
        APP_ID="com.fbraz3.GeneralsXZH"
        OUTPUT_BUNDLE="${PROJECT_ROOT}/build/linux-x86_64-GeneralsXZH.flatpak"
        FLATPAK_RUNTIME="org.freedesktop.Platform//25.08"
        FLATPAK_SDK="org.freedesktop.Sdk//25.08"
        ;;
    Generals)
        MANIFEST="${FLATPAK_DIR}/com.fbraz3.GeneralsX.yml"
        APP_ID="com.fbraz3.GeneralsX"
        OUTPUT_BUNDLE="${PROJECT_ROOT}/build/linux-x86_64-GeneralsX.flatpak"
        FLATPAK_RUNTIME="org.freedesktop.Platform//25.08"
        FLATPAK_SDK="org.freedesktop.Sdk//25.08"
        ;;
    WorldBuilder|WorldBuilderX)
        MANIFEST="${FLATPAK_DIR}/com.fbraz3.WorldBuilderX.yml"
        APP_ID="com.fbraz3.WorldBuilderX"
        OUTPUT_BUNDLE="${PROJECT_ROOT}/build/linux-x86_64-WorldBuilderX.flatpak"
        FLATPAK_RUNTIME="org.kde.Platform//6.10"
        FLATPAK_SDK="org.kde.Sdk//6.10"
        ;;
    *)
        echo "ERROR: Unsupported game '${GAME}'. Use GeneralsMD, Generals, or WorldBuilderX." >&2
        exit 1
        ;;
esac

BUILD_START=$(date +%s)
echo "[$(ts)] Building Flatpak in SDK for game ${GAME} (preset label: ${PRESET})"

if [[ ! -f "${MANIFEST}" ]]; then
    echo "ERROR: Missing Flatpak manifest ${MANIFEST}" >&2
    exit 1
fi
if ! command -v flatpak-builder >/dev/null 2>&1; then
    echo "ERROR: flatpak-builder is not installed." >&2
    echo "Install with: sudo apt-get install flatpak flatpak-builder" >&2
    exit 1
fi
if ! command -v flatpak >/dev/null 2>&1; then
    echo "ERROR: flatpak is not installed." >&2
    echo "Install with: sudo apt-get install flatpak" >&2
    exit 1
fi

if ! flatpak --user remote-list | awk '{print $1}' | grep -qx "flathub"; then
    echo "[$(ts)] Adding flathub remote for current user..."
    flatpak --user remote-add --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
fi

if ! flatpak --user info "${FLATPAK_RUNTIME}" >/dev/null 2>&1 || \
   ! flatpak --user info "${FLATPAK_SDK}" >/dev/null 2>&1; then
    echo "[$(ts)] Installing required Flatpak runtime (${FLATPAK_RUNTIME}) and SDK (${FLATPAK_SDK}) for current user..."
    flatpak --user install -y flathub "${FLATPAK_RUNTIME}" "${FLATPAK_SDK}"
fi

if [[ "${GENERALSX_FLATPAK_PURGE_CACHE}" == "1" ]]; then
    echo "[$(ts)] Full purge requested (GENERALSX_FLATPAK_PURGE_CACHE=1): removing Flatpak build dirs and local flatpak-builder cache..."
    rm -rf "${FLATPAK_BUILD_DIR}" "${FLATPAK_REPO_DIR}"
    rm -rf "${FLATPAK_STATE_DIR}"
fi

mkdir -p "${FLATPAK_BUILD_DIR}" "${FLATPAK_REPO_DIR}" "${FLATPAK_STATE_DIR}"

echo "[$(ts)] Running flatpak-builder (build inside SDK sandbox)..."
FLATPAK_BUILDER_START=$(date +%s)
BUILDER_ARGS=(
    --verbose
    --user
    --force-clean
    --state-dir="${FLATPAK_STATE_DIR}"
    --repo="${FLATPAK_REPO_DIR}"
    --install-deps-from=flathub
)

if [[ -n "${GENERALS_GIT_OVERRIDE_TAG:-}" ]] || [[ -n "${GENERALS_GIT_OVERRIDE_TSTAMP:-}" ]]; then
    cat > "${PROJECT_ROOT}/.git-override.cmake" <<EOF
set(GENERALS_GIT_OVERRIDE_TAG "${GENERALS_GIT_OVERRIDE_TAG:-}")
set(GENERALS_GIT_OVERRIDE_TSTAMP "${GENERALS_GIT_OVERRIDE_TSTAMP:-0}")
EOF
else
    rm -f "${PROJECT_ROOT}/.git-override.cmake"
fi

if [[ -n "${NGMP_DEFAULT_HOST:-}" ]] || [[ -n "${NGMP_SERVER_HOST:-}" ]] || [[ -n "${NGMP_SERVER_PORT:-}" ]] || [[ -n "${NGMP_USE_SSL:-}" ]] || [[ -n "${NGMP_WEB_PORTAL_URL:-}" ]] || [[ -n "${NGMP_MOTD_URL:-}" ]]; then
    HOST_VAL="${NGMP_SERVER_HOST:-${NGMP_DEFAULT_HOST:-localhost}}"
    PORT_VAL="${NGMP_SERVER_PORT:-9001}"
    SSL_VAL="${NGMP_USE_SSL:-OFF}"
    PORTAL_VAL="${NGMP_WEB_PORTAL_URL:-}"
    MOTD_VAL="${NGMP_MOTD_URL:-}"
    cat > "${PROJECT_ROOT}/cmake/ngmp_env.cmake" <<EOF
set(NGMP_SERVER_HOST "${HOST_VAL}" CACHE STRING "NGMP Server Host" FORCE)
set(NGMP_DEFAULT_HOST "${HOST_VAL}" CACHE STRING "NGMP Server Host" FORCE)
set(NGMP_SERVER_PORT "${PORT_VAL}" CACHE STRING "NGMP Server Port" FORCE)
set(NGMP_USE_SSL "${SSL_VAL}" CACHE STRING "NGMP Use SSL" FORCE)
set(NGMP_WEB_PORTAL_URL "${PORTAL_VAL}" CACHE STRING "NGMP Web Portal URL" FORCE)
set(NGMP_MOTD_URL "${MOTD_VAL}" CACHE STRING "NGMP MOTD URL" FORCE)
EOF
    echo "[$(ts)] Configured NGMP server: ${HOST_VAL}:${PORT_VAL} (SSL: ${SSL_VAL}, WebPortal: ${PORTAL_VAL}, MOTD: ${MOTD_VAL})"
else
    rm -f "${PROJECT_ROOT}/cmake/ngmp_env.cmake"
fi

if [[ "${GENERALSX_FLATPAK_USE_CCACHE}" == "1" ]]; then
    BUILDER_ARGS+=(--ccache)
    echo "[$(ts)] flatpak-builder ccache enabled (GENERALSX_FLATPAK_USE_CCACHE=1)."
else
    echo "[$(ts)] flatpak-builder ccache disabled (GENERALSX_FLATPAK_USE_CCACHE=0)."
fi
if [[ "${GENERALSX_FLATPAK_DISABLE_ROFILES_FUSE}" == "1" ]]; then
    BUILDER_ARGS+=(--disable-rofiles-fuse)
    echo "[$(ts)] flatpak-builder rofiles-fuse disabled (GENERALSX_FLATPAK_DISABLE_ROFILES_FUSE=1)."
fi

echo "Using flatpak-builder state/cache dir: ${FLATPAK_STATE_DIR}"
echo "Set GENERALSX_FLATPAK_PURGE_CACHE=1 for full purge."
echo "Note: flatpak-builder can stay quiet for a while during finalization/export."
echo "Do not interrupt after the last module command unless an explicit error is shown."

flatpak-builder "${BUILDER_ARGS[@]}" \
    "${FLATPAK_BUILD_DIR}" \
    "${MANIFEST}"

echo "[$(ts)] flatpak-builder completed in $(elapsed ${FLATPAK_BUILDER_START}). Building final .flatpak bundle..."
BUNDLE_START=$(date +%s)
flatpak build-bundle --runtime-repo="${RUNTIME_REPO_URL}" "${FLATPAK_REPO_DIR}" "${OUTPUT_BUNDLE}" "${APP_ID}"

echo "[$(ts)] .flatpak bundle created in $(elapsed ${BUNDLE_START}) (total: $(elapsed ${BUILD_START})). Output: ${OUTPUT_BUNDLE}"
echo "Install example:"
echo "  flatpak --user install -y \"${OUTPUT_BUNDLE}\""
