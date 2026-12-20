#!/usr/bin/env python3
"""
Build turnkey drop-onto-FAT32-SD-card LibreNode release archives:
  librenode-<board>-<version>.zip
    ├── sdimg/            (Copy everything here to root of a FAT32 microSD card!)
    │   ├── BOOT.bin
    │   ├── uImage
    │   ├── devicetree.dtb
    │   ├── uEnv.txt
    │   ├── system_top.bin        (LibreNode Full-DSP Low-IF FPGA bitstream)
    │   ├── uramdisk.image.xz     (Patched Linux rootfs with /usr/bin/librenode_daemon + Web UI + S99librenode)
    │   └── librenode/fpga_util.json
    ├── flash/            (JTAG / DFU bootloader recovery + README.txt)
    ├── bom/              (Buildroot SBOM & open-source package licenses)
    ├── LICENSE
    ├── CREDITS.md
    └── README.md

How it works (lossless, zero root required):
  1. Reads upstream Zynq-7020 Linux base `sdimg/uramdisk.image.xz` (64-byte U-Boot
     legacy uImage header + XZ CRC32 CPIO).
  2. Losslessly parses `newc` CPIO entries (preserving every original uid/gid,
     mode, symlink, setuid bit, and /dev/* device node bit-for-bit).
  3. Injects:
       - /usr/bin/librenode_daemon
       - /usr/share/librenode/index.html (and /root/index.html)
       - /etc/init.d/S99librenode (mutes TX on boot, auto-generates TLS cert, starts LibreNode Web UI on HTTP :80/:8089 + HTTPS :443/:8489)
     And disables unused background services (S60maia-httpd, S61classifier,
     S96plutostream, S97datv, S50mosquitto) so nothing clashes with port 80 or AD9361.
  4. Recompresses with `xz --check=crc32` and writes a valid 64-byte U-Boot legacy
     uImage RAMDisk header (0x27051956 + exact header/data CRC32).
  5. Replaces `sdimg/system_top.bin` with our board-specific LibreNode FPGA bitstream
     and writes `sdimg/librenode/fpga_util.json`.

Usage:
  python3 scripts/build_sd_release.py --board libre --version v1.1.0 <upstream_sd_dir_or_zip> [output.zip]
  python3 scripts/build_sd_release.py --ramdisk <src uramdisk.image.xz> <dst uramdisk.image.xz>
"""

import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
import zlib

UIMAGE_MAGIC = 0x27051956

NOOP_STUB = """#!/bin/sh
# Disabled in LibreNode standalone firmware (dedicated AD936x FPGA RF Hotspot)
exit 0
"""

CHRONY_CONF = """# LibreNode NTP Configuration (global pool.ntp.org + optional GPSDO SHM)
pool pool.ntp.org iburst maxsources 4

refclock SHM 0 refid NMEA offset 0.000 precision 1e-3 poll 3
makestep 1 -1
rtcsync
allow
"""

UDHCPC_DNS_NTP_HOOK = """#!/bin/sh
# Ensure DNS fallback (Quad9 9.9.9.9 / Cloudflare 1.1.1.1 / Google 8.8.8.8) when DHCP omits DNS,
# record fresh DHCP leases for RF IP announcement, and kick chronyd online once leased.
case "$1" in
  bound|renew)
    RES=/etc/resolv.conf
    CNT=$(grep -c '^nameserver ' "$RES" 2>/dev/null || echo 0)
    if [ "$CNT" -eq 0 ]; then
      GW=$(ip route 2>/dev/null | awk '/^default/ {print $3; exit}')
      [ -n "$GW" ] && echo "nameserver $GW" >> "$RES" && CNT=$((CNT + 1))
    fi
    for fb in 9.9.9.9 1.1.1.1 8.8.8.8; do
      [ "$CNT" -ge 3 ] && break
      grep -q "^nameserver $fb" "$RES" 2>/dev/null && continue
      echo "nameserver $fb" >> "$RES"
      CNT=$((CNT + 1))
    done
    grep -q '^options ' "$RES" 2>/dev/null || echo "options timeout:2 attempts:1" >> "$RES"
    if [ -n "$ip" ]; then
      LEASE_FILE=/tmp/librenode_dhcp_lease
      PREV_IP=$(awk '{print $1; exit}' "$LEASE_FILE" 2>/dev/null || true)
      if [ "$1" = "bound" ] || [ "$ip" != "$PREV_IP" ]; then
        printf '%s %s %s\n' "$ip" "${interface:-eth0}" "$(date +%s 2>/dev/null || echo 1)" > "${LEASE_FILE}.tmp" 2>/dev/null && \
          mv -f "${LEASE_FILE}.tmp" "$LEASE_FILE" 2>/dev/null || true
      fi
    fi
    if command -v chronyc >/dev/null 2>&1; then
      chronyc -a online >/dev/null 2>&1 || true
      chronyc -a burst 4/4 >/dev/null 2>&1 || true
    fi
    ;;
esac
exit 0
"""

IFPLUGD_ACTION_SCRIPT = """#!/bin/sh
# LibreNode ifplugd action: support DHCP, static IP recovery, and automatic static->DHCP fallback on link-up
ETH_IPADDR=$(fw_printenv -n ipaddr_eth 2>/dev/null || true)

case "$2" in
  up)
    if [ -z "$ETH_IPADDR" ] || [ "$ETH_IPADDR" = "dhcp" ]; then
      /sbin/udhcpc -i "$1" -t 15 -T 4 -n -q -x "hostname:$(hostname)"
    elif [ "$ETH_IPADDR" != "AP" ]; then
      /sbin/ifdown "$1" >/dev/null 2>&1 || true
      /sbin/ifup "$1" >/dev/null 2>&1 || true
      if [ -x /etc/init.d/S99librenode ]; then
        /etc/init.d/S99librenode dhcp-fallback >/dev/null 2>&1 &
      fi
    fi
    ;;
  down)
    if [ -f "/var/run/udhcpc.${1}.pid" ]; then
      kill "$(cat "/var/run/udhcpc.${1}.pid" 2>/dev/null)" 2>/dev/null || true
      rm -f "/var/run/udhcpc.${1}.pid"
    fi
    /sbin/ip addr flush dev "$1"
    ;;
esac
exit 0
"""

S99LIBRENODE_BOOT_SCRIPT = """#!/bin/sh
# LibreNode Standalone Open-Source FPGA RF Hotspot Init Script
# Boots automatically out-of-the-box on a FAT32 microSD card (HTTP :80/:8089 + HTTPS :443/:8489)

CFG_DIR=/boot/librenode
CRT="$CFG_DIR/server.crt"
KEY="$CFG_DIR/server.key"
TLS_PIDS=/tmp/librenode_tls.pids

ensure_network_dhcp_fallback() {
  # If eth0 has Ethernet carrier and is configured with a static IP (not AP mode),
  # verify its gateway is actually reachable (ICMP or ARP). If unreachable on this LAN,
  # fall back to DHCP automatically; if no DHCP server answers either (e.g. direct bench
  # cable), restore the original static IP so direct connections keep working.
  if [ -f "$CFG_DIR/dhcp_fallback.conf" ]; then
    . "$CFG_DIR/dhcp_fallback.conf" 2>/dev/null || true
    [ "${DHCP_FALLBACK:-1}" = "0" ] && return 0
  fi
  [ -d /sys/class/net/eth0 ] || return 0
  grep -Eq 'iface[[:space:]]+eth0[[:space:]]+inet[[:space:]]+static' /etc/network/interfaces 2>/dev/null || return 0
  if [ -f /var/run/udhcpdlan.pid ] && kill -0 "$(cat /var/run/udhcpdlan.pid 2>/dev/null)" 2>/dev/null; then
    return 0
  fi
  if [ -f /var/run/udhcpc.eth0.pid ] && kill -0 "$(cat /var/run/udhcpc.eth0.pid 2>/dev/null)" 2>/dev/null; then
    return 0
  fi

  # Wait up to 5s for link carrier on eth0
  CARRIER=0
  for _i in 1 2 3 4 5; do
    if [ "$(cat /sys/class/net/eth0/carrier 2>/dev/null || echo 0)" = "1" ]; then
      CARRIER=1
      break
    fi
    sleep 1
  done
  [ "$CARRIER" -eq 1 ] || return 0

  OLD_CIDR=$(ip -4 addr show dev eth0 2>/dev/null | awk '/inet / {print $2; exit}')
  OLD_GW=$(ip route show dev eth0 2>/dev/null | awk '/^default/ {print $3; exit}')
  [ -n "$OLD_CIDR" ] || return 0

  REACHABLE=0
  if [ -n "$OLD_GW" ]; then
    if ping -c 2 -W 2 -I eth0 "$OLD_GW" >/dev/null 2>&1; then
      REACHABLE=1
    elif ip neigh show dev eth0 "$OLD_GW" 2>/dev/null | grep -Eq 'REACHABLE|STALE|DELAY'; then
      REACHABLE=1
    fi
  else
    if ping -c 1 -W 2 9.9.9.9 >/dev/null 2>&1; then
      REACHABLE=1
    fi
  fi
  [ "$REACHABLE" -eq 1 ] && return 0

  logger -t librenode "Static IP ($OLD_CIDR gw=${OLD_GW:-none}) unreachable on eth0; trying DHCP fallback" 2>/dev/null || true
  rm -f /tmp/librenode_dhcp_lease /tmp/librenode_dhcp_fallback
  HN=$(cat /etc/hostname 2>/dev/null || echo librenode)
  udhcpc -i eth0 -x "hostname:$HN" -s /usr/share/udhcpc/default.script \
    -p /var/run/udhcpc.eth0.pid -t 4 -T 2 -b >/dev/null 2>&1

  LEASED=0
  for _w in 1 2 3 4 5 6 7 8 9; do
    if [ -s /tmp/librenode_dhcp_lease ] && grep -q ' eth0 ' /tmp/librenode_dhcp_lease 2>/dev/null; then
      LEASED=1
      break
    fi
    sleep 1
  done

  if [ "$LEASED" -eq 1 ]; then
    echo 1 > /tmp/librenode_dhcp_fallback
    NEW_IP=$(awk '{print $1; exit}' /tmp/librenode_dhcp_lease 2>/dev/null || true)
    logger -t librenode "DHCP fallback succeeded on eth0: $NEW_IP" 2>/dev/null || true
  else
    if [ -f /var/run/udhcpc.eth0.pid ]; then
      kill "$(cat /var/run/udhcpc.eth0.pid 2>/dev/null)" 2>/dev/null || true
      rm -f /var/run/udhcpc.eth0.pid
    fi
    ip addr flush dev eth0 2>/dev/null || true
    ip addr add "$OLD_CIDR" dev eth0 2>/dev/null || true
    ip link set eth0 up 2>/dev/null || true
    [ -n "$OLD_GW" ] && ip route replace default via "$OLD_GW" dev eth0 2>/dev/null || true
    logger -t librenode "No DHCP server responded on eth0; restored static IP $OLD_CIDR" 2>/dev/null || true
  fi
}

ensure_dns() {
  # Keep DHCP-supplied nameservers first; if DHCP did not provide DNS (static IP or
  # default 8.8.8.8-only image), use gateway -> Quad9 (9.9.9.9) -> Cloudflare (1.1.1.1)
  # -> Google (8.8.8.8), capped at Linux MAXNS=3.
  GW=$(ip route 2>/dev/null | awk '/^default/ {print $3; exit}')
  DHCP_NS=$(grep -E '^nameserver[[:space:]]+.*#' /etc/resolv.conf 2>/dev/null | awk '{print $2}')
  TMP_RES=/tmp/librenode_resolv.conf
  : > "$TMP_RES"
  CNT=0
  add_ns() {
    [ -z "$1" ] && return
    [ "$CNT" -ge 3 ] && return
    grep -qx "nameserver $1" "$TMP_RES" 2>/dev/null && return
    echo "nameserver $1" >> "$TMP_RES"
    CNT=$((CNT + 1))
  }
  for ns in $DHCP_NS; do
    add_ns "$ns"
  done
  if [ "$CNT" -eq 0 ]; then
    add_ns "$GW"
  fi
  add_ns "9.9.9.9"
  add_ns "1.1.1.1"
  add_ns "8.8.8.8"
  echo "options timeout:2 attempts:1" >> "$TMP_RES"
  cat "$TMP_RES" > /etc/resolv.conf 2>/dev/null || true
  rm -f "$TMP_RES"
}

ensure_ntp() {
  NTP_FILE="$CFG_DIR/ntp_servers.txt"
  if [ -s "$NTP_FILE" ]; then
    TMP_CHR=/tmp/librenode_chrony.conf
    echo "# LibreNode NTP Configuration (from $NTP_FILE)" > "$TMP_CHR"
    ADDED=0
    while IFS= read -r h; do
      h=$(echo "$h" | tr -d '\r' | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')
      [ -z "$h" ] && continue
      case "$h" in
        *[!A-Za-z0-9.:-]*) continue ;;
        *pool.*) echo "pool $h iburst maxsources 4" >> "$TMP_CHR"; ADDED=$((ADDED + 1)) ;;
        *)       echo "server $h iburst" >> "$TMP_CHR"; ADDED=$((ADDED + 1)) ;;
      esac
    done < "$NTP_FILE"
    if [ "$ADDED" -gt 0 ]; then
      cat >> "$TMP_CHR" << 'EOF'

refclock SHM 0 refid NMEA offset 0.000 precision 1e-3 poll 3
makestep 1 -1
rtcsync
allow
EOF
      cat "$TMP_CHR" > /etc/chrony.conf 2>/dev/null || true
    fi
    rm -f "$TMP_CHR"
  elif [ ! -f /etc/chrony.conf ] || ! grep -q "^pool pool.ntp.org" /etc/chrony.conf 2>/dev/null || grep -q "fr.pool.ntp.org" /etc/chrony.conf 2>/dev/null; then
    cat > /etc/chrony.conf << 'EOF'
pool pool.ntp.org iburst maxsources 4

refclock SHM 0 refid NMEA offset 0.000 precision 1e-3 poll 3
makestep 1 -1
rtcsync
allow
EOF
  fi
  if [ -x /etc/init.d/S49chronyd ]; then
    /etc/init.d/S49chronyd restart >/dev/null 2>&1 || true
  elif command -v chronyd >/dev/null 2>&1; then
    killall chronyd 2>/dev/null || true
    chronyd >/dev/null 2>&1 || true
  fi
  if command -v chronyc >/dev/null 2>&1; then
    chronyc -a online >/dev/null 2>&1 || true
    chronyc -a burst 4/4 >/dev/null 2>&1 || true
    chronyc waitsync 10 0.5 0.0 1 >/dev/null 2>&1 || true
    chronyc -a makestep >/dev/null 2>&1 || true
  fi
}

ensure_cert() {
  mkdir -p "$CFG_DIR" 2>/dev/null || true
  NEED_CERT=0
  if [ ! -s "$CRT" ] || [ ! -s "$KEY" ]; then
    NEED_CERT=1
  elif command -v openssl >/dev/null 2>&1 && [ "$(date +%Y 2>/dev/null || echo 1970)" -ge 2024 ]; then
    SUBJ=$(openssl x509 -in "$CRT" -noout -subject 2>/dev/null || true)
    ENDDATE=$(openssl x509 -in "$CRT" -noout -enddate 2>/dev/null || true)
    case "$SUBJ" in
      *CN*librenode.local*)
        case "$ENDDATE" in
          *197[0-9]*|*198[0-9]*|*199[0-9]*) NEED_CERT=1 ;;
        esac
        ;;
    esac
  fi
  if [ "$NEED_CERT" -eq 1 ]; then
    if command -v openssl >/dev/null 2>&1; then
      openssl req -x509 -newkey rsa:2048 -nodes \
        -keyout "$KEY" -out "$CRT" -days 3650 \
        -subj "/CN=librenode.local/O=LibreNode" >/dev/null 2>&1 || true
      chmod 600 "$KEY" 2>/dev/null || true
    fi
  fi
}

write_openssl_cnf() {
  cat > /tmp/librenode_openssl.cnf << 'EOF'
openssl_conf = default_conf
[default_conf]
ssl_conf = ssl_sect
[ssl_sect]
system_default = system_default_sect
[system_default_sect]
MinProtocol = TLSv1.2
Ciphersuites = TLS_CHACHA20_POLY1305_SHA256:TLS_AES_128_GCM_SHA256
CipherString = ECDHE-RSA-CHACHA20-POLY1305:ECDHE-RSA-AES128-GCM-SHA256:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-ECDSA-AES128-GCM-SHA256
EOF
}

stop_tls() {
  if [ -f "$TLS_PIDS" ]; then
    while read -r p; do
      [ -n "$p" ] && kill "$p" 2>/dev/null || true
    done < "$TLS_PIDS"
    rm -f "$TLS_PIDS"
  fi
}

start_tls() {
  stop_tls
  ensure_cert
  if command -v socat >/dev/null 2>&1 && [ -s "$CRT" ] && [ -s "$KEY" ]; then
    write_openssl_cnf
    OPENSSL_CONF=/tmp/librenode_openssl.cnf socat \
      OPENSSL-LISTEN:443,reuseaddr,fork,nodelay,cert="$CRT",key="$KEY",verify=0 \
      TCP:127.0.0.1:8091,nodelay >/dev/null 2>&1 </dev/null &
    echo "$!" >> "$TLS_PIDS"
    OPENSSL_CONF=/tmp/librenode_openssl.cnf socat \
      OPENSSL-LISTEN:8489,reuseaddr,fork,nodelay,cert="$CRT",key="$KEY",verify=0 \
      TCP:127.0.0.1:8091,nodelay >/dev/null 2>&1 </dev/null &
    echo "$!" >> "$TLS_PIDS"
  fi
}

start() {
  # RF Safety: mute both TX ports immediately before any boot delay
  _SYS=/sys/bus/iio/devices/iio:device0
  if [ -d "$_SYS" ]; then
    echo -89 > "$_SYS/out_voltage0_hardwaregain" 2>/dev/null || true
    echo -89 > "$_SYS/out_voltage1_hardwaregain" 2>/dev/null || true
    echo 1   > "$_SYS/out_altvoltage1_TX_LO_powerdown" 2>/dev/null || true
  fi
  (
    sleep 2
    killall -q maia-httpd classifier pluto_stream mosquitto librenode_daemon socat 2>/dev/null || true
    rm -f "$TLS_PIDS"
    sleep 1

    # Allow optional persistent SD-card overrides under /boot/librenode/
    if [ -f "$CFG_DIR/librenode_daemon" ]; then
      cp -f "$CFG_DIR/librenode_daemon" /usr/bin/librenode_daemon
      chmod 755 /usr/bin/librenode_daemon
    fi
    if [ -f "$CFG_DIR/index.html" ]; then
      mkdir -p /usr/share/librenode
      cp -f "$CFG_DIR/index.html" /usr/share/librenode/index.html
      cp -f "$CFG_DIR/index.html" /root/index.html
    fi

    SYS=/sys/bus/iio/devices/iio:device0
    if [ -d "$SYS" ]; then
      echo 1   > "$SYS/out_altvoltage1_TX_LO_powerdown" 2>/dev/null || true
      echo -89 > "$SYS/out_voltage0_hardwaregain" 2>/dev/null || true
      echo -89 > "$SYS/out_voltage1_hardwaregain" 2>/dev/null || true
      echo fdd > "$SYS/ensm_mode" 2>/dev/null || true
    fi

    # If static IP on eth0 is unreachable on this LAN, automatically fall back to DHCP
    # before configuring DNS fallback, NTP sync, TLS certs, and LibreNode daemon!
    ensure_network_dhcp_fallback
    ensure_dns
    ensure_ntp

    # Start HTTPS (:443 & :8489 -> loopback TLS backend :8091) and plain compat :8089 -> :80
    start_tls
    if command -v socat >/dev/null 2>&1; then
      socat TCP-LISTEN:8089,reuseaddr,fork,nodelay TCP:127.0.0.1:80,nodelay >/dev/null 2>&1 </dev/null &
    fi

    if [ -x /usr/bin/librenode_daemon ]; then
      exec nice -n -10 /usr/bin/librenode_daemon -f 0x43C50000 -b 0.0.0.0 -w 80 -T 8091 -H /usr/share/librenode/index.html >/tmp/librenode_daemon.log 2>&1
    fi
  ) </dev/null >/dev/null 2>&1 &
}

stop() {
  stop_tls
  killall -q librenode_daemon socat 2>/dev/null || true
  SYS=/sys/bus/iio/devices/iio:device0
  if [ -d "$SYS" ]; then
    echo -89 > "$SYS/out_voltage0_hardwaregain" 2>/dev/null || true
    echo -89 > "$SYS/out_voltage1_hardwaregain" 2>/dev/null || true
    echo 1   > "$SYS/out_altvoltage1_TX_LO_powerdown" 2>/dev/null || true
  fi
}

case "$1" in
  start)         start ;;
  stop)          stop ;;
  restart)       stop; sleep 1; start ;;
  reload-tls)    start_tls ;;
  dhcp-fallback) ensure_network_dhcp_fallback; ensure_dns; ensure_ntp ;;
  *)             echo "Usage: $0 {start|stop|restart|reload-tls|dhcp-fallback}"; exit 1 ;;
esac
exit 0
"""

FLASH_README = """LibreNode MicroSD Boot & Recovery Notes
=======================================

To install on a fresh microSD card (LibreSDR / PlutoSky R2):
  1. Format a microSD card as FAT32.
  2. Copy ALL files and folders inside `sdimg/` directly to the root of the microSD card.
  3. Insert the microSD card into the SDR board and power on.
  4. Open http://<sdr-ip>/ or https://<sdr-ip>/ in any desktop or smartphone browser!
     (Settings, TLS certs & encrypted credentials persist automatically under /boot/librenode/.)

The `jtag/` and `boot.*` files in `flash/` are preserved for JTAG/DFU bootloader
recovery if your board's QSPI bootloader ever needs to be restored.
"""


def align4(n: int) -> int:
    return (n + 3) & ~3


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def make_newc_entry(name: str, mode: int, data: bytes, ino: int, mtime: int) -> bytes:
    name_b = name.encode("utf-8") + b"\x00"
    nlink = 2 if (mode & 0o170000) == 0o040000 else 1
    hdr = (
        f"070701"
        f"{ino:08x}"
        f"{mode:08x}"
        f"{0:08x}"
        f"{0:08x}"
        f"{nlink:08x}"
        f"{mtime:08x}"
        f"{len(data):08x}"
        f"{0:08x}{0:08x}"
        f"{0:08x}{0:08x}"
        f"{len(name_b):08x}"
        f"{0:08x}"
    ).encode("ascii")
    out = bytearray(hdr)
    out.extend(name_b)
    while len(out) & 3:
        out.append(0)
    out.extend(data)
    while len(out) & 3:
        out.append(0)
    return bytes(out)


def wrap_uimage_ramdisk(payload: bytes, orig_hdr: bytes) -> bytes:
    magic, _, _, _, load, ep, _, os_, arch, typ, comp, name = struct.unpack(">IIIIIIIBBBB32s", orig_hdr)
    assert magic == UIMAGE_MAGIC, f"Unexpected uImage magic {hex(magic)}"
    ts = int(time.time())
    dcrc = zlib.crc32(payload) & 0xFFFFFFFF
    hdr0 = struct.pack(">IIIIIIIBBBB32s", magic, 0, ts, len(payload), load, ep, dcrc, os_, arch, typ, comp, name)
    hcrc = zlib.crc32(hdr0) & 0xFFFFFFFF
    hdr = struct.pack(">IIIIIIIBBBB32s", magic, hcrc, ts, len(payload), load, ep, dcrc, os_, arch, typ, comp, name)
    return hdr + payload


def patch_uramdisk(src_uramdisk: str, dst_uramdisk: str, overlay_files: list) -> None:
    print(f"[1/4] Reading base {src_uramdisk} ...")
    with open(src_uramdisk, "rb") as f:
        orig_hdr = f.read(64)
        xz_data = f.read()

    print("[2/4] Decompressing base XZ CPIO rootfs ...")
    p = subprocess.run(["xz", "-dc"], input=xz_data, capture_output=True, check=True)
    orig_cpio = p.stdout
    print(f"      Base CPIO size: {len(orig_cpio)/1024/1024:.2f} MiB")

    replace_paths = {path.lstrip("/") for path, _, _ in overlay_files}
    kept_chunks = []
    skipped = []
    existing_dirs = set()
    max_ino = 100000

    pos = 0
    total = len(orig_cpio)
    count = 0
    while pos + 110 <= total:
        magic = orig_cpio[pos:pos + 6]
        if magic not in (b"070701", b"070702"):
            raise ValueError(f"Bad CPIO magic {magic!r} at {pos}")
        ino = int(orig_cpio[pos + 6:pos + 14], 16)
        mode = int(orig_cpio[pos + 14:pos + 22], 16)
        filesize = int(orig_cpio[pos + 54:pos + 62], 16)
        namesize = int(orig_cpio[pos + 94:pos + 102], 16)
        if ino > max_ino:
            max_ino = ino
        name_start = pos + 110
        name_end = name_start + namesize
        name = orig_cpio[name_start:name_end].rstrip(b"\x00").decode("utf-8", errors="surrogateescape")
        norm = name.lstrip("./")
        data_start = align4(name_end)
        next_pos = align4(data_start + filesize)
        if name == "TRAILER!!!":
            break
        if (mode & 0o170000) == 0o040000:
            existing_dirs.add(norm)
        if norm in replace_paths and (mode & 0o170000) != 0o040000:
            skipped.append(norm)
        else:
            kept_chunks.append(orig_cpio[pos:next_pos])
            count += 1
        pos = next_pos

    print(f"      Preserved {count} base CPIO entries; replaced {len(skipped)} entries")

    now = int(time.time())
    next_ino = max_ino + 10
    added = 0
    for rel_path, mode, data in overlay_files:
        norm = rel_path.lstrip("/")
        if (mode & 0o170000) == 0o040000 and norm in existing_dirs:
            continue
        kept_chunks.append(make_newc_entry(norm, mode, data, next_ino, now))
        next_ino += 1
        added += 1

    kept_chunks.append(make_newc_entry("TRAILER!!!", 0, b"", 0, 0))
    new_cpio = b"".join(kept_chunks)
    rem = len(new_cpio) % 512
    if rem:
        new_cpio += b"\x00" * (512 - rem)

    print(f"      Injected {added} LibreNode entries; new CPIO size: {len(new_cpio)/1024/1024:.2f} MiB")
    print("[3/4] Compressing new rootfs with xz --check=crc32 ...")
    p2 = subprocess.run(["xz", "-T0", "--check=crc32", "-6", "-c"], input=new_cpio, capture_output=True, check=True)
    new_xz = p2.stdout
    print(f"      Compressed XZ size: {len(new_xz)/1024/1024:.2f} MiB")

    uimg = wrap_uimage_ramdisk(new_xz, orig_hdr)
    with open(dst_uramdisk, "wb") as f:
        f.write(uimg)
    print(f"[4/4] Wrote {dst_uramdisk} ({len(uimg)/1024/1024:.2f} MiB)")


def build_overlay(root_dir: str) -> list:
    def rd(p):
        with open(p, "rb") as f:
            return f.read()

    daemon_bytes = rd(os.path.join(root_dir, "sw", "librenode_daemon_arm"))
    html_bytes   = rd(os.path.join(root_dir, "web", "index.html"))
    stub_bytes   = NOOP_STUB.encode("utf-8")
    init_bytes   = S99LIBRENODE_BOOT_SCRIPT.encode("utf-8")
    chrony_bytes = CHRONY_CONF.encode("utf-8")
    hook_bytes   = UDHCPC_DNS_NTP_HOOK.encode("utf-8")
    ifplug_bytes = IFPLUGD_ACTION_SCRIPT.encode("utf-8")

    return [
        ("usr/bin/librenode_daemon",                        0o100755, daemon_bytes),
        ("usr/share",                                       0o040755, b""),
        ("usr/share/librenode",                             0o040755, b""),
        ("usr/share/librenode/index.html",                  0o100644, html_bytes),
        ("root/index.html",                                 0o100644, html_bytes),
        ("etc/chrony.conf",                                 0o100644, chrony_bytes),
        ("etc/ifplugd",                                     0o040755, b""),
        ("etc/ifplugd/ifplugd.action",                      0o100755, ifplug_bytes),
        ("usr/share/udhcpc",                                0o040755, b""),
        ("usr/share/udhcpc/default.script.d",               0o040755, b""),
        ("usr/share/udhcpc/default.script.d/90-librenode",  0o100755, hook_bytes),
        ("etc/init.d/S50mosquitto",                         0o100755, stub_bytes),
        ("etc/init.d/S60maia-httpd",                        0o100755, stub_bytes),
        ("etc/init.d/S61classifier",                        0o100755, stub_bytes),
        ("etc/init.d/S96plutostream",                       0o100755, stub_bytes),
        ("etc/init.d/S97datv",                              0o100755, stub_bytes),
        ("etc/init.d/S99librenode",                         0o100755, init_bytes),
    ]


def resolve_upstream_root(path: str, work_dir: str) -> str:
    if os.path.isfile(path) and path.lower().endswith(".zip"):
        ex = os.path.join(work_dir, "upstream_ex")
        os.makedirs(ex, exist_ok=True)
        with zipfile.ZipFile(path, "r") as z:
            z.extractall(ex)
        for root, _, files in os.walk(ex):
            if "uramdisk.image.xz" in files and os.path.basename(root) == "sdimg":
                return os.path.dirname(root)
        raise SystemExit(f"Could not find sdimg/uramdisk.image.xz inside {path}")
    return os.path.abspath(path)


def build_sd_zip(root_dir: str, board: str, version: str, upstream_path: str, out_zip: str) -> str:
    bitstream_path = os.path.join(root_dir, "firmware", f"allstar_fm_{board}.bin")
    fpga_util_path = os.path.join(root_dir, "firmware", f"fpga_util_{board}.json")
    for req in (
        bitstream_path,
        os.path.join(root_dir, "sw", "librenode_daemon_arm"),
        os.path.join(root_dir, "web", "index.html"),
    ):
        if not os.path.exists(req):
            raise SystemExit(f"Missing required build artifact: {req}")

    stage = tempfile.mkdtemp(prefix=f"librenode_{board}_")
    try:
        upstream_dir = resolve_upstream_root(upstream_path, stage)
        src_uramdisk = os.path.join(upstream_dir, "sdimg", "uramdisk.image.xz")
        if not os.path.exists(src_uramdisk):
            raise SystemExit(f"Missing base ramdisk: {src_uramdisk}")

        pkg_name = os.path.splitext(os.path.basename(out_zip))[0]
        pkg_root = os.path.join(stage, pkg_name)
        os.makedirs(pkg_root)

        # Preserve full Buildroot SBOM & licenses for GPLv3 compliance
        if os.path.isdir(os.path.join(upstream_dir, "bom")):
            shutil.copytree(os.path.join(upstream_dir, "bom"), os.path.join(pkg_root, "bom"))

        # Copy base SD boot files (BOOT.bin, uImage, devicetree.dtb, uEnv.txt, overclock/)
        sdimg_dst = os.path.join(pkg_root, "sdimg")
        shutil.copytree(os.path.join(upstream_dir, "sdimg"), sdimg_dst)

        # Remove unused legacy bitstream filename; install our AllStar Low-IF FPGA bitstream as system_top.bin
        legacy_top = os.path.join(sdimg_dst, "tezuka_top.bin")
        if os.path.exists(legacy_top):
            os.remove(legacy_top)
        shutil.copy2(bitstream_path, os.path.join(sdimg_dst, "system_top.bin"))

        # Create clean /boot/librenode/ metadata folder on the SD card
        sd_ln = os.path.join(sdimg_dst, "librenode")
        os.makedirs(sd_ln, exist_ok=True)
        if os.path.exists(fpga_util_path):
            shutil.copy2(fpga_util_path, os.path.join(sd_ln, "fpga_util.json"))

        # Patch uramdisk.image.xz losslessly with LibreNode standalone daemon, Web UI & S99librenode
        patch_uramdisk(src_uramdisk, os.path.join(sdimg_dst, "uramdisk.image.xz"), build_overlay(root_dir))

        # Copy JTAG/DFU bootloader recovery files (omit mismatched upstream pluto.frm/pluto.dfu)
        flash_dst = os.path.join(pkg_root, "flash")
        os.makedirs(flash_dst, exist_ok=True)
        if os.path.isdir(os.path.join(upstream_dir, "flash", "jtag")):
            shutil.copytree(os.path.join(upstream_dir, "flash", "jtag"), os.path.join(flash_dst, "jtag"))
        for bf in ("boot.frm", "boot.dfu"):
            src_bf = os.path.join(upstream_dir, "flash", bf)
            if os.path.exists(src_bf):
                shutil.copy2(src_bf, os.path.join(flash_dst, bf))
        with open(os.path.join(flash_dst, "README.txt"), "w", encoding="utf-8") as f:
            f.write(FLASH_README)

        # Top-level license, credits & README
        for doc in ("LICENSE", "CREDITS.md", "README.md"):
            shutil.copy2(os.path.join(root_dir, doc), os.path.join(pkg_root, doc))

        os.makedirs(os.path.dirname(os.path.abspath(out_zip)) or ".", exist_ok=True)
        with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for base, dirs, files in os.walk(pkg_root):
                dirs.sort()
                files.sort()
                for fn in files:
                    full = os.path.join(base, fn)
                    rel = os.path.relpath(full, stage)
                    z.write(full, rel)
        print(f"[sd-release] {out_zip} ({os.path.getsize(out_zip)/1024/1024:.2f} MiB) sha256={sha256_file(out_zip)}")
        return out_zip
    finally:
        shutil.rmtree(stage, ignore_errors=True)


def main() -> int:
    if len(sys.argv) >= 2 and sys.argv[1] == "--ramdisk":
        if len(sys.argv) != 4:
            print(f"Usage: {sys.argv[0]} --ramdisk <src uramdisk.image.xz> <dst uramdisk.image.xz>", file=sys.stderr)
            return 1
        root_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        patch_uramdisk(os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3]), build_overlay(root_dir))
        return 0

    ap = argparse.ArgumentParser(description="Build bootable FAT32 SD card release zip for LibreNode")
    ap.add_argument("--board", choices=["libre", "plutoskyr2"], default="libre")
    ap.add_argument("--version", default="v1.1.0")
    ap.add_argument("upstream", help="Path to upstream Zynq-7020 Linux base zip or extracted dir containing sdimg/")
    ap.add_argument("output", nargs="?", default=None, help="Output .zip path")
    args = ap.parse_args()

    root_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_zip = args.output or os.path.join(root_dir, "dist", f"librenode-{args.board}-{args.version}.zip")
    build_sd_zip(root_dir, args.board, args.version, args.upstream, out_zip)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
