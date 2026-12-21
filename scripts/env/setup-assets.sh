#!/usr/bin/env bash
# GeneralsX @feature sam27697 16/12/2026 Find the Steam copy of the game data, copy it into the layout GeneralsX expects, and validate it.
#
# Usage:
#   ./scripts/env/setup-assets.sh                 Find the Steam copy and set it up
#   ./scripts/env/setup-assets.sh --from <dir>    Set up from a folder you name
#   ./scripts/env/setup-assets.sh --validate      Check an existing setup, change nothing
#   ./scripts/env/setup-assets.sh --help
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

# The folders the last validation accepted. Empty when there is none.
VALID_ZH=""
VALID_BASE=""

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

# Prints the modification time of a file, as fine as the filesystem keeps it.
file_mtime() {
    stat -c %y "$1" 2>/dev/null || stat -f %Fm "$1" 2>/dev/null
}

# The same two for a source file. A linked source file counts as the file it
# leads to, because that is what gets copied.
source_size() {
    stat -L -c %s "$1" 2>/dev/null || stat -L -f %z "$1" 2>/dev/null
}

source_mtime() {
    stat -L -c %y "$1" 2>/dev/null || stat -L -f %Fm "$1" 2>/dev/null
}

# Prints the first entry in directory $1 whose name matches $2 without regard
# to case. $3 is the kind wanted: f for a file, d for a folder. Links are
# followed, so a link to a file is a file, and a folder named like an archive
# is not an archive.
find_ci() {
    local entry
    find -H "$1" -mindepth 1 -maxdepth 1 -iname "$2" 2>/dev/null | while IFS= read -r entry; do
        case "$3" in
            d) [ -d "${entry}" ] || continue ;;
            *) [ -f "${entry}" ] || continue ;;
        esac
        printf '%s\n' "${entry}"
        break
    done
}

# Zero Hour ships *ZH.big archives and the base game does not.
has_zh_archives() {
    [ -d "$1" ] && [ -n "$(find_ci "$1" '*zh.big' f)" ]
}

has_base_archive() {
    [ -d "$1" ] && [ -n "$(find_ci "$1" 'ini.big' f)" ]
}

# Prints the physical path of file $1 after following every link on the way.
# Prints nothing when the chain cannot be followed.
resolve_file() {
    local path="$1" target dir hops=0
    while [ -L "${path}" ]; do
        hops=$((hops + 1))
        [ "${hops}" -le 40 ] || return 1
        target="$(readlink "${path}")" || return 1
        case "${target}" in
            /*) path="${target}" ;;
            *) path="$(dirname "${path}")/${target}" ;;
        esac
    done
    dir="$(real_dir "$(dirname "${path}")")"
    [ -n "${dir}" ] || return 1
    printf '%s/%s\n' "${dir%/}" "$(basename "${path}")"
}

# Strips redundant slashes and '.' components from absolute path $1 without
# collapsing '..' across potential symlinks.
norm_dots() {
    local rest="${1#/}" out="" part
    while [ -n "${rest}" ]; do
        case "${rest}" in
            */*) part="${rest%%/*}"; rest="${rest#*/}" ;;
            *) part="${rest}"; rest="" ;;
        esac
        [ -n "${part}" ] && [ "${part}" != "." ] || continue
        out="${out}/${part}"
    done
    [ -n "${out}" ] || out="/"
    printf '%s\n' "${out}"
}

# True when directory $1 and every intermediate symlink/component resolves
# hop-by-hop inside resolved root $2 without leaving $2.
dir_stays_inside() {
    local cur_path root_real="$2" dest_norm
    local prefix rest part target next_path restarted hops=0
    cur_path="$(norm_dots "$1")"
    dest_norm="$(norm_dots "${DEST_ROOT%/}")"

    while :; do
        if [ -n "${dest_norm}" ] && [ "${cur_path}" = "${dest_norm}" ]; then
            prefix="${root_real}"
            rest=""
        elif [ -n "${dest_norm}" ] && [ "${#cur_path}" -gt "${#dest_norm}" ] && [ "${cur_path:0:$((${#dest_norm} + 1))}" = "${dest_norm}/" ]; then
            prefix="${root_real}"
            rest="${cur_path:$((${#dest_norm} + 1))}"
        elif [ "${cur_path}" = "${root_real}" ]; then
            prefix="${root_real}"
            rest=""
        elif [ "${#cur_path}" -gt "${#root_real}" ] && [ "${cur_path:0:$((${#root_real} + 1))}" = "${root_real}/" ]; then
            prefix="${root_real}"
            rest="${cur_path:$((${#root_real} + 1))}"
        else
            return 1
        fi

        restarted=0
        while [ -n "${rest}" ]; do
            case "${rest}" in
                */*) part="${rest%%/*}"; rest="${rest#*/}" ;;
                *) part="${rest}"; rest="" ;;
            esac
            [ -n "${part}" ] && [ "${part}" != "." ] || continue
            if [ "${part}" = ".." ]; then
                [ "${prefix}" != "${root_real}" ] || return 1
                prefix="${prefix%/*}"
                [ -n "${prefix}" ] || return 1
                continue
            fi
            prefix="${prefix}/${part}"
            if [ -L "${prefix}" ]; then
                hops=$((hops + 1))
                [ "${hops}" -le 40 ] || return 1
                target="$(readlink "${prefix}")" || return 1
                case "${target}" in
                    /*) next_path="${target}" ;;
                    *) next_path="${prefix%/*}/${target}" ;;
                esac
                if [ -n "${rest}" ]; then
                    cur_path="$(norm_dots "${next_path%/}/${rest}")"
                else
                    cur_path="$(norm_dots "${next_path%/}")"
                fi
                restarted=1
                break
            fi
        done
        [ "${restarted}" -eq 1 ] || break
    done

    [ -d "${prefix}" ] || return 1
    if [ "${prefix}" = "${root_real}" ] || { [ "${#prefix}" -gt "${#root_real}" ] && [ "${prefix:0:$((${#root_real} + 1))}" = "${root_real}/" ]; }; then
        return 0
    fi
    return 1
}

# True when symlink $1 and every intermediate hop (and parent directory)
# stays inside resolved root $2, so Flatpak can read it.
link_stays_inside() {
    local path="$1" root_real="$2" target dir hops=0
    while [ -L "${path}" ]; do
        hops=$((hops + 1))
        [ "${hops}" -le 40 ] || return 1
        dir="$(dirname "${path}")"
        dir_stays_inside "${dir}" "${root_real}" || return 1
        target="$(readlink "${path}")" || return 1
        case "${target}" in
            /*) path="${target}" ;;
            *) path="${dir}/${target}" ;;
        esac
    done
    dir_stays_inside "$(dirname "${path}")" "${root_real}"
}

# Prints $1 escaped for safe use inside POSIX shell double quotes.
shell_dq() {
    printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g; s/\$/\\$/g; s/`/\\`/g'
}

# Rejects paths containing literal tabs or newlines that would break plan records.
check_safe_path() {
    case "$2" in
        *$'\t'*|*$'\n'*) die 2 "$1 must not contain tabs or newlines." ;;
    esac
}

# True when target $2 already holds the content of source file $1 of size $3.
same_content() {
    [ "$(file_size "$2")" = "$3" ] || return 1
    cmp -s "$1" "$2"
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
    local appid="$1" lib manifest installdir state common_real dir dir_real
    while IFS= read -r lib; do
        manifest="${lib}/steamapps/appmanifest_${appid}.acf"
        [ -f "${manifest}" ] || continue
        installdir="$(vdf_values "${manifest}" "installdir" | head -n 1)"
        case "${installdir}" in
            "" | "." | ".." | */* | *\\*)
                warn "Steam manifest ${manifest} has an invalid installdir '${installdir}'; skipping."
                continue
                ;;
        esac
        common_real="$(real_dir "${lib}/steamapps/common")"
        [ -n "${common_real}" ] || continue
        dir="${lib}/steamapps/common/${installdir}"
        [ -d "${dir}" ] || continue
        dir_real="$(real_dir "${dir}")"
        case "${dir_real}" in
            "${common_real%/}/"*) ;;
            *)
                warn "Steam install directory ${dir} resolves outside ${common_real}; skipping."
                continue
                ;;
        esac
        state="$(vdf_values "${manifest}" "StateFlags" | head -n 1)"
        if [ "${state}" != "4" ]; then
            warn "Steam reports that the download of app ${appid} is not complete (${dir})."
        fi
        printf '%s\n' "${dir_real}"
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

# Rejects linked directories in source $1 that resolve inside (or contain) the
# destination, before find -L descends into them. Skips top-level $2 if set.
# GeneralsX @bugfix felipebraz 18/12/2026 Reject linked source directories that enter destination
check_source_dirs() {
    local src_root="$1" exclude="$2" dest_real="" dest_check=""
    local queue_file="${WORK_DIR}/dir_queue"
    local next_file="${WORK_DIR}/dir_queue.next"
    local entries_file="${WORK_DIR}/dir_entries"
    local seen="|"
    local cur entry entry_real is_root=1

    if [ -d "${DEST_ROOT}" ]; then
        dest_real="$(real_dir "${DEST_ROOT}")"
        dest_check="${dest_real}"
    else
        local parent suffix="" probe="${DEST_ROOT}"
        while [ ! -d "${probe}" ] && [ "${probe}" != "/" ]; do
            suffix="/$(basename "${probe}")${suffix}"
            probe="$(dirname "${probe}")"
        done
        parent="$(real_dir "${probe}")"
        dest_check="${parent%/}${suffix}"
    fi

    printf '%s\n' "${src_root}" > "${queue_file}"
    while [ -s "${queue_file}" ]; do
        : > "${next_file}"
        while IFS= read -r cur; do
            find -H "${cur}" -mindepth 1 -maxdepth 1 2>/dev/null > "${entries_file}"
            while IFS= read -r entry; do
                [ -d "${entry}" ] || continue
                if [ "${is_root}" -eq 1 ] && [ -n "${exclude}" ] && [ "$(basename "${entry}")" = "${exclude}" ]; then
                    continue
                fi
                entry_real="$(real_dir "${entry}")"
                [ -n "${entry_real}" ] || continue
                if [ -n "${dest_real}" ]; then
                    case "${entry_real}/" in
                        "${dest_real}/"*)
                            die 2 "${entry} leads into the target ${dest_real} through a link. Remove the link and run the setup again."
                            ;;
                    esac
                fi
                case "${dest_check}/" in
                    "${entry_real}/"*)
                        die 2 "${entry} leads to ${entry_real}, which contains the target ${DEST_ROOT}. Remove the link and run the setup again."
                        ;;
                esac
                case "${seen}" in
                    *"|${entry_real}|"*) continue ;;
                esac
                seen="${seen}${entry_real}|"
                printf '%s\n' "${entry}" >> "${next_file}"
            done < "${entries_file}"
            is_root=0
        done < "${queue_file}"
        mv "${next_file}" "${queue_file}"
    done
    rm -f "${queue_file}" "${next_file}" "${entries_file}"
}

# Adds one line per source file to the plan: action, size and relative path.
#   $1 source dir   $2 target dir   $3 top-level folder to leave out, or empty
plan_tree() {
    local src="$1" dst="$2" exclude="$3" rel size target dest_real="" src_file_real
    check_source_dirs "${src}" "${exclude}"
    if [ -d "${DEST_ROOT}" ]; then
        dest_real="$(real_dir "${DEST_ROOT}")"
    fi
    # -L: a linked file or folder in the source is copied as what it leads to,
    # the same way the source folder was recognized.
    if [ -n "${exclude}" ]; then
        ( cd "${src}" && find -L . \( -path "./${exclude}" -o -path "./${exclude}/*" \) -prune -o -type f -print0 ) > "${WORK_DIR}/files" || return 1
    else
        ( cd "${src}" && find -L . -type f -print0 ) > "${WORK_DIR}/files" || return 1
    fi
    while IFS= read -r -d '' rel; do
        rel="${rel#./}"
        if [ -n "${exclude}" ]; then
            case "${rel}" in "${exclude}/"*) continue ;; esac
        fi
        case "${rel}" in
            *$'\t'*|*$'\n'*) fail "${src}/${rel} contains a tab or newline in its name and cannot be planned."; continue ;;
        esac
        # Reject linked source files whose backing file lives inside the target,
        # so replacing another destination entry under --force cannot alter the source.
        if [ -n "${dest_real}" ] && [ -L "${src}/${rel}" ]; then
            src_file_real="$(resolve_file "${src}/${rel}")"
            if [ -n "${src_file_real}" ]; then
                case "${src_file_real}" in
                    "${dest_real%/}/"*)
                        die 2 "${src}/${rel} leads into the target ${dest_real} through a link. Remove the link and run the setup again."
                        ;;
                esac
            fi
        fi
        size="$(source_size "${src}/${rel}")"
        [ -n "${size}" ] || size=0
        target="${dst}/${rel}"
        if [ -d "${target}" ]; then
            fail "${target} is a folder where the game needs a file. Move the folder away and run the setup again."
            continue
        fi
        if [ -L "${target}" ] || { [ -e "${target}" ] && [ ! -f "${target}" ]; }; then
            if [ "${FORCE}" -ne 1 ]; then
                COUNT_DIFFER=$((COUNT_DIFFER + 1))
                warn "${target} is not a regular file and was left as it is. Use --force to replace it."
                continue
            fi
        elif [ -f "${target}" ]; then
            if same_content "${src}/${rel}" "${target}" "${size}"; then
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
# final name is always complete. The temporary name is new every time, so no
# file that is already in the target is touched.
copy_file() {
    local src="$1" target="$2" size="$3" partial copied
    # mv would put the file inside a folder that has the target's name.
    [ ! -d "${target}" ] || return 1
    mkdir -p "$(dirname "${target}")" || return 1
    partial="$(mktemp "${target}${PARTIAL_SUFFIX}.XXXXXX")" || return 1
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
    if [ "${FORCE}" -eq 1 ]; then
        if mv -f -T "${partial}" "${target}" 2>/dev/null; then
            return 0
        fi
        if [ -d "${target}" ] || ! mv -f "${partial}" "${target}"; then
            rm -f "${partial}"
            return 1
        fi
        return 0
    fi
    if ln -T "${partial}" "${target}" 2>/dev/null; then
        rm -f "${partial}"
        return 0
    fi
    if [ -e "${target}" ] || [ -L "${target}" ] || [ -d "${target}" ]; then
        rm -f "${partial}"
        return 1
    fi
    if mv -n -T "${partial}" "${target}" 2>/dev/null; then
        if [ -e "${partial}" ]; then
            rm -f "${partial}"
            return 1
        fi
        return 0
    fi
    if [ ! -d "${target}" ] && mv -n "${partial}" "${target}" 2>/dev/null; then
        if [ -e "${partial}" ]; then
            rm -f "${partial}"
            return 1
        fi
        return 0
    fi
    rm -f "${partial}"
    return 1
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

# Stops when a planned file would land inside a source folder. That happens
# when a folder in the target is a link into the source, and --force would then
# overwrite the files the copy reads from.
#   $1 Zero Hour source or empty   $2 base game source or empty
check_target_dirs() {
    local size src dst rel dir real origin dest_real
    if [ -d "${DEST_ROOT}" ]; then
        dest_real="$(real_dir "${DEST_ROOT}")"
    else
        dest_real="$(real_dir "$(existing_parent "${DEST_ROOT}")")"
    fi
    while IFS="$(printf '\t')" read -r size src dst rel; do
        dirname "${dst}/${rel}"
    done < "${WORK_DIR}/plan" | sort -u > "${WORK_DIR}/target_dirs"
    while IFS= read -r dir; do
        real="$(real_dir "$(existing_parent "${dir}")")"
        for origin in "$1" "$2"; do
            [ -n "${origin}" ] || continue
            case "${real}/" in
                "${origin}/"*) die 2 "${dir} leads into the source folder ${origin} through a link. Remove the link and run the setup again." ;;
            esac
        done
        case "${real}/" in
            "${dest_real}/"*) ;;
            *) die 2 "${dir} leads outside the target ${DEST_ROOT} through a link. Remove the link and run the setup again." ;;
        esac
    done < "${WORK_DIR}/target_dirs"
}

# True when a copy from source file $1 to target directory $2 shares the data
# blocks with the source. Tries one planned file for real instead of guessing
# from the filesystem type.
shares_blocks() {
    local src_file="$1" probe_dir="$2" probe shared=1
    mkdir -p "${probe_dir}" || return 1
    probe="$(mktemp "${probe_dir}/.setup-assets.probe.XXXXXX")" || return 1
    if cp --reflink=always "${src_file}" "${probe}" 2>/dev/null; then
        shared=0
    fi
    rm -f "${probe}"
    return "${shared}"
}

run_copy() {
    local size src dst rel available_kb needed_kb mount_dir fs_id
    local fs_seen="|" fs_bytes reflink_count=0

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
    # and needs no free space. Probe each planned file individually so differing
    # checksum policies (e.g. COW vs NOCOW on btrfs) or linked files on another
    # filesystem never inherit another file's exemption.
    CP_REFLINK=0
    case "$(cp --help 2>/dev/null)" in
        *--reflink*) CP_REFLINK=1 ;;
    esac
    : > "${WORK_DIR}/fs_needed"
    while IFS="$(printf '\t')" read -r size src dst rel; do
        mount_dir="$(existing_parent "$(dirname "${dst}/${rel}")")"
        if [ "${CP_REFLINK}" -eq 1 ] && shares_blocks "${src}/${rel}" "${mount_dir}"; then
            reflink_count=$((reflink_count + 1))
            continue
        fi
        fs_id="$(df -Pk "${mount_dir}" 2>/dev/null | awk 'NR == 2 { print $1 }')"
        [ -n "${fs_id}" ] || fs_id="default"
        printf '%s\t%s\t%s\n' "${fs_id}" "${mount_dir}" "${size}" >> "${WORK_DIR}/fs_needed"
    done < "${WORK_DIR}/plan"
    if [ "${reflink_count}" -gt 0 ]; then
        info "${reflink_count} file(s) can share blocks via reflinks and take no extra space."
    fi

    while IFS="$(printf '\t')" read -r fs_id mount_dir size; do
        case "${fs_seen}" in
            *"|${fs_id}|"*) continue ;;
        esac
        fs_seen="${fs_seen}${fs_id}|"
        fs_bytes="$(FS_ID="${fs_id}" awk -F '\t' '$1 == ENVIRON["FS_ID"] { sum += $3 } END { printf "%.0f\n", sum }' "${WORK_DIR}/fs_needed")"
        if [ "${fs_bytes}" -gt 0 ]; then
            available_kb="$(df -Pk "${mount_dir}" | awk 'NR == 2 { print $4 }')"
            needed_kb=$((fs_bytes / 1024 + 1))
            if [ -n "${available_kb}" ] && [ "${needed_kb}" -gt "${available_kb}" ]; then
                die 1 "Not enough free space in ${mount_dir}: $(human_size "${fs_bytes}") needed, $(human_size "$((available_kb * 1024))") available."
            fi
        fi
    done < "${WORK_DIR}/fs_needed"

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

# Checks every archive in a folder: a broken link, an empty file, and a link
# that ends outside the target root, which the Flatpak build cannot read. A
# linked archive is judged by the file at the end of the chain.
# Scans $1 and any accepted internal directory aliases inside $2 for leftover
# partial files, guarding against symlink loops and external targets.
scan_partials() {
    local start_dir="$1" root_real="$2"
    local queue_file="${WORK_DIR}/partial_queue"
    local next_file="${WORK_DIR}/partial_queue.next"
    local entries_file="${WORK_DIR}/partial_entries"
    local seen="|" cur cur_real entry entry_real

    cur_real="$(real_dir "${start_dir}")"
    [ -n "${cur_real}" ] || return 0
    seen="${seen}${cur_real}|"
    printf '%s\n' "${start_dir}" > "${queue_file}"
    while [ -s "${queue_file}" ]; do
        : > "${next_file}"
        while IFS= read -r cur; do
            find -H "${cur}" -mindepth 1 -maxdepth 1 2>/dev/null > "${entries_file}"
            while IFS= read -r entry; do
                if [ -d "${entry}" ]; then
                    if [ -L "${entry}" ] && ! dir_stays_inside "${entry}" "${root_real}"; then
                        continue
                    fi
                    entry_real="$(real_dir "${entry}")"
                    [ -n "${entry_real}" ] || continue
                    case "${seen}" in
                        *"|${entry_real}|"*) continue ;;
                    esac
                    seen="${seen}${entry_real}|"
                    printf '%s\n' "${entry}" >> "${next_file}"
                elif [ -f "${entry}" ]; then
                    case "$(basename "${entry}")" in
                        *"${PARTIAL_SUFFIX}."*)
                            warn "${entry} is left over from an interrupted copy. Delete it and run the setup again."
                            ;;
                    esac
                fi
            done < "${entries_file}"
        done < "${queue_file}"
        mv "${next_file}" "${queue_file}"
    done
    rm -f "${queue_file}" "${next_file}" "${entries_file}"
}

check_archives() {
    local dir="$1" root_real="$2" entry base_name lower_name seen_names="|"
    find -H "${dir}" -mindepth 1 -maxdepth 1 -iname '*.big' -print0 2>/dev/null > "${WORK_DIR}/archives"
    while IFS= read -r -d '' entry; do
        if [ -L "${entry}" ] && [ ! -e "${entry}" ]; then
            fail "${entry} is a broken link."
            continue
        fi
        [ -f "${entry}" ] || continue
        if [ ! -s "${entry}" ]; then
            fail "${entry} is empty."
        fi
        if [ -L "${entry}" ]; then
            if ! link_stays_inside "${entry}" "${root_real}"; then
                fail "${entry} is a link to a file outside ${DEST_ROOT}. The Flatpak build cannot read it. Use a real copy."
            fi
        fi
        base_name="$(basename "${entry}")"
        lower_name="$(printf '%s.' "${base_name}" | tr '[:upper:]' '[:lower:]')"
        lower_name="${lower_name%.}"
        lower_name="${lower_name//%/%%}"
        lower_name="${lower_name//|/%p}"
        case "${seen_names}" in
            *"|${lower_name}|"*)
                fail "${entry} has the same name apart from letter case as another archive in ${dir}. Remove the old one so the engine does not load the wrong archive."
                ;;
            *)
                seen_names="${seen_names}${lower_name}|"
                ;;
        esac
    done < "${WORK_DIR}/archives"
    scan_partials "${dir}" "${root_real}"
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
        "PolishZH.big:polish" \
        "German2.big:German2"; do
        archive="${pair%%:*}"
        language="${pair##*:}"
        if [ -n "$(find_ci "${dir}" "${archive}" f)" ]; then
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

    if [ -n "${zh}" ]; then
        if ! dir_stays_inside "${zh}" "${root_real}"; then
            fail "${zh} is a link outside ${DEST_ROOT}. The Flatpak build cannot read it."
        fi
    fi
    if has_base_archive "${generals_dir}"; then
        base="${generals_dir}"
    elif [ -n "${zh}" ]; then
        nested="$(find_ci "${zh}" 'zh_generals' d)"
        if [ -n "${nested}" ] && has_base_archive "${nested}"; then
            base="${nested}"
        fi
    fi
    if [ -n "${base}" ]; then
        if ! dir_stays_inside "${base}" "${root_real}"; then
            fail "${base} is a link outside ${DEST_ROOT}. The Flatpak build cannot read it."
        fi
    fi
    VALID_ZH="${zh}"
    VALID_BASE="${base}"

    if [ -z "${zh}" ] && [ -z "${base}" ]; then
        fail "No game data found. Expected Zero Hour archives in ${zh_dir}."
        return
    fi

    if [ -n "${zh}" ]; then
        info "  Zero Hour data:  ${zh}"
        if [ -z "$(find_ci "${zh}" 'INIZH.big' f)" ]; then
            fail "INIZH.big is missing from ${zh}. The engine needs it to accept the folder as a Zero Hour install."
        fi
        for archive in W3DZH.big TexturesZH.big MapsZH.big AudioZH.big TerrainZH.big; do
            if [ -z "$(find_ci "${zh}" "${archive}" f)" ]; then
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
    local env_native="" env_flatpak="" shadowed=0
    if [ -z "${VALID_ZH}" ]; then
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
        "${home_real}/GeneralsX") default_root=1 ;;
        "${home_real}/.local/share/GeneralsX")
            if [ -n "${VALID_ZH}" ] && { [ -d "${HOME}/GeneralsX/GeneralsZH" ] || [ -d "${HOME}/GeneralsX/GeneralsMD" ]; }; then
                shadowed=1
            fi
            if [ -n "${VALID_BASE}" ] && [ -d "${HOME}/GeneralsX/Generals" ]; then
                shadowed=1
            fi
            if [ "${shadowed}" -eq 0 ]; then
                default_root=1
            fi
            ;;
    esac
    info ""
    if [ "${default_root}" -eq 1 ]; then
        info "Start the game, for example with the Flatpak release:"
        info "  flatpak run ${app}"
    else
        # Name the folders the check accepted, which can be the old GeneralsMD
        # folder or a base game nested in the Zero Hour folder.
        if [ -n "${VALID_ZH}" ]; then
            local q_zh
            q_zh="$(shell_dq "${VALID_ZH}")"
            env_native="CNC_GENERALS_ZH_PATH=\"${q_zh}\" "
            env_flatpak="--env=CNC_GENERALS_ZH_PATH=\"${q_zh}\" "
        fi
        if [ -n "${VALID_BASE}" ]; then
            local q_base
            q_base="$(shell_dq "${VALID_BASE}")"
            env_native="${env_native}CNC_GENERALS_PATH=\"${q_base}\" "
            env_flatpak="${env_flatpak}--env=CNC_GENERALS_PATH=\"${q_base}\" "
        fi
        if [ "${shadowed}" -eq 1 ]; then
            info "${home_real}/GeneralsX also exists and the launcher prefers it. Point the game at this copy:"
        else
            info "${DEST_ROOT} is not a folder GeneralsX looks in by default. Point the game at it:"
        fi
        info "  ${env_native}./${binary}"
        info "The Flatpak build also needs access to the folder:"
        info "  flatpak run --filesystem=\"$(shell_dq "${DEST_ROOT}")\" ${env_flatpak}${app}"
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
        while IFS= read -r candidate; do
            if has_base_archive "${candidate}"; then
                generals_src="${candidate}"
                break
            fi
        done < "${WORK_DIR}/generals_candidates"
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
        nested="$(find_ci "${zh_src}" 'zh_generals' d)"
        if [ -n "${nested}" ] && has_base_archive "${nested}"; then
            [ -n "${FROM_GENERALS}" ] || generals_src="${nested}"
            nested="$(basename "${nested}")"
        else
            nested=""
        fi
    fi

    # Physical paths, so that the checks below compare like with like.
    [ -z "${zh_src}" ] || zh_src="$(real_dir "${zh_src}")"
    [ -z "${generals_src}" ] || generals_src="$(real_dir "${generals_src}")"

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

    check_target_dirs "${zh_src}" "${generals_src}"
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
check_safe_path "--dest" "${DEST_ROOT}"
[ -z "${FROM_PATH}" ] || check_safe_path "--from" "${FROM_PATH}"
[ -z "${FROM_GENERALS}" ] || check_safe_path "--generals-from" "${FROM_GENERALS}"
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
    if [ "${DRY_RUN}" -ne 1 ]; then
        print_result
    fi
fi

if [ "${ERRORS}" -gt 0 ]; then
    exit 1
fi
exit 0
