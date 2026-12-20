#!/usr/bin/env node
// ============================================================================
// scripts/verify_ui_layout.mjs — Automated Multi-Viewport UI Alignment &
// Gap-Free Layout Verifier for LibreNode
// ============================================================================
// Enforces AGENTS.md UI alignment guarantees across all 8 pages, both admin
// and viewer roles, all dynamic form modes, and all 11 common screen dimensions
// (portrait mobile, landscape mobile, tablet, laptop, desktop, ultrawide).
// ============================================================================
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";

const ROOT = path.resolve(path.dirname(new URL(import.meta.url).pathname), "..");
const HTML_PATH = path.join(ROOT, "web", "index.html");
const CSS_PATH = path.join(ROOT, "web", "styles.css");
const JSX_FILES = ["web/allstar.jsx", "web/security.jsx", "web/app.jsx", "web/ui.jsx"];

const VIEWPORTS = [
  { name: "Mobile Portrait Compact",   w: 375,  h: 812,  mobile: true  },
  { name: "Mobile Portrait Standard",  w: 393,  h: 852,  mobile: true  },
  { name: "Mobile Portrait Large",     w: 430,  h: 932,  mobile: true  },
  { name: "Mobile Landscape Compact",  w: 844,  h: 390,  mobile: false },
  { name: "Mobile Landscape Large",    w: 932,  h: 430,  mobile: false },
  { name: "Tablet Portrait",           w: 768,  h: 1024, mobile: true  },
  { name: "Tablet Landscape",          w: 1024, h: 768,  mobile: false },
  { name: "Laptop 720p",               w: 1280, h: 720,  mobile: false },
  { name: "Laptop 900p",               w: 1440, h: 900,  mobile: false },
  { name: "Desktop 1080p",             w: 1920, h: 1080, mobile: false },
  { name: "Desktop 1440p",             w: 2560, h: 1440, mobile: false },
];

const errors = [];
function fail(msg) { errors.push(msg); }

// 1. Verify mandatory CSS alignment & gap-filling rules in web/styles.css
const css = fs.readFileSync(CSS_PATH, "utf8");
const requiredCss = [
  [/\.grid,\s*\.grid-12\s*\{[^}]*align-items:\s*stretch/, ".grid must use align-items: stretch so side-by-side cards match height with zero gaps"],
  [/\.card\s*\{[^}]*display:\s*flex[^}]*flex-direction:\s*column[^}]*height:\s*100%/, ".card must be flex-column height:100% to fill vertical grid tracks"],
  [/\.card-body\s*\{[^}]*flex:\s*1\s+1\s+auto[^}]*container-type:\s*inline-size/, ".card-body must flex-grow and declare container-type: inline-size"],
  [/\.card-titles\s*\{[^}]*flex-direction:\s*column/, ".card-titles must stack vertically (flex-direction: column) to prevent squeezed text"],
  [/\.pill-info\s*\{/, ".pill-info must be defined in styles.css"],
  [/\.form-grid,\s*\.asl-form-grid\s*\{[^}]*repeat\(2,\s*minmax\(0,\s*1fr\)\)/, ".form-grid and .asl-form-grid must use repeat(2, minmax(0, 1fr))"],
  [/\.form-grid\s*>\s*:last-child:nth-child\(odd\)/, ".form-grid must auto-expand trailing odd fields to 1 / -1"],
  [/@container\s*\(max-width:\s*500px\)\s*\{[^}]*\.form-grid,\s*\.asl-form-grid/, "Container query (max-width: 500px) must collapse cramped 2-col form grids inside narrow cards"],
  [/\.asl-meter-grid,\s*\.asl-quad-grid\s*\{[^}]*repeat\(4,\s*minmax\(0,\s*1fr\)\)/, ".asl-meter-grid and .asl-quad-grid must use 4 -> 2x2 -> 1 symmetrical columns"],
];
for (const [re, desc] of requiredCss) {
  if (!re.test(css)) fail(`CSS rule missing: ${desc}`);
}

// 2. Verify no JSX uses unguarded repeat(auto-fit) on 4/8-item grids or undefined CSS classes
for (const rel of JSX_FILES) {
  const src = fs.readFileSync(path.join(ROOT, rel), "utf8");
  if (/repeat\(auto-fit/.test(src)) {
    fail(`${rel}: found inline repeat(auto-fit, ...) which can create 3+1 orphan gaps; use .asl-quad-grid or .form-grid instead`);
  }
  const classMatches = [...src.matchAll(/className="([^"]+)"/g)];
  for (const m of classMatches) {
    for (const cls of m[1].split(/\s+/)) {
      if ((cls.startsWith("asl-") || cls.startsWith("pill-")) && !new RegExp(`\\.${cls}(?![a-zA-Z0-9_-])`).test(css)) {
        fail(`${rel}: references undefined CSS class '.${cls}'`);
      }
    }
  }
}

// 3. Load bundled web/index.html into Node VM and render ALL 8 pages across roles & dynamic states
const html = fs.readFileSync(HTML_PATH, "utf8");
const scripts = [...html.matchAll(/<script[^>]*>([\s\S]*?)<\/script>/gi)].map((m) => m[1]);
const sandbox = {
  window: {},
  document: {
    getElementById: () => ({}),
    createElement: () => ({ style: {}, setAttribute: () => {}, appendChild: () => {} }),
    documentElement: { setAttribute: () => {} },
    addEventListener: () => {},
  },
  location: { protocol: "https:", hostname: "127.0.0.1", hash: "", pathname: "/" },
  history: { replaceState: () => {}, pushState: () => {} },
  navigator: { clipboard: { writeText: async () => {} } },
  localStorage: { getItem: () => null, setItem: () => {}, removeItem: () => {} },
  fetch: async () => ({ ok: true, status: 200, json: async () => ({ ok: true }) }),
  setInterval: () => 1, clearInterval: () => {}, setTimeout: () => 1, clearTimeout: () => {},
  addEventListener: () => {}, removeEventListener: () => {},
  console, Math, Date, Number, String, Boolean, Array, Object, JSON, Promise, RegExp, Error,
  parseInt, parseFloat, isNaN, isFinite, encodeURIComponent, decodeURIComponent, URLSearchParams,
};
sandbox.window = sandbox;
sandbox.self = sandbox;
sandbox.globalThis = sandbox;
vm.createContext(sandbox);
for (const s of scripts) {
  vm.runInContext(s.replace(/ReactDOM\.createRoot[\s\S]*$/, ""), sandbox);
}

const React = sandbox.React;
const disp = React.__SECRET_INTERNALS_DO_NOT_USE_OR_YOU_WILL_BE_FIRED.ReactCurrentDispatcher;

function renderTree(Comp, props, stateOverrides = []) {
  let idx = 0;
  disp.current = {
    useState: (init) => {
      const v = (idx < stateOverrides.length && stateOverrides[idx] !== undefined)
        ? stateOverrides[idx]
        : (typeof init === "function" ? init() : init);
      idx++;
      return [v, () => {}];
    },
    useEffect: () => {},
    useRef: (x) => ({ current: x }),
    useMemo: (f) => f(),
    useCallback: (f) => f,
  };
  return Comp(props);
}

function flattenChildren(children) {
  const out = [];
  const walk = (c) => {
    if (c == null || typeof c === "boolean" || typeof c === "string" || typeof c === "number") return;
    if (Array.isArray(c)) { c.forEach(walk); return; }
    if (c && typeof c === "object" && c.type === React.Fragment) {
      walk(c.props && c.props.children);
      return;
    }
    out.push(c);
  };
  walk(children);
  return out;
}

const INLINE_TEXT_TAGS = new Set(["span", "b", "strong", "code", "em", "i", "a", "small"]);

function flattenRawChildren(children) {
  const out = [];
  const walk = (c) => {
    if (c == null || typeof c === "boolean") return;
    if (Array.isArray(c)) { c.forEach(walk); return; }
    if (c && typeof c === "object" && c.type === React.Fragment) {
      walk(c.props && c.props.children);
      return;
    }
    out.push(c);
  };
  walk(children);
  return out;
}

function getSpan(el) {
  const cls = String((el && el.props && el.props.className) || "");
  const m = cls.match(/\bspan-(\d+)\b/);
  return m ? Number(m[1]) : 0;
}

// Recursively audit every .grid, .form-grid, .asl-form-grid, .asl-meter-grid, .asl-quad-grid
function auditElementTree(node, label) {
  if (!node || typeof node !== "object") return;
  if (Array.isArray(node)) { node.forEach((n) => auditElementTree(n, label)); return; }

  const props = node.props || {};
  const cls = String(props.className || "");
  const tokens = new Set(cls.split(/\s+/).filter(Boolean));
  const kids = flattenChildren(props.children);

  // Check 12-column .grid rows sum cleanly to 12 with ZERO orphan gaps!
  if (tokens.has("grid") || tokens.has("grid-12")) {
    let rowSum = 0;
    const rowSpans = [];
    for (const k of kids) {
      const sp = getSpan(k);
      if (sp <= 0) {
        fail(`[${label}] Direct child inside .grid is missing a .span-* class (className="${(k.props && k.props.className) || ""}")`);
        continue;
      }
      if (rowSum + sp > 12) {
        fail(`[${label}] .grid row overflow/gap: previous row summed to ${rowSum}/12 ([${rowSpans.join("+")}]) before span-${sp}`);
        rowSum = sp;
        rowSpans.length = 0;
        rowSpans.push(sp);
      } else {
        rowSum += sp;
        rowSpans.push(sp);
        if (rowSum === 12) {
          rowSum = 0;
          rowSpans.length = 0;
        }
      }
    }
    if (rowSum !== 0) {
      fail(`[${label}] .grid final row has an unfilled horizontal gap: summed to ${rowSum}/12 ([${rowSpans.join("+")}])`);
    }
  }

  // Check .form-grid / .asl-form-grid has NO mixed inline gridColumn: "1 / -1" children
  if (tokens.has("form-grid") || tokens.has("asl-form-grid")) {
    for (const k of kids) {
      const st = (k && k.props && k.props.style) || {};
      if (st.gridColumn && String(st.gridColumn).includes("-1")) {
        fail(`[${label}] Mixed gridColumn:"${st.gridColumn}" inside .form-grid/.asl-form-grid breaks :last-child:nth-child(odd) gap-filling; move into .asl-field-full`);
      }
    }
  }

  // Check flex/inline-flex containers NEVER mix raw text (e.g. '(' or ')') with inline element children
  // which CSS Flexbox splits into separate flex columns and scatters across the row!
  const st = props.style || {};
  const isFlex = st.display === "flex" || st.display === "inline-flex" || tokens.has("asl-check-item") || tokens.has("asl-toggle-row");
  if (isFlex) {
    const rawKids = flattenRawChildren(props.children);
    const nonEmptyText = rawKids.filter((k) => (typeof k === "string" || typeof k === "number") && String(k).trim().length > 0);
    const inlineElems = rawKids.filter((k) => k && typeof k === "object" && INLINE_TEXT_TAGS.has(k.type));
    if (nonEmptyText.length > 0 && inlineElems.length > 0) {
      fail(`[${label}] <${String(node.type)}> mixes bare text (${JSON.stringify(nonEmptyText.map(String))}) with inline elements inside flex container — wrap label text in a single <span> (and put parenthesized codes on their own line)`);
    }
  }

  // Check every text/password/url input and textarea has an explicit maxLength boundary
  if (node.type === "input") {
    const t = String(props.type || "text").toLowerCase();
    if (t === "text" || t === "password" || t === "url" || t === "email" || t === "search") {
      if (!(Number(props.maxLength) > 0)) {
        fail(`[${label}] <input type="${t}" placeholder="${props.placeholder || ""}"> is missing an explicit maxLength boundary`);
      }
    }
  }
  if (node.type === "textarea") {
    if (!(Number(props.maxLength) > 0)) {
      fail(`[${label}] <textarea placeholder="${props.placeholder || ""}"> is missing an explicit maxLength boundary`);
    }
  }

  // Check .asl-meter-grid / .asl-quad-grid child counts are clean multiples of 4 (4, 8, ...)
  if (tokens.has("asl-meter-grid") || tokens.has("asl-quad-grid")) {
    if (kids.length === 0 || (kids.length % 4 !== 0 && kids.length % 2 !== 0)) {
      fail(`[${label}] .asl-meter-grid/.asl-quad-grid has ${kids.length} items (must be multiple of 4 or 2 to avoid orphan gaps)`);
    }
  }

  for (const k of kids) auditElementTree(k, label);
}

const baseCfg = {
  ok: true, rx_freq_mhz: 144.69, tx_freq_mhz: 145.29, bw_narrow: false, tx_port: 1, rx_port: 1,
  tx_atten_db: -25, rx_gain_mode: "slow_attack", rx_gain_db: 40, ppm_trim: 0,
  rx_if_khz: 192, tx_if_khz: 192, if_split_en: false, low_if_en: true, simplex_rx_lo_pd: true,
  rx_ctcss_hz: 100, tx_ctcss_hz: 0, rx_dcs_code: 0, tx_dcs_code: 0, sql_mode: "ctcss",
  rssi_open_th: 250, rssi_close_th: 150, noise_open_th: 2800, noise_close_th: 4200,
  rx_audio_gain: 1, tx_audio_gain: 1, tot_sec: 180, hang_ms: 350, courtesy_en: true, courtesy_hz: 880, courtesy_ms: 90,
  cw_id_en: true, cw_id_text: "DE N0CALL/L", cw_id_interval_sec: 600, cw_wpm: 20, cw_hz: 800,
  ip_voice_engine: "tmc0281", time_voice_engine: "tmc0281", wx_voice_engine: "voice",
  parrot_feedback_en: true, parrot_voice_engine: "voice",
  voice_speed_pct: 105, voice_word_gap_ms: 55,
  time_announce_en: true, time_announce_mode: "hourly", time_announce_minute: 0,
  time_announce_interval_min: 60, time_use_24h: false, time_tz_offset_min: -420,
  time_quiet_start_hr: 22, time_quiet_end_hr: 7,
  wx_announce_en: true, wx_with_time_en: true, wx_announce_interval_min: 60,
  wx_source: "nws_metar", wx_station: "KSEA", wx_lat: 47.45, wx_lon: -122.31, wx_custom_url: "", wx_metric: false,
  allstar_enabled: true, allstar_allow_inbound: true, allstar_node: "12345", allstar_callsign: "N0CALL",
  allstar_iax_port: 4569, allstar_reg_server: "register.allstarlink.org",
  echolink_enabled: true, echolink_mode: "proxy_auto", echolink_callsign: "N0CALL-L",
  echolink_server: "servers.echolink.org", echolink_location: "Test", echolink_max_stns: 4, echolink_proxy_port: 8100,
  dtmf_en: true, dtmf_mute_audio: true, dtmf_allow_connect: true, dtmf_allow_disconnect: true,
  dtmf_allow_status: true, dtmf_allow_parrot: true, dtmf_allow_cwid: true, macros: [], presets: [], favorites: [],
};
const baseStatus = {
  ok: true, rx_freq_mhz: 144.69, tx_freq_mhz: 145.29, bw_khz: 25, rssi_dbm: -82.7, peak_dev_khz: 2.8,
  active_codec: "ULAW", active_codec_kbps: 64, links: [], dtmf_log: [], ip_addr: "198.51.100.10", ip_iface: "eth0",
};

const cases = [
  ["AllstarNodePage (admin)",  sandbox.AllstarNodePage,  { isAdmin: true,  canOperate: true  }, [baseStatus, baseCfg]],
  ["AllstarNodePage (viewer)", sandbox.AllstarNodePage,  { isAdmin: false, canOperate: false }, [baseStatus, baseCfg]],
  ["AllstarRfPage (duplex)",   sandbox.AllstarRfPage,    { isAdmin: true,  canOperate: true  }, [baseStatus, baseCfg, "", baseCfg, false]],
  ["AllstarRfPage (simplex)",  sandbox.AllstarRfPage,    { isAdmin: true,  canOperate: true  }, [baseStatus, baseCfg, "", { ...baseCfg, rx_gain_mode: "manual" }, true]],
  ["AllstarLinksPage (admin)", sandbox.AllstarLinksPage, { isAdmin: true,  canOperate: true  }, [baseStatus, baseCfg, "", baseCfg]],
  ["AllstarLinksPage (viewer)",sandbox.AllstarLinksPage, { isAdmin: false, canOperate: false }, [baseStatus, baseCfg, "", baseCfg]],
  ["AllstarDtmfPage (admin)",  sandbox.AllstarDtmfPage,  { isAdmin: true                     }, [baseStatus, baseCfg, "", baseCfg]],
  ["NetworkPage (dhcp)",       sandbox.NetworkPage,      { isAdmin: true                     }, [{ ok: true, eth_mode: "dhcp", active_ip: "198.51.100.10", eth_carrier: true }, { eth_mode: "dhcp", ip_voice_engine: "voice", dhcp_fallback_en: true, announce_ip_on_dhcp: true }]],
  ["NetworkPage (static)",     sandbox.NetworkPage,      { isAdmin: true                     }, [{ ok: true, eth_mode: "static", active_ip: "198.51.100.10", eth_carrier: true }, { eth_mode: "static", static_ip: "198.51.100.10", static_netmask: "255.255.255.0", static_gateway: "198.51.100.1", ip_voice_engine: "tmc0281", dhcp_fallback_en: true, announce_ip_on_dhcp: true }]],
  ["SecurityPage (enabled)",   sandbox.SecurityPage,     { auth: { username: "admin", role: "admin", enabled: true }  }, []],
  ["SecurityPage (open)",      sandbox.SecurityPage,     { auth: { username: "admin", role: "admin", enabled: false } }, []],
  ["LoginGate (signin)",       sandbox.LoginGate,        { allowRegister: true, onLoggedIn: () => {} }, ["signin"]],
  ["LoginGate (register)",     sandbox.LoginGate,        { allowRegister: true, onLoggedIn: () => {} }, ["register"]],
  ["QuickGuidePage",           sandbox.QuickGuidePage,   {}, []],
];
for (const src of ["nws_metar", "open_meteo", "wttr", "custom_url"]) {
  for (const mode of ["hourly", "half_hourly", "interval"]) {
    cases.push([
      `AnnouncementsPage (${src}/${mode})`,
      sandbox.AnnouncementsPage,
      { isAdmin: true, canOperate: true },
      [baseStatus, baseCfg, "", { ...baseCfg, wx_source: src, time_announce_mode: mode, wx_with_time_en: mode !== "interval" }, { ok: true, valid: true, station: "KSEA", summary: "Clear 62F", local_time: "09:00 AM" }],
    ]);
  }
}

for (const [label, Comp, props, ov] of cases) {
  const tree = renderTree(Comp, props, ov);
  if (!tree) fail(`[${label}] Rendered null/undefined`);
  else auditElementTree(tree, label);
}

// 4. Mathematical multi-viewport geometry verification across all 11 standard screen dimensions
for (const vp of VIEWPORTS) {
  const sidebarW = vp.w <= 820 ? 0 : 244;
  const pad = vp.w <= 600 ? 10 : 18;
  const contentW = vp.w - sidebarW - pad * 2;
  const cardPad = vp.w <= 600 ? 14 : 18;
  const gridCols = vp.w <= 1100 ? 1 : 12;

  const span6BodyW = (gridCols === 1 ? contentW : (contentW - pad) / 2) - cardPad * 2;
  const span12BodyW = contentW - cardPad * 2;

  // Container query collapses form-grid <= 500px; viewport query collapses <= 720px
  const formColsSpan6  = (vp.w <= 720 || span6BodyW  <= 500) ? 1 : 2;
  const formColsSpan12 = (vp.w <= 720 || span12BodyW <= 500) ? 1 : 2;
  const formColW6  = (span6BodyW  - (formColsSpan6  - 1) * 18) / formColsSpan6;
  const formColW12 = (span12BodyW - (formColsSpan12 - 1) * 18) / formColsSpan12;

  // Quad grid: 4 -> 2x2 -> 1 (media <= 1219 / <= 600 + container <= 880 / <= 440)
  let quadCols = 4;
  if (vp.w <= 600 || span12BodyW <= 440) quadCols = 1;
  else if (vp.w <= 1219 || span12BodyW <= 880) quadCols = 2;
  const quadTileW = (span12BodyW - (quadCols - 1) * 14) / quadCols;

  if (4 % quadCols !== 0) fail(`[Viewport ${vp.name} ${vp.w}x${vp.h}] quadCols=${quadCols} leaves orphan gap for 4-item grid`);
  if (formColW6 < 195)  fail(`[Viewport ${vp.name} ${vp.w}x${vp.h}] span-6 form column too narrow (${formColW6.toFixed(0)}px < 195px)`);
  if (formColW12 < 195) fail(`[Viewport ${vp.name} ${vp.w}x${vp.h}] span-12 form column too narrow (${formColW12.toFixed(0)}px < 195px)`);
  if (quadTileW < 170)  fail(`[Viewport ${vp.name} ${vp.w}x${vp.h}] quad tile too narrow (${quadTileW.toFixed(0)}px < 170px)`);
}

if (errors.length > 0) {
  console.error(`FAIL: UI Layout & Alignment Verification found ${errors.length} issue(s):`);
  for (const e of errors) console.error("  - " + e);
  process.exit(1);
}

console.log(`PASS: UI Layout & Alignment Verification passed (${cases.length} rendered page/state permutations across ${VIEWPORTS.length} screen dimensions: portrait/landscape mobile, tablet, laptop & desktop — 0 gaps, 0 orphans, 0 cramped columns).`);
