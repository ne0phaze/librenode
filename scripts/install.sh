#!/bin/sh
# ============================================================================
# SDR-AllStar On-Device Installer (Zynq-7020 / AD936x Boards)
# ============================================================================
# Installs the AllStar FPGA bitstream, standalone allstar_daemon, and Web UI
# into /boot/allstar/ (persistent SD partition) and activates immediately.
#
# Usage (from extracted release folder on the SDR):
#   sh install.sh
# ============================================================================
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
BOOT_DIR="/boot"
ASL_DIR="$BOOT_DIR/allstar"

echo "=== Installing SDR-AllStar ==="
mkdir -p "$ASL_DIR" /usr/share/sdr-allstar

if [ -f "$HERE/system_top.bin" ]; then
    echo "Installing FPGA bitstream -> $BOOT_DIR/system_top.bin"
    cp "$HERE/system_top.bin" "$BOOT_DIR/system_top.bin"
    # Live hot-load via Linux FPGA manager if present
    if [ -w /sys/class/fpga_manager/fpga0/firmware ]; then
        mkdir -p /lib/firmware
        cp "$HERE/system_top.bin" /lib/firmware/allstar_fm.bin
        echo 0 > /sys/class/fpga_manager/fpga0/flags 2>/dev/null || true
        echo allstar_fm.bin > /sys/class/fpga_manager/fpga0/firmware || true
    fi
fi

if [ -f "$HERE/allstar_daemon" ]; then
    echo "Installing standalone daemon -> /usr/bin/allstar_daemon"
    killall allstar_daemon 2>/dev/null || true
    sleep 1
    cp "$HERE/allstar_daemon" "$ASL_DIR/allstar_daemon"
    chmod +x "$ASL_DIR/allstar_daemon"
    cp "$ASL_DIR/allstar_daemon" /usr/bin/allstar_daemon
    chmod +x /usr/bin/allstar_daemon
fi

if [ -f "$HERE/index.html" ]; then
    echo "Installing Web UI -> /usr/share/sdr-allstar/index.html"
    cp "$HERE/index.html" "$ASL_DIR/index.html"
    cp "$ASL_DIR/index.html" /usr/share/sdr-allstar/index.html
fi

if [ -f "$HERE/S99allstar" ]; then
    cp "$HERE/S99allstar" "$ASL_DIR/S99allstar"
    chmod +x "$ASL_DIR/S99allstar"
    if [ -d /etc/init.d ]; then
        cp "$HERE/S99allstar" /etc/init.d/S99allstar
        chmod +x /etc/init.d/S99allstar
    fi
fi

sync
if [ -x /etc/init.d/S99allstar ]; then
    /etc/init.d/S99allstar restart
else
    nohup /usr/bin/allstar_daemon -b 0.0.0.0 -w 8089 -H /usr/share/sdr-allstar/index.html > /tmp/allstar_daemon.log 2>&1 < /dev/null &
fi

echo "=== SDR-AllStar installed! Open http://<board-ip>:8089/ ==="
