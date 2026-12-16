#!/usr/bin/env bash
# GeneralsX @feature sam27697 16/12/2026 Find the Steam copy of the game data, copy it into the layout GeneralsX expects, and validate it.
#
# Usage:
#   ./scripts/setup/setup-assets.sh                 Find the Steam copy and set it up
#   ./scripts/setup/setup-assets.sh --from <dir>    Set up from a folder you name
#   ./scripts/setup/setup-assets.sh --validate      Check an existing setup, change nothing
#   ./scripts/setup/setup-assets.sh --help
#
# The script only reads the source folder. In the target it adds files, never
# deletes any, and replaces a file only with --force. It avoids Bash 4 features
# so the same file can serve macOS later.

set -u
set -o pipefail

PROG="setup-assets.sh"
ZH_APPID="2732960"
GENERALS_APPID="2229870"
PARTIAL_SUFFIX=".setup-assets.partial"

DEST_ROOT="${HOME}/GeneralsX"
FROM_PATH=""
FROM_GENERALS=""
MODE="setup"
DRY_RUN=0
FORCE=0
VERBOSE=0

ERRORS=0
WARNINGS=0
FOUND_ZH=0

COUNT_COPY=0
COUNT_SKIP=0
COUNT_DIFFER=0
COUNT_FAILED=0
BYTES_NEEDED=0

WORK_DIR=""

usage() {
    cat <<USAGE
Usage: ${PROG} [options]

Finds your own copy of Command & Conquer Generals Zero Hour, copies the game
data to the folders GeneralsX reads, and checks the result.

  Zero Hour data   -> <dest>/GeneralsZH
  Base game data   -> <dest>/Generals

Options:
  --from <dir>           Game folder to copy from. Skips the Steam search.
                         A Zero Hour folder or a base Generals folder.
  --generals-from <dir>  Base Generals folder, when it is not inside the
                         Zero Hour folder as ZH_Generals.
  --dest <dir>           Target root. Default: ~/GeneralsX
  --validate             Check the target only. Copies nothing.
  --dry-run              Show what would be copied. Writes nothing.
  --force                Replace target files that differ from the source.
  -v, --verbose          Print every file.
  -h, --help             Show this help.

Exit codes: 0 ready, 1 the setup has errors, 2 nothing to set up or bad usage.
USAGE
}

info() { printf '%s\n' "$*"; }
warn() { WARNINGS=$((WARNINGS + 1)); printf 'WARNING: %s\n' "$*" >&2; }
fail() { ERRORS=$((ERRORS + 1)); printf 'ERROR: %s\n' "$*" >&2; }
die() { printf 'ERROR: %s\n' "$2" >&2; exit "$1"; }

trap 'if [ -n "${WORK_DIR}" ] && [ -d "${WORK_DIR}" ]; then rm -rf "${WORK_DIR}"; fi' EXIT

# Prints the physical path of a directory, or nothing when it cannot be entered.
real_dir() {
    ( cd "$1" 2>/dev/null && pwd -P )
}

# Prints the size of a file in bytes. GNU stat first, then BSD stat.
file_size() {
    stat -c %s "$1" 2>/dev/null || stat -f %z "$1" 2>/dev/null
}

# Prints the first entry in directory $1 whose name matches $2 without regard to case.
find_ci() {
    find "$1" -maxdepth 1 -iname "$2" 2>/dev/null | head -n 1
}

# Zero Hour ships *ZH.big archives and the base game does not.
has_zh_archives() {
    [ -d "$1" ] && [ -n "$(find_ci "$1" '*zh.big')" ]
}

has_base_archive() {
    [ -d "$1" ] && [ -n "$(find_ci "$1" 'ini.big')" ]
}

# Prints the values of key $2 in the Valve text file $1.
vdf_values() {
    tr -d '\r' < "$1" \
        | sed -n 's/^[[:space:]]*"'"$2"'"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' \
        | sed 's/\\\\/\\/g'
}

# Prints each Steam root that exists, once, by physical path.
steam_roots() {
    local seen="" candidate real
    for candidate in \
        "${HOME}/.local/share/Steam" \
        "${HOME}/.steam/steam" \
        "${HOME}/.steam/root" \
        "${HOME}/.steam/debian-installation" \
        "${HOME}/.var/app/com.valvesoftware.Steam/.local/share/Steam" \
        "${HOME}/.var/app/com.valvesoftware.Steam/data/Steam" \
        "${HOME}/snap/steam/common/.local/share/Steam"; do
        [ -d "${candidate}/steamapps" ] || continue
        real="$(real_dir "${candidate}")"
        [ -n "${real}" ] || continue
        case "${seen}" in *"|${real}|"*) continue ;; esac
        seen="${seen}|${real}|"
        printf '%s\n' "${real}"
    done
}

# Prints each Steam library folder, once. A root is a library, and its
# libraryfolders.vdf lists the libraries on other drives.
steam_libraries() {
    local seen="" root vdf lib real
    while IFS= read -r root; do
        [ -n "${root}" ] || continue
        {
            printf '%s\n' "${root}"
            for vdf in "${root}/steamapps/libraryfolders.vdf" "${root}/config/libraryfolders.vdf"; do
                [ -f "${vdf}" ] || continue
                vdf_values "${vdf}" "path"
                # Older Steam clients wrote each library as "1" "/path".
                tr -d '\r' < "${vdf}" \
                    | sed -n 's/^[[:space:]]*"[0-9][0-9]*"[[:space:]]*"\(\/.*\)"[[:space:]]*$/\1/p'
            done
        } > "${WORK_DIR}/libraries.raw"
        while IFS= read -r lib; do
            [ -d "${lib}/steamapps" ] || continue
            real="$(real_dir "${lib}")"
            [ -n "${real}" ] || continue
            case "${seen}" in *"|${real}|"*) continue ;; esac
            seen="${seen}|${real}|"
            printf '%s\n' "${real}"
        done < "${WORK_DIR}/libraries.raw"
    done < "${WORK_DIR}/roots"
}

# Prints the install folder of Steam app $1 for every library that has it.
steam_app_dirs() {
    local appid="$1" lib manifest installdir state dir
    while IFS= read -r lib; do
        manifest="${lib}/steamapps/appmanifest_${appid}.acf"
        [ -f "${manifest}" ] || continue
        installdir="$(vdf_values "${manifest}" "installdir" | head -n 1)"
        [ -n "${installdir}" ] || continue
        dir="${lib}/steamapps/common/${installdir}"
        [ -d "${dir}" ] || continue
        state="$(vdf_values "${manifest}" "StateFlags" | head -n 1)"
        if [ "${state}" != "4" ]; then
            warn "Steam reports that the download of app ${appid} is not complete (${dir})."
        fi
        printf '%s\n' "${dir}"
    done < "${WORK_DIR}/libraries"
}

print_no_source_help() {
    cat >&2 <<HELP
ERROR: No copy of the game was found in a Steam library.

To get the files:
  - Install Command & Conquer Generals Zero Hour in Steam. It is a Windows
    title, so Steam Play (Proton) has to be enabled for it.
  - Or copy the game folder from a Windows PC.
Then run this script again, or name the folder:
  ${PROG} --from "/path/to/the/game/folder"

See "Getting the Game Files" in the project wiki for every option.
HELP
}

# Adds one line per source file to the plan: action, size and relative path.
#   $1 source dir   $2 target dir   $3 top-level folder to leave out, or empty
plan_tree() {
    local src="$1" dst="$2" exclude="$3" rel size target tsize
    ( cd "${src}" && find . -type f -print ) > "${WORK_DIR}/files" || return 1
    while IFS= read -r rel; do
        rel="${rel#./}"
        if [ -n "${exclude}" ]; then
            case "${rel}" in "${exclude}/"*) continue ;; esac
        fi
        size="$(file_size "${src}/${rel}")"
        [ -n "${size}" ] || size=0
        target="${dst}/${rel}"
        if [ -f "${target}" ]; then
            tsize="$(file_size "${target}")"
            if [ "${tsize}" = "${size}" ]; then
                COUNT_SKIP=$((COUNT_SKIP + 1))
                continue
            fi
            if [ "${FORCE}" -ne 1 ]; then
                COUNT_DIFFER=$((COUNT_DIFFER + 1))
                warn "${target} differs from the source and was left as it is. Use --force to replace it."
                continue
            fi
        fi
        COUNT_COPY=$((COUNT_COPY + 1))
        BYTES_NEEDED=$((BYTES_NEEDED + size))
        printf '%s\t%s\t%s\t%s\n' "${size}" "${src}" "${dst}" "${rel}" >> "${WORK_DIR}/plan"
    done < "${WORK_DIR}/files"
}

# Copies one file under a temporary name, then renames it, so a file with its
# final name is always complete.
copy_file() {
    local src="$1" target="$2" size="$3" partial copied
    partial="${target}${PARTIAL_SUFFIX}"
    mkdir -p "$(dirname "${target}")" || return 1
    rm -f "${partial}"
    if [ "${CP_REFLINK}" -eq 1 ]; then
        cp -p --reflink=auto "${src}" "${partial}" || { rm -f "${partial}"; return 1; }
    else
        cp -p "${src}" "${partial}" || { rm -f "${partial}"; return 1; }
    fi
    copied="$(file_size "${partial}")"
    if [ "${copied}" != "${size}" ]; then
        rm -f "${partial}"
        return 1
    fi
    mv -f "${partial}" "${target}"
}

human_size() {
    local bytes="$1"
    if [ "${bytes}" -ge 1073741824 ]; then
        printf '%s.%s GB' "$((bytes / 1073741824))" "$(((bytes % 1073741824) * 10 / 1073741824))"
    elif [ "${bytes}" -ge 1048576 ]; then
        printf '%s MB' "$((bytes / 1048576))"
    else
        printf '%s KB' "$(((bytes + 1023) / 1024))"
    fi
}

# Prints the nearest existing parent of path $1.
existing_parent() {
    local path="$1"
    while [ ! -d "${path}" ]; do
        path="$(dirname "${path}")"
    done
    printf '%s\n' "${path}"
}

run_copy() {
    local size src dst rel first_src="" available_kb needed_kb probe

    if [ "${COUNT_COPY}" -eq 0 ]; then
        info "Nothing to copy: ${COUNT_SKIP} file(s) are already in place."
        return 0
    fi

    info "To copy: ${COUNT_COPY} file(s), $(human_size "${BYTES_NEEDED}"). Already in place: ${COUNT_SKIP}."

    if [ "${DRY_RUN}" -eq 1 ]; then
        while IFS="$(printf '\t')" read -r size src dst rel; do
            info "  would copy ${rel} -> ${dst}/"
        done < "${WORK_DIR}/plan"
        info "Dry run: nothing was written."
        return 0
    fi

    mkdir -p "${DEST_ROOT}" || die 1 "Cannot create ${DEST_ROOT}."

    # A reflink copy shares the data blocks with the source, so it is instant
    # and needs no free space. Try one for real instead of guessing from the
    # filesystem type.
    CP_REFLINK=0
    SHARED_BLOCKS=0
    case "$(cp --help 2>/dev/null)" in
        *--reflink*) CP_REFLINK=1 ;;
    esac
    if [ "${CP_REFLINK}" -eq 1 ]; then
        IFS="$(printf '\t')" read -r size src dst rel < "${WORK_DIR}/plan"
        first_src="${src}/${rel}"
        probe="${DEST_ROOT}/.setup-assets.probe"
        rm -f "${probe}"
        if cp --reflink=always "${first_src}" "${probe}" 2>/dev/null; then
            SHARED_BLOCKS=1
        fi
        rm -f "${probe}"
    fi

    if [ "${SHARED_BLOCKS}" -eq 1 ]; then
        info "Source and target share a filesystem that supports reflinks: the copy takes no extra space."
    else
        available_kb="$(df -Pk "${DEST_ROOT}" | awk 'NR == 2 { print $4 }')"
        needed_kb=$((BYTES_NEEDED / 1024 + 1))
        if [ -n "${available_kb}" ] && [ "${needed_kb}" -gt "${available_kb}" ]; then
            die 1 "Not enough free space in ${DEST_ROOT}: $(human_size "${BYTES_NEEDED}") needed, $(human_size "$((available_kb * 1024))") available."
        fi
    fi

    while IFS="$(printf '\t')" read -r size src dst rel; do
        case "${rel}" in
            */*) [ "${VERBOSE}" -eq 1 ] && info "  ${rel}" ;;
            *) info "  ${rel}" ;;
        esac
        if ! copy_file "${src}/${rel}" "${dst}/${rel}" "${size}"; then
            COUNT_FAILED=$((COUNT_FAILED + 1))
            fail "Could not copy ${src}/${rel}"
        fi
    done < "${WORK_DIR}/plan"

    info "Copied $((COUNT_COPY - COUNT_FAILED)) file(s)."
}

# Reports an archive that is a symlink leading out of the target root. The
# Flatpak build can only read inside its allowed folders.
check_symlinks() {
    local dir="$1" root_real="$2" link target target_dir real
    find "${dir}" -maxdepth 1 -type l -iname '*.big' 2>/dev/null > "${WORK_DIR}/links"
    while IFS= read -r link; do
        if [ ! -e "${link}" ]; then
            fail "${link} is a broken link."
            continue
        fi
        target="$(readlink "${link}")"
        case "${target}" in
            /*) target_dir="$(dirname "${target}")" ;;
            *) target_dir="$(dirname "${link}")/$(dirname "${target}")" ;;
        esac
        real="$(real_dir "${target_dir}")"
        case "${real}/" in
            "${root_real}/"*) ;;
            *) fail "${link} is a link to a file outside ${DEST_ROOT}. The Flatpak build cannot read it. Use a real copy." ;;
        esac
    done < "${WORK_DIR}/links"
}

check_archives() {
    local dir="$1" root_real="$2" entry
    find "${dir}" -maxdepth 1 -type f -iname '*.big' -empty 2>/dev/null > "${WORK_DIR}/empty"
    while IFS= read -r entry; do
        fail "${entry} is empty."
    done < "${WORK_DIR}/empty"
    find "${dir}" -type f -name "*${PARTIAL_SUFFIX}" 2>/dev/null > "${WORK_DIR}/partials"
    while IFS= read -r entry; do
        warn "${entry} is left over from an interrupted copy. Run the setup again."
    done < "${WORK_DIR}/partials"
    check_symlinks "${dir}" "${root_real}"
    if [ ! -w "${dir}" ]; then
        warn "${dir} is not writable. The Flatpak launcher places generalsx.big in it at every start."
    fi
}

# Same archives and order as the engine's own language detection.
detect_language() {
    local dir="$1" pair archive language
    for pair in \
        "BrazilianZH.big:brazilian" \
        "EnglishZH.big:english" \
        "GermanZH.big:german" \
        "German2ZH.big:German2" \
        "FrenchZH.big:french" \
        "SpanishZH.big:spanish" \
        "ChineseZH.big:chinese" \
        "KoreanZH.big:korean" \
        "PolishZH.big:polish"; do
        archive="${pair%%:*}"
        language="${pair##*:}"
        if [ -n "$(find_ci "${dir}" "${archive}")" ]; then
            printf '%s (%s)\n' "${language}" "${archive}"
            return 0
        fi
    done
    return 1
}

validate_layout() {
    local zh_dir="${DEST_ROOT}/GeneralsZH" legacy_dir="${DEST_ROOT}/GeneralsMD"
    local generals_dir="${DEST_ROOT}/Generals" root_real zh="" base="" nested archive language

    info ""
    info "Checking ${DEST_ROOT}"

    if [ ! -d "${DEST_ROOT}" ]; then
        fail "${DEST_ROOT} does not exist."
        return
    fi
    root_real="$(real_dir "${DEST_ROOT}")"

    if has_zh_archives "${zh_dir}"; then
        zh="${zh_dir}"
        if has_zh_archives "${legacy_dir}"; then
            warn "${legacy_dir} also holds game data. GeneralsX uses ${zh_dir}; the old folder can be removed once the game runs."
        fi
    elif has_zh_archives "${legacy_dir}"; then
        zh="${legacy_dir}"
        warn "Zero Hour data is in the old folder ${legacy_dir}. It still works, but ${zh_dir} is the current name."
    fi

    if has_base_archive "${generals_dir}"; then
        base="${generals_dir}"
    elif [ -n "${zh}" ]; then
        nested="$(find_ci "${zh}" 'zh_generals')"
        if [ -n "${nested}" ] && has_base_archive "${nested}"; then
            base="${nested}"
        fi
    fi

    if [ -z "${zh}" ] && [ -z "${base}" ]; then
        fail "No game data found. Expected Zero Hour archives in ${zh_dir}."
        return
    fi

    if [ -n "${zh}" ]; then
        FOUND_ZH=1
        info "  Zero Hour data:  ${zh}"
        if [ -z "$(find_ci "${zh}" 'INIZH.big')" ]; then
            fail "INIZH.big is missing from ${zh}. The engine needs it to accept the folder as a Zero Hour install."
        fi
        for archive in W3DZH.big TexturesZH.big MapsZH.big AudioZH.big TerrainZH.big; do
            if [ -z "$(find_ci "${zh}" "${archive}")" ]; then
                warn "${archive} was not found in ${zh}."
            fi
        done
        if language="$(detect_language "${zh}")"; then
            info "  Language:        ${language}"
        else
            warn "No language archive (for example EnglishZH.big) was found in ${zh}."
        fi
        check_archives "${zh}" "${root_real}"
        if [ -z "${base}" ]; then
            fail "Base Generals data is missing. Zero Hour needs it in ${generals_dir} or in ${zh}/ZH_Generals."
        fi
    else
        warn "Zero Hour data was not found in ${zh_dir}. Only the base game is set up."
    fi

    if [ -n "${base}" ]; then
        info "  Base game data:  ${base}"
        check_archives "${base}" "${root_real}"
    fi
}

print_result() {
    local home_real default_root=0 app="com.fbraz3.GeneralsXZH" binary="GeneralsXZH"
    if [ "${FOUND_ZH}" -ne 1 ]; then
        app="com.fbraz3.GeneralsX"
        binary="GeneralsX"
    fi
    info ""
    if [ "${ERRORS}" -gt 0 ]; then
        info "Result: ${ERRORS} error(s), ${WARNINGS} warning(s). The game data is not ready."
        return
    fi
    info "Result: ready, with ${WARNINGS} warning(s)."
    home_real="$(real_dir "${HOME}")"
    case "$(real_dir "${DEST_ROOT}")" in
        "${home_real}/GeneralsX" | "${home_real}/.local/share/GeneralsX") default_root=1 ;;
    esac
    info ""
    if [ "${default_root}" -eq 1 ]; then
        info "Start the game, for example with the Flatpak release:"
        info "  flatpak run ${app}"
    else
        info "${DEST_ROOT} is not a folder GeneralsX looks in by default. Point the game at it:"
        info "  CNC_GENERALS_ZH_PATH=\"${DEST_ROOT}/GeneralsZH\" CNC_GENERALS_PATH=\"${DEST_ROOT}/Generals\" ./${binary}"
        info "The Flatpak build also needs access to the folder:"
        info "  flatpak run --filesystem=\"${DEST_ROOT}\" --env=CNC_GENERALS_ZH_PATH=\"${DEST_ROOT}/GeneralsZH\" --env=CNC_GENERALS_PATH=\"${DEST_ROOT}/Generals\" ${app}"
    fi
    info "At start the engine prints \"[ASSET_ROOT] Selected source=...\" with the folder it uses."
}

# One folder must not contain the other, or the copy would feed on itself.
check_not_nested() {
    local src_real dest_real
    src_real="$(real_dir "$1")"
    dest_real="$(real_dir "$(existing_parent "${DEST_ROOT}")")"
    if [ -d "${DEST_ROOT}" ]; then
        dest_real="$(real_dir "${DEST_ROOT}")"
        case "${src_real}/" in
            "${dest_real}/"*) die 2 "The source ${src_real} is inside the target ${dest_real}. Nothing to copy." ;;
        esac
    fi
    case "${dest_real}/" in
        "${src_real}/"*) die 2 "The target ${DEST_ROOT} is inside the source ${src_real}. Choose another --dest." ;;
    esac
}

run_setup() {
    local zh_src="" generals_src="" nested="" count

    if [ -n "${FROM_PATH}" ]; then
        [ -d "${FROM_PATH}" ] || die 2 "--from: ${FROM_PATH} is not a folder."
        if has_zh_archives "${FROM_PATH}"; then
            zh_src="$(real_dir "${FROM_PATH}")"
        elif has_base_archive "${FROM_PATH}"; then
            generals_src="$(real_dir "${FROM_PATH}")"
        else
            die 2 "--from: no game archives (.big files) in ${FROM_PATH}. Name the folder that holds INIZH.big."
        fi
    else
        steam_roots > "${WORK_DIR}/roots"
        steam_libraries > "${WORK_DIR}/libraries"
        steam_app_dirs "${ZH_APPID}" > "${WORK_DIR}/zh_candidates"
        steam_app_dirs "${GENERALS_APPID}" > "${WORK_DIR}/generals_candidates"

        count="$(grep -c . "${WORK_DIR}/zh_candidates")"
        if [ "${count}" -gt 1 ]; then
            printf 'ERROR: Zero Hour is installed in more than one Steam library:\n' >&2
            sed 's/^/  /' "${WORK_DIR}/zh_candidates" >&2
            die 2 "Choose one with --from <dir>."
        fi
        if [ "${count}" -eq 1 ]; then
            zh_src="$(head -n 1 "${WORK_DIR}/zh_candidates")"
            if ! has_zh_archives "${zh_src}"; then
                warn "Steam lists Zero Hour at ${zh_src}, but the folder holds no Zero Hour archives."
                zh_src=""
            fi
        fi
        count="$(grep -c . "${WORK_DIR}/generals_candidates")"
        if [ "${count}" -ge 1 ]; then
            generals_src="$(head -n 1 "${WORK_DIR}/generals_candidates")"
            has_base_archive "${generals_src}" || generals_src=""
        fi
        if [ -z "${zh_src}" ] && [ -z "${generals_src}" ]; then
            print_no_source_help
            exit 2
        fi
    fi

    # Base game data: the folder named by the user wins, then the copy Steam
    # ships inside Zero Hour, then the separate Steam app.
    if [ -n "${FROM_GENERALS}" ]; then
        has_base_archive "${FROM_GENERALS}" || die 2 "--generals-from: INI.big was not found in ${FROM_GENERALS}."
        generals_src="$(real_dir "${FROM_GENERALS}")"
    fi
    if [ -n "${zh_src}" ]; then
        nested="$(find_ci "${zh_src}" 'zh_generals')"
        if [ -n "${nested}" ] && has_base_archive "${nested}"; then
            [ -n "${FROM_GENERALS}" ] || generals_src="${nested}"
            nested="$(basename "${nested}")"
        else
            nested=""
        fi
    fi

    : > "${WORK_DIR}/plan"
    if [ -n "${zh_src}" ]; then
        info "Zero Hour source:  ${zh_src}"
        check_not_nested "${zh_src}"
        plan_tree "${zh_src}" "${DEST_ROOT}/GeneralsZH" "${nested}" || die 1 "Cannot read ${zh_src}."
    fi
    if [ -n "${generals_src}" ]; then
        info "Base game source:  ${generals_src}"
        check_not_nested "${generals_src}"
        plan_tree "${generals_src}" "${DEST_ROOT}/Generals" "" || die 1 "Cannot read ${generals_src}."
    else
        warn "No base Generals data was found next to Zero Hour. Name it with --generals-from <dir>."
    fi
    info "Target:            ${DEST_ROOT}"
    info ""

    run_copy
    if [ "${DRY_RUN}" -eq 1 ]; then
        return
    fi
    validate_layout
}

need_value() {
    [ "$#" -ge 2 ] || die 2 "$1 needs a value. See --help."
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --from) need_value "$@"; FROM_PATH="$2"; shift ;;
        --from=*) FROM_PATH="${1#*=}" ;;
        --generals-from) need_value "$@"; FROM_GENERALS="$2"; shift ;;
        --generals-from=*) FROM_GENERALS="${1#*=}" ;;
        --dest) need_value "$@"; DEST_ROOT="$2"; shift ;;
        --dest=*) DEST_ROOT="${1#*=}" ;;
        --validate) MODE="validate" ;;
        --dry-run) DRY_RUN=1 ;;
        --force) FORCE=1 ;;
        -v | --verbose) VERBOSE=1 ;;
        -h | --help) usage; exit 0 ;;
        *) usage >&2; die 2 "Unknown option: $1" ;;
    esac
    shift
done

[ -n "${DEST_ROOT}" ] || die 2 "--dest must not be empty."
case "${DEST_ROOT}" in
    /*) ;;
    *) DEST_ROOT="$(pwd)/${DEST_ROOT}" ;;
esac
DEST_ROOT="${DEST_ROOT%/}"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/setup-assets.XXXXXX")" || die 1 "Cannot create a temporary folder."
CP_REFLINK=0

if [ "${MODE}" = "validate" ]; then
    validate_layout
    print_result
else
    run_setup
    if [ "${DRY_RUN}" -eq 1 ]; then
        exit 0
    fi
    print_result
fi

if [ "${ERRORS}" -gt 0 ]; then
    exit 1
fi
exit 0
