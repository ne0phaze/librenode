# LibreNode

**Open-Source Standalone FPGA RF Hotspot for Zynq-7020 / AD936x SDRs** *(compatible with AllStarLink® & EchoLink® networks)*

[![LibreNode v1.1.1 Hero Showcase — Click to Launch Interactive Demo](docs/images/librenode-hero.png)](https://w7itl.org/projects/librenode/demo/)

> **Live Interactive Demo:** [**Try LibreNode in Your Browser →**](https://w7itl.org/projects/librenode/demo/) — Sign in through the demo login gate, explore all 8 live dashboard pages, key up the simulated VHF handheld radio, dial **`*83`**, and hear the hotspot announce live weather, time (`*81`), IP (`*82`), parrot (`*55`), and Morse CW ID (`*80`) using the real **Natural Spoken Voice**, **TalkiePCM TMS5220**, and **Hardware CW** engines via Web Audio.  
> **Project Page:** [w7itl.org/projects/librenode](https://w7itl.org/projects/librenode/)

Turn a Zynq-7020 + AD9361/AD9363 SDR board (**LibreSDR**, **PlutoSky R2**, and compatible Zynq-7020 transceivers) into a self-contained, multi-band amateur radio RF hotspot — **no Raspberry Pi, no Asterisk installation, and no USB soundcard required**.

Everything runs directly on the SDR board:
- **FPGA Hardware DSP (`rtl/allstar_*.v`)**: Full NBFM modulator & demodulator (25 kHz Wide / 12.5 kHz Narrow), **Tunable Low-IF (`-500..+500 kHz`, FPGA `v1.2.0`)** with linked or split RX/TX IF and CIC-null presets for DC/LO-leakage immunity, hardware Goertzel CTCSS (PL) & Golay(23,12) DCS encoder/decoder, 8-tone Goertzel hardware DTMF decoder with audio muting gate, courtesy roger beep, and activity-only FCC Part 97.119 Morse CW station ID (silent when idle).
- **Standalone C IAX2 & EchoLink Engine (`sw/`)**: Direct AllStarLink registration & DNS SRV node lookup, outbound & optional inbound IAX2 linking, RFC 5456 `CALLTOKEN` + `NEW` retransmission/timeouts, **7 audio codecs** in quality-priority order, **full EchoLink TCP:5200 directory login + auto Node # discovery + 4-frame GSM `0xC0` RTP + RTCP SDES/BYE + NAT/CGNAT Auto Public Proxy & Manual Proxy (`TCP:8100`)**, **3 completely independent RF Voice Engines** (TalkiePCM TMS5220 LPC-10, standalone Natural Spoken Voice G.711 µ-law, and Hardware Morse CW) for **Time (`*81`), Weather (`*83`/`*A2`), IP/DHCP (`*82`/`*A1`), and 55553-style Local Parrot (`*55`) audio/deviation feedback**, plus an encrypted credential vault (`0600`, device-bound SHA-256 CTR).
- **Responsive Web Dashboard (`web/`)**: Self-contained offline single-file UI with desktop & smartphone layouts, live RF S-Meter, FM Deviation meter, real-time AllStar Audio VU meter, Node TX Keyed indicator, interactive DTMF keypad, multi-band simplex/duplex frequency picker, **Network & IP (`#network`)** page with Static-IP → DHCP fallback, **Time & Weather (`#announcements`)** scheduler with multi-source weather feeds & speech cadence control, custom DTMF macro editor, and a full **Security & Logs** management screen.
- **Built-in HTTPS/TLS, Login Screen, RBAC & Audit Logging**: Auto-generated RSA-2048 self-signed TLS certificates on first boot (HTTPS on `:443` / `:8489`, optional Force-HTTPS redirect, custom PEM cert/key upload), hardened PBKDF2-style 10,000-iteration salted SHA-256 login screen, multi-user Role-Based Access Control (`admin` / `operator` / `viewer`) with self-service callsign registration & admin approval queue, automatic remote/tunnel fresh-install lockout until LAN password setup, CSRF origin protection, exponential-backoff brute-force rate limiting, and a persistent filterable security audit log.

---

## Dashboard Previews

<details>
<summary><b>Click to view additional dashboard renders (Desktop, Mobile Trio, Time &amp; Weather, Network &amp; IP)</b></summary>

| AllStar Node Dashboard (Desktop) | Responsive Smartphone UI |
|---|---|
| ![AllStar Node Desktop Dashboard](docs/images/librenode-dashboard-desktop.png) | ![LibreNode Mobile Responsive Dashboard](docs/images/librenode-dashboard-mobile.png) |

| Time, Weather & Independent Voice Engines | Network & IP (Static → Auto DHCP Fallback) |
|---|---|
| ![Time, Weather & Voice Engines](docs/images/librenode-time-weather.png) | ![Network & IP Configuration](docs/images/librenode-network-ip.png) |

</details>

---

## Why LibreNode vs. Traditional Hotspots

| Feature | LibreNode (Zynq-7020 / AD936x) | Traditional Pi + SHARI / SA818 |
|---|---|---|
| **Hardware** | Single Zynq-7020 / AD936x SDR board | Raspberry Pi + RF module + USB audio |
| **Frequency Coverage** | Multi-band: **2m, 1.25m, 70cm, 33cm** (simplex or split duplex) | Single-band VHF or UHF |
| **FM / PL / DCS / DTMF / CW** | Pure FPGA hardware DSP (`1.536 MSPS` Low-IF) | Software + SA818 / soundcard |
| **Asterisk / OS Setup** | None — single static ARM binary + FPGA bitstream | Full Debian + Asterisk + `app_rpt` |
| **Audio Codecs** | **7 codecs** (`SLIN 128k` → `ULAW` → `ALAW` → `G.726` → `G.726-AAL2` → `ADPCM` → `GSM 13k`) | Configured in `iax.conf` |
| **Web Control & Security** | Built-in responsive UI, HTTPS (`:443`), Login Screen, RBAC, Audit Log | Separate Allmon / Supermon + reverse proxy |

---

## Supported Boards

| Board | FPGA | Transceiver | Prebuilt Bitstream |
|---|---|---|---|
| **LibreSDR** | Xilinx XC7Z020 | AD9361 / AD9363 | `firmware/allstar_fm_libre.bin` |
| **PlutoSky R2** | Xilinx XC7Z020 | AD9361 / AD9363 | `firmware/allstar_fm_plutoskyr2.bin` |
| **Other Zynq-7020 / AD936x** | Xilinx XC7Z020 | AD9361 / AD9363 | Buildable via `scripts/build_bitstream.sh` |

---

## Audio Codecs (Automatic Highest-Quality Negotiation)

Both outbound and inbound IAX2 links negotiate the highest-quality shared codec automatically (`IE 0x2D CODEC_PREFS = "HDEFNGC"`), displaying the live codec and bitrate on the dashboard and raising an alert if no common codec is detected:

1. **SLIN** — 16-bit Signed Linear 8 kHz PCM (`128 kbps`, highest quality)
2. **ULAW** — ITU-T G.711 µ-law (`64 kbps`)
3. **ALAW** — ITU-T G.711 A-law (`64 kbps`)
4. **G.726** — ITU-T G.726-32 RFC 3551 (`32 kbps`)
5. **G.726-AAL2** — ITU-T G.726-32 AAL2 (`32 kbps`)
6. **ADPCM** — Dialogic OKI 4-bit ADPCM (`32 kbps`)
7. **GSM** — ETSI GSM 06.10 Full-Rate (`13 kbps`, fallback — vendored permissive TU Berlin `libgsm 1.0.22`)

---

## Quick Start (Bootable MicroSD Card Image)

1. Download the release archive for your board from **Releases**:
   - `librenode-libre-v1.1.1.zip` (LibreSDR Zynq-7020)
   - `librenode-plutoskyr2-v1.1.1.zip` (PlutoSky R2 Zynq-7020)
2. Format a microSD card as **FAT32** and copy **all files and folders inside `sdimg/`** directly to the root of the microSD card (`BOOT.bin`, `uImage`, `devicetree.dtb`, `uEnv.txt`, `system_top.bin`, `uramdisk.image.xz`, `librenode/`).
3. Insert the microSD card into your SDR board and power on.
4. Open **`http://<board-ip>/`** or **`https://<board-ip>/`** from any desktop or smartphone browser.
5. Configure your **AllStarLink Node #**, callsign, and password under **AllStar & EchoLink**, set your local simplex/duplex channel under **RF & Audio**, and connect!

*(Settings, TLS certificates, audit logs, and encrypted credentials persist automatically in `/boot/librenode/` on the microSD card.)*

---

## Security, HTTPS & Multi-User Access

Open the **Security & Logs** page in the sidebar to configure device security:

- **Automatic HTTPS / TLS (`:443` & `:8489`)**: On first boot, `S99librenode` generates a persistent RSA-2048 self-signed certificate (`/boot/librenode/server.crt` & `0600` `server.key`) using fast ARM NEON cipher suites (`ChaCha20-Poly1305` / `AES-128-GCM`). From the Web UI you can download the `.crt` to trust on your devices, regenerate the self-signed cert, upload a custom PEM certificate & private key (e.g. Let's Encrypt / local CA), and toggle **Force HTTPS Redirect**.
- **Login Screen & Strong Password Policy**: Enable authentication from the LAN with salted 10,000-iteration SHA-256 hashing, `HttpOnly` + `SameSite=Lax` + `Secure` session cookies, per-IP exponential-backoff rate limiting, and strict cross-origin CSRF enforcement.
- **Remote / Tunnel Fresh-Install Lockout**: If exposed via a reverse proxy or tunnel (e.g. Cloudflare Tunnel) before a password is set, remote visitors are automatically locked out until an administrator enables password protection from the local LAN.
- **Role-Based Access Control (RBAC)**: Optionally allow operators to request accounts (with amateur callsign validation) and approve them as `viewer` (read-only telemetry), `operator` (connect/disconnect, DTMF, parrot), or `admin` (RF config, credentials, HTTPS, user management, audit logs).
- **System Time (NTP) & DNS Fallback**: Automatically syncs the board clock via `pool.ntp.org` (`chrony`) with DHCP-preserving DNS fallback (local gateway → Quad9 `9.9.9.9` → Cloudflare `1.1.1.1` → Google `8.8.8.8`) and auto-heals `1970`-dated self-signed TLS certs. Custom NTP server IPs or hostnames can be configured directly under **Security & Logs → System Time & NTP Servers**.
- **Persistent Security Audit Log**: Records logins, failed attempts, lockouts, CSRF blocks, RF/config/NTP changes, node connects/disconnects, and user approvals in `/boot/librenode/access.log` (`0600`), viewable and filterable directly in the dashboard.

---

## RF & Hardware Bench Notes

- **Filtering & Attenuation**: AD936x outputs are wideband unfiltered RF. Always place an appropriate low-pass / bandpass filter on the TX port and test into a dummy load before going on the air.
- **Band Cleanliness**: On Zynq/AD936x boards, **2m (144–148 MHz)** and **1.25m (222–225 MHz)** exhibit lower clock-multiplier phase noise than 70cm (`f_RF / 40 MHz` scaling). Use a clean low-noise 5 V power supply.
- **RX vs. TX PL Tones**: Enable **RX PL** to gate local interference from keying your node; leave **TX PL** off unless your handheld requires tone squelch. An 8th-order `305 Hz` Butterworth HPF + surgical notch strips your handheld's PL tone before sending audio to AllStar.
- **EchoLink Behind NAT / CGNAT / Field Hotspots**: EchoLink defaults to **Auto Public Proxy** (`TCP:8100`, automatically selecting an available `Ready` public proxy from `echolink.org/proxylist.jsp` that supports `-L`/`-R` callsigns) so it works behind home NAT, cellular CGNAT, or hotel Wi-Fi with zero port forwarding. You can also switch to a **Manual / Private Proxy** or **Direct** mode (`UDP 5198–5199` forwarded). Your EchoLink Node # is **auto-discovered** directly from the directory upon login — no manual lookup needed.
- **Inbound Node Links**: Toggle **Inbound: ON** and forward your configured IAX2 UDP port (default `4569`) on your router to allow remote AllStar nodes to connect in.
- **AD9361 Self-Healing Watchdog**: `librenode_daemon` monitors `iio:device0` (`ad9361-phy`) every 2 seconds while idle and automatically restores LibreNode's `1.536 MSPS` FIR and Low-IF LO if another IIO client retunes the radio.

---

## Building & Verification (From Source)

### Prerequisites

#### Ubuntu / Debian / WSL2
```bash
sudo apt-get update
sudo apt-get install -y verilator build-essential gcc-arm-linux-gnueabihf \
    python3 curl git xz-utils nodejs npm
npm install --prefix web esbuild
```

#### Fedora / RHEL / Rocky / AlmaLinux
```bash
sudo dnf install -y verilator gcc gcc-c++ make python3 curl git xz nodejs npm \
    gcc-arm-linux-gnu glibc-static
npm install --prefix web esbuild
# Note: Fedora ships arm-linux-gnu-gcc (pass ARM_CC=arm-linux-gnu-gcc if using distro toolchain,
# or install Arm GNU Toolchain arm-none-linux-gnueabihf-gcc for Cortex-A9 hard-float static builds).
```

#### Arch Linux / Manjaro
```bash
sudo pacman -S --needed verilator base-devel python curl git xz nodejs npm
# For ARM Cortex-A9 hard-float cross-compilation (via AUR or Arm GNU Toolchain):
# yay -S arm-linux-gnueabihf-gcc
npm install --prefix web esbuild
```

#### openSUSE (Tumbleweed / Leap)
```bash
sudo zypper install -y verilator gcc gcc-c++ make python3 curl git xz nodejs npm \
    cross-arm-linux-gnueabihf-gcc
npm install --prefix web esbuild
```

#### macOS (Homebrew)
```bash
brew install verilator python3 curl git xz node esbuild
# Host verification (`make verify`) and web bundling (`make web`) run natively on macOS.
# For static Linux ARM cross-compilation (`make arm`), use a Linux container/VM or an
# arm-linux-gnueabihf cross-toolchain and pass ARM_CC=<path-to-arm-gcc>.
```

#### Windows
Use **WSL2** with Ubuntu (recommended) and follow the **Ubuntu / Debian / WSL2** commands above.

*(To cross-compile with a custom ARM toolchain prefix, override `ARM_CC`, e.g. `make arm ARM_CC=arm-none-linux-gnueabihf-gcc`.)*

### Run Full Verification Suite
```bash
make verify
```
Runs:
1. **Verilator FPGA RTL QA (`sim/tb_allstar_fm.cpp`)** — 10 full-DSP checks covering hard TX mute, NBFM loopback SINAD, CTCSS/DCS encode/decode, hardware DTMF decode, Morse CW ID, Wide/Narrow selectivity & desense, 1.536 MSPS CIC aliasing immunity, ±192 kHz Low-IF DC/PL buzz rejection (`-67.3 dB`), and arbitrary programmable `-500..+500 kHz` Tunable Low-IF offsets.
2. **7-Codec, DTMF, DevMeter & Crypto QA (`sim/test_allstar_codecs.c`)** — FIPS 180-4 SHA-256 NIST vector, codec priority ordering, round-trip SNR verification for all 7 codecs, post-DSP ITU-T Q.24 DTMF decode, calibrated FM deviation meter, and G.726-AAL2 stability.
3. **EchoLink Directory, Proxy & IAX2 QA (`sim/test_echolink.c`)** — `proxylist.jsp` HTML parser, RTCP SDES/BYE framing, loopback EchoLink Proxy (`TCP:8100`) MD5 challenge-response, tunneled Directory `ONLINE` + station list sync + auto Node # discovery, 4-frame `0xC0/PT=3` GSM audio round-trip, and IAX2 `!NEWKEY1!` / keepalive / `VNAK` retransmit recovery.
4. **Standalone HTTP, UI, Voice & Security Smoke Test** — launches `sim/librenode_daemon -s` with both HTTP and loopback TLS backend sockets, serving `web/index.html` and verifying RF/Tunable-IF APIs, independent Voice Engines (IP, Time, Weather, Parrot), HTTPS detection (`Secure` cookies), remote fresh-install lockout (`403`), cross-origin CSRF rejection (`403`), password protection (`401` → login → `200`), Network/DHCP & NTP admin APIs, and audit log event recording.

### Cross-Compile ARM Binary & Package Releases
```bash
make arm
make web
make release
```

### Build FPGA Bitstream (Vivado 2023.2)
```bash
BOARD=libre scripts/build_bitstream.sh
BOARD=plutoskyr2 scripts/build_bitstream.sh
```

---

## Repository Layout

```text
rtl/         AllStar Full-DSP NBFM FPGA Verilog cores (7 modules)
vivado/      Vivado 2023.2 block-design hook & CDC/multicycle XDC constraints
firmware/    Prebuilt Zynq-7020 bitstreams (LibreSDR, PlutoSky R2) & utilization JSONs
sw/          Standalone C daemon, IAX2/EchoLink stack, 7-codec engine, DSP, encrypted vault
sim/         Verilator FPGA testbench & 7-codec C verification suite
web/         Offline single-file responsive React dashboard (desktop + smartphone)
docs/images/ Dashboard showcase renders for README and project documentation
scripts/     Bitstream builder, on-device installer, SysV init script, release packager
```

---

## Credits, Trademarks & License

- Full upstream attributions, vendored third-party copyrights (`libgsm 1.0.22`, `React 18.3.1`, ADI HDL, Maia SDR, Tezuka Firmware), and GPLv3 corresponding source details are documented in [`CREDITS.md`](CREDITS.md).
- Released under the **GNU General Public License v3.0** ([`LICENSE`](LICENSE)).
- *Trademark Notice*: **AllStarLink®** is a registered trademark of AllStarLink, Inc. **EchoLink®** is a registered trademark of Synergenics, LLC. **LibreNode** is an independent open-source project and is not affiliated with, sponsored by, or endorsed by AllStarLink, Inc., Synergenics, LLC, or Analog Devices, Inc.
