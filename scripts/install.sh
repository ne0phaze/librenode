#!/bin/sh
# ============================================================================
# LibreNode On-Device Installer (Zynq-7020 / AD936x Boards)
# ============================================================================
# Installs the LibreNode FPGA bitstream, standalone librenode_daemon, and Web UI
# into /boot/librenode/ (persistent SD partition) and activates immediately.
#
# Usage (from extracted release folder on the SDR):
#   sh install.sh
# ============================================================================
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
BOOT_DIR="/boot"
LN_DIR="$BOOT_DIR/librenode"

echo "=== Installing LibreNode ==="
mkdir -p "$LN_DIR" /usr/share/librenode

if [ -f "$HERE/system_top.bin" ]; then
    echo "Installing FPGA bitstream -> $BOOT_DIR/system_top.bin"
    cp "$HERE/system_top.bin" "$BOOT_DIR/system_top.bin"
    # Live hot-load via Linux FPGA manager if present
    if [ -w /sys/class/fpga_manager/fpga0/firmware ]; then
        mkdir -p /lib/firmware
        cp "$HERE/system_top.bin" /lib/firmware/librenode_fm.bin
        echo 0 > /sys/class/fpga_manager/fpga0/flags 2>/dev/null || true
        echo librenode_fm.bin > /sys/class/fpga_manager/fpga0/firmware || true
    fi
fi

if [ -f "$HERE/librenode_daemon" ]; then
    echo "Installing standalone daemon -> /usr/bin/librenode_daemon"
    killall librenode_daemon 2>/dev/null || true
    sleep 1
    cp "$HERE/librenode_daemon" "$LN_DIR/librenode_daemon"
    chmod +x "$LN_DIR/librenode_daemon"
    cp "$LN_DIR/librenode_daemon" /usr/bin/librenode_daemon
    chmod +x /usr/bin/librenode_daemon
fi

if [ -f "$HERE/index.html" ]; then
    echo "Installing Web UI -> /usr/share/librenode/index.html"
    cp "$HERE/index.html" "$LN_DIR/index.html"
    cp "$LN_DIR/index.html" /usr/share/librenode/index.html
fi

if [ -f "$HERE/S99librenode" ]; then
    cp "$HERE/S99librenode" "$LN_DIR/S99librenode"
    chmod +x "$LN_DIR/S99librenode"
    if [ -d /etc/init.d ]; then
        cp "$HERE/S99librenode" /etc/init.d/S99librenode
        chmod +x /etc/init.d/S99librenode
    fi
fi

sync
if [ -x /etc/init.d/S99librenode ]; then
    /etc/init.d/S99librenode restart
else
    nohup /usr/bin/librenode_daemon -b 0.0.0.0 -w 80 -T 8091 -H /usr/share/librenode/index.html > /tmp/librenode_daemon.log 2>&1 < /dev/null &
fi

echo "=== LibreNode installed! Open http://<board-ip>/ or https://<board-ip>/ ==="
