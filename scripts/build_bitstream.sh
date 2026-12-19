#!/usr/bin/env bash
# ============================================================================
# Build Zynq-7020 / AD936x LibreNode FPGA bitstream (system_top.bin)
# Target toolchain: Vivado 2023.2 + ADI HDL / Zynq-7020 reference carrier
#
# Usage:
#   BOARD=libre scripts/build_bitstream.sh [HDL_BASE_DIR]
#   BOARD=plutoskyr2 scripts/build_bitstream.sh [HDL_BASE_DIR]
# ============================================================================
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HDL_DIR="${1:-${HDL_DIR:-$REPO/../maia-sdr}}"
HDL_REF="${HDL_REF:-refactor}"
BOARD="${BOARD:-libre}"
case "$BOARD" in
    libre|plutoskyr2|plutoplus) ;;
    *) echo "ERROR: BOARD must be libre, plutoskyr2, or plutoplus (got '$BOARD')" >&2; exit 1 ;;
esac
OUT_DIR="${OUT_DIR:-$REPO/build/bitstream-$BOARD}"
REQUIRED_VIVADO_VERSION="${REQUIRED_VIVADO_VERSION:-2023.2}"

if [ -z "${VIVADO_BIN:-}" ] && ! command -v vivado >/dev/null 2>&1; then
    for d in /tools/Xilinx/Vivado/$REQUIRED_VIVADO_VERSION/bin \
             /opt/Xilinx/Vivado/$REQUIRED_VIVADO_VERSION/bin \
             /c/Xilinx/Vivado/$REQUIRED_VIVADO_VERSION/bin; do
        [ -d "$d" ] && { VIVADO_BIN="$d"; break; }
    done
fi
[ -n "${VIVADO_BIN:-}" ] && export PATH="$VIVADO_BIN:$PATH"
# Work around Vivado 2023.2 libXil_lmgr11/libudev glibc realloc crash on Ubuntu 24.04+
if [ -f /lib/x86_64-linux-gnu/libudev.so.1 ] && [[ ":${LD_PRELOAD:-}:" != *":/lib/x86_64-linux-gnu/libudev.so.1:"* ]]; then
    export LD_PRELOAD="/lib/x86_64-linux-gnu/libudev.so.1${LD_PRELOAD:+:$LD_PRELOAD}"
fi

native_path() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else echo "$1"; fi; }

for tool in vivado bootgen make git python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: '$tool' not found in PATH" >&2; exit 1; }
done

if [ ! -d "$HDL_DIR/.git" ]; then
    git clone https://github.com/F5OEO/maia-sdr.git "$HDL_DIR"
fi
git -C "$HDL_DIR" checkout --quiet "$HDL_REF" 2>/dev/null || {
    git -C "$HDL_DIR" fetch --quiet origin
    git -C "$HDL_DIR" checkout --quiet "$HDL_REF"
}
git -C "$HDL_DIR" submodule update --init --recursive --quiet

HDL_DIR="$(cd "$HDL_DIR" && pwd)"
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"
PROJ="$HDL_DIR/maia-hdl/projects/tezuka"
BD="$PROJ/system_bd.tcl"
REPO_TCL="$(native_path "$REPO")"

# Patch carrier block design cleanly to splice rtl/allstar_fm_axi.v at 0x43C50000
python3 - "$BD" <<'PY'
import re, sys
path = sys.argv[1]
txt = open(path, "r", encoding="utf-8").read()
txt = re.sub(
    r"\n?# ---- (?:SDR-ALLSTAR|LIBRENODE) hooks.*?# ---- END (?:SDR-ALLSTAR|LIBRENODE) hooks\n?",
    "\n", txt, flags=re.S,
)
hook = """
# ---- LIBRENODE hooks (portable via LIBRENODE_REPO)
if {$project_name eq "libre" || $project_name eq "plutoskyr2" || $project_name eq "plutoplus"} {
    if {![info exists ::env(LIBRENODE_REPO)] || $::env(LIBRENODE_REPO) eq ""} {
        error "LIBRENODE_REPO environment variable is not set"
    }
    set ln_repo $::env(LIBRENODE_REPO)
    source "$ln_repo/vivado/integrate_allstar_fm.tcl"
    add_allstar_fm_to_bd "$ln_repo/rtl"
}
# ---- END LIBRENODE hooks
"""
open(path, "w", encoding="utf-8", newline="\n").write(txt.rstrip() + "\n" + hook)
PY

export LIBRENODE_REPO="$REPO_TCL"

# Purge cached OOC checkpoints for module_reference submodules
IPCACHE_DIR="$HDL_DIR/maia-hdl/adi-hdl/ipcache"
if [ -d "$IPCACHE_DIR" ]; then
    find "$IPCACHE_DIR" -maxdepth 5 -type f -name "system_allstar_*" \
        -exec dirname {} \; 2>/dev/null | sort -u | xargs -r rm -rf
fi

cd "$PROJ"
PROJECT_NAME="$BOARD" make -W system_bd.tcl "$BOARD.sdk/system_top.xsa"
XSA="$PROJ/$BOARD.sdk/system_top.xsa"
[ -f "$XSA" ] || { echo "ERROR: $XSA not produced" >&2; exit 1; }

python3 - "$(native_path "$XSA")" "$(native_path "$OUT_DIR")" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    open(sys.argv[2] + "/system_top.bit", "wb").write(z.read("system_top.bit"))
PY
echo "img : {system_top.bit}" > "$OUT_DIR/system.bif"
( cd "$OUT_DIR" && rm -f system_top.bit.bin && bootgen -image system.bif -arch zynq -process_bitstream bin -w >/dev/null )
mv -f "$OUT_DIR/system_top.bit.bin" "$OUT_DIR/system_top.bin"
ls -lh "$OUT_DIR/system_top.bin"
sha256sum "$OUT_DIR/system_top.bin" 2>/dev/null || true
