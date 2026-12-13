#!/usr/bin/env bash
# Configure and build Zero Hour WebAssembly (WebGPU + WebGL2) using Docker
# Usage: ./scripts/build/wasm/docker-build-wasm.sh [webgpu|webgl2]

set -euo pipefail

PRESET="${1:-webgpu}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
cd "$PROJECT_ROOT"

if [[ "$PRESET" != "webgpu" && "$PRESET" != "webgl2" ]]; then
    echo "ERROR: Invalid WASM preset '$PRESET' (expected 'webgpu' or 'webgl2')" >&2
    exit 1
fi

LOG_FILE="logs/build_${PRESET}_docker.log"
DOCKER_IMAGE="generalsx/wasm-builder:latest"
CONTAINER_NAME="generalsx-build-${PRESET}"
HOST_UID="$(id -u)"
HOST_GID="$(id -g)"
VCPKG_DIR="${VCPKG_DIR:-${HOME}/.generalsx/vcpkg}"

echo "🐳 Building WebAssembly (preset: ${PRESET})..."
mkdir -p logs "$VCPKG_DIR"

if ! docker image inspect "$DOCKER_IMAGE" &> /dev/null; then
    echo "📦 Building Docker image $DOCKER_IMAGE..."
    ./scripts/env/docker/docker-build-images.sh wasm
fi

BUILD_REAL="$(realpath "$PROJECT_ROOT/build" 2>/dev/null || true)"
BUILD_MOUNT=()
if [[ -n "$BUILD_REAL" && "$BUILD_REAL" != "$PROJECT_ROOT/build" && -d "$BUILD_REAL" ]]; then
    BUILD_MOUNT=(-v "$BUILD_REAL:$BUILD_REAL:z")
fi

docker run --rm \
    --name "$CONTAINER_NAME" \
    --platform linux/amd64 \
    --user "${HOST_UID}:${HOST_GID}" \
    -e HOME=/tmp/generalsx-home \
    -e XDG_CACHE_HOME=/tmp/generalsx-cache \
    -e EM_CACHE=/tmp/emscripten-cache \
    -v "$PROJECT_ROOT:/work:z" \
    ${BUILD_MOUNT[@]+"${BUILD_MOUNT[@]}"} \
    -v "$VCPKG_DIR:/opt/vcpkg:z" \
    -w /work \
    "$DOCKER_IMAGE" \
    bash -c "
        set -e
        mkdir -p \"\$HOME\" \"\$XDG_CACHE_HOME\" \"\$EM_CACHE\"
        source /opt/emsdk/emsdk_env.sh

        if [ ! -x /opt/vcpkg/vcpkg ]; then
            echo '📦 Bootstrapping vcpkg...'
            if [ -f /opt/vcpkg/bootstrap-vcpkg.sh ]; then
                /opt/vcpkg/bootstrap-vcpkg.sh -disableMetrics
            else
                git clone https://github.com/microsoft/vcpkg.git /tmp/vcpkg-bootstrap
                cp -a /tmp/vcpkg-bootstrap/. /opt/vcpkg/
                /opt/vcpkg/bootstrap-vcpkg.sh -disableMetrics
            fi
        fi

        export VCPKG_ROOT=/opt/vcpkg
        export PATH=\"\$EMSCRIPTEN_ROOT:\$PATH\"

        cmake --preset \"${PRESET}\" \
            -DCMAKE_C_COMPILER_LAUNCHER=ccache \
            -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
        cmake --build \"build/${PRESET}\" --target z_generals -j\"\$(nproc)\"
    " 2>&1 | tee "$LOG_FILE"

echo "✅ WASM build complete: build/${PRESET}/GeneralsMD/GeneralsXZH.{js,wasm,data}"
