# SDR-AllStar

**Standalone FPGA AllStarLink & EchoLink RF Hotspot for Zynq-7020 / AD936x SDRs**

Turn a Zynq-7020 + AD9361/AD9363 SDR board (**LibreSDR**, **PlutoSky R2**, and compatible Zynq-7020 transceivers) into a self-contained, multi-band AllStarLink & EchoLink RF hotspot — **no Raspberry Pi, no Asterisk installation, and no USB soundcard required**.

Everything runs directly on the SDR board:
- **FPGA Hardware DSP (`rtl/allstar_*.v`)**: Full NBFM modulator & demodulator (25 kHz Wide / 12.5 kHz Narrow), Low-IF (`±192 kHz = Fs/8`) DC/LO-leakage immunity, hardware Goertzel CTCSS (PL) & Golay(23,12) DCS encoder/decoder, 8-tone Goertzel hardware DTMF decoder with audio muting gate, courtesy roger beep, and FCC Part 97.119 Morse CW station ID.
- **Standalone C IAX2 & EchoLink Engine (`sw/`)**: Direct AllStarLink registration & DNS SRV node lookup, outbound & optional inbound IAX2 linking, RFC 5456 `CALLTOKEN` + `NEW` retransmission/timeouts, **7 audio codecs** in quality-priority order, and an encrypted credential vault (`0600`, device-bound SHA-256 CTR).
- **Responsive Web Dashboard (`web/`)**: Self-contained offline single-file UI with desktop & smartphone portrait layouts, live RF S-Meter, FM Deviation meter, real-time AllStar Audio VU meter, Node TX Keyed indicator, interactive DTMF keypad, WWARA frequency picker, and custom DTMF macro editor.

---

## Why SDR-AllStar vs. Traditional Hotspots

| Feature | SDR-AllStar (Zynq-7020 / AD936x) | Traditional Pi + SHARI / SA818 |
|---|---|---|
| **Hardware** | Single Zynq-7020 / AD936x SDR board | Raspberry Pi + RF module + USB audio |
| **Frequency Coverage** | Multi-band: **2m, 1.25m, 70cm, 33cm** (simplex or split duplex) | Single-band VHF or UHF |
| **FM / PL / DCS / DTMF / CW** | Pure FPGA hardware DSP (`1.536 MSPS` Low-IF) | Software + SA818 / soundcard |
| **Asterisk / OS Setup** | None — single static ARM binary + FPGA bitstream | Full Debian + Asterisk + `app_rpt` |
| **Audio Codecs** | **7 codecs** (`SLIN 128k` → `ULAW` → `ALAW` → `G.726` → `G.726-AAL2` → `ADPCM` → `GSM 13k`) | Configured in `iax.conf` |
| **Web Control** | Built-in responsive desktop & smartphone UI | Separate Allmon / Supermon setup |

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
   - `sdr-allstar-libre-v1.0.0.zip` (LibreSDR Zynq-7020)
   - `sdr-allstar-plutoskyr2-v1.0.0.zip` (PlutoSky R2 Zynq-7020)
2. Format a microSD card as **FAT32** and copy **all files and folders inside `sdimg/`** directly to the root of the microSD card (`BOOT.bin`, `uImage`, `devicetree.dtb`, `uEnv.txt`, `system_top.bin`, `uramdisk.image.xz`, `allstar/`).
3. Insert the microSD card into your SDR board and power on.
4. Open **`http://<board-ip>/`** (port 80, or `:8089` / `https://<board-ip>/`) from any desktop or smartphone browser.
5. Configure your **AllStar Node #**, callsign, and password under **AllStar & EchoLink**, set your local simplex/duplex channel under **RF & Audio**, and connect!

*(Settings and encrypted credentials persist automatically in `/boot/allstar/` on the microSD card.)*

---

## RF & Hardware Bench Notes

- **Filtering & Attenuation**: AD936x outputs are wideband unfiltered RF. Always place an appropriate low-pass / bandpass filter on the TX port and test into a dummy load before going on the air.
- **Band Cleanliness**: On Zynq/AD936x boards, **2m (144–148 MHz)** and **1.25m (222–225 MHz)** exhibit lower clock-multiplier phase noise than 70cm (`f_RF / 40 MHz` scaling). Use a clean low-noise 5 V power supply.
- **RX vs. TX PL Tones**: Enable **RX PL** to gate local interference from keying your node; leave **TX PL** off unless your handheld requires tone squelch. An 8th-order `305 Hz` Butterworth HPF + surgical notch strips your handheld's PL tone before sending audio to AllStar.
- **Inbound Node Links**: Toggle **Inbound: ON** and forward your configured IAX2 UDP port (default `4569`) on your router to allow remote AllStar nodes to connect in.
- **AD9361 Self-Healing Watchdog**: `allstar_daemon` monitors `iio:device0` (`ad9361-phy`) every 2 seconds while idle and automatically restores AllStar's `1.536 MSPS` FIR and Low-IF LO if another IIO client retunes the radio.

---

## Building & Verification (From Source)

### Prerequisites (Ubuntu / Debian)
```bash
sudo apt-get install verilator build-essential gcc-arm-linux-gnueabihf python3 curl nodejs npm
npm install --prefix web esbuild
```

### Run Full Verification Suite
```bash
make verify
```
Runs:
1. **Verilator FPGA RTL QA (`sim/tb_allstar_fm.cpp`)** — 9 full-DSP checks covering hard TX mute, NBFM loopback SINAD, CTCSS/DCS encode/decode, hardware DTMF decode, Morse CW ID, Wide/Narrow selectivity & desense, 1.536 MSPS CIC aliasing immunity, and ±192 kHz Low-IF DC/PL buzz rejection (`-67.2 dB`).
2. **7-Codec & Crypto QA (`sim/test_allstar_codecs.c`)** — FIPS 180-4 SHA-256 NIST vector, codec priority ordering, and round-trip SNR verification for all 7 codecs.
3. **Standalone HTTP & UI Smoke Test** — launches `sim/allstar_daemon -s` serving the bundled `web/index.html` and verifies `/`, `/api/allstar/status`, and `/api/allstar/config`.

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
scripts/     Bitstream builder, on-device installer, SysV init script, release packager
```

---

## Credits & License

- Full upstream attributions, vendored third-party copyrights (`libgsm 1.0.22`, `React 18.3.1`, ADI HDL, Maia SDR, Tezuka Firmware), and GPLv3 corresponding source details are documented in [`CREDITS.md`](CREDITS.md).
- Released under the **GNU General Public License v3.0** ([`LICENSE`](LICENSE)).
