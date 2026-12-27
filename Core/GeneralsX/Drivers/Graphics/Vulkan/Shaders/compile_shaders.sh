#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VULKAN_CPP="${SCRIPT_DIR}/../Source/VulkanShaders.cpp"

if ! command -v glslc >/dev/null 2>&1; then
    echo "ERROR: glslc not found in PATH. Install vulkan-sdk / shaderc / glslang tools." >&2
    exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "ERROR: python3 not found in PATH." >&2
    exit 1
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/canonical.vert" -o "${TMP_DIR}/canonical.vert.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/ffp.vert" -o "${TMP_DIR}/ffp.vert.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/ffp_instanced.vert" -o "${TMP_DIR}/ffp_instanced.vert.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/ffp_billboard.vert" -o "${TMP_DIR}/ffp_billboard.vert.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/combiner.frag" -o "${TMP_DIR}/combiner.frag.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/combiner_no_discard.frag" -o "${TMP_DIR}/combiner_no_discard.frag.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/combiner_fast_tex0_mod.frag" -o "${TMP_DIR}/combiner_fast_tex0_mod.frag.spv"
glslc -O --target-env=vulkan1.1 "${SCRIPT_DIR}/combiner_fast_diffuse.frag" -o "${TMP_DIR}/combiner_fast_diffuse.frag.spv"

python3 - "${TMP_DIR}" "${VULKAN_CPP}" << 'PYEOF'
import pathlib
import struct
import sys

tmp_dir = pathlib.Path(sys.argv[1])
cpp_path = pathlib.Path(sys.argv[2])
text = cpp_path.read_text(encoding="utf-8")

def format_spv_array(var_name: str, spv_file: pathlib.Path) -> str:
    data = spv_file.read_bytes()
    assert len(data) % 4 == 0
    words = struct.unpack("<" + "I" * (len(data) // 4), data)
    lines = [f"const uint32_t {var_name}[] = {{"]
    for i in range(0, len(words), 8):
        chunk = ", ".join(f"0x{w:08x}u" for w in words[i:i + 8])
        suffix = "," if (i + 8) < len(words) else ""
        lines.append(f"\t{chunk}{suffix}")
    lines.append("};")
    return "\n".join(lines)

def replace_array(src: str, var_name: str, spv_file: pathlib.Path) -> str:
    marker = f"const uint32_t {var_name}[] = {{"
    start = src.index(marker)
    end = src.index("};", start) + 2
    return src[:start] + format_spv_array(var_name, spv_file) + src[end:]

text = replace_array(text, "kCanonicalVertSpirv", tmp_dir / "canonical.vert.spv")
text = replace_array(text, "kFfpVertSpirv", tmp_dir / "ffp.vert.spv")
text = replace_array(text, "kFfpInstancedVertSpirv", tmp_dir / "ffp_instanced.vert.spv")
text = replace_array(text, "kFfpBillboardVertSpirv", tmp_dir / "ffp_billboard.vert.spv")
text = replace_array(text, "kCombinerFragSpirv", tmp_dir / "combiner.frag.spv")
text = replace_array(text, "kCombinerNoDiscardFragSpirv", tmp_dir / "combiner_no_discard.frag.spv")
text = replace_array(text, "kCombinerFastTex0ModFragSpirv", tmp_dir / "combiner_fast_tex0_mod.frag.spv")
text = replace_array(text, "kCombinerFastDiffuseFragSpirv", tmp_dir / "combiner_fast_diffuse.frag.spv")
cpp_path.write_text(text, encoding="utf-8")
print(f"Updated embedded SPIR-V arrays in {cpp_path}")
PYEOF
