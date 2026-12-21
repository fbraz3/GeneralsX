#!/usr/bin/env bash
# Bundle WorldBuilderX + libMapEditorEngine + Qt 6 + external dylibs into a self-signed macOS .app zip archive.
# GeneralsX @feature Meeseeks 15/12/2026 Package self-contained, ad-hoc signed WorldBuilderX.app for macOS ARM64 distribution.
#
# Usage:
#   ./scripts/build/macos/bundle-macos-worldbuilder.sh
#
# Environment:
#   BUILD_DIR                         Override build directory (default: build/macos-vulkan)
#   OUTPUT_ZIP                        Override output zip path (default: macos-arm64-WorldBuilderX.zip)
#   VULKAN_SDK / VULKAN_SDK_ROOT      Explicit Vulkan SDK macOS path (fallback: ~/VulkanSDK/*/macOS)
#   GX_ALLOW_MISSING_VULKAN_IN_BUNDLE Set to 1 to allow bundling without MoltenVK from Vulkan SDK

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${PROJECT_ROOT}/build/macos-vulkan}"
BINARY_SRC="${BUILD_DIR}/Core/WorldBuilderX"
ENGINE_LIB_SRC="${BUILD_DIR}/Core/libMapEditorEngine.dylib"
OUTPUT_ZIP="${OUTPUT_ZIP:-${PROJECT_ROOT}/macos-arm64-WorldBuilderX.zip}"
APP_NAME="WorldBuilderX"
APP_DIR_NAME="${APP_NAME}.app"

if [[ "$(uname -m)" == "arm64" && -d "/opt/homebrew/bin" ]]; then
    export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:${PATH}"
fi

# Validate built binaries
if [[ ! -f "${BINARY_SRC}" ]]; then
    echo "ERROR: Binary not found at ${BINARY_SRC}" >&2
    echo "Build first: cmake --build build/macos-vulkan --target MapEditorEngine MapEditor" >&2
    exit 1
fi
if [[ ! -s "${BINARY_SRC}" ]]; then
    echo "ERROR: Binary at ${BINARY_SRC} is empty - build may have failed" >&2
    exit 1
fi
if [[ ! -f "${ENGINE_LIB_SRC}" ]]; then
    echo "ERROR: Engine library not found at ${ENGINE_LIB_SRC}" >&2
    exit 1
fi
if [[ ! -s "${ENGINE_LIB_SRC}" ]]; then
    echo "ERROR: Engine library at ${ENGINE_LIB_SRC} is empty" >&2
    exit 1
fi

# Locate macdeployqt
MACDEPLOYQT=""
for candidate in \
    "$(command -v macdeployqt 2>/dev/null || true)" \
    "/opt/homebrew/bin/macdeployqt" \
    "/opt/homebrew/opt/qtbase/bin/macdeployqt" \
    "/usr/local/bin/macdeployqt"; do
    if [[ -n "${candidate}" && -x "${candidate}" ]]; then
        MACDEPLOYQT="${candidate}"
        break
    fi
done
if [[ -z "${MACDEPLOYQT}" ]]; then
    echo "ERROR: macdeployqt not found. Install Qt 6 (e.g. brew install qtbase qtsvg)." >&2
    exit 1
fi

# Locate Vulkan SDK (for MoltenVK)
VULKAN_SDK_ROOT="${VULKAN_SDK_ROOT:-}"
if [[ -n "${VULKAN_SDK:-}" && -f "${VULKAN_SDK}/lib/libvulkan.dylib" ]]; then
    VULKAN_SDK_ROOT="${VULKAN_SDK}"
elif [[ -n "${VULKAN_SDK_ROOT}" && -f "${VULKAN_SDK_ROOT}/lib/libvulkan.dylib" ]]; then
    : # pre-exported VULKAN_SDK_ROOT is valid
else
    VULKAN_SDK_ROOT=""
    for sdk_candidate in "${HOME}/VulkanSDK"/*/macOS; do
        if [[ -f "${sdk_candidate}/lib/libvulkan.dylib" ]]; then
            VULKAN_SDK_ROOT="${sdk_candidate}"
        fi
    done
    if [[ -z "${VULKAN_SDK_ROOT}" && -f "/usr/local/lib/libvulkan.dylib" && -f "/usr/local/lib/libMoltenVK.dylib" ]]; then
        VULKAN_SDK_ROOT="/usr/local"
    fi
fi

echo "Bundling ${APP_NAME} (macOS ARM64)"
echo "  Binary:      ${BINARY_SRC}"
echo "  Engine lib:  ${ENGINE_LIB_SRC}"
echo "  macdeployqt: ${MACDEPLOYQT}"
echo "  Vulkan SDK:  ${VULKAN_SDK_ROOT:-<not found>}"

STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "${STAGE_DIR}"' EXIT

APP_DIR="${STAGE_DIR}/${APP_DIR_NAME}"
CONTENTS_DIR="${APP_DIR}/Contents"
MACOS_DIR="${CONTENTS_DIR}/MacOS"
FRAMEWORKS_DIR="${CONTENTS_DIR}/Frameworks"
PLUGINS_DIR="${CONTENTS_DIR}/PlugIns"
RESOURCES_DIR="${CONTENTS_DIR}/Resources"
mkdir -p "${MACOS_DIR}" "${FRAMEWORKS_DIR}" "${PLUGINS_DIR}" "${RESOURCES_DIR}"

echo "  Staging files to ${APP_DIR}..."
cp "${BINARY_SRC}" "${MACOS_DIR}/${APP_NAME}"
chmod +x "${MACOS_DIR}/${APP_NAME}"

cp -L "${ENGINE_LIB_SRC}" "${MACOS_DIR}/libMapEditorEngine.dylib"
chmod +x "${MACOS_DIR}/libMapEditorEngine.dylib"

# Build .icns icon from the original C&C Generals WorldBuilder.ico (32-bit RGBA layers)
ICON_SRC="${PROJECT_ROOT}/GeneralsMD/Code/Tools/WorldBuilder/res/WorldBuilder.ico"
ICON_FILE_ENTRY="WorldBuilderX.icns"
if [[ -f "${ICON_SRC}" ]]; then
    ICON_SRC="${ICON_SRC}" STAGE_DIR="${STAGE_DIR}" python3 - <<'PY'
import os, struct, zlib
ico_path = os.environ["ICON_SRC"]
stage_dir = os.environ["STAGE_DIR"]
data = open(ico_path, "rb").read()
_, _, count = struct.unpack_from("<HHH", data, 0)
best = {}
for i in range(count):
    w, h, _, _, _, bpp, _, off = struct.unpack_from("<BBBBHHII", data, 6 + i * 16)
    w = w or 256
    h = h or 256
    if w == h and w in (16, 32, 48):
        if w not in best or bpp > best[w][0]:
            best[w] = (bpp, off)

def write_png(dim, off, out_path):
    hdr_sz = struct.unpack_from("<I", data, off)[0]
    px = data[off + hdr_sz : off + hdr_sz + dim * dim * 4]
    raw = bytearray()
    for y in range(dim - 1, -1, -1):
        raw.append(0)
        row = px[y * dim * 4 : (y + 1) * dim * 4]
        for x in range(dim):
            b, g, r, a = row[x * 4 : x * 4 + 4]
            raw.extend([r, g, b, a])
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", dim, dim, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    open(out_path, "wb").write(png)

for dim in (16, 32, 48):
    if dim in best and best[dim][0] == 32:
        write_png(dim, best[dim][1], os.path.join(stage_dir, f"wb_icon_{dim}.png"))
PY
    ICON_16="${STAGE_DIR}/wb_icon_16.png"
    ICON_32="${STAGE_DIR}/wb_icon_32.png"
    ICON_48="${STAGE_DIR}/wb_icon_48.png"
    [[ -f "${ICON_16}" ]] || ICON_16="${ICON_48}"
    [[ -f "${ICON_32}" ]] || ICON_32="${ICON_48}"
    ICONSET_DIR="${STAGE_DIR}/WorldBuilderX.iconset"
    mkdir -p "${ICONSET_DIR}"
    if [[ -f "${ICON_48}" ]] && command -v sips >/dev/null 2>&1 && command -v iconutil >/dev/null 2>&1; then
        cp "${ICON_16}" "${ICONSET_DIR}/icon_16x16.png"
        cp "${ICON_32}" "${ICONSET_DIR}/icon_16x16@2x.png"
        cp "${ICON_32}" "${ICONSET_DIR}/icon_32x32.png"
        sips -z 64 64     "${ICON_48}" --out "${ICONSET_DIR}/icon_32x32@2x.png"   >/dev/null 2>&1 || true
        sips -z 128 128   "${ICON_48}" --out "${ICONSET_DIR}/icon_128x128.png"    >/dev/null 2>&1 || true
        sips -z 256 256   "${ICON_48}" --out "${ICONSET_DIR}/icon_128x128@2x.png" >/dev/null 2>&1 || true
        sips -z 256 256   "${ICON_48}" --out "${ICONSET_DIR}/icon_256x256.png"    >/dev/null 2>&1 || true
        sips -z 512 512   "${ICON_48}" --out "${ICONSET_DIR}/icon_256x256@2x.png" >/dev/null 2>&1 || true
        sips -z 512 512   "${ICON_48}" --out "${ICONSET_DIR}/icon_512x512.png"    >/dev/null 2>&1 || true
        sips -z 1024 1024 "${ICON_48}" --out "${ICONSET_DIR}/icon_512x512@2x.png" >/dev/null 2>&1 || true
        if iconutil -c icns "${ICONSET_DIR}" -o "${RESOURCES_DIR}/WorldBuilderX.icns" 2>/dev/null; then
            echo "  + WorldBuilderX.icns (from WorldBuilder.ico)"
        else
            cp "${ICON_48}" "${RESOURCES_DIR}/WorldBuilderX.png"
            ICON_FILE_ENTRY="WorldBuilderX.png"
            echo "  + WorldBuilderX.png (iconutil fallback)"
        fi
    elif [[ -f "${ICON_48}" ]]; then
        cp "${ICON_48}" "${RESOURCES_DIR}/WorldBuilderX.png"
        ICON_FILE_ENTRY="WorldBuilderX.png"
        echo "  + WorldBuilderX.png"
    fi
fi

# Info.plist
cat > "${CONTENTS_DIR}/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>
    <string>WorldBuilderX</string>
    <key>CFBundleDisplayName</key>
    <string>GeneralsX WorldBuilder</string>
    <key>CFBundleIdentifier</key>
    <string>com.generalsx.worldbuilderx</string>
    <key>CFBundleVersion</key>
    <string>0.1.0</string>
    <key>CFBundleShortVersionString</key>
    <string>0.1.0</string>
    <key>CFBundleExecutable</key>
    <string>WorldBuilderX</string>
    <key>CFBundleIconFile</key>
    <string>${ICON_FILE_ENTRY}</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>LSMinimumSystemVersion</key>
    <string>15.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
</dict>
</plist>
PLIST

# Deploy Qt frameworks and plugins without modifying code signatures yet
echo "  + Running macdeployqt..."
DEPLOY_ARGS=(
    "${APP_DIR}"
    "-executable=${MACOS_DIR}/libMapEditorEngine.dylib"
    "-no-strip"
    "-no-codesign"
    "-always-overwrite"
    "-libpath=${BUILD_DIR}"
    "-libpath=${BUILD_DIR}/bin"
    "-libpath=${BUILD_DIR}/_deps/sdl3-build"
    "-libpath=${BUILD_DIR}/_deps/sdl3_image-build"
)
if [[ -n "${VULKAN_SDK_ROOT}" && -d "${VULKAN_SDK_ROOT}/lib" ]]; then
    DEPLOY_ARGS+=("-libpath=${VULKAN_SDK_ROOT}/lib")
fi
"${MACDEPLOYQT}" "${DEPLOY_ARGS[@]}"

# Stage MoltenVK + ICD after macdeployqt so universal slices stay intact
if [[ -n "${VULKAN_SDK_ROOT}" && -f "${VULKAN_SDK_ROOT}/lib/libMoltenVK.dylib" ]]; then
    echo "  + libMoltenVK (from ${VULKAN_SDK_ROOT})"
    cp -L "${VULKAN_SDK_ROOT}/lib/libMoltenVK.dylib" "${FRAMEWORKS_DIR}/libMoltenVK.dylib"
    cat > "${RESOURCES_DIR}/MoltenVK_icd.json" <<'EOF'
{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "../Frameworks/libMoltenVK.dylib",
        "api_version": "1.4.0",
        "is_portability_driver": true
    }
}
EOF
elif [[ "${GX_ALLOW_MISSING_VULKAN_IN_BUNDLE:-0}" != "1" ]]; then
    echo "ERROR: Vulkan SDK not found at ~/VulkanSDK/*/macOS - MoltenVK cannot be bundled." >&2
    echo "  Set VULKAN_SDK or GX_ALLOW_MISSING_VULKAN_IN_BUNDLE=1." >&2
    exit 1
else
    echo "WARNING: Vulkan SDK not found; proceeding without bundled MoltenVK (GX_ALLOW_MISSING_VULKAN_IN_BUNDLE=1)"
fi

# Ensure qt.conf points Qt plugins to Contents/PlugIns
cat > "${RESOURCES_DIR}/qt.conf" <<'EOF'
[Paths]
Plugins = PlugIns
EOF

# Ensure everything inside the staged .app is writable before install_name_tool and codesign
chmod -R u+w "${CONTENTS_DIR}"

# Recursively collect missing external dylibs/frameworks, rewrite install names to @rpath,
# sanitize LC_RPATH, and enforce zero external path leaks.
echo "  + Collecting transitive dependencies and rewriting Mach-O load commands..."
APP_DIR="${APP_DIR}" \
BUILD_DIR="${BUILD_DIR}" \
VULKAN_SDK_LIB="${VULKAN_SDK_ROOT:+${VULKAN_SDK_ROOT}/lib}" \
python3 - <<'PY'
import glob
import os
import re
import shutil
import subprocess
import sys
from collections import deque
from pathlib import Path

app_dir = Path(os.environ["APP_DIR"]).resolve()
contents_dir = app_dir / "Contents"
macos_dir = contents_dir / "MacOS"
frameworks_dir = contents_dir / "Frameworks"
plugins_dir = contents_dir / "PlugIns"
build_dir = os.environ["BUILD_DIR"]
vulkan_lib = os.environ.get("VULKAN_SDK_LIB", "")

forbidden_prefixes = ("/opt/homebrew", "/usr/local", "/Users/", "/Volumes/", build_dir)

search_dirs = [
    str(frameworks_dir),
    str(macos_dir),
    build_dir,
    os.path.join(build_dir, "bin"),
    os.path.join(build_dir, "_deps", "sdl3-build"),
    os.path.join(build_dir, "_deps", "sdl3_image-build"),
]
if vulkan_lib:
    search_dirs.append(vulkan_lib)
search_dirs.extend(["/opt/homebrew/lib", "/usr/local/lib"])
for opt_lib in sorted(glob.glob("/opt/homebrew/opt/*/lib")):
    search_dirs.append(opt_lib)
for opt_lib in sorted(glob.glob("/usr/local/opt/*/lib")):
    search_dirs.append(opt_lib)


def run(cmd, check=True):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=check)


def is_macho(path: Path) -> bool:
    if path.is_symlink() or not path.is_file():
        return False
    res = run(["file", "-b", str(path)], check=False)
    return "Mach-O" in res.stdout


def parse_otool_l(path: Path):
    res = run(["otool", "-l", str(path)])
    load_deps = []
    rpaths = []
    cmd_type = None
    for line in res.stdout.splitlines():
        s = line.strip()
        if s.startswith("cmd "):
            cmd_type = s.split()[1]
        elif cmd_type in ("LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB", "LC_LAZY_LOAD_DYLIB") and s.startswith("name "):
            dep = s[len("name "):].split(" (offset")[0]
            load_deps.append(dep)
        elif cmd_type == "LC_RPATH" and s.startswith("path "):
            rp = s[len("path "):].split(" (offset")[0]
            rpaths.append(rp)
    return load_deps, rpaths


def is_system_dep(dep: str) -> bool:
    return dep.startswith("/System/Library/") or dep.startswith("/usr/lib/")


def resolve_dep(caller: Path, dep: str, caller_rpaths: list[str]) -> str | None:
    loader_dir = str(caller.parent)
    exe_dir = str(macos_dir)

    if dep.startswith("/"):
        return dep if os.path.exists(dep) else None
    if dep.startswith("@loader_path/"):
        cand = os.path.normpath(os.path.join(loader_dir, dep[len("@loader_path/"):]))
        return cand if os.path.exists(cand) else None
    if dep.startswith("@executable_path/"):
        cand = os.path.normpath(os.path.join(exe_dir, dep[len("@executable_path/"):]))
        return cand if os.path.exists(cand) else None
    if dep.startswith("@rpath/"):
        rel = dep[len("@rpath/"):]
        for rp in caller_rpaths:
            expanded = rp.replace("@loader_path", loader_dir).replace("@executable_path", exe_dir)
            cand = os.path.normpath(os.path.join(expanded, rel))
            if os.path.exists(cand):
                return cand
        for sd in search_dirs:
            cand = os.path.normpath(os.path.join(sd, rel))
            if os.path.exists(cand):
                return cand
        base = os.path.basename(rel)
        for sd in search_dirs:
            cand = os.path.normpath(os.path.join(sd, base))
            if os.path.exists(cand):
                return cand
    return None


def make_writable_tree(path: Path):
    if path.is_file() and not path.is_symlink():
        os.chmod(path, os.stat(path).st_mode | 0o200)
    elif path.is_dir():
        os.chmod(path, os.stat(path).st_mode | 0o700)
        for root, dirs, files in os.walk(path):
            for d in dirs:
                dp = os.path.join(root, d)
                if not os.path.islink(dp):
                    os.chmod(dp, os.stat(dp).st_mode | 0o700)
            for f in files:
                fp = os.path.join(root, f)
                if not os.path.islink(fp):
                    os.chmod(fp, os.stat(fp).st_mode | 0o200)


def collect_initial_machos():
    items = []
    for sub in (macos_dir, frameworks_dir, plugins_dir):
        if not sub.exists():
            continue
        for root, _, files in os.walk(sub):
            for f in sorted(files):
                p = Path(root) / f
                if is_macho(p):
                    items.append(p)
    return items


queue = deque(collect_initial_machos())
processed = set()

while queue:
    target = queue.popleft().resolve()
    if target in processed or not target.exists():
        continue
    processed.add(target)

    deps, rpaths = parse_otool_l(target)
    changes = []

    for dep in deps:
        if is_system_dep(dep):
            continue

        fw_match = re.search(r"([^/]+\.framework)/Versions/([^/]+)/(.+)$", dep)
        if fw_match:
            fw_name, fw_ver, fw_sub = fw_match.group(1), fw_match.group(2), fw_match.group(3)
            new_ref = f"@rpath/{fw_name}/Versions/{fw_ver}/{fw_sub}"
            dst_fw = frameworks_dir / fw_name
            dst_bin = dst_fw / "Versions" / fw_ver / fw_sub
            if not dst_bin.exists():
                resolved = resolve_dep(target, dep, rpaths)
                if not resolved:
                    raise RuntimeError(f"Unable to resolve framework dependency '{dep}' for '{target}'")
                src_fw_match = re.match(r"(.+?/[^/]+\.framework)/", resolved)
                if not src_fw_match:
                    raise RuntimeError(f"Unexpected framework path '{resolved}' for '{dep}'")
                src_fw = Path(src_fw_match.group(1))
                if dst_fw.exists():
                    shutil.rmtree(dst_fw)
                shutil.copytree(src_fw, dst_fw, symlinks=True)
                make_writable_tree(dst_fw)
                print(f"    + framework {fw_name} (from {src_fw})")
            if dst_bin.exists() and dst_bin.resolve() not in processed:
                queue.append(dst_bin)
            if dep != new_ref:
                changes.append((dep, new_ref))
            continue

        dep_basename = os.path.basename(dep.split("/")[-1])
        new_ref = f"@rpath/{dep_basename}"
        # Prefer existing file in Contents/Frameworks or Contents/MacOS
        if (frameworks_dir / dep_basename).exists():
            dst_dylib = frameworks_dir / dep_basename
        elif dep_basename == "libMapEditorEngine.dylib" and (macos_dir / dep_basename).exists():
            dst_dylib = macos_dir / dep_basename
        else:
            resolved = resolve_dep(target, dep, rpaths)
            if not resolved:
                raise RuntimeError(f"Unable to resolve dylib dependency '{dep}' for '{target}'")
            dst_dylib = frameworks_dir / dep_basename
            shutil.copy2(os.path.realpath(resolved), dst_dylib)
            make_writable_tree(dst_dylib)
            run(["install_name_tool", "-id", new_ref, str(dst_dylib)])
            print(f"    + dylib {dep_basename} (from {resolved})")

        if dst_dylib.resolve() not in processed:
            queue.append(dst_dylib)
        if dep != new_ref:
            changes.append((dep, new_ref))

    if changes:
        make_writable_tree(target)
        for old_ref, new_ref in changes:
            run(["install_name_tool", "-change", old_ref, new_ref, str(target)])

# Normalize LC_ID_DYLIB and LC_RPATH across every Mach-O binary in the bundle
all_machos = collect_initial_machos()
for macho in all_machos:
    make_writable_tree(macho)
    deps, rpaths = parse_otool_l(macho)

    desired_id = None
    if macho.parent == frameworks_dir and macho.suffix == ".dylib":
        desired_id = f"@rpath/{macho.name}"
    elif macho == macos_dir / "libMapEditorEngine.dylib":
        desired_id = "@rpath/libMapEditorEngine.dylib"
    elif ".framework/" in str(macho):
        fw_m = re.search(r"([^/]+\.framework/Versions/[^/]+/.+)$", str(macho))
        if fw_m:
            desired_id = f"@rpath/{fw_m.group(1)}"

    if desired_id:
        id_out = run(["otool", "-D", str(macho)]).stdout.splitlines()
        cur_id = id_out[1].strip() if len(id_out) >= 2 else None
        if cur_id != desired_id:
            run(["install_name_tool", "-id", desired_id, str(macho)])

    # Delete only non-bundle / external LC_RPATH entries
    unique_rpaths = list(dict.fromkeys(rpaths))
    remaining_rpaths = []
    for rp in unique_rpaths:
        if any(p in rp for p in forbidden_prefixes) or not rp.startswith("@"):
            run(["install_name_tool", "-delete_rpath", rp, str(macho)], check=False)
        else:
            remaining_rpaths.append(rp)

    needs_rpath = (
        any(d.startswith("@rpath/") for d in deps)
        or macho.parent == macos_dir
        or str(macho).startswith(str(plugins_dir))
        or ".framework/" in str(macho)
    )
    if needs_rpath:
        desired_rpaths = ["@executable_path/../Frameworks"]
        if macho.parent == macos_dir and macho.name != "WorldBuilderX":
            desired_rpaths.insert(0, "@loader_path/../Frameworks")
        elif str(macho).startswith(str(plugins_dir)):
            desired_rpaths.insert(0, "@loader_path/../../Frameworks")
        elif macho.parent == frameworks_dir:
            desired_rpaths.insert(0, "@loader_path")
        elif ".framework/" in str(macho):
            desired_rpaths.insert(0, "@loader_path/../../..")

        for rp in desired_rpaths:
            if rp not in remaining_rpaths:
                run(["install_name_tool", "-add_rpath", rp, str(macho)])
                remaining_rpaths.append(rp)

# Strict portability verification pass
leaks = []
for macho in collect_initial_machos():
    deps, rpaths = parse_otool_l(macho)
    for dep in deps:
        if any(dep.startswith(p) for p in forbidden_prefixes):
            leaks.append(f"{macho}: forbidden LC_LOAD_DYLIB '{dep}'")
    for rp in rpaths:
        if any(p in rp for p in forbidden_prefixes):
            leaks.append(f"{macho}: forbidden LC_RPATH '{rp}'")

if leaks:
    print("ERROR: Non-portable Mach-O references remain in bundle:", file=sys.stderr)
    for leak in leaks:
        print(f"  {leak}", file=sys.stderr)
    sys.exit(1)

print(f"  + Verified {len(collect_initial_machos())} Mach-O binaries: zero external path leaks.")
PY

echo "  + Stripping extended attributes and ad-hoc signing every binary/framework/plugin..."
xattr -cr "${APP_DIR}" 2>/dev/null || true

# 1. Sign bundled dylibs under Frameworks and PlugIns
while IFS= read -r -d '' dylib_path; do
    chmod u+w "${dylib_path}"
    codesign --force --sign - "${dylib_path}"
    codesign --verify --strict "${dylib_path}"
done < <(find "${FRAMEWORKS_DIR}" "${PLUGINS_DIR}" -type f -name "*.dylib" -print0)

# 2. Sign every .framework (inner Mach-O executables first, then the .framework bundle)
while IFS= read -r -d '' fw_dir; do
    while IFS= read -r -d '' fw_bin; do
        if file -b "${fw_bin}" | grep -q "Mach-O"; then
            chmod u+w "${fw_bin}"
            codesign --force --sign - "${fw_bin}"
        fi
    done < <(find "${fw_dir}" -type f -print0)
    codesign --force --sign - "${fw_dir}"
    codesign --verify --strict "${fw_dir}"
done < <(find "${FRAMEWORKS_DIR}" -maxdepth 1 -type d -name "*.framework" -print0)

# 3. Sign libMapEditorEngine.dylib and WorldBuilderX executable
chmod u+w "${MACOS_DIR}/libMapEditorEngine.dylib"
codesign --force --sign - "${MACOS_DIR}/libMapEditorEngine.dylib"
codesign --verify --strict "${MACOS_DIR}/libMapEditorEngine.dylib"

chmod u+w "${MACOS_DIR}/${APP_NAME}"
codesign --force --sign - "${MACOS_DIR}/${APP_NAME}"
codesign --verify --strict "${MACOS_DIR}/${APP_NAME}"

# 4. Sign and deeply verify the outer .app bundle
codesign --force --sign - "${APP_DIR}"
codesign --verify --deep --strict --verbose=2 "${APP_DIR}"

echo "  + Creating ${OUTPUT_ZIP}..."
rm -f "${OUTPUT_ZIP}"
(cd "${STAGE_DIR}" && zip -y -q -r "${OUTPUT_ZIP}" "${APP_DIR_NAME}")

echo ""
echo "Bundle complete: ${OUTPUT_ZIP}"
ls -lh "${OUTPUT_ZIP}"
echo "To verify locally:"
echo "  unzip -q ${OUTPUT_ZIP} -d /tmp/verify-worldbuilderx"
echo "  codesign --verify --deep --strict --verbose=2 /tmp/verify-worldbuilderx/${APP_DIR_NAME}"
echo "  open /tmp/verify-worldbuilderx/${APP_DIR_NAME}"
