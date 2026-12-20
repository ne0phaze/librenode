# Credits, Upstream Attribution & Third-Party Licenses

**LibreNode** is licensed under the **GNU General Public License v3.0** (`LICENSE`).
In accordance with GPLv3 Sections 4–6 and third-party license terms, this document lists all vendored components, upstream open-source projects, and protocol standards used by or incorporated into LibreNode.

---

## 1. Vendored Third-Party Software (Included in Source & Binaries)

### TU Berlin `libgsm` 1.0.22 (GSM 06.10 Full-Rate Codec)
- **Location**: `sw/third_party/gsm/` (statically linked into `librenode_daemon`)
- **Copyright**: Copyright 1992, 1993, 1994 by Jutta Degener and Carsten Bormann, Technische Universitaet Berlin
- **License**: Permissive BSD-like license (GPLv3-compatible). Full notice preserved verbatim in [`sw/third_party/gsm/COPYRIGHT`](sw/third_party/gsm/COPYRIGHT).
- **Upstream**: https://www.quut.com/gsm/

### React & ReactDOM 18.3.1
- **Location**: `web/vendor/react.js`, `web/vendor/react-dom.js` (inlined into `web/index.html`)
- **Copyright**: Copyright (c) Meta Platforms, Inc. and affiliates (formerly Facebook, Inc.)
- **License**: MIT License (GPLv3-compatible)
- **Upstream**: https://github.com/facebook/react

### TalkiePCM (TI TMS5220 LPC-10 Speech Synthesizer & US Large Vocabulary)
- **Location**: `sw/allstar_lpc_synth.h`, `sw/allstar_lpc_vocab.h` (exact C port of `TalkiePCM.h` + selected words from `Vocab_US_Large.h`)
- **Copyright**: Copyright 2011 Peter Knight (`going-digital/Talkie`), adapted for 8 kSPS PCM output by Phil Schatzmann (`pschatzmann/TalkiePCM`)
- **License**: GNU General Public License v3.0 (`LICENSE.txt` upstream)
- **Upstream**: https://github.com/pschatzmann/TalkiePCM

### Pre-Rendered Spoken Voice Prompts (`en_US-lessac-medium`)
- **Location**: `sw/allstar_voice_prompts.h` (8 kSPS ITU-T G.711 µ-law vocabulary compiled into `librenode_daemon`)
- **Source**: Synthesized with open-source [Piper TTS](https://github.com/rhasspy/piper) (MIT License) using the `en_US-lessac-medium` voice model trained on the public-domain LJSpeech dataset.
- **License**: MIT / Public Domain (GPLv3-compatible)

---

## 2. Upstream Open-Source Hardware, Firmware & UI Projects

LibreNode's Zynq-7020 FPGA carrier integration, board support, and dark-theme web dashboard design build upon the following open-source amateur radio and SDR projects:

### Analog Devices HDL (`analogdevicesinc/hdl`)
- **Role**: AD9361/AD9363 AXI transceiver interface (`axi_ad9361`), Zynq-7000 PS7 interconnect, DMA/FIFO infrastructure, and ADI Linux IIO drivers.
- **License**: Dual-licensed GPLv2 / Analog Devices BSD License
- **Upstream**: https://github.com/analogdevicesinc/hdl

### Maia SDR (`maia-sdr/maia-sdr` & `F5OEO/maia-sdr`)
- **Role**: Zynq-7020 SDR carrier FPGA project (`maia-hdl`), Vivado build infrastructure, and LibreSDR / PlutoSky R2 board definitions used by `scripts/build_bitstream.sh` and prebuilt `firmware/*.bin` bitstreams.
- **Authors**: Daniel Estévez (EA4GPZ), Evariste Courjaud (F5OEO), and contributors
- **License**: MIT / GPLv3 (see upstream repositories for per-module licensing)
- **Upstream**: https://github.com/maia-sdr/maia-sdr · https://github.com/F5OEO/maia-sdr

### Tezuka Firmware (`F5OEO/tezuka_fw`)
- **Role**: Zynq-7020 / LibreSDR / PlutoSky Linux board image compatibility, VCTCXO calibration register interface (`0x43C00000`), and base CSS/icon design system adapted for the standalone LibreNode web UI (`web/styles.css`, `web/icons.jsx`).
- **Authors**: Evariste Courjaud (F5OEO) and contributors
- **License**: GNU General Public License v3.0
- **Upstream**: https://github.com/F5OEO/tezuka_fw

---

## 3. Clean-Room Protocol & DSP Implementations

The following components in `rtl/` and `sw/` were written specifically for LibreNode to interoperate with public standards and amateur radio networks:

- **AllStarLink / IAX2 (`sw/allstar_net.h`)**: Clean-room C implementation of RFC 5456 (IAX2), `CALLTOKEN`, DNS SRV node resolution, and AllStarLink `app_rpt` radio telemetry (`RADIO_KEY` / `RADIO_UNKEY` / link status text). Interoperates with the [AllStarLink](https://www.allstarlink.org/) network and Asterisk `chan_iax2` / `app_rpt`.
- **EchoLink RTP (`sw/allstar_net.h`)**: Clean-room RTP v2 audio transport compatible with EchoLink directory nodes.
- **Audio Codecs (`sw/allstar_codecs.h`)**: Clean-room inline C implementations of SLIN (16-bit BE PCM), ITU-T G.711 µ-law & A-law, ITU-T G.726-32 (RFC 3551 & AAL2), and Dialogic OKI 4-bit ADPCM, plus wrapper around vendored `libgsm`.
- **Cryptography (`sw/allstar_crypto.h`)**: Clean-room FIPS 180-4 SHA-256 implementation used for device-bound credential vault encryption.
- **FPGA Full-DSP NBFM Core (`rtl/allstar_*.v`)**: Custom Verilog RTL for programmable `-500..+500 kHz` Tunable Low-IF mixing, CIC decimation, CORDIC FM demodulation, Goertzel CTCSS/DTMF detection, Golay(23,12) DCS, Morse CW ID, and high-slew NBFM modulation.

---

## 4. Build & Verification Toolchain (Not Redistributed)

The following tools are used at build/CI time and are not redistributed inside release binaries:
- **GCC / `arm-linux-gnueabihf-gcc`** — GPLv3 with GCC Runtime Library Exception (static ARM builds link standard C/math/pthread runtimes under the GCC Runtime Library Exception and LGPLv2.1+ glibc terms).
- **Verilator** — LGPL-3.0 / Artistic-2.0 (`make verify-rtl`)
- **esbuild** — MIT License (`web/bundle.py`)
- **Xilinx / AMD Vivado** — Proprietary FPGA synthesis tool (used to synthesize open-source RTL into `firmware/*.bin`)

---

## 5. GPLv3 Corresponding Source Offer

Complete corresponding source code — including all Verilog RTL (`rtl/`), Vivado integration scripts & constraints (`vivado/`, `scripts/build_bitstream.sh`), C daemon & codec sources (`sw/`), and unminified React/JSX/CSS web UI sources (`web/`) — is publicly available in this repository:

- **Repository**: https://github.com/ne0phaze/librenode
- **License**: [`LICENSE`](LICENSE) (GNU General Public License v3.0)

---

## 6. Trademark Notice

AllStarLink® is a registered trademark of AllStarLink, Inc. EchoLink® is a registered trademark of Synergenics, LLC. LibreNode is an independent open-source project and is not affiliated with or endorsed by AllStarLink, Inc., Synergenics, LLC, or Analog Devices, Inc.
