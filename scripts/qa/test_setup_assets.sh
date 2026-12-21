#!/usr/bin/env bash
# Automated test suite for setup-assets.sh
#
# Builds small fake Steam libraries in a temporary home folder. No game data is needed.
#
# Usage:
#   ./scripts/qa/test_setup_assets.sh

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SETUP_SCRIPT="${SCRIPT_DIR}/../env/setup-assets.sh"

# Every fixture path starts with TEST_DIR, so an empty value would write to /.
TEST_DIR="$(mktemp -d -t test_setup_assets_XXXXXX)" || TEST_DIR=""
if [ -z "$TEST_DIR" ] || [ ! -d "$TEST_DIR" ]; then
  echo "ERROR: Cannot create a temporary folder." >&2
  exit 1
fi
trap 'rm -rf "$TEST_DIR"' EXIT

ZH_FOLDER="Command & Conquer Generals - Zero Hour"

pass_count=0
fail_count=0
OUTPUT=""
STATUS=0

pass() {
  echo "  [PASS] $1"
  pass_count=$((pass_count + 1))
}

fail() {
  echo "  [FAIL] $1" >&2
  fail_count=$((fail_count + 1))
}

assert_equals() {
  if [ "$2" = "$3" ]; then pass "$1"; else fail "$1 -> expected '$2', got '$3'"; fi
}

assert_file() {
  if [ -f "$2" ]; then pass "$1"; else fail "$1 -> missing file $2"; fi
}

assert_missing() {
  if [ ! -e "$2" ]; then pass "$1"; else fail "$1 -> $2 should not exist"; fi
}

assert_output() {
  case "$OUTPUT" in
    *"$2"*) pass "$1" ;;
    *) fail "$1 -> output lacks '$2'" ;;
  esac
}

# Runs the script with HOME set to $1 and keeps its output and exit code.
run_setup() {
  local home="$1"
  shift
  OUTPUT="$(HOME="$home" "$SETUP_SCRIPT" "$@" 2>&1)"
  STATUS=$?
}

# Creates a Zero Hour folder the way Steam lays it out, with the base game nested inside.
make_zh_folder() {
  local dir="$1"
  mkdir -p "$dir/Data/Movies" "$dir/ZH_Generals/Data"
  for name in INIZH.big W3DZH.big TexturesZH.big MapsZH.big AudioZH.big TerrainZH.big EnglishZH.big; do
    printf 'zero hour %s' "$name" > "$dir/$name"
  done
  printf 'movie' > "$dir/Data/Movies/intro.bik"
  printf 'windows binary' > "$dir/generals.exe"
  for name in INI.big W3D.big English.big; do
    printf 'base game %s' "$name" > "$dir/ZH_Generals/$name"
  done
  printf 'base data' > "$dir/ZH_Generals/Data/base.dat"
}

# Registers app 2732960 in library $1, with the given StateFlags.
make_manifest() {
  local library="$1" state="$2"
  mkdir -p "$library/steamapps/common"
  printf '"AppState"\n{\n\t"appid"\t\t"2732960"\n\t"name"\t\t"Command & Conquer Generals Zero Hour"\n\t"StateFlags"\t\t"%s"\n\t"installdir"\t\t"%s"\n}\n' \
    "$state" "$ZH_FOLDER" > "$library/steamapps/appmanifest_2732960.acf"
}

# Writes libraryfolders.vdf in Steam root $1, listing the root and library $2.
make_library_list() {
  local root="$1" second="$2"
  mkdir -p "$root/steamapps"
  printf '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"apps"\n\t\t{\n\t\t\t"228980"\t\t"1"\n\t\t}\n\t}\n\t"1"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n}\n' \
    "$root" "$second" > "$root/steamapps/libraryfolders.vdf"
}

echo "Running tests for setup-assets.sh..."

# Test 1: the game sits in a second Steam library that only libraryfolders.vdf names
HOME1="${TEST_DIR}/home1"
ROOT1="${HOME1}/.local/share/Steam"
LIB1="${TEST_DIR}/drive two/SteamLibrary"
mkdir -p "${HOME1}/.steam"
make_library_list "$ROOT1" "$LIB1"
ln -s "$ROOT1" "${HOME1}/.steam/steam"
make_manifest "$LIB1" 4
make_zh_folder "${LIB1}/steamapps/common/${ZH_FOLDER}"
run_setup "$HOME1"
assert_equals "Steam library on another drive: exit code" "0" "$STATUS"
assert_file "Zero Hour archive copied" "${HOME1}/GeneralsX/GeneralsZH/INIZH.big"
assert_file "Nested file copied" "${HOME1}/GeneralsX/GeneralsZH/Data/Movies/intro.bik"
assert_file "Base game copied to its own folder" "${HOME1}/GeneralsX/Generals/INI.big"
assert_file "Base game nested file copied" "${HOME1}/GeneralsX/Generals/Data/base.dat"
assert_missing "ZH_Generals is not duplicated inside GeneralsZH" "${HOME1}/GeneralsX/GeneralsZH/ZH_Generals"
assert_output "Language reported" "english (EnglishZH.big)"
assert_output "Result is ready" "Result: ready, with 0 warning(s)."
assert_equals "Copied content matches" "zero hour INIZH.big" "$(cat "${HOME1}/GeneralsX/GeneralsZH/INIZH.big")"
assert_equals "No temporary files left" "" "$(find "${HOME1}/GeneralsX" -name '*.setup-assets.*')"
assert_equals "Source is untouched" "13" "$(find "${LIB1}/steamapps/common/${ZH_FOLDER}" -type f | wc -l | tr -d ' ')"

# Test 2: a second run copies nothing
run_setup "$HOME1"
assert_equals "Second run: exit code" "0" "$STATUS"
assert_output "Second run copies nothing" "Nothing to copy: 13 file(s) are already in place."

# Test 3: a changed target file is kept unless --force is given
printf 'my own change' > "${HOME1}/GeneralsX/GeneralsZH/MapsZH.big"
run_setup "$HOME1"
assert_output "Changed file is reported" "differs from the source and was left as it is"
assert_equals "Changed file is kept" "my own change" "$(cat "${HOME1}/GeneralsX/GeneralsZH/MapsZH.big")"
run_setup "$HOME1" --force
assert_equals "--force restores the file" "zero hour MapsZH.big" "$(cat "${HOME1}/GeneralsX/GeneralsZH/MapsZH.big")"

# Test 4: --validate alone on the finished setup
run_setup "$HOME1" --validate
assert_equals "--validate on a good setup: exit code" "0" "$STATUS"

# Test 5: --dry-run writes nothing
HOME5="${TEST_DIR}/home5"
mkdir -p "$HOME5"
run_setup "$HOME5" --from "${LIB1}/steamapps/common/${ZH_FOLDER}" --dry-run
assert_equals "--dry-run: exit code" "0" "$STATUS"
assert_output "--dry-run lists the plan" "would copy INIZH.big"
assert_missing "--dry-run creates no target" "${HOME5}/GeneralsX"

# Test 6: --from with lowercase file names and a custom --dest
HOME6="${TEST_DIR}/home6"
SRC6="${TEST_DIR}/manual copy"
mkdir -p "$HOME6" "$SRC6/zh_generals"
for name in inizh.big w3dzh.big textureszh.big mapszh.big audiozh.big terrainzh.big germanzh.big; do
  printf 'data' > "$SRC6/$name"
done
printf 'data' > "$SRC6/zh_generals/ini.big"
run_setup "$HOME6" --from "$SRC6" --dest "${TEST_DIR}/custom dest"
assert_equals "Lowercase names and custom --dest: exit code" "0" "$STATUS"
assert_file "File names are kept as they are" "${TEST_DIR}/custom dest/GeneralsZH/inizh.big"
assert_file "Lowercase zh_generals goes to Generals" "${TEST_DIR}/custom dest/Generals/ini.big"
assert_output "Lowercase language archive detected" "german (GermanZH.big)"
assert_output "Custom target prints the environment hint" "CNC_GENERALS_ZH_PATH="

# Test 7: --from with a base game folder only
HOME7="${TEST_DIR}/home7"
mkdir -p "$HOME7"
run_setup "$HOME7" --from "${LIB1}/steamapps/common/${ZH_FOLDER}/ZH_Generals"
assert_equals "Base game only: exit code" "0" "$STATUS"
assert_file "Base game only: copied" "${HOME7}/GeneralsX/Generals/INI.big"
assert_output "Base game only: says so" "Only the base game is set up."

# Test 8: nothing installed
HOME8="${TEST_DIR}/home8"
mkdir -p "${HOME8}/.local/share/Steam/steamapps"
run_setup "$HOME8"
assert_equals "No game found: exit code" "2" "$STATUS"
assert_output "No game found: explains what to do" "No copy of the game was found in a Steam library."
run_setup "$HOME8" --validate
assert_equals "--validate without a setup: exit code" "1" "$STATUS"

# Test 9: Flatpak Steam, with a download that is not finished
HOME9="${TEST_DIR}/home9"
ROOT9="${HOME9}/.var/app/com.valvesoftware.Steam/.local/share/Steam"
make_manifest "$ROOT9" 1026
make_zh_folder "${ROOT9}/steamapps/common/${ZH_FOLDER}"
run_setup "$HOME9"
assert_equals "Flatpak Steam: exit code" "0" "$STATUS"
assert_file "Flatpak Steam: copied" "${HOME9}/GeneralsX/GeneralsZH/INIZH.big"
assert_output "Unfinished download is reported" "is not complete"

# Test 10: two installed copies need a choice
HOME10="${TEST_DIR}/home10"
ROOT10A="${HOME10}/.local/share/Steam"
ROOT10B="${HOME10}/.var/app/com.valvesoftware.Steam/.local/share/Steam"
make_manifest "$ROOT10A" 4
make_zh_folder "${ROOT10A}/steamapps/common/${ZH_FOLDER}"
make_manifest "$ROOT10B" 4
make_zh_folder "${ROOT10B}/steamapps/common/${ZH_FOLDER}"
run_setup "$HOME10"
assert_equals "Two copies: exit code" "2" "$STATUS"
assert_output "Two copies: asks for --from" "Choose one with --from <dir>."
assert_missing "Two copies: nothing copied" "${HOME10}/GeneralsX"

# Test 11: --validate finds a broken setup
HOME11="${TEST_DIR}/home11"
mkdir -p "${HOME11}/GeneralsX/GeneralsZH" "${HOME11}/GeneralsX/Generals" "${HOME11}/elsewhere"
printf 'data' > "${HOME11}/GeneralsX/GeneralsZH/W3DZH.big"
: > "${HOME11}/GeneralsX/GeneralsZH/TexturesZH.big"
printf 'data' > "${HOME11}/elsewhere/MapsZH.big"
ln -s "${HOME11}/elsewhere/MapsZH.big" "${HOME11}/GeneralsX/GeneralsZH/MapsZH.big"
run_setup "$HOME11" --validate
assert_equals "Broken setup: exit code" "1" "$STATUS"
assert_output "Missing INIZH.big is an error" "INIZH.big is missing"
assert_output "Empty archive is an error" "TexturesZH.big is empty."
assert_output "Link out of the target is an error" "is a link to a file outside"
assert_output "Missing base game is an error" "Base Generals data is missing."
assert_output "Missing language archive is a warning" "No language archive"

# Test 12: the old GeneralsMD folder is still accepted
HOME12="${TEST_DIR}/home12"
mkdir -p "${HOME12}/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME12}/GeneralsX/GeneralsMD"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME12}/GeneralsX/Generals"
run_setup "$HOME12" --validate
assert_equals "Old GeneralsMD folder: exit code" "0" "$STATUS"
assert_output "Old GeneralsMD folder: reported" "is the current name"

# Test 13: a target inside the source is refused
run_setup "$HOME5" --from "${LIB1}/steamapps/common/${ZH_FOLDER}" --dest "${LIB1}/steamapps/common/${ZH_FOLDER}/GeneralsX"
assert_equals "Target inside the source: exit code" "2" "$STATUS"

# Test 14: bad usage
run_setup "$HOME5" --no-such-option
assert_equals "Unknown option: exit code" "2" "$STATUS"
run_setup "$HOME5" --from "${TEST_DIR}/missing"
assert_equals "--from a missing folder: exit code" "2" "$STATUS"

# Test 15: a file with the same size and other content counts as changed
HOME15="${TEST_DIR}/home15"
mkdir -p "$HOME15"
SRC15="${LIB1}/steamapps/common/${ZH_FOLDER}"
run_setup "$HOME15" --from "$SRC15"
printf 'ZERO HOUR INIZH.BIG' > "${HOME15}/GeneralsX/GeneralsZH/INIZH.big"
touch -t 202001010000 "${HOME15}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME15" --from "$SRC15"
assert_output "Same size, other content: reported" "INIZH.big differs from the source"
assert_equals "Same size, other content: kept" "ZERO HOUR INIZH.BIG" "$(cat "${HOME15}/GeneralsX/GeneralsZH/INIZH.big")"
run_setup "$HOME15" --from "$SRC15" --force
assert_equals "Same size, other content: --force restores" "zero hour INIZH.big" "$(cat "${HOME15}/GeneralsX/GeneralsZH/INIZH.big")"
# Same content with another time is still in place
touch -t 202001010000 "${HOME15}/GeneralsX/GeneralsZH/W3DZH.big"
run_setup "$HOME15" --from "$SRC15"
assert_output "Same content, other time: nothing to copy" "Nothing to copy: 13 file(s) are already in place."

# Test 16: a folder with the name of a file is refused, not filled
HOME16="${TEST_DIR}/home16"
mkdir -p "${HOME16}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME16" --from "$SRC15"
assert_equals "Folder at a file path: exit code" "1" "$STATUS"
assert_output "Folder at a file path: reported" "INIZH.big is a folder where the game needs a file"
assert_equals "Folder at a file path: nothing put inside" "" "$(find "${HOME16}/GeneralsX/GeneralsZH/INIZH.big" -mindepth 1)"
assert_output "Folder at a file path: not counted as the archive" "INIZH.big is missing"

# Test 17: folders named like archives are not a setup
HOME17="${TEST_DIR}/home17"
mkdir -p "${HOME17}/GeneralsX/GeneralsZH/INIZH.big" "${HOME17}/GeneralsX/Generals/INI.big"
run_setup "$HOME17" --validate
assert_equals "Folders named like archives: exit code" "1" "$STATUS"
assert_output "Folders named like archives: no game data" "No game data found."

# Test 18: a linked folder in the target that leads into a source folder is refused
HOME18="${TEST_DIR}/home18"
SRC18="${TEST_DIR}/source18"
make_zh_folder "$SRC18"
mkdir -p "${HOME18}/GeneralsX/GeneralsZH"
ln -s "${SRC18}/ZH_Generals/Data" "${HOME18}/GeneralsX/GeneralsZH/Data"
run_setup "$HOME18" --from "$SRC18"
assert_equals "Linked folder into the source: exit code" "2" "$STATUS"
assert_output "Linked folder into the source: reported" "leads into the source folder"
assert_missing "Linked folder into the source: source is untouched" "${SRC18}/ZH_Generals/Data/Movies"
assert_missing "Linked folder into the source: nothing copied" "${HOME18}/GeneralsX/GeneralsZH/INIZH.big"

# Test 19: linked archives are judged by the file at the end of the chain
HOME19="${TEST_DIR}/home19"
mkdir -p "${HOME19}/GeneralsX" "${HOME19}/outside"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME19}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME19}/GeneralsX/Generals"
mv "${HOME19}/GeneralsX/GeneralsZH/INIZH.big" "${HOME19}/outside/INIZH.big"
ln -s "${HOME19}/outside/INIZH.big" "${HOME19}/GeneralsX/GeneralsZH/ini-alias"
ln -s "ini-alias" "${HOME19}/GeneralsX/GeneralsZH/INIZH.big"
: > "${HOME19}/GeneralsX/Generals/empty.data"
rm "${HOME19}/GeneralsX/GeneralsZH/W3DZH.big"
ln -s "../Generals/empty.data" "${HOME19}/GeneralsX/GeneralsZH/W3DZH.big"
run_setup "$HOME19" --validate
assert_equals "Linked archives: exit code" "1" "$STATUS"
assert_output "Link chain out of the target is an error" "INIZH.big is a link to a file outside"
assert_output "Link to an empty file is an error" "W3DZH.big is empty."

# Test 20: the hint names the folders the check accepted
DEST20="${TEST_DIR}/dest20"
mkdir -p "$DEST20"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${DEST20}/GeneralsMD"
cp -R "${HOME1}/GeneralsX/Generals" "${DEST20}/Generals"
run_setup "$HOME5" --validate --dest "$DEST20"
assert_equals "Old folder in a custom target: exit code" "0" "$STATUS"
assert_output "Old folder in a custom target: hint names it" "CNC_GENERALS_ZH_PATH=\"${DEST20}/GeneralsMD\""

# Test 21: --generals-from names the base game folder
HOME21="${TEST_DIR}/home21"
mkdir -p "$HOME21"
run_setup "$HOME21" --from "$SRC15" --generals-from "${SRC15}/ZH_Generals"
assert_equals "--generals-from: exit code" "0" "$STATUS"
assert_file "--generals-from: base game copied" "${HOME21}/GeneralsX/Generals/INI.big"
assert_equals "--generals-from: no probe file left" "" "$(find "${HOME21}/GeneralsX" -name '.setup-assets.probe*')"

# Test 22: archives that are links in the source are copied as real files
HOME22="${TEST_DIR}/home22"
SRC22="${TEST_DIR}/source22"
STORE22="${TEST_DIR}/store22"
mkdir -p "$HOME22" "$STORE22"
make_zh_folder "$SRC22"
for name in INIZH.big W3DZH.big TexturesZH.big MapsZH.big AudioZH.big TerrainZH.big EnglishZH.big; do
  mv "${SRC22}/${name}" "${STORE22}/${name}"
  ln -s "${STORE22}/${name}" "${SRC22}/${name}"
done
run_setup "$HOME22" --from "$SRC22"
assert_equals "Linked source archives: exit code" "0" "$STATUS"
assert_output "Linked source archives: Zero Hour is set up" "english (EnglishZH.big)"
assert_equals "Linked source archives: copied as a real file" "zero hour INIZH.big" "$(cat "${HOME22}/GeneralsX/GeneralsZH/INIZH.big")"
assert_equals "Linked source archives: the copy is not a link" "" "$(find "${HOME22}/GeneralsX" -type l)"
run_setup "$HOME22" --from "$SRC22"
assert_output "Linked source archives: second run copies nothing" "Nothing to copy: 13 file(s) are already in place."

# Test 23: files in the target that carry the script's temporary names are kept
HOME23="${TEST_DIR}/home23"
mkdir -p "${HOME23}/GeneralsX/GeneralsZH"
printf 'mine' > "${HOME23}/GeneralsX/GeneralsZH/.setup-assets.probe"
printf 'mine' > "${HOME23}/GeneralsX/GeneralsZH/INIZH.big.setup-assets.partial"
run_setup "$HOME23" --from "$SRC15"
assert_equals "Files with temporary names: exit code" "0" "$STATUS"
assert_equals "Files with temporary names: probe name kept" "mine" "$(cat "${HOME23}/GeneralsX/GeneralsZH/.setup-assets.probe")"
assert_equals "Files with temporary names: partial name kept" "mine" "$(cat "${HOME23}/GeneralsX/GeneralsZH/INIZH.big.setup-assets.partial")"
assert_equals "Copied files keep the permissions of the source" "$(stat -c %a "${SRC15}/INIZH.big" 2>/dev/null || stat -f %Lp "${SRC15}/INIZH.big")" "$(stat -c %a "${HOME23}/GeneralsX/GeneralsZH/INIZH.big" 2>/dev/null || stat -f %Lp "${HOME23}/GeneralsX/GeneralsZH/INIZH.big")"

# Test 24: linked source directories that enter the destination are rejected
SRC24="${TEST_DIR}/source24"
DEST24="${TEST_DIR}/dest24"
make_zh_folder "$SRC24"
mkdir -p "$DEST24"
printf 'seed' > "${DEST24}/seed"
ln -s "$DEST24" "${SRC24}/Data"
run_setup "$HOME5" --from "$SRC24" --dest "$DEST24"
assert_equals "Linked source dir into dest: exit code" "2" "$STATUS"
assert_output "Linked source dir into dest: reported" "leads into the target"
assert_missing "Linked source dir into dest: nothing copied" "${DEST24}/GeneralsZH/Data/seed"

# Test 25: linked source directories outside the destination are still copied
HOME25="${TEST_DIR}/home25"
SRC25="${TEST_DIR}/source25"
OUTSIDE25="${TEST_DIR}/outside25"
mkdir -p "$HOME25" "$OUTSIDE25"
make_zh_folder "$SRC25"
printf 'outside map' > "${OUTSIDE25}/extra.map"
ln -s "$OUTSIDE25" "${SRC25}/Data/Extra"
run_setup "$HOME25" --from "$SRC25"
assert_equals "Linked source dir outside dest: exit code" "0" "$STATUS"
assert_equals "Linked source dir outside dest: copied" "outside map" "$(cat "${HOME25}/GeneralsX/GeneralsZH/Data/Extra/extra.map")"

# Test 26: same size and same mtime with different bytes is detected and --force restores it
HOME26="${TEST_DIR}/home26"
SRC26="${TEST_DIR}/source26"
make_zh_folder "$SRC26"
mkdir -p "$HOME26"
run_setup "$HOME26" --from "$SRC26"
printf 'XXXX' > "${SRC26}/INIZH.big"
printf 'YYYY' > "${HOME26}/GeneralsX/GeneralsZH/INIZH.big"
touch -r "${SRC26}/INIZH.big" "${HOME26}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME26" --from "$SRC26"
assert_output "Same size and mtime, other bytes: reported" "differs from the source"
assert_equals "Same size and mtime, other bytes: kept" "YYYY" "$(cat "${HOME26}/GeneralsX/GeneralsZH/INIZH.big")"
run_setup "$HOME26" --from "$SRC26" --force
assert_equals "Same size and mtime, other bytes: --force restores" "XXXX" "$(cat "${HOME26}/GeneralsX/GeneralsZH/INIZH.big")"

# Test 27: --from symlink to a valid folder works
HOME27="${TEST_DIR}/home27"
mkdir -p "$HOME27"
ln -s "$SRC15" "${TEST_DIR}/source15_alias"
run_setup "$HOME27" --from "${TEST_DIR}/source15_alias"
assert_equals "Symlinked --from folder: exit code" "0" "$STATUS"
assert_file "Symlinked --from folder: copied" "${HOME27}/GeneralsX/GeneralsZH/INIZH.big"

# Test 28: dangling symlink in target is preserved without --force
HOME28="${TEST_DIR}/home28"
mkdir -p "${HOME28}/GeneralsX/GeneralsZH"
ln -s "/nonexistent/target" "${HOME28}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME28" --from "$SRC15"
assert_output "Dangling target symlink without --force: warned" "is not a regular file"
assert_equals "Dangling target symlink without --force: kept" "1" "$([ -L "${HOME28}/GeneralsX/GeneralsZH/INIZH.big" ] && echo 1 || echo 0)"

# Test 29: target folder symlink pointing outside --dest is rejected
HOME29="${TEST_DIR}/home29"
OUT29="${TEST_DIR}/outside29"
mkdir -p "${HOME29}/GeneralsX/GeneralsZH" "$OUT29"
ln -s "$OUT29" "${HOME29}/GeneralsX/GeneralsZH/Data"
run_setup "$HOME29" --from "$SRC15"
assert_equals "Target link outside dest: exit code" "2" "$STATUS"
assert_output "Target link outside dest: reported" "leads outside the target"
assert_missing "Target link outside dest: nothing written outside" "${OUT29}/Movies"

# Test 30: shell-special characters in --dest are escaped in launch hints
DEST30="${TEST_DIR}/dest \$Games"
mkdir -p "$DEST30"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${DEST30}/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${DEST30}/Generals"
run_setup "$HOME5" --validate --dest "$DEST30"
assert_equals "Shell-escaped --dest hint: exit code" "0" "$STATUS"
assert_output "Shell-escaped --dest hint: dollar escaped" "dest \\\$Games"

# Test 31: nested linked source store that links back into destination is rejected
SRC31="${TEST_DIR}/source31"
STORE31="${TEST_DIR}/store31"
DEST31="${TEST_DIR}/dest31"
make_zh_folder "$SRC31"
mkdir -p "$STORE31" "$DEST31"
printf 'seed' > "${DEST31}/seed"
ln -s "$DEST31" "${STORE31}/Back"
ln -s "$STORE31" "${SRC31}/Data/StoreLink"
run_setup "$HOME5" --from "$SRC31" --dest "$DEST31"
assert_equals "Nested linked source store into dest: exit code" "2" "$STATUS"
assert_output "Nested linked source store into dest: reported" "leads into the target"

# Test 32: intermediate archive symlink hop outside destination is rejected for Flatpak
HOME32="${TEST_DIR}/home32"
mkdir -p "${HOME32}/GeneralsX" "${HOME32}/outside32"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME32}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME32}/GeneralsX/Generals"
mv "${HOME32}/GeneralsX/GeneralsZH/INIZH.big" "${HOME32}/GeneralsX/GeneralsZH/real_ini.big"
ln -s "../GeneralsX/GeneralsZH/real_ini.big" "${HOME32}/outside32/hop.big"
ln -s "../../outside32/hop.big" "${HOME32}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME32" --validate
assert_equals "Intermediate external hop: exit code" "1" "$STATUS"
assert_output "Intermediate external hop: reported" "INIZH.big is a link to a file outside"

# Test 33: in-root directory alias has its archives checked (e.g. empty archive detected)
HOME33="${TEST_DIR}/home33"
mkdir -p "${HOME33}/GeneralsX/StoreZH"
cp -R "${HOME1}/GeneralsX/GeneralsZH"/* "${HOME33}/GeneralsX/StoreZH/"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME33}/GeneralsX/Generals"
: > "${HOME33}/GeneralsX/StoreZH/INIZH.big"
ln -s "StoreZH" "${HOME33}/GeneralsX/GeneralsZH"
run_setup "$HOME33" --validate
assert_equals "In-root directory alias empty archive: exit code" "1" "$STATUS"
assert_output "In-root directory alias empty archive: reported" "INIZH.big is empty."

# Test 34: intermediate parent alias leaving destination and returning is rejected
HOME34="${TEST_DIR}/home34"
mkdir -p "${HOME34}/GeneralsX" "${HOME34}/outside34/x"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME34}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME34}/GeneralsX/Generals"
mv "${HOME34}/GeneralsX/GeneralsZH/INIZH.big" "${HOME34}/GeneralsX/GeneralsZH/real_ini.big"
ln -s "${HOME34}/outside34/x" "${HOME34}/GeneralsX/Alias"
ln -s "../Alias/../../GeneralsX/GeneralsZH/real_ini.big" "${HOME34}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME34" --validate
assert_equals "Intermediate parent alias outside dest: exit code" "1" "$STATUS"
assert_output "Intermediate parent alias outside dest: reported" "INIZH.big is a link to a file outside"

# Test 35: glob characters in --dest do not break internal link validation
DEST35="${TEST_DIR}/game[12]/GeneralsX"
mkdir -p "${TEST_DIR}/game1" "${DEST35}"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${DEST35}/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${DEST35}/Generals"
mv "${DEST35}/GeneralsZH/INIZH.big" "${DEST35}/GeneralsZH/real_ini.big"
ln -s "real_ini.big" "${DEST35}/GeneralsZH/INIZH.big"
( cd "$TEST_DIR" && HOME="$HOME5" bash "$SETUP_SCRIPT" --validate --dest "$DEST35" ) > "${TEST_DIR}/out35" 2>&1
assert_equals "Glob chars in --dest internal link: exit code" "0" "$?"

# Test 36: multi-hop directory alias leaving and returning to destination is rejected
HOME36="${TEST_DIR}/home36"
mkdir -p "${HOME36}/GeneralsX/Store" "${HOME36}/outside36"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME36}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME36}/GeneralsX/Generals"
mv "${HOME36}/GeneralsX/GeneralsZH/INIZH.big" "${HOME36}/GeneralsX/Store/real_ini.big"
ln -s "${HOME36}/GeneralsX/Store" "${HOME36}/outside36/relay"
ln -s "${HOME36}/outside36/relay" "${HOME36}/GeneralsX/Alias"
ln -s "../Alias/real_ini.big" "${HOME36}/GeneralsX/GeneralsZH/INIZH.big"
run_setup "$HOME36" --validate
assert_equals "Multi-hop dir alias outside dest: exit code" "1" "$STATUS"
assert_output "Multi-hop dir alias outside dest: reported" "INIZH.big is a link to a file outside"

# Test 37: --dest via an external symlink allows valid internal archive links
HOME37="${TEST_DIR}/home37"
mkdir -p "${HOME37}/physical/root" "${HOME37}/alias-side"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME37}/physical/root/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME37}/physical/root/Generals"
mv "${HOME37}/physical/root/GeneralsZH/INIZH.big" "${HOME37}/physical/root/GeneralsZH/real_ini.big"
ln -s "real_ini.big" "${HOME37}/physical/root/GeneralsZH/INIZH.big"
ln -s "${HOME37}/physical/root" "${HOME37}/alias-side/assets"
run_setup "$HOME5" --validate --dest "${HOME37}/alias-side/assets"
assert_equals "Symlinked --dest internal link: exit code" "0" "$STATUS"

# Test 38: relative --dest ../GeneralsX from inside GeneralsX validates cleanly
HOME38="${TEST_DIR}/home38"
mkdir -p "${HOME38}/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME38}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME38}/GeneralsX/Generals"
( cd "${HOME38}/GeneralsX" && HOME="$HOME5" bash "$SETUP_SCRIPT" --validate --dest "../GeneralsX" ) > "${TEST_DIR}/out38" 2>&1
assert_equals "Relative --dest ../GeneralsX: exit code" "0" "$?"

# Test 39: redundant / and . in internal archive link target are accepted
HOME39="${TEST_DIR}/home39"
mkdir -p "${HOME39}/assets"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME39}/assets/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME39}/assets/Generals"
mv "${HOME39}/assets/GeneralsZH/INIZH.big" "${HOME39}/assets/GeneralsZH/real_ini.big"
ln -s "${HOME39}/./assets//GeneralsZH/real_ini.big" "${HOME39}/assets/GeneralsZH/INIZH.big"
run_setup "$HOME5" --validate --dest "${HOME39}/assets"
assert_equals "Dot/slash in internal link: exit code" "0" "$STATUS"

# Test 40: linked source file pointing into destination is rejected
SRC40="${TEST_DIR}/source40"
DEST40="${TEST_DIR}/dest40"
make_zh_folder "$SRC40"
mkdir -p "${DEST40}/GeneralsZH"
printf 'old ini' > "${DEST40}/GeneralsZH/INIZH.big"
ln -s "${DEST40}/GeneralsZH/INIZH.big" "${SRC40}/linked_copy.big"
run_setup "$HOME5" --from "$SRC40" --dest "$DEST40" --force
assert_equals "Linked source file into dest: exit code" "2" "$STATUS"
assert_output "Linked source file into dest: reported" "leads into the target"
assert_equals "Linked source file into dest: target untouched" "old ini" "$(cat "${DEST40}/GeneralsZH/INIZH.big")"

# Test 41: source filename containing a newline is rejected during planning
SRC41="${TEST_DIR}/source41"
DEST41="${TEST_DIR}/dest41"
make_zh_folder "$SRC41"
printf 'bad' > "${SRC41}/a"$'\n'"b.big"
run_setup "$HOME5" --from "$SRC41" --dest "$DEST41"
assert_equals "Newline in source filename: exit code" "1" "$STATUS"
assert_output "Newline in source filename: reported" "tab or newline"

# Test 42: leftover partial file inside accepted internal directory alias is warned
HOME42="${TEST_DIR}/home42"
mkdir -p "${HOME42}/GeneralsX/Store"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME42}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME42}/GeneralsX/Generals"
printf 'partial' > "${HOME42}/GeneralsX/Store/leftover.setup-assets.partial.abc123"
ln -s "../Store" "${HOME42}/GeneralsX/GeneralsZH/DataAlias"
run_setup "$HOME42" --validate
assert_equals "Partial inside internal alias: exit code" "0" "$STATUS"
assert_output "Partial inside internal alias: warned" "left over from an interrupted copy"

# Test 43: German2.big fallback is detected when no *ZH language archive exists
HOME43="${TEST_DIR}/home43"
mkdir -p "${HOME43}/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME43}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME43}/GeneralsX/Generals"
rm -f "${HOME43}/GeneralsX/GeneralsZH/EnglishZH.big"
printf 'german2' > "${HOME43}/GeneralsX/GeneralsZH/German2.big"
run_setup "$HOME43" --validate
assert_equals "German2.big fallback: exit code" "0" "$STATUS"
assert_output "German2.big fallback: detected" "German2 (German2.big)"

# Test 44: XDG-data root prints explicit env hints when ~/GeneralsX shadows it
HOME44="${TEST_DIR}/home44"
mkdir -p "${HOME44}/GeneralsX/GeneralsZH" "${HOME44}/.local/share/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME44}/.local/share/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME44}/.local/share/GeneralsX/Generals"
run_setup "$HOME44" --validate --dest "${HOME44}/.local/share/GeneralsX"
assert_equals "Shadowed XDG-data root: exit code" "0" "$STATUS"
assert_output "Shadowed XDG-data root: explicit ZH env hint" "--env=CNC_GENERALS_ZH_PATH=\"${HOME44}/.local/share/GeneralsX/GeneralsZH\""

# Test 45: distinct newline-containing .big names do not collide during --validate
HOME45="${TEST_DIR}/home45"
mkdir -p "${HOME45}/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME45}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME45}/GeneralsX/Generals"
printf 'a' > "${HOME45}/GeneralsX/GeneralsZH/Alpha"$'\n'"Shared.big"
printf 'b' > "${HOME45}/GeneralsX/GeneralsZH/Beta"$'\n'"Shared.big"
run_setup "$HOME45" --validate
assert_equals "Newline .big names no false collision: exit code" "0" "$STATUS"

# Test 46: XDG-data root prints explicit base env hint when ~/GeneralsX/Generals shadows it
HOME46="${TEST_DIR}/home46"
mkdir -p "${HOME46}/GeneralsX/Generals" "${HOME46}/.local/share/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME46}/.local/share/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME46}/.local/share/GeneralsX/Generals"
run_setup "$HOME46" --validate --dest "${HOME46}/.local/share/GeneralsX"
assert_equals "Shadowed XDG-data base root: exit code" "0" "$STATUS"
assert_output "Shadowed XDG-data base root: explicit base env hint" "--env=CNC_GENERALS_PATH=\"${HOME46}/.local/share/GeneralsX/Generals\""

# Test 47: pipe-containing .big names do not cause false collisions
HOME47="${TEST_DIR}/home47"
mkdir -p "${HOME47}/GeneralsX"
cp -R "${HOME1}/GeneralsX/GeneralsZH" "${HOME47}/GeneralsX/GeneralsZH"
cp -R "${HOME1}/GeneralsX/Generals" "${HOME47}/GeneralsX/Generals"
printf 'a' > "${HOME47}/GeneralsX/GeneralsZH/Alpha|Shared.big"
printf 'b' > "${HOME47}/GeneralsX/GeneralsZH/Shared.big"
run_setup "$HOME47" --validate
assert_equals "Pipe .big names no false collision: exit code" "0" "$STATUS"

echo ""
echo "Passed: ${pass_count}, failed: ${fail_count}"
if [ "$fail_count" -gt 0 ]; then
  exit 1
fi
