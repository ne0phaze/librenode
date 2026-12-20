# AGENTS.md — LibreNode Engineering & UI Alignment Guidelines

This document defines mandatory project conventions, hardware safety rules, and verification requirements for any AI agent or contributor working in the **LibreNode** repository.

---

## 1. Mandatory UI & Responsive Layout Alignment Rules

**CONTEXT RULE — REQUIRED WHENEVER ADDING OR EDITING ANY UI ELEMENT (`web/`):**

Whenever you add, move, resize, or modify **any** UI component, card, form field, meter, pill, button bar, or stylesheet rule in `web/`:

1. **Mandatory Multi-Viewport Alignment Check**: Every page MUST be verified across **all common screen dimensions and both orientations** before deploying or committing:
   - **Mobile Portrait (Vertical)**: `375×812`, `393×852`, `430×932`
   - **Mobile Landscape (Horizontal)**: `844×390`, `932×430`
   - **Tablet Portrait & Landscape**: `768×1024`, `1024×768`
   - **Laptop & Desktop (Horizontal)**: `1280×720`, `1440×900`, `1920×1080`, `2560×1440`

2. **Boxes Must Fill Out All Gaps (Zero Jagged Edges or Empty Holes)**:
   - **Horizontal Row Sum = 12 Columns**: Every row inside a `.grid` / `.grid-12` container MUST sum to **exactly 12 columns** (`span-12`, `span-6 + span-6`, `span-7 + span-5`, `span-8 + span-4`, or `span-4 × 3`) for **both `admin` and non-admin (`viewer`/`operator`) roles**. Never leave an orphan `span-6` or an `11/12` row with an empty gap beside it!
   - **Vertical Equal-Height Stretching**: `.grid` MUST keep `align-items: stretch;`, `.card` MUST keep `display: flex; flex-direction: column; height: 100%;`, and `.card-body` MUST keep `flex: 1 1 auto; display: flex; flex-direction: column;`. Side-by-side cards MUST always stretch to match each other's bottom edge so they align flush with the card beside them and the card below them.
   - **Full-Width Expansion for Odd Trailing Form Fields**: Never mix inline `style={{ gridColumn: "1 / -1" }}` children inside `.form-grid` or `.asl-form-grid`. Place full-width standalone fields in a `.asl-field-full` wrapper above or below the grid so the CSS rule `.form-grid > :last-child:nth-child(odd)` automatically stretches any trailing odd field to full width (`1 / -1`), eliminating 50% empty half-row holes across all dynamic modes (simplex/duplex, DHCP/static, weather sources, auth enabled/disabled).
   - **Symmetrical 4-Item & 8-Item Grids (No `3+1` Orphans)**: Never use `repeat(auto-fit, ...)` for 4-box or 8-box grids (which wrap into `3+1` or `3+3+2` on medium viewports). Always use `.asl-meter-grid` or `.asl-quad-grid` so boxes always arrange symmetrically as **`4` → `2×2` → `1`** with zero gaps.
   - **Container-Aware Form Reflow**: `.card-body` defines `container-type: inline-size;`, collapsing 2-column `.form-grid` / `.asl-form-grid` cleanly to 1 column whenever a card's interior width is `<= 500px` (e.g., side-by-side `span-6` cards on `1280×720` laptops) so controls and buttons never cramp or wrap vertically.
   - **Card Headers Never Squeeze Text Vertically**: `.card-titles` MUST remain `flex-direction: column` (title on top, subtitle cleanly below) with `min-width: 0; flex: 1 1 240px`, and stack cleanly above `.card-head` action pills below `820px`.
   - **Flex-Container & Parenthesized Text Boundary Rule**: NEVER mix bare text (especially punctuation like `(` or trailing `)`) with inline elements (`<span>`, `<b>`, `<code>`, `<a>`) directly inside a `display: flex` or `display: inline-flex` container — CSS Flexbox turns every text fragment (including a trailing `)`) into a separate flex column separated by `gap`, scattering alignment across the row. Always wrap all text inside a single `<span>`, and whenever a label carries a parenthesized suffix or code list (e.g., `Allow Status, Time, IP & WX (*70 / *81 / *82 / *83)`), place the parenthesized block on its own dedicated line (`.asl-check-text` + `.asl-check-code`) so text and special characters never split or scatter.
   - **Zero Horizontal Overflow**: `scrollWidth <= clientWidth` across all 11 viewport sizes; every table uses `.asl-table-wrap`.

3. **Run the Automated UI Alignment & Geometry Verifier**:
   ```bash
   make web verify-ui
   ```
   `scripts/verify_ui_layout.mjs` is wired into `make verify` and GitHub Actions CI. Do not commit or deploy UI changes unless `make web verify-ui` passes with 0 errors.

---

## 2. Architecture & Voice Engine Separation Rules

- **Voice Engines Must Remain Completely Separate**: TalkiePCM TMS5220 (`sw/allstar_lpc_synth.h` + `sw/allstar_lpc_vocab.h`), Natural Spoken Voice (`sw/allstar_voice_prompts.h`), and Hardware Morse CW (`allstar_fpga_trigger_cw`) are completely independent engines with zero cross-engine fallback. Each announcement feature (`ip_voice_engine`, `time_voice_engine`, `wx_voice_engine`, `parrot_voice_engine`) maintains its own independent engine setting.
- **Activity-Only CW ID**: Automatic periodic CW ID (`cw_id_en`) must only trigger on/during real RF keyup activity and stay silent when idle.
- **Child Process FD Safety**: All listening sockets must use `SOCK_CLOEXEC`, and all `fork()` children must close inherited FDs `>= 3` before `execvp()`. Never use `system()`/`popen()` with user-supplied input.

---

## 3. Hardware Safety, Privacy & Git Attribution Rules

- **Zynq AXI Base**: The LibreNode FPGA NBFM core lives at `0x43C50000` (`MAGIC=0x43C50008`, `VERSION=0x43C5000C`). Never `devmem` unmapped Zynq AXI addresses (can hang the AXI bus).
- **Privacy**: Never commit personal IP addresses, personal callsigns, real node credentials, or local user paths (`/home/...`) into tracked files, commits, or release notes.
- **Verification Before Release**: Always run `make web verify arm` before packaging or tagging a release.
- **Commits & Releases**: Sign off commits (`git commit -s`), keep GitHub release titles strictly to the tag name (e.g. `v1.1.0`), and include required attribution trailers.
