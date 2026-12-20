// ============================================================================
// allstar.jsx — LibreNode FPGA RF Hotspot Portal (Zynq-7020 / AD936x)
// ============================================================================
const { useState: useAslS, useEffect: useAslE, useRef: useAslR } = React;

const ALLSTAR_CTCSS_TONES = [
  0, 67.0, 69.3, 71.9, 74.4, 77.0, 79.7, 82.5, 85.4, 88.5, 91.5, 94.8, 97.4,
  100.0, 103.5, 107.2, 110.9, 114.8, 118.8, 123.0, 127.3, 131.8, 136.5, 141.3,
  146.2, 151.4, 156.7, 159.8, 162.2, 165.5, 167.9, 171.3, 173.8, 177.3, 179.9,
  183.5, 186.2, 189.9, 192.8, 196.6, 199.5, 203.5, 206.5, 210.7, 218.1, 225.7,
  229.1, 233.6, 241.8, 250.3, 254.1
];

const ALLSTAR_DCS_CODES = [
  0, 23, 25, 26, 31, 32, 36, 43, 47, 51, 53, 54, 65, 71, 72, 73, 74, 114, 115,
  116, 122, 125, 131, 132, 134, 143, 145, 152, 155, 156, 162, 165, 172, 174,
  205, 212, 223, 225, 226, 243, 244, 245, 246, 251, 252, 255, 261, 263, 265,
  266, 271, 274, 306, 311, 315, 325, 331, 332, 343, 346, 351, 356, 364, 365,
  371, 411, 412, 413, 423, 431, 432, 445, 446, 452, 454, 455, 462, 464, 465,
  466, 503, 506, 516, 523, 526, 532, 546, 565, 606, 612, 624, 627, 631, 632,
  654, 662, 664, 703, 712, 723, 731, 732, 734, 743, 754
];

// Common amateur hotspot & shared non-protected (SNP) frequency allocations
// (2m, 1.25m & 70cm; calling channels intentionally omitted).
const ALLSTAR_2M_DUPLEX = [
  { label: "2m Pair", rx: 144.690, tx: 145.290, desc: "144.690 / 145.290" },
];

const ALLSTAR_2M_SIMPLEX = [
  { label: "146.540", rx: 146.540, tx: 146.540 },
  { label: "146.560", rx: 146.560, tx: 146.560 },
  { label: "146.580", rx: 146.580, tx: 146.580 },
  { label: "147.520", rx: 147.520, tx: 147.520 },
  { label: "147.540", rx: 147.540, tx: 147.540 },
  { label: "147.560", rx: 147.560, tx: 147.560 },
  { label: "147.580", rx: 147.580, tx: 147.580 },
  { label: "147.600", rx: 147.600, tx: 147.600 },
];

const ALLSTAR_125M_DUPLEX = [
  { label: "1.25m Pair 1", rx: 222.400, tx: 224.000, desc: "222.400 / 224.000" },
  { label: "1.25m Pair 2", rx: 223.120, tx: 224.720, desc: "223.120 / 224.720" },
  { label: "1.25m Pair 3", rx: 223.240, tx: 224.840, desc: "223.240 / 224.840" },
];

const ALLSTAR_70CM_SIMPLEX = [
  { label: "430.4125", rx: 430.4125, tx: 430.4125 },
  { label: "430.4250", rx: 430.4250, tx: 430.4250 },
  { label: "439.4125", rx: 439.4125, tx: 439.4125 },
  { label: "439.4250", rx: 439.4250, tx: 439.4250 },
];

const ALLSTAR_70CM_DUPLEX = [
  { label: "Pair 1", rx: 430.4375, tx: 439.4375, desc: "430.4375 / 439.4375" },
  { label: "Pair 2", rx: 430.4500, tx: 439.4500, desc: "430.4500 / 439.4500" },
  { label: "Pair 3", rx: 430.4625, tx: 439.4625, desc: "430.4625 / 439.4625" },
  { label: "Pair 4", rx: 430.4750, tx: 439.4750, desc: "430.4750 / 439.4750" },
];

const ALLSTAR_MACRO_ACTIONS = [
  { id: "connect_allstar",   label: "Connect AllStar Node (Transceive)" },
  { id: "monitor_allstar",   label: "Monitor AllStar Node (RX Only)" },
  { id: "connect_echolink",  label: "Connect EchoLink Node" },
  { id: "disconnect_node",   label: "Disconnect Specific Node" },
  { id: "disconnect_all",    label: "Disconnect All Links" },
  { id: "switch_preset",     label: "Switch RF Channel Preset (index 0..15)" },
  { id: "parrot_test",       label: "Arm Local RF Audio Parrot" },
  { id: "cw_id",             label: "Transmit Hardware CW Station ID" },
  { id: "announce_status",   label: "Announce Active Link Count (CW)" },
  { id: "announce_ip",       label: "Speak Node IP Address (Voice)" },
  { id: "announce_time",     label: "Speak Local Time (Voice)" },
  { id: "announce_weather",  label: "Speak Current Weather (Voice)" },
  { id: "toggle_tx_inhibit", label: "Toggle RF TX Safety Inhibit" },
];

function aslApiBase() {
  return "";
}

function aslAuthHeaders(json = true) {
  return (typeof secHeaders === "function") ? secHeaders(json) : (json ? { "Content-Type": "application/json" } : {});
}

function fmtDcs(code) {
  if (!code || code <= 0) return "Off";
  return "D" + String(code).padStart(3, "0") + "N";
}

function codecPillTone(codec) {
  if (!codec || codec === "IDLE") return "muted";
  if (codec === "SLIN" || codec === "ULAW" || codec === "ALAW" || codec === "G726" || codec === "G726-AAL2" || codec === "ADPCM") return "ok";
  if (codec === "GSM" || codec === "CONNECTING" || codec === "DETECTING") return "warn";
  if (codec === "UNDETECTED" || codec === "UNSUPPORTED" || codec === "NONE") return "bad";
  return "muted";
}

function fmtCodecBadge(codec) {
  if (!codec || codec === "IDLE") return "Idle";
  if (codec === "CONNECTING") return "Connecting";
  if (codec === "DETECTING") return "Detecting";
  if (codec === "UNDETECTED") return "No Codec";
  if (codec === "UNSUPPORTED") return "Unsupported";
  if (codec === "G726" || codec === "G726-AAL2") return "G.726";
  return codec;
}

function fmtElapsed(sec) {
  const s = Math.max(0, Number(sec || 0));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const r = s % 60;
  return h > 0 ? `${h}h ${m}m` : (m > 0 ? `${m}m ${r}s` : `${r}s`);
}

function useAllstarState(pollMs = 1000) {
  const [status, setStatus] = useAslS(null);
  const [cfg, setCfg] = useAslS(null);
  const [err, setErr] = useAslS("");

  const loadConfig = async () => {
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/config", {
        cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false)
      });
      const j = await r.json().catch(() => null);
      if (r.ok && j && j.ok) { setCfg(j); setErr(""); }
      else if (j && j.error) setErr(j.error);
    } catch (e) {
      setErr("AllStar daemon unreachable (:8090)");
    }
  };

  const loadStatus = async () => {
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/status", {
        cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false)
      });
      const j = await r.json().catch(() => null);
      if (r.ok && j && j.ok) { setStatus(j); setErr(""); }
      else if (j && j.error) setErr(j.error);
    } catch (e) {
      setErr("AllStar daemon offline — verify AllStar FPGA core is active.");
    }
  };

  useAslE(() => {
    loadConfig();
    loadStatus();
    if (!pollMs) return;
    const t = setInterval(loadStatus, pollMs);
    return () => clearInterval(t);
  }, [pollMs]);

  return { status, setStatus, cfg, setCfg, err, setErr, loadConfig, loadStatus };
}

// ============================================================================
// 1. AllStar Hotspot Dashboard (Live RF Telemetry, Active Links & DTMF Keypad)
// ============================================================================
function AllstarNodePage({ isAdmin, canOperate }) {
  const { status, setStatus, cfg, err, loadConfig, loadStatus } = useAllstarState(350);
  const [dialNode, setDialNode] = useAslS("");
  const [dialNet, setDialNet] = useAslS("allstar");
  const [dialMode, setDialMode] = useAslS("transceive");
  const [dtmfInput, setDtmfInput] = useAslS("");
  const [busy, setBusy] = useAslS(false);
  const [msg, setMsg] = useAslS("");
  const [actErr, setActErr] = useAslS("");
  const lastRxPlRef = useAslR(100.0);
  const lastTxPlRef = useAslR(100.0);

  useAslE(() => {
    if (cfg && Number(cfg.rx_ctcss_hz || 0) > 50) lastRxPlRef.current = Number(cfg.rx_ctcss_hz);
    if (cfg && Number(cfg.tx_ctcss_hz || 0) > 50) lastTxPlRef.current = Number(cfg.tx_ctcss_hz);
  }, [cfg]);

  const rxPlEnabled = !!(cfg && Number(cfg.rx_ctcss_hz || 0) > 50);
  const txPlEnabled = !!(cfg && Number(cfg.tx_ctcss_hz || 0) > 50);
  const inboundAllowed = !!(cfg && cfg.allstar_allow_inbound !== false);
  const cwIdEnabled = !!(cfg && cfg.cw_id_en);
  const parrotFeedbackOn = !!(cfg && cfg.parrot_feedback_en !== false);

  const toggleInbound = async () => {
    if (!isAdmin || !cfg) return;
    const next = !inboundAllowed;
    await doPost("/api/allstar/config", { allstar_allow_inbound: next },
      next ? "Incoming AllStar node connections ALLOWED" : "Incoming AllStar node connections BLOCKED (outbound only)");
    loadConfig();
  };

  const toggleCwId = async () => {
    if (!isAdmin || !cfg) return;
    const next = !cwIdEnabled;
    await doPost("/api/allstar/config", { cw_id_en: next },
      next ? "CW ID enabled (announces on keyup & periodically during activity — silent when idle)"
           : "Automatic CW ID turned OFF");
    loadConfig();
  };

  const toggleParrotFeedback = async () => {
    if (!isAdmin || !cfg) return;
    const next = !parrotFeedbackOn;
    await doPost("/api/allstar/config", { parrot_feedback_en: next },
      next ? "Local Parrot (*55) voice feedback ON (55553-style audio & deviation report)"
           : "Local Parrot (*55) voice feedback OFF (pure audio loopback only)");
    loadConfig();
  };

  const toggleRxPl = async () => {
    if (!isAdmin || !cfg) return;
    if (rxPlEnabled) {
      lastRxPlRef.current = Number(cfg.rx_ctcss_hz);
      await doPost("/api/allstar/config", {
        rx_ctcss_hz: 0,
        sql_mode: (cfg.sql_mode === "ctcss" || !cfg.sql_mode) ? "carrier" : cfg.sql_mode
      }, "RX PL Gate (HT -> Node) turned OFF — Carrier Squelch active");
    } else {
      const tone = lastRxPlRef.current > 50 ? lastRxPlRef.current : (lastTxPlRef.current > 50 ? lastTxPlRef.current : 100.0);
      await doPost("/api/allstar/config", {
        rx_ctcss_hz: tone,
        sql_mode: "ctcss"
      }, `RX PL Gate (HT -> Node) turned ON (${tone.toFixed(1)} Hz)`);
    }
    loadConfig();
  };

  const toggleTxPl = async () => {
    if (!isAdmin || !cfg) return;
    if (txPlEnabled) {
      lastTxPlRef.current = Number(cfg.tx_ctcss_hz);
      await doPost("/api/allstar/config", {
        tx_ctcss_hz: 0
      }, "TX PL Encode (Node -> HT) turned OFF");
    } else {
      const tone = lastTxPlRef.current > 50 ? lastTxPlRef.current : (lastRxPlRef.current > 50 ? lastRxPlRef.current : 100.0);
      await doPost("/api/allstar/config", {
        tx_ctcss_hz: tone
      }, `TX PL Encode (Node -> HT) turned ON (${tone.toFixed(1)} Hz)`);
    }
    loadConfig();
  };

  const doPost = async (path, payload, okMsg) => {
    setBusy(true); setMsg(""); setActErr("");
    try {
      const r = await fetch(aslApiBase() + path, {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify(payload || {})
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setActErr(j.error || `HTTP ${r.status}`);
      } else {
        if (j.links !== undefined) setStatus(j);
        else loadStatus();
        if (j.message || okMsg) setMsg(j.message || okMsg);
      }
    } catch (e) {
      setActErr("Request failed — check AllStar daemon connection.");
    } finally {
      setBusy(false);
    }
  };

  const applyPreset = async (pr) => {
    if (!isAdmin) return;
    await doPost("/api/allstar/config", {
      rx_freq_mhz: pr.rx_freq_mhz,
      tx_freq_mhz: pr.tx_freq_mhz,
      rx_ctcss_hz: pr.rx_ctcss_hz,
      tx_ctcss_hz: pr.tx_ctcss_hz,
      rx_dcs_code: pr.rx_dcs_code || 0,
      tx_dcs_code: pr.tx_dcs_code || 0,
      bw_narrow: !!pr.bw_narrow,
      sql_mode: pr.sql_mode || "ctcss",
    }, `Tuned RF channel to ${pr.label} (${Number(pr.rx_freq_mhz).toFixed(4)} MHz)`);
    loadConfig();
  };

  const rssiDbm = status ? Number(status.rssi_dbm ?? -120) : -120;
  const rssiPct = Math.max(0, Math.min(100, ((rssiDbm + 120) / 90) * 100));
  const devKhz  = status ? Number(status.peak_dev_khz ?? 0) : 0;
  const devPct  = Math.max(0, Math.min(100, (devKhz / 5.5) * 100));
  const aslAudioDb  = status ? Number(status.allstar_audio_dbfs ?? -60) : -60;
  const aslAudioPct = Math.max(0, Math.min(100, ((aslAudioDb + 60) / 60) * 100));
  const aslAudioDir = (status && status.allstar_audio_dir) || "idle";
  const nodeTxKeyed = !!(status && (status.node_tx_keyed || status.ptt_active));
  const nodeTxSrc   = (status && status.node_tx_source) || (nodeTxKeyed ? "TX Active" : "Standby");
  const netRxKeyed  = !!(status && status.net_rx_keyed);
  const netTxKeyed  = !!(status && status.net_tx_keyed);
  const links   = (status && Array.isArray(status.links)) ? status.links : [];
  const dtmfLog = (status && Array.isArray(status.dtmf_log)) ? status.dtmf_log : [];
  const presets = (cfg && Array.isArray(cfg.presets)) ? cfg.presets : [];
  const favs    = (cfg && Array.isArray(cfg.favorites)) ? cfg.favorites : [];

  const keys = ["1","2","3","A", "4","5","6","B", "7","8","9","C", "*","0","#","D"];

  return (
    <div className="page">
      <div className="grid">
        {err && (
          <Card title="AllStar Hotspot Status" className="span-12">
            <Pill tone="warn" dot>{err}</Pill>
          </Card>
        )}

        {/* Top Live Status Strip */}
        <Card
          title="AllStar / EchoLink FPGA Hotspot"
          sub={status ? `${Number(status.rx_freq_mhz).toFixed(4)} MHz ${Math.abs(status.rx_freq_mhz - status.tx_freq_mhz) < 0.0001 ? "Simplex" : `Split TX ${Number(status.tx_freq_mhz).toFixed(4)} MHz`} · ${status.bw_khz} kHz FM · ${status.sim_mode ? "Sim Mode" : "Zynq-7020 FPGA HW"}` : "Connecting..."}
          className="span-12"
          right={
            <div style={{ display: "flex", gap: 8, flexWrap: "wrap", alignItems: "center" }}>
              <Pill tone={status && status.ptt_active ? "bad" : (status && status.cor_active ? "ok" : "muted")} dot style={{ minWidth: 124, justifyContent: "center" }}>
                {status && status.ptt_active ? "TX ON AIR" : (status && status.cor_active ? "RX COR ACTIVE" : "STANDBY")}
              </Pill>
              {status && status.active_codec && status.active_codec !== "IDLE" && (
                <Pill tone={codecPillTone(status.active_codec)} dot title={status.active_codec_kbps ? `${status.active_codec} (${status.active_codec_kbps} kbps)` : status.active_codec}>
                  Codec: {fmtCodecBadge(status.active_codec)}
                </Pill>
              )}
              {status && status.tx_inhibit && <Pill tone="warn" dot>TX INHIBITED</Pill>}
              {status && status.tot_tripped && <Pill tone="bad" dot>TOT TRIPPED</Pill>}
              {status && status.parrot_armed && <Pill tone="ok" dot>PARROT ARMED</Pill>}
            </div>
          }
        >
          <div className="asl-meter-grid">
            <div style={{ padding: 12, borderRadius: 10, background: "var(--surface-2, rgba(255,255,255,0.03))", border: "1px solid var(--border)" }}>
              <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", gap: 8, flexWrap: "wrap", fontSize: "0.78rem", marginBottom: 6 }}>
                <span className="dim">RF Carrier S-Meter</span>
                <b className="mono">{rssiDbm.toFixed(1)} dBm</b>
              </div>
              <div style={{ height: 10, borderRadius: 6, background: "rgba(255,255,255,0.08)", overflow: "hidden" }}>
                <div style={{ width: `${rssiPct}%`, height: "100%", background: "linear-gradient(90deg, #22c55e, #eab308, #ef4444)", transition: "width 120ms" }} />
              </div>
              <div style={{ display: "flex", gap: 6, flexWrap: "wrap", marginTop: 10 }}>
                <Pill tone={status && status.sql_open ? "ok" : "muted"} dot>SQL</Pill>
                <Pill tone={status && status.ctcss_lock ? "ok" : "muted"} dot>PL</Pill>
                <Pill tone={status && status.dcs_lock ? "ok" : "muted"} dot>DCS</Pill>
                <Pill tone={status && status.dtmf_active ? "warn" : "muted"} dot>DTMF</Pill>
                <Pill tone={status && status.cw_busy ? "warn" : "muted"} dot>CW</Pill>
              </div>
            </div>

            <div style={{ padding: 12, borderRadius: 10, background: "var(--surface-2, rgba(255,255,255,0.03))", border: "1px solid var(--border)" }}>
              <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", gap: 8, flexWrap: "wrap", fontSize: "0.78rem", marginBottom: 6 }}>
                <span className="dim">Peak FM Deviation (0–5 kHz)</span>
                <b className="mono">{devKhz.toFixed(2)} kHz</b>
              </div>
              <div style={{ height: 10, borderRadius: 6, background: "rgba(255,255,255,0.08)", overflow: "hidden" }}>
                <div style={{ width: `${devPct}%`, height: "100%", background: devKhz > 4.6 ? "#ef4444" : "#38bdf8", transition: "width 120ms" }} />
              </div>
              <div className="mono dim" style={{ fontSize: "0.75rem", marginTop: 10 }}>
                Ports: RX{status ? status.rx_port : 1} / TX{status ? status.tx_port : 1} · FIFOs: RX {status ? status.rx_fifo : 0} / TX {status ? status.tx_fifo : 0}
              </div>
            </div>

            <div style={{ padding: 12, borderRadius: 10, background: nodeTxKeyed ? "rgba(239,68,68,0.08)" : "var(--surface-2, rgba(255,255,255,0.03))", border: nodeTxKeyed ? "1px solid rgba(239,68,68,0.45)" : "1px solid var(--border)", transition: "border-color 150ms, background 150ms" }}>
              <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", gap: 6, fontSize: "0.78rem", marginBottom: 6 }}>
                <span className="dim">AllStar Audio Meter</span>
                <b className="mono">{aslAudioDb <= -59.5 ? "— dBFS" : `${aslAudioDb.toFixed(1)} dBFS`}</b>
              </div>
              <div style={{ height: 10, borderRadius: 6, background: "rgba(255,255,255,0.08)", overflow: "hidden" }}>
                <div style={{ width: `${aslAudioPct}%`, height: "100%", background: aslAudioDb > -6 ? "#ef4444" : (aslAudioDb > -14 ? "#f59e0b" : "#22c55e"), transition: "width 90ms" }} />
              </div>
              <div style={{ display: "flex", gap: 6, flexWrap: "wrap", marginTop: 10 }}>
                <Pill tone={nodeTxKeyed ? "bad" : "muted"} dot>
                  {nodeTxKeyed ? `NODE TX: KEYED (${nodeTxSrc})` : "NODE TX: IDLE"}
                </Pill>
                {(() => {
                  const dirTone = (aslAudioDir === "rx" || netRxKeyed) ? "ok" : ((aslAudioDir === "tx" || netTxKeyed) ? "warn" : "muted");
                  const dirLbl  = (aslAudioDir === "rx" || netRxKeyed) ? "AUDIO: LINK → RF" : ((aslAudioDir === "tx" || netTxKeyed) ? "AUDIO: RF → LINK" : "AUDIO: IDLE");
                  return <Pill tone={dirTone} dot>{dirLbl}</Pill>;
                })()}
              </div>
            </div>

            <div style={{ padding: 12, borderRadius: 10, background: "var(--surface-2, rgba(255,255,255,0.03))", border: "1px solid var(--border)" }}>
              <div style={{ fontSize: "0.78rem", marginBottom: 6 }} className="dim">Network Registration</div>
              <div style={{ display: "flex", flexDirection: "column", gap: 6, alignItems: "flex-start" }}>
                {(() => {
                  const aslOn = !!(status && status.allstar_enabled);
                  const aslOk = !!(status && status.allstar_registered);
                  const aslNode = (status && status.allstar_node) ? `#${status.allstar_node}` : "";
                  const aslRaw = (status && status.allstar_reg_status) || "";
                  const aslTxt = !aslOn
                    ? "AllStar · Off"
                    : aslOk
                      ? `AllStar ${aslNode} · Online`.replace(/\s+/g, " ")
                      : `AllStar ${aslNode} · ${aslRaw.replace(/\s*\(AllStar Node [^)]+\)/i, "") || "Connecting"}`.replace(/\s+/g, " ");
                  return (
                    <span className={`pill pill-wrap pill-${aslOk ? "ok" : (aslOn ? "warn" : "neutral")}`} title={aslRaw || undefined}>
                      <span className="pill-dot" />
                      {aslTxt}
                    </span>
                  );
                })()}
                {(() => {
                  const elOn = !!(status && status.echolink_enabled);
                  const elOk = !!(status && status.echolink_registered);
                  const elCs = (status && status.echolink_callsign) || "";
                  const elNode = (status && status.echolink_discovered_node) ? ` (#${status.echolink_discovered_node})` : "";
                  const elRaw = (status && status.echolink_reg_status) || "";
                  const elVia = elRaw.includes("Proxy") ? " · Proxy" : (elOk ? " · Direct" : "");
                  const elTxt = !elOn
                    ? "EchoLink · Off"
                    : elOk
                      ? `EchoLink ${elCs}${elNode} · Online${elVia}`.replace(/\s+/g, " ")
                      : `EchoLink ${elCs}${elNode} · ${elRaw || "Connecting"}`.replace(/\s+/g, " ");
                  return (
                    <span className={`pill pill-wrap pill-${elOk ? "ok" : (elOn ? "warn" : "neutral")}`} title={elRaw || undefined}>
                      <span className="pill-dot" />
                      {elTxt}
                    </span>
                  );
                })()}
              </div>
            </div>
          </div>

          {canOperate && (
            <div style={{ display: "flex", gap: 8, flexWrap: "wrap", alignItems: "center", paddingTop: 10, borderTop: "1px solid var(--border)" }}>
              {isAdmin && cfg && (
                <>
                  <button
                    type="button"
                    className={`btn sm ${rxPlEnabled ? "primary" : "ghost"}`}
                    disabled={busy}
                    onClick={toggleRxPl}
                    title="Gate HT transmissions into the node with RX CTCSS PL tone (Off = Carrier Squelch)"
                  >
                    {rxPlEnabled ? `RX PL: ${Number(cfg.rx_ctcss_hz).toFixed(1)} Hz` : "RX PL: OFF"}
                  </button>
                  <button
                    type="button"
                    className={`btn sm ${txPlEnabled ? "primary" : "ghost"}`}
                    disabled={busy}
                    onClick={toggleTxPl}
                    title="Encode TX CTCSS PL tone from the node to your handheld (usually Off)"
                  >
                    {txPlEnabled ? `TX PL: ${Number(cfg.tx_ctcss_hz).toFixed(1)} Hz` : "TX PL: OFF"}
                  </button>
                  <button
                    type="button"
                    className={`btn sm ${inboundAllowed ? "primary" : "ghost"}`}
                    disabled={busy}
                    onClick={toggleInbound}
                    title="Allow or reject incoming IAX2 connections initiated by remote AllStarLink nodes (requires UDP 4569 port forward on WAN)"
                  >
                    {inboundAllowed ? "Inbound: ON" : "Inbound: OFF"}
                  </button>
                  <button
                    type="button"
                    className={`btn sm ${cwIdEnabled ? "primary" : "ghost"}`}
                    disabled={busy}
                    onClick={toggleCwId}
                    title="Auto CW Station ID: announces on keyup and periodically during active keyups only — completely silent when idle"
                  >
                    {cwIdEnabled ? "CW ID: KEYUP" : "CW ID: OFF"}
                  </button>
                  <button
                    type="button"
                    className={`btn sm ${parrotFeedbackOn ? "primary" : "ghost"}`}
                    disabled={busy}
                    onClick={toggleParrotFeedback}
                    title="Speak 55553-style audio level &amp; FM deviation report after local *55 parrot playback (Off = pure loopback only)"
                  >
                    {parrotFeedbackOn ? "Parrot Report: ON" : "Parrot Report: OFF"}
                  </button>
                </>
              )}
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/cw_id", {}, "Triggered Hardware CW ID")}>
                Send CW ID
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/dtmf", { digits: "*55" }, "RF Parrot armed (*55)")}>
                Parrot (*55)
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/test_tone", {}, "Sent Courtesy Test Beep")}>
                Test Beep
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/announce_time", { include_weather: false }, "Speaking local time (*81)")} title="Speak local time over RF TX (*81)">
                Time (*81)
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/announce_weather", {}, "Speaking current weather (*83)")} title="Fetch &amp; speak current weather over RF TX (*83)">
                Weather (*83)
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/announce_ip", {}, "Speaking node IP (*82)")} title="Speak active IPv4 address over RF TX (*82)">
                IP (*82)
              </button>
              {(() => {
                const carrierOn = !!(status && status.test_carrier_active);
                const el = status ? Number(status.tx_elapsed_s || 0) : 0;
                const tot = status ? Number(status.tot_sec || 180) : 180;
                const fmt = (s) => `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
                return (
                  <button
                    type="button"
                    className={`btn sm ${carrierOn ? "danger" : "ghost"}`}
                    style={carrierOn ? { background: "#dc2626", color: "#fff", borderColor: "#ef4444" } : undefined}
                    disabled={busy || (status && status.tx_inhibit && !carrierOn)}
                    onClick={() => doPost("/api/allstar/test_carrier", { active: !carrierOn }, carrierOn ? "Continuous Carrier unkeyed" : "Continuous Carrier TX ON (3m TOT)")}
                    title="Key a continuous unmodulated carrier for RF/audio bench testing (auto-unkeys at 3-minute TOT)"
                  >
                    {carrierOn ? `Unkey Carrier (${fmt(el)} / ${fmt(tot)})` : "Key Carrier (3m TOT)"}
                  </button>
                );
              })()}
            </div>
          )}
          {status && status.codec_warning && (
            <div style={{ marginTop: 10, padding: "8px 12px", borderRadius: 8, background: "rgba(239,68,68,0.14)", border: "1px solid rgba(239,68,68,0.45)", color: "#fca5a5", fontSize: "0.82rem", display: "flex", flexWrap: "wrap", alignItems: "center", gap: 8 }}>
              <Pill tone="bad" dot>CODEC ALERT</Pill>
              <span style={{ minWidth: 0, overflowWrap: "anywhere" }}>{status.codec_warning}</span>
            </div>
          )}
          {status && status.link_alert && (
            <div style={{ marginTop: 10, padding: "8px 12px", borderRadius: 8, background: "rgba(245,158,11,0.14)", border: "1px solid rgba(245,158,11,0.45)", color: "#fcd34d", fontSize: "0.82rem", display: "flex", flexWrap: "wrap", alignItems: "center", gap: 8 }}>
              <Pill tone="warn" dot>LINK ALERT</Pill>
              <span style={{ minWidth: 0, overflowWrap: "anywhere" }}>{status.link_alert}</span>
            </div>
          )}
          {status && status.status_msg && (
            <div className="mono dim" style={{ fontSize: "0.78rem", marginTop: 10 }}>Last Event: {status.status_msg}</div>
          )}
          {msg && <div style={{ marginTop: 8 }}><Pill tone="ok" dot>{msg}</Pill></div>}
          {actErr && <div style={{ marginTop: 8 }}><Pill tone="bad" dot>{actErr}</Pill></div>}
        </Card>

        {/* Active Connections & Quick Connect */}
        <Card title="Active Links &amp; Quick Connect" sub="Connect AllStarLink (IAX2) or EchoLink nodes over your local handheld RF link" className="span-7">
          {canOperate && (
            <div className="asl-connect-row">
              <select className="inp" style={{ width: 120 }} value={dialNet} onChange={(e) => setDialNet(e.target.value)}>
                <option value="allstar">AllStar</option>
                <option value="echolink">EchoLink</option>
              </select>
              <input
                type="text"
                className="inp mono"
                maxLength={24}
                style={{ flex: 1, minWidth: 130 }}
                placeholder={dialNet === "echolink" ? "Node # or Callsign" : "AllStar Node #"}
                value={dialNode}
                onChange={(e) => setDialNode(e.target.value.replace(dialNet === "echolink" ? /[^0-9A-Za-z*-]/g : /[^0-9A-Za-z-]/g, ""))}
              />
              <select className="inp" style={{ width: 130 }} value={dialMode} onChange={(e) => setDialMode(e.target.value)}>
                <option value="transceive">Transceive (*3)</option>
                <option value="monitor">Monitor (*2)</option>
              </select>
              <button
                type="button"
                className="btn primary"
                disabled={busy || !dialNode.trim()}
                onClick={() => doPost("/api/allstar/connect", { network: dialNet, node: dialNode.trim(), mode: dialMode }, `Connecting ${dialNet} ${dialNode.trim()}...`)}
              >
                Connect
              </button>
              {links.length > 0 && (
                <button
                  type="button"
                  className="btn ghost"
                  style={{ borderColor: "var(--bad)", color: "var(--bad)" }}
                  disabled={busy}
                  onClick={() => doPost("/api/allstar/disconnect", { node: "all" }, "Disconnected all links")}
                >
                  Drop All (*73)
                </button>
              )}
            </div>
          )}

          {favs.length > 0 && canOperate && (
            <div style={{ display: "flex", gap: 6, flexWrap: "wrap", marginBottom: 14, alignItems: "center" }}>
              <span className="dim" style={{ fontSize: "0.78rem" }}>Favorites:</span>
              {favs.map((fv, idx) => (
                <button
                  key={idx}
                  type="button"
                  className="btn ghost sm"
                  disabled={busy}
                  onClick={() => doPost("/api/allstar/connect", { network: fv.network, node: fv.node, mode: fv.mode, label: fv.label }, `Connecting ${fv.label || fv.node}...`)}
                >
                  {fv.label || `${fv.network.toUpperCase()} ${fv.node}`}
                </button>
              ))}
            </div>
          )}

          {links.length === 0 ? (
            <div className="dim" style={{ padding: "18px 8px", textAlign: "center", fontSize: "0.86rem" }}>
              No remote AllStar or EchoLink nodes connected. Dial via your handheld DTMF (<span className="mono">*3&lt;node&gt;</span>) or click Connect above.
            </div>
          ) : (
            <div className="asl-table-wrap">
              <table className="tbl asl-links-tbl" style={{ width: "100%", fontSize: "0.84rem" }}>
                <thead>
                  <tr>
                    <th className="col-hide-sm col-hide-md col-net">Network</th><th className="col-node">Node</th><th className="col-hide-sm col-hide-md col-hide-lg col-mode">Mode</th><th className="col-codec">Codec</th><th className="col-state">State</th><th className="col-hide-sm col-elapsed">Connected</th><th className="col-act"></th>
                  </tr>
                </thead>
                <tbody>
                  {links.map((lk, idx) => (
                    <tr key={idx}>
                      <td className="col-hide-sm col-hide-md col-net"><Pill tone={lk.network === "echolink" ? "warn" : "ok"}>{lk.network === "echolink" ? "EchoLink" : "AllStar"}</Pill></td>
                      <td className="mono col-node">
                        <b>{lk.node}</b>
                        {lk.label && lk.label !== lk.node && !lk.label.includes(lk.node)
                          ? <> <span className="dim">({lk.label})</span></>
                          : null}
                      </td>
                      <td className="col-hide-sm col-hide-md col-hide-lg col-mode">{lk.mode}</td>
                      <td className="col-pill col-codec">
                        <Pill className="asl-codec-pill" tone={codecPillTone(lk.codec)} dot title={lk.codec_warn || (lk.codec ? `${lk.codec}${lk.codec_kbps ? ` (${lk.codec_kbps} kbps)` : ""}` : "Unknown")}>
                          {fmtCodecBadge(lk.codec)}
                        </Pill>
                      </td>
                      <td className="col-pill col-state"><Pill className="asl-state-pill" tone={lk.established === false ? "warn" : (lk.keyed ? "ok" : "muted")} dot>{lk.established === false ? "Connecting" : (lk.keyed ? "RX Audio" : "Idle")}</Pill></td>
                      <td className="mono dim col-hide-sm col-elapsed">{fmtElapsed(lk.elapsed_s)}</td>
                      <td className="col-pill col-act" style={{ textAlign: "right" }}>
                        {canOperate && (
                          <button type="button" className="btn ghost sm" disabled={busy} onClick={() => doPost("/api/allstar/disconnect", { node: lk.node }, `Disconnected ${lk.node}`)}>
                            Disconnect
                          </button>
                        )}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
          <div className="dim mono asl-card-footer" style={{ fontSize: "0.73rem", borderTop: "1px solid var(--border)" }}>
            Codec priority: SLIN → ULAW → ALAW → G.726 → ADPCM → GSM
          </div>
        </Card>

        {/* Interactive DTMF Keypad & Hardware Decoder Log */}
        <Card title="DTMF Remote Keypad &amp; Hardware Log" sub="Send commands remotely or watch live FPGA Goertzel RF DTMF decodes" className="span-5">
          {canOperate && (
            <>
              <div className="asl-dtmf-row">
                <input
                  type="text"
                  className="inp mono"
                  maxLength={24}
                  style={{ fontSize: "1rem", letterSpacing: 2 }}
                  placeholder="*3<node>"
                  value={dtmfInput}
                  onChange={(e) => setDtmfInput(e.target.value.toUpperCase().replace(/[^0-9A-D*#]/g, ""))}
                />
                <button
                  type="button"
                  className="btn primary"
                  disabled={busy || !dtmfInput}
                  onClick={() => { doPost("/api/allstar/dtmf", { digits: dtmfInput }, `Sent DTMF ${dtmfInput}`); setDtmfInput(""); }}
                >
                  Send
                </button>
                <button type="button" className="btn ghost" onClick={() => setDtmfInput("")}>Clr</button>
              </div>
              <div style={{ display: "grid", gridTemplateColumns: "repeat(4, 1fr)", gap: 6, marginBottom: 14 }}>
                {keys.map((k) => (
                  <button
                    key={k}
                    type="button"
                    className="btn ghost mono asl-keypad-btn"
                    onClick={() => setDtmfInput((prev) => (prev + k).slice(0, 20))}
                  >
                    {k}
                  </button>
                ))}
              </div>
            </>
          )}
          <div style={{ maxHeight: 170, overflowY: "auto", borderTop: "1px solid var(--border)", paddingTop: 8 }}>
            {dtmfLog.length === 0 ? (
              <div className="dim" style={{ fontSize: "0.8rem" }}>No DTMF commands decoded yet.</div>
            ) : dtmfLog.slice(0, 10).map((e, i) => (
              <div key={i} style={{ display: "flex", gap: 8, fontSize: "0.78rem", padding: "4px 0", borderBottom: "1px solid rgba(255,255,255,0.05)" }}>
                <Pill tone={e.source === "rf_hw" ? "ok" : "muted"}>{e.source === "rf_hw" ? "RF HW" : "WEB"}</Pill>
                <b className="mono">{e.digits}</b>
                <span className="dim" style={{ flex: 1 }}>{e.result}</span>
              </div>
            ))}
          </div>
        </Card>
      </div>
    </div>
  );
}

// ============================================================================
// 2. RF, Simplex Frequency, Squelch, PL/DCS, Audio & CW ID Settings
// ============================================================================
function AllstarRfPage({ isAdmin }) {
  const { cfg, setCfg, status, err: loadErr, loadConfig } = useAllstarState(2000);
  const [form, setForm] = useAslS(null);
  const [simplex, setSimplex] = useAslS(true);
  const [busy, setBusy] = useAslS(false);
  const [msg, setMsg] = useAslS("");
  const [err, setErr] = useAslS("");
  const [newPrLabel, setNewPrLabel] = useAslS("");
  const lastRxPlRef = useAslR(100.0);
  const lastTxPlRef = useAslR(100.0);

  useAslE(() => {
    if (cfg && !form) {
      const defIf = (cfg.rx_if_khz !== undefined && cfg.rx_if_khz !== null) ? Number(cfg.rx_if_khz) : (cfg.low_if_en !== false ? 192 : 0);
      const defTxIf = (cfg.tx_if_khz !== undefined && cfg.tx_if_khz !== null) ? Number(cfg.tx_if_khz) : defIf;
      setForm({
        ...cfg,
        rx_if_khz: defIf,
        tx_if_khz: defTxIf,
        if_split_en: !!cfg.if_split_en,
        announce_ip_on_dhcp: cfg.announce_ip_on_dhcp !== false,
      });
      setSimplex(Math.abs(Number(cfg.rx_freq_mhz) - Number(cfg.tx_freq_mhz)) < 0.0001);
      if (Number(cfg.rx_ctcss_hz || 0) > 50) lastRxPlRef.current = Number(cfg.rx_ctcss_hz);
      if (Number(cfg.tx_ctcss_hz || 0) > 50) lastTxPlRef.current = Number(cfg.tx_ctcss_hz);
    }
  }, [cfg]);

  if (!form) {
    return (
      <div className="page">
        <Card title="RF &amp; Audio Configuration" className="span-12">
          <div style={{ display: "flex", alignItems: "center", gap: 12, flexWrap: "wrap" }}>
            <span className="dim">{loadErr ? `Failed to load RF config: ${loadErr}` : "Loading AllStar RF configuration..."}</span>
            {loadErr && <button type="button" className="btn ghost sm" onClick={loadConfig}>Retry</button>}
          </div>
        </Card>
      </div>
    );
  }

  const rxPlOn = Number(form.rx_ctcss_hz || 0) > 50;
  const txPlOn = Number(form.tx_ctcss_hz || 0) > 50;
  const IF_PRESETS_KHZ = [-384, -288, -192, -96, 0, 96, 192, 288, 384, 480];
  const clampIf = (v) => {
    const n = Number(v);
    if (!Number.isFinite(n)) return 0;
    return Math.max(-500, Math.min(500, Math.round(n * 2) / 2));
  };
  const rxIfKhz = clampIf(form.rx_if_khz !== undefined ? form.rx_if_khz : (form.low_if_en !== false ? 192 : 0));
  const txIfKhz = form.if_split_en ? clampIf(form.tx_if_khz !== undefined ? form.tx_if_khz : rxIfKhz) : rxIfKhz;
  const ppmFactor = 1.0 + (Number(form.ppm_trim || 0) * 1e-6);
  const rxLoMhz = Number(form.rx_freq_mhz || 0) * ppmFactor - rxIfKhz / 1000.0;
  const txFreqEff = simplex ? Number(form.rx_freq_mhz || 0) : Number(form.tx_freq_mhz || 0);
  const txLoMhz = txFreqEff * ppmFactor - txIfKhz / 1000.0;
  const calcRfBwKhz = (ifk) => Math.max(200, Math.min(1500, Math.round(2 * Math.abs(ifk) + 200)));
  const isCicNull = (ifk) => Math.abs(ifk) > 0 && Math.abs(Math.round(ifk * 10) % 480) === 0;
  const setRxIf = (val) => {
    const v = clampIf(val);
    setForm((p) => {
      const nextTx = p.if_split_en ? clampIf(p.tx_if_khz) : v;
      return { ...p, rx_if_khz: v, tx_if_khz: nextTx, low_if_en: (Math.abs(v) > 0.01 || Math.abs(nextTx) > 0.01) };
    });
  };
  const setTxIf = (val) => {
    const v = clampIf(val);
    setForm((p) => ({ ...p, tx_if_khz: v, low_if_en: (Math.abs(clampIf(p.rx_if_khz)) > 0.01 || Math.abs(v) > 0.01) }));
  };
  const triggerAnnounceIp = async () => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/announce_ip", {
        method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true), body: "{}"
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else setMsg(j.message || "Triggered RF IP announcement (*82).");
    } catch (e) {
      setErr("Failed to trigger IP announcement.");
    } finally {
      setBusy(false);
    }
  };

  const upd = (k, v) => setForm((p) => {
    const n = { ...p, [k]: v };
    if (simplex && k === "rx_freq_mhz") n.tx_freq_mhz = v;
    if (k === "rx_ctcss_hz") {
      if (v > 50) {
        lastRxPlRef.current = v;
        if (n.sql_mode === "carrier") n.sql_mode = "ctcss";
      } else if (n.sql_mode === "ctcss") {
        n.sql_mode = "carrier";
      }
    }
    if (k === "tx_ctcss_hz" && v > 50) {
      lastTxPlRef.current = v;
    }
    if (simplex && k === "rx_dcs_code") n.tx_dcs_code = v;
    return n;
  });

  const setRxPlToggle = (enabled) => setForm((p) => {
    if (enabled) {
      const tone = lastRxPlRef.current > 50 ? lastRxPlRef.current : (lastTxPlRef.current > 50 ? lastTxPlRef.current : 100.0);
      return { ...p, rx_ctcss_hz: tone, sql_mode: "ctcss" };
    }
    if (Number(p.rx_ctcss_hz || 0) > 50) lastRxPlRef.current = Number(p.rx_ctcss_hz);
    return { ...p, rx_ctcss_hz: 0, sql_mode: p.sql_mode === "ctcss" ? "carrier" : p.sql_mode };
  });

  const setTxPlToggle = (enabled) => setForm((p) => {
    if (enabled) {
      const tone = lastTxPlRef.current > 50 ? lastTxPlRef.current : (lastRxPlRef.current > 50 ? lastRxPlRef.current : 100.0);
      return { ...p, tx_ctcss_hz: tone };
    }
    if (Number(p.tx_ctcss_hz || 0) > 50) lastTxPlRef.current = Number(p.tx_ctcss_hz);
    return { ...p, tx_ctcss_hz: 0 };
  });

  const save = async (overrideForm = null) => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const payload = overrideForm || form;
      const r = await fetch(aslApiBase() + "/api/allstar/config", {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify(payload)
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setErr(j.error || `HTTP ${r.status}`);
      } else {
        setCfg(j); setForm({ ...j });
        setMsg("Saved & applied live to LibreSDR FPGA NBFM core + AD9363A.");
      }
    } catch (e) {
      setErr("Failed to save RF configuration.");
    } finally {
      setBusy(false);
    }
  };

  const addPreset = () => {
    const lbl = (newPrLabel.trim() || `${Number(form.rx_freq_mhz).toFixed(3)} MHz`);
    const nextPresets = [...(form.presets || []), {
      label: lbl,
      rx_freq_mhz: Number(form.rx_freq_mhz),
      tx_freq_mhz: Number(simplex ? form.rx_freq_mhz : form.tx_freq_mhz),
      rx_ctcss_hz: Number(form.rx_ctcss_hz || 0),
      tx_ctcss_hz: Number(form.tx_ctcss_hz || 0),
      rx_dcs_code: Number(form.rx_dcs_code || 0),
      tx_dcs_code: Number(form.tx_dcs_code || 0),
      bw_narrow: !!form.bw_narrow,
      sql_mode: form.sql_mode || "ctcss",
    }];
    const nf = { ...form, presets: nextPresets };
    setForm(nf);
    setNewPrLabel("");
    save(nf);
  };

  const delPreset = (idx) => {
    const nf = { ...form, presets: (form.presets || []).filter((_, i) => i !== idx) };
    setForm(nf);
    save(nf);
  };

  return (
    <div className="page">
      <div className="grid">
        <Card title="Hotspot RF Frequency &amp; Band Setup" sub="2m (144–148 MHz), 1.25m (222–225 MHz), 70cm (420–450 MHz), and 33cm (902–928 MHz) — keep calling &amp; voice simplex channels clear" className="span-12">
          <div style={{ display: "grid", gap: 8, marginBottom: 14 }}>
            <div style={{ display: "flex", gap: 8, flexWrap: "wrap", alignItems: "center", justifyContent: "space-between", paddingBottom: 6, borderBottom: "1px solid var(--border)" }}>
              <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.84rem", cursor: "pointer", fontWeight: 600 }}>
                <input type="checkbox" checked={simplex} onChange={(e) => {
                  setSimplex(e.target.checked);
                  if (e.target.checked) setForm((p) => ({ ...p, tx_freq_mhz: p.rx_freq_mhz }));
                }} />
                Simplex Mode (TX Freq = RX Freq)
              </label>
              {!simplex && isAdmin && (
                <button
                  type="button"
                  className="btn ghost sm"
                  title="Swap Node RX and TX frequencies"
                  onClick={() => setForm((p) => ({ ...p, rx_freq_mhz: p.tx_freq_mhz, tx_freq_mhz: p.rx_freq_mhz }))}
                >
                  ⇄ Swap RX/TX
                </button>
              )}
            </div>
            {simplex ? (
              <>
                <div style={{ display: "flex", gap: 6, flexWrap: "wrap", alignItems: "center" }}>
                  <span className="dim asl-band-lbl">2m Simplex:</span>
                  {ALLSTAR_2M_SIMPLEX.map((b) => (
                    <button
                      key={b.label}
                      type="button"
                      className="btn ghost sm mono"
                      disabled={!isAdmin}
                      onClick={() => { setSimplex(true); setForm((p) => ({ ...p, rx_freq_mhz: b.rx, tx_freq_mhz: b.tx })); }}
                    >
                      {b.label} MHz
                    </button>
                  ))}
                </div>
                <div style={{ display: "flex", gap: 6, flexWrap: "wrap", alignItems: "center" }}>
                  <span className="dim asl-band-lbl">70cm Simplex:</span>
                  {ALLSTAR_70CM_SIMPLEX.map((b) => (
                    <button
                      key={b.label}
                      type="button"
                      className="btn ghost sm mono"
                      disabled={!isAdmin}
                      onClick={() => { setSimplex(true); setForm((p) => ({ ...p, rx_freq_mhz: b.rx, tx_freq_mhz: b.tx })); }}
                    >
                      {b.label} MHz
                    </button>
                  ))}
                </div>
              </>
            ) : (
              <>
                <div style={{ display: "flex", gap: 6, flexWrap: "wrap", alignItems: "center" }}>
                  <span className="dim asl-band-lbl">2m Duplex (-600k):</span>
                  {ALLSTAR_2M_DUPLEX.map((b) => (
                    <button
                      key={b.label}
                      type="button"
                      className="btn ghost sm mono"
                      disabled={!isAdmin}
                      title={`Node RX ${b.rx.toFixed(3)} / Node TX ${b.tx.toFixed(3)} MHz (HT ${b.tx.toFixed(3)} -0.6 MHz)`}
                      onClick={() => { setSimplex(false); setForm((p) => ({ ...p, rx_freq_mhz: b.rx, tx_freq_mhz: b.tx })); }}
                    >
                      {b.desc}
                    </button>
                  ))}
                </div>
                <div style={{ display: "flex", gap: 6, flexWrap: "wrap", alignItems: "center" }}>
                  <span className="dim asl-band-lbl">1.25m Duplex (-1.6M):</span>
                  {ALLSTAR_125M_DUPLEX.map((b) => (
                    <button
                      key={b.label}
                      type="button"
                      className="btn ghost sm mono"
                      disabled={!isAdmin}
                      title={`Node RX ${b.rx.toFixed(3)} / Node TX ${b.tx.toFixed(3)} MHz (HT ${b.tx.toFixed(3)} -1.6 MHz)`}
                      onClick={() => { setSimplex(false); setForm((p) => ({ ...p, rx_freq_mhz: b.rx, tx_freq_mhz: b.tx })); }}
                    >
                      {b.desc}
                    </button>
                  ))}
                </div>
                <div style={{ display: "flex", gap: 6, flexWrap: "wrap", alignItems: "center" }}>
                  <span className="dim asl-band-lbl">70cm Duplex (±9M):</span>
                  {ALLSTAR_70CM_DUPLEX.map((b) => (
                    <button
                      key={b.label}
                      type="button"
                      className="btn ghost sm mono"
                      disabled={!isAdmin}
                      title={`Node RX ${b.rx} / Node TX ${b.tx} MHz (RX/TX swappable)`}
                      onClick={() => { setSimplex(false); setForm((p) => ({ ...p, rx_freq_mhz: b.rx, tx_freq_mhz: b.tx })); }}
                    >
                      {b.desc}
                    </button>
                  ))}
                </div>
              </>
            )}
          </div>

          <div className="form-grid">
            <Field label="RX Frequency (MHz)" hint="Local handheld TX -> LibreSDR RX">
              <input type="number" step="0.0005" className="inp mono" value={form.rx_freq_mhz} onChange={(e) => upd("rx_freq_mhz", parseFloat(e.target.value) || 430.4125)} disabled={!isAdmin} />
            </Field>
            {!simplex && (
              <Field label="TX Frequency (MHz)" hint="LibreSDR TX -> Local handheld RX">
                <input type="number" step="0.0005" className="inp mono" value={form.tx_freq_mhz} onChange={(e) => upd("tx_freq_mhz", parseFloat(e.target.value) || 439.4375)} disabled={!isAdmin} />
              </Field>
            )}
            <Field label="FM Channel Bandwidth">
              <select className="inp" value={form.bw_narrow ? "12.5" : "25"} onChange={(e) => upd("bw_narrow", e.target.value === "12.5")} disabled={!isAdmin}>
                <option value="25">Wide FM — 25 kHz (±5.0 kHz dev)</option>
                <option value="12.5">Narrow FM — 12.5 kHz (±2.5 kHz dev)</option>
              </select>
            </Field>
            <Field label="RF Ports (AD9363A)">
              <div style={{ display: "flex", gap: 8 }}>
                <select className="inp" value={form.rx_port} onChange={(e) => upd("rx_port", Number(e.target.value))} disabled={!isAdmin}>
                  <option value={1}>RX1</option><option value={2}>RX2</option>
                </select>
                <select className="inp" value={form.tx_port} onChange={(e) => upd("tx_port", Number(e.target.value))} disabled={!isAdmin}>
                  <option value={1}>TX1</option><option value={2}>TX2</option>
                </select>
              </div>
            </Field>
            <Field label={`TX Attenuation (${Number(form.tx_atten_db).toFixed(1)} dB)`} hint="-89 dB min to 0 dB max (use -25 to -15 dB for local handheld)">
              <input type="range" min="-60" max="0" step="0.5" value={form.tx_atten_db} onChange={(e) => upd("tx_atten_db", parseFloat(e.target.value))} disabled={!isAdmin} />
            </Field>
            <Field label="RX Gain Mode &amp; Level">
              <div style={{ display: "flex", gap: 8 }}>
                <select className="inp" value={form.rx_gain_mode} onChange={(e) => upd("rx_gain_mode", e.target.value)} disabled={!isAdmin}>
                  <option value="slow_attack">AGC (Slow Attack)</option>
                  <option value="manual">Manual Gain</option>
                </select>
                {form.rx_gain_mode === "manual" && (
                  <input type="number" min="0" max="71" className="inp mono" style={{ width: 80 }} value={form.rx_gain_db} onChange={(e) => upd("rx_gain_db", Number(e.target.value))} disabled={!isAdmin} />
                )}
              </div>
            </Field>
            <Field label="Crystal PPM Trim" hint="Fine LO offset (-25 to +25 ppm)">
              <input type="number" step="0.1" min="-25" max="25" className="inp mono" value={form.ppm_trim} onChange={(e) => upd("ppm_trim", parseFloat(e.target.value) || 0)} disabled={!isAdmin} />
            </Field>
            <Field label="Simplex VCO Isolation" hint="Powers down RX LO during simplex TX (<500 kHz split) to stop dual-VCO pulling on 70cm">
              <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer", paddingTop: 6 }}>
                <input type="checkbox" checked={form.simplex_rx_lo_pd !== false} onChange={(e) => upd("simplex_rx_lo_pd", e.target.checked)} disabled={!isAdmin} />
                <span>Power down RX LO during simplex TX</span>
              </label>
            </Field>
            <Field label="RF TX Safety">
              <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer", paddingTop: 6 }}>
                <input type="checkbox" checked={!!form.tx_inhibit} onChange={(e) => upd("tx_inhibit", e.target.checked)} disabled={!isAdmin} />
                <span style={{ color: form.tx_inhibit ? "var(--warn)" : "inherit" }}>TX INHIBIT (Receive-Only Safety Lock)</span>
              </label>
            </Field>
          </div>

          <div style={{ marginTop: 14, padding: "12px 14px", borderRadius: 10, background: "var(--inset)", border: "1px solid var(--border)", display: "grid", gap: 10 }}>
            <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", gap: 8, flexWrap: "wrap" }}>
              <div>
                <div style={{ fontWeight: 600, fontSize: "0.88rem" }}>AD9363A IF Architecture &amp; LO Offset Tuning</div>
                <div className="dim" style={{ fontSize: "0.75rem" }}>
                  Shift digital NCO IF (-500 to +500 kHz) to move AD9363A RX/TX LO away from 70cm integer-boundary spurs while keeping RF channel exact
                </div>
              </div>
              <div style={{ display: "flex", gap: 6, flexWrap: "wrap", alignItems: "center" }}>
                <Pill tone={rxIfKhz === 0 ? "warn" : (isCicNull(rxIfKhz) ? "ok" : "muted")} dot>
                  {rxIfKhz === 0 ? "Zero-IF" : (isCicNull(rxIfKhz) ? "CIC Null (k×48k)" : "Off-Grid NCO")}
                </Pill>
                {status && (
                  <Pill tone={status.tunable_if ? "ok" : "warn"}>
                    {status.tunable_if ? "FPGA v1.2 Tunable IF" : "FPGA v1.1 (0 / +192k only)"}
                  </Pill>
                )}
              </div>
            </div>

            {status && status.tunable_if === false && (
              <div style={{ padding: "8px 10px", borderRadius: 8, background: "rgba(245,158,11,0.12)", border: "1px solid rgba(245,158,11,0.35)", fontSize: "0.78rem", color: "var(--warn)" }}>
                Loaded FPGA bitstream ({status.fpga_version || "v1.1"}) supports only 0 kHz or +192 kHz IF. Flash the v1.2+ <code>system_top.bin</code> and cold-reboot to enable full -500 to +500 kHz IF tuning.
              </div>
            )}

            <div style={{ display: "grid", gap: 8 }}>
              <div style={{ display: "flex", alignItems: "center", gap: 10, flexWrap: "wrap" }}>
                <span style={{ fontSize: "0.8rem", fontWeight: 600, minWidth: 112 }}>
                  {form.if_split_en ? "RX IF Offset" : "RX / TX IF Offset"}
                </span>
                <input
                  type="range"
                  min="-500"
                  max="500"
                  step="1"
                  style={{ flex: "1 1 180px", minWidth: 140 }}
                  value={rxIfKhz}
                  onChange={(e) => setRxIf(parseFloat(e.target.value))}
                  disabled={!isAdmin}
                />
                <div style={{ display: "inline-flex", alignItems: "center", gap: 6 }}>
                  <input
                    type="number"
                    min="-500"
                    max="500"
                    step="0.5"
                    className="inp mono"
                    style={{ width: 92 }}
                    value={rxIfKhz}
                    onChange={(e) => setRxIf(parseFloat(e.target.value))}
                    disabled={!isAdmin}
                  />
                  <span className="dim mono" style={{ fontSize: "0.78rem" }}>kHz</span>
                </div>
              </div>

              <div style={{ display: "flex", gap: 5, flexWrap: "wrap", alignItems: "center" }}>
                <span className="dim" style={{ fontSize: "0.74rem", marginRight: 4 }}>CIC Nulls:</span>
                {IF_PRESETS_KHZ.map((p) => {
                  const active = Math.abs(rxIfKhz - p) < 0.05;
                  return (
                    <button
                      key={p}
                      type="button"
                      className={`btn sm mono ${active ? "primary" : "ghost"}`}
                      style={{ padding: "3px 7px", fontSize: "0.74rem" }}
                      disabled={!isAdmin}
                      onClick={() => setRxIf(p)}
                    >
                      {p > 0 ? `+${p}` : `${p}`}k
                    </button>
                  );
                })}
              </div>

              <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", gap: 10, flexWrap: "wrap", paddingTop: 4 }}>
                <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.8rem", cursor: "pointer" }}>
                  <input
                    type="checkbox"
                    checked={!!form.if_split_en}
                    onChange={(e) => {
                      const on = e.target.checked;
                      setForm((p) => ({ ...p, if_split_en: on, tx_if_khz: on ? clampIf(p.tx_if_khz) : clampIf(p.rx_if_khz) }));
                    }}
                    disabled={!isAdmin}
                  />
                  <span>Split RX / TX IF (independent TX LO offset)</span>
                </label>
                {isAdmin && (
                  <button type="button" className="btn primary sm" disabled={busy} onClick={() => save()}>
                    {busy ? "Applying..." : "Apply IF Live"}
                  </button>
                )}
              </div>

              {form.if_split_en && (
                <div style={{ display: "flex", alignItems: "center", gap: 10, flexWrap: "wrap", paddingTop: 6, borderTop: "1px dashed var(--border)" }}>
                  <span style={{ fontSize: "0.8rem", fontWeight: 600, minWidth: 112 }}>TX IF Offset</span>
                  <input
                    type="range"
                    min="-500"
                    max="500"
                    step="1"
                    style={{ flex: "1 1 180px", minWidth: 140 }}
                    value={txIfKhz}
                    onChange={(e) => setTxIf(parseFloat(e.target.value))}
                    disabled={!isAdmin}
                  />
                  <div style={{ display: "inline-flex", alignItems: "center", gap: 6 }}>
                    <input
                      type="number"
                      min="-500"
                      max="500"
                      step="0.5"
                      className="inp mono"
                      style={{ width: 92 }}
                      value={txIfKhz}
                      onChange={(e) => setTxIf(parseFloat(e.target.value))}
                      disabled={!isAdmin}
                    />
                    <span className="dim mono" style={{ fontSize: "0.78rem" }}>kHz</span>
                    <button type="button" className="btn ghost sm" disabled={!isAdmin} onClick={() => setTxIf(rxIfKhz)}>Match RX</button>
                  </div>
                </div>
              )}
            </div>

            <div style={{ display: "flex", gap: 14, flexWrap: "wrap", fontSize: "0.78rem", paddingTop: 6, borderTop: "1px solid var(--border)" }} className="mono">
              <span><span className="dim">RX LO:</span> <b>{rxLoMhz.toFixed(4)} MHz</b></span>
              <span><span className="dim">TX LO:</span> <b>{txLoMhz.toFixed(4)} MHz</b></span>
              <span><span className="dim">RF BW:</span> <b>{calcRfBwKhz(rxIfKhz)} kHz</b>{form.if_split_en && calcRfBwKhz(txIfKhz) !== calcRfBwKhz(rxIfKhz) ? ` / TX ${calcRfBwKhz(txIfKhz)} kHz` : ""}</span>
            </div>
          </div>
        </Card>

        <Card title="Hardware Squelch, CTCSS (PL) &amp; DCS (FPGA DSP)" sub="Independent RX (HT -> Node) and TX (Node -> HT) PL tone gating in Zynq-7020 FPGA" className="span-6">
          <div style={{ display: "grid", gap: 8, marginBottom: 12 }}>
            <div className="asl-toggle-row">
              <div>
                <div style={{ fontWeight: 600, fontSize: "0.84rem" }}>RX PL Gate (HT → Node)</div>
                <div className="dim" style={{ fontSize: "0.74rem" }}>
                  {rxPlOn
                    ? `Required (${Number(form.rx_ctcss_hz).toFixed(1)} Hz) — only HT transmissions with this PL tone open the node`
                    : "Off — pure Carrier + Noise Squelch (no PL tone needed from your HT)"}
                </div>
              </div>
              <button
                type="button"
                className={`btn sm ${rxPlOn ? "primary" : "ghost"}`}
                disabled={!isAdmin}
                onClick={() => setRxPlToggle(!rxPlOn)}
              >
                {rxPlOn ? "RX PL: ON" : "RX PL: OFF"}
              </button>
            </div>
            <div className="asl-toggle-row">
              <div>
                <div style={{ fontWeight: 600, fontSize: "0.84rem" }}>TX PL Encode (Node → HT)</div>
                <div className="dim" style={{ fontSize: "0.74rem" }}>
                  {txPlOn
                    ? `Transmitting ${Number(form.tx_ctcss_hz).toFixed(1)} Hz PL tone to gate your handheld's tone squelch`
                    : "Off (recommended default) — clean voice carrier to your handheld with no PL tone"}
                </div>
              </div>
              <button
                type="button"
                className={`btn sm ${txPlOn ? "primary" : "ghost"}`}
                disabled={!isAdmin}
                onClick={() => setTxPlToggle(!txPlOn)}
              >
                {txPlOn ? "TX PL: ON" : "TX PL: OFF"}
              </button>
            </div>
          </div>
          <div className="form-grid">
            <Field label="COR Squelch Mode">
              <select className="inp" value={form.sql_mode} onChange={(e) => upd("sql_mode", e.target.value)} disabled={!isAdmin}>
                <option value="carrier">Carrier + Noise Squelch Only (No PL)</option>
                <option value="ctcss">Carrier + CTCSS (PL Tone)</option>
                <option value="dcs">Carrier + DCS (Digital Squelch)</option>
                <option value="open">Open Squelch (Bench Monitor)</option>
              </select>
            </Field>
            {rxPlOn && (
              <Field label="RX PL Tone (HT → Node)">
                <select className="inp mono" value={form.rx_ctcss_hz} onChange={(e) => upd("rx_ctcss_hz", parseFloat(e.target.value))} disabled={!isAdmin}>
                  {ALLSTAR_CTCSS_TONES.map((t) => <option key={t} value={t}>{t === 0 ? "Off" : `${t.toFixed(1)} Hz`}</option>)}
                </select>
              </Field>
            )}
            {txPlOn && (
              <Field label="TX PL Tone (Node → HT)">
                <select className="inp mono" value={form.tx_ctcss_hz} onChange={(e) => upd("tx_ctcss_hz", parseFloat(e.target.value))} disabled={!isAdmin}>
                  {ALLSTAR_CTCSS_TONES.map((t) => <option key={t} value={t}>{t === 0 ? "Off" : `${t.toFixed(1)} Hz`}</option>)}
                </select>
              </Field>
            )}
            <Field label="RX DCS Code">
              <select className="inp mono" value={form.rx_dcs_code} onChange={(e) => upd("rx_dcs_code", Number(e.target.value))} disabled={!isAdmin}>
                {ALLSTAR_DCS_CODES.map((c) => <option key={c} value={c}>{fmtDcs(c)}</option>)}
              </select>
            </Field>
            <Field label={`RSSI Open / Close (${form.rssi_open_th} / ${form.rssi_close_th})`}>
              <input type="range" min="200" max="8000" step="100" value={form.rssi_open_th} onChange={(e) => {
                const v = Number(e.target.value);
                setForm((p) => ({ ...p, rssi_open_th: v, rssi_close_th: Math.max(100, Math.round(v * 0.7)) }));
              }} disabled={!isAdmin} />
            </Field>
            <Field label={`HF Noise Squelch (${form.noise_open_th})`} hint="Lower = tighter noise squelch (0 = disabled)">
              <input type="range" min="0" max="10000" step="200" value={form.noise_open_th} onChange={(e) => {
                const v = Number(e.target.value);
                setForm((p) => ({ ...p, noise_open_th: v, noise_close_th: Math.round(v * 1.45) }));
              }} disabled={!isAdmin} />
            </Field>
          </div>
          <div style={{ display: "flex", gap: 16, flexWrap: "wrap", marginTop: 12 }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.84rem" }}>
              <input type="checkbox" checked={!!form.rev_burst_en} onChange={(e) => upd("rev_burst_en", e.target.checked)} disabled={!isAdmin} />
              180° Reverse Burst (Squelch-Tail Elimination)
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.84rem" }}>
              <input type="checkbox" checked={!!form.dcs_invert} onChange={(e) => upd("dcs_invert", e.target.checked)} disabled={!isAdmin} />
              Invert DCS Polarity
            </label>
          </div>
        </Card>

        <Card title="Audio DSP, Courtesy Tone &amp; Hardware Morse CW ID" sub="Pre/De-emphasis, 300 Hz HPF washout, TOT, and FCC Part 97.119 FPGA CW ID" className="span-6">
          <div className="form-grid">
            <Field label={`RX Audio Gain (${Number(form.rx_audio_gain).toFixed(2)}x)`}>
              <input type="range" min="0.2" max="3.0" step="0.05" value={form.rx_audio_gain} onChange={(e) => upd("rx_audio_gain", parseFloat(e.target.value))} disabled={!isAdmin} />
            </Field>
            <Field label={`TX Audio Gain (${Number(form.tx_audio_gain).toFixed(2)}x)`}>
              <input type="range" min="0.2" max="3.0" step="0.05" value={form.tx_audio_gain} onChange={(e) => upd("tx_audio_gain", parseFloat(e.target.value))} disabled={!isAdmin} />
            </Field>
            <Field label="Max TX Time-Out Timer (sec)">
              <input type="number" min="15" max="600" className="inp mono" value={form.tot_sec} onChange={(e) => upd("tot_sec", Number(e.target.value) || 180)} disabled={!isAdmin} />
            </Field>
            <Field label="TX Hang Time (ms)">
              <input type="number" min="0" max="3000" step="50" className="inp mono" value={form.hang_ms} onChange={(e) => upd("hang_ms", Number(e.target.value) || 0)} disabled={!isAdmin} />
            </Field>
            <Field label="CW Station ID Text (max 31 chars)">
              <input type="text" maxLength={31} className="inp mono" value={form.cw_id_text} onChange={(e) => upd("cw_id_text", e.target.value.toUpperCase().replace(/[^A-Z0-9 /.-]/g, ""))} disabled={!isAdmin} />
            </Field>
            <Field label="CW Interval (sec) / WPM" hint="Repeats only during active keyups — silent when idle">
              <div style={{ display: "flex", gap: 8 }}>
                <input type="number" min="60" max="900" className="inp mono" value={form.cw_id_interval_sec} onChange={(e) => upd("cw_id_interval_sec", Number(e.target.value) || 600)} disabled={!isAdmin} />
                <input type="number" min="12" max="32" className="inp mono" style={{ width: 80, flexShrink: 0 }} value={form.cw_wpm} onChange={(e) => upd("cw_wpm", Number(e.target.value) || 20)} disabled={!isAdmin} />
              </div>
            </Field>
            <Field label="IP Announcement Voice Engine (*82 / DHCP)" hint="Independent from Time &amp; Weather engines (configured under Time &amp; Weather)">
              <select className="inp" value={form.ip_voice_engine || form.voice_engine || "tmc0281"} onChange={(e) => upd("ip_voice_engine", e.target.value)} disabled={!isAdmin}>
                {ASL_VOICE_ENGINES.map((ve) => <option key={ve.id} value={ve.id}>{ve.label}</option>)}
              </select>
            </Field>
          </div>
          <div style={{ display: "flex", gap: 14, flexWrap: "wrap", marginTop: 12 }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }}>
              <input type="checkbox" checked={!!form.deemph_en} onChange={(e) => upd("deemph_en", e.target.checked)} disabled={!isAdmin} /> RX De-emph
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }}>
              <input type="checkbox" checked={!!form.preemph_en} onChange={(e) => upd("preemph_en", e.target.checked)} disabled={!isAdmin} /> TX Pre-emph
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }}>
              <input type="checkbox" checked={!!form.hpf_en} onChange={(e) => upd("hpf_en", e.target.checked)} disabled={!isAdmin} /> 300 Hz HPF
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }}>
              <input type="checkbox" checked={!!form.courtesy_en} onChange={(e) => upd("courtesy_en", e.target.checked)} disabled={!isAdmin} /> Courtesy Beep
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }} title="Announces CW ID on keyup and periodically during active keyups only — silent when idle">
              <input type="checkbox" checked={!!form.cw_id_en} onChange={(e) => upd("cw_id_en", e.target.checked)} disabled={!isAdmin} /> CW ID on Keyup (Idle Silent)
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }}>
              <input type="checkbox" checked={form.announce_ip_on_dhcp !== false} onChange={(e) => upd("announce_ip_on_dhcp", e.target.checked)} disabled={!isAdmin} /> Auto-Announce IP on DHCP Lease
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 6, fontSize: "0.82rem" }} title="Speak 55553-style audio level &amp; deviation report after local *55 parrot playback (uncheck for pure loopback)">
              <input type="checkbox" checked={form.parrot_feedback_en !== false} onChange={(e) => upd("parrot_feedback_en", e.target.checked)} disabled={!isAdmin} /> Parrot Voice Report (*55)
            </label>
          </div>
          <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", gap: 10, flexWrap: "wrap", marginTop: "auto", paddingTop: 12 }}>
            <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", gap: 10, flexWrap: "wrap", width: "100%", padding: "8px 10px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)", fontSize: "0.8rem" }}>
              <div style={{ display: "flex", alignItems: "center", gap: 8, flexWrap: "wrap" }}>
                <span className="dim">Node IP:</span>
                <b className="mono">{(status && status.ip_addr) ? status.ip_addr : "—"}</b>
                {status && status.ip_iface && <span className="dim mono">({status.ip_iface})</span>}
                {status && status.dhcp_fallback && <Pill tone="warn">DHCP Fallback</Pill>}
              </div>
              {isAdmin && (
                <button type="button" className="btn ghost sm" disabled={busy} onClick={triggerAnnounceIp}>
                  Announce IP over RF (*82)
                </button>
              )}
            </div>
          </div>
        </Card>

        <Card title="Saved RF Channel Presets" sub="1-click simplex / split frequency profiles (also callable via DTMF macros!)" className="span-12">
          {isAdmin && (
            <div className="asl-connect-row" style={{ marginBottom: 12 }}>
              <input type="text" className="inp" maxLength={39} style={{ flex: 1, minWidth: 200 }} placeholder="Preset label (e.g. 70cm Hotspot)" value={newPrLabel} onChange={(e) => setNewPrLabel(e.target.value.replace(/[<>"'`\\$|;]/g, ""))} />
              <button type="button" className="btn ghost" disabled={busy} onClick={addPreset}>+ Save Current RF Settings as Preset</button>
              <button type="button" className="btn primary" disabled={busy} onClick={() => save()}>{busy ? "Applying..." : "Apply & Save RF Settings"}</button>
            </div>
          )}
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap" }}>
            {(form.presets || []).map((pr, idx) => (
              <div key={idx} style={{ display: "inline-flex", alignItems: "center", gap: 8, padding: "6px 10px", borderRadius: 8, border: "1px solid var(--border)", fontSize: "0.82rem" }}>
                <span className="mono dim">#{idx}</span>
                <b>{pr.label}</b>
                <span className="mono dim">{Number(pr.rx_freq_mhz).toFixed(4)} MHz · PL {pr.rx_ctcss_hz || "Off"}</span>
                {isAdmin && <button type="button" className="btn ghost sm" onClick={() => delPreset(idx)}>×</button>}
              </div>
            ))}
          </div>
          {msg && <div style={{ marginTop: 10 }}><Pill tone="ok" dot>{msg}</Pill></div>}
          {err && <div style={{ marginTop: 10 }}><Pill tone="bad" dot>{err}</Pill></div>}
        </Card>
      </div>
    </div>
  );
}

// ============================================================================
// 3. Secure AllStarLink & EchoLink Node Credentials + Favorites + USB Wi-Fi
// ============================================================================
function AllstarLinksPage({ isAdmin }) {
  const { cfg, setCfg, status } = useAllstarState(2000);
  const [form, setForm] = useAslS(null);
  const [aslPw, setAslPw] = useAslS("");
  const [elPw, setElPw] = useAslS("");
  const [elProxyPw, setElProxyPw] = useAslS("");
  const [elProxies, setElProxies] = useAslS([]);
  const [elProxyTotal, setElProxyTotal] = useAslS(0);
  const [showProxies, setShowProxies] = useAslS(false);
  const [scanBusy, setScanBusy] = useAslS(false);
  const [favLabel, setFavLabel] = useAslS("");
  const [favNet, setFavNet] = useAslS("allstar");
  const [favNode, setFavNode] = useAslS("");
  const [wifi, setWifi] = useAslS(null);
  const [wifiSsid, setWifiSsid] = useAslS("");
  const [wifiPsk, setWifiPsk] = useAslS("");
  const [busy, setBusy] = useAslS(false);
  const [msg, setMsg] = useAslS("");
  const [err, setErr] = useAslS("");

  useAslE(() => {
    if (cfg && !form) setForm({ ...cfg });
  }, [cfg]);

  useAslE(() => {
    fetch(aslApiBase() + "/api/allstar/wifi", { cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false) })
      .then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (j && j.ok) setWifi(j); })
      .catch(() => {});
  }, []);

  const loadProxies = async () => {
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/echolink/proxies", { cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false) });
      const j = await r.json().catch(() => ({}));
      if (j && j.ok) {
        setElProxies(j.proxies || []);
        setElProxyTotal(j.total_ready || 0);
      }
    } catch (e) {}
  };

  const scanProxies = async () => {
    setScanBusy(true); setShowProxies(true);
    try {
      await fetch(aslApiBase() + "/api/allstar/echolink/scan_proxies", { method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true), body: "{}" });
      setTimeout(() => { loadProxies(); setScanBusy(false); }, 2500);
    } catch (e) { setScanBusy(false); }
  };

  useAslE(() => {
    if (showProxies) loadProxies();
  }, [showProxies]);

  if (!form) {
    return <div className="page"><Card title="AllStar &amp; EchoLink Credentials" className="span-12"><div className="dim">Loading node credentials...</div></Card></div>;
  }

  const saveCreds = async (extra = {}) => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const payload = { ...form, ...extra };
      if (aslPw) payload.allstar_password = aslPw;
      if (elPw)  payload.echolink_password = elPw;
      if (elProxyPw) payload.echolink_proxy_password = elProxyPw;
      const r = await fetch(aslApiBase() + "/api/allstar/config", {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify(payload)
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setErr(j.error || `HTTP ${r.status}`);
      } else {
        setCfg(j); setForm({ ...j });
        setAslPw(""); setElPw(""); setElProxyPw("");
        setMsg("Credentials encrypted & saved securely to LibreNode vault (0600, write-only).");
      }
    } catch (e) {
      setErr("Failed to save credentials.");
    } finally {
      setBusy(false);
    }
  };

  const addFav = () => {
    if (!favNode.trim()) return;
    const nf = {
      ...form,
      favorites: [...(form.favorites || []), { label: favLabel.trim() || `${favNet.toUpperCase()} ${favNode.trim()}`, network: favNet, node: favNode.trim(), mode: "transceive" }]
    };
    setForm(nf); setFavLabel(""); setFavNode("");
    saveCreds({ favorites: nf.favorites });
  };

  const delFav = (idx) => {
    const next = (form.favorites || []).filter((_, i) => i !== idx);
    setForm((p) => ({ ...p, favorites: next }));
    saveCreds({ favorites: next });
  };

  const saveWifi = async () => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/wifi", {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify({ ssid: wifiSsid, psk: wifiPsk })
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else { setWifi(j); setWifiPsk(""); setMsg("Updated USB Wi-Fi configuration."); }
    } catch (e) { setErr("Wi-Fi update failed."); }
    finally { setBusy(false); }
  };

  return (
    <div className="page">
      <div className="grid">
        <Card
          title="AllStarLink Node Credentials (Encrypted Vault)"
          sub="Passwords are encrypted at rest with a device-bound key (0600) and are never returned to browsers"
          className="span-6"
          right={<Pill tone={status && status.allstar_registered ? "ok" : "muted"} dot>{status ? status.allstar_reg_status : "Standby"}</Pill>}
        >
          <div style={{ display: "grid", gap: 8, marginBottom: 12 }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer" }}>
              <input type="checkbox" checked={!!form.allstar_enabled} onChange={(e) => setForm((p) => ({ ...p, allstar_enabled: e.target.checked }))} disabled={!isAdmin} />
              <b>Enable AllStarLink (IAX2) Registration &amp; Linking</b>
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer", fontSize: "0.85rem" }}>
              <input type="checkbox" checked={form.allstar_allow_inbound !== false} onChange={(e) => setForm((p) => ({ ...p, allstar_allow_inbound: e.target.checked }))} disabled={!isAdmin} />
              <span>Allow Incoming Connections from Remote AllStar Nodes <span className="dim">(UDP {form.allstar_iax_port || 4569} forwarded on router)</span></span>
            </label>
          </div>
          <div className="form-grid">
            <Field label="AllStar Node Number">
              <input type="text" className="inp mono" maxLength={16} placeholder="Node #" value={form.allstar_node || ""} onChange={(e) => setForm((p) => ({ ...p, allstar_node: e.target.value.replace(/[^0-9]/g, "") }))} disabled={!isAdmin} />
            </Field>
            <Field label="Station Callsign">
              <input type="text" className="inp mono" maxLength={16} placeholder="e.g. N0CALL" value={form.allstar_callsign || ""} onChange={(e) => setForm((p) => ({ ...p, allstar_callsign: e.target.value.toUpperCase().replace(/[^A-Z0-9/-]/g, "") }))} disabled={!isAdmin} />
            </Field>
            <Field label="AllStar Node Password (Write-Only)" hint={form.has_allstar_password ? "Stored securely in encrypted vault — leave blank to keep" : "Not yet configured"}>
              <input type="password" className="inp" maxLength={120} autoComplete="new-password" placeholder={form.has_allstar_password ? "•••••••• (encrypted — enter new to replace)" : "Enter AllStar node password"} value={aslPw} onChange={(e) => setAslPw(e.target.value)} disabled={!isAdmin} />
            </Field>
            <Field label="IAX2 UDP Port &amp; Registration Server">
              <div style={{ display: "flex", gap: 8, width: "100%" }}>
                <input type="number" className="inp mono" style={{ width: 90, flexShrink: 0 }} value={form.allstar_iax_port || 4569} onChange={(e) => setForm((p) => ({ ...p, allstar_iax_port: Number(e.target.value) || 4569 }))} disabled={!isAdmin} />
                <input type="text" className="inp mono" maxLength={95} style={{ flex: "1 1 0", minWidth: 0 }} value={form.allstar_reg_server || "register.allstarlink.org"} onChange={(e) => setForm((p) => ({ ...p, allstar_reg_server: e.target.value.replace(/[^A-Za-z0-9.:-]/g, "") }))} disabled={!isAdmin} />
              </div>
            </Field>
          </div>
        </Card>

        <Card
          title="EchoLink Credentials &amp; NAT Proxy (Encrypted Vault)"
          sub="Auto Public Proxy works behind NAT, CGNAT &amp; cellular hotspots (like iOS/Android) with zero port forwarding"
          className="span-6"
          right={<Pill tone={status && status.echolink_registered ? "ok" : (status && status.echolink_enabled ? "warn" : "muted")} dot>{status ? status.echolink_reg_status : "Standby"}</Pill>}
        >
          <div style={{ display: "grid", gap: 8, marginBottom: 12 }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer" }}>
              <input type="checkbox" checked={!!form.echolink_enabled} onChange={(e) => setForm((p) => ({ ...p, echolink_enabled: e.target.checked }))} disabled={!isAdmin} />
              <b>Enable EchoLink Directory &amp; GSM Voice Linking</b>
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer", fontSize: "0.85rem" }}>
              <input type="checkbox" checked={!!form.echolink_allow_inbound} onChange={(e) => setForm((p) => ({ ...p, echolink_allow_inbound: e.target.checked }))} disabled={!isAdmin} />
              <span>Allow Inbound EchoLink Connections <span className="dim">(verified against live directory)</span></span>
            </label>
          </div>
          <div className="form-grid">
            <Field label="Connection Mode (NAT / CGNAT Traversal)" hint="Auto Public Proxy probes EchoLink's live public proxy pool (including 44net/AMPRNet servers) for lowest ping &amp; least congestion. Note: EchoLink's proprietary iOS/Android Relay protocol is closed to third-party software.">
              <select className="inp" value={form.echolink_mode || "proxy_auto"} onChange={(e) => setForm((p) => ({ ...p, echolink_mode: e.target.value }))} disabled={!isAdmin}>
                <option value="proxy_auto">Auto Public Proxy — Lowest Ping &amp; Least Congested (NAT/CGNAT)</option>
                <option value="proxy_manual">Manual / Picked Public or Private Proxy (TCP 8100)</option>
                <option value="direct">Direct (Port Forward UDP 5198–5199)</option>
              </select>
            </Field>
            <Field
              label="Auto-Discovered Node #"
              hint={<span>Automatically discovered on login · <a href="https://www.echolink.org/validation/node_lookup.jsp" target="_blank" rel="noopener noreferrer" style={{ color: "var(--accent)" }}>Verify callsign</a></span>}
            >
              <div style={{ display: "flex", alignItems: "center", gap: 8, flexWrap: "wrap", minHeight: 38 }}>
                <Pill tone={status && status.echolink_discovered_node ? "ok" : "muted"} dot>
                  {status && status.echolink_discovered_node ? `#${status.echolink_discovered_node}` : "Discovered automatically on login"}
                </Pill>
                {status && status.echolink_dir_count > 0 && (
                  <Pill tone="info">{status.echolink_dir_count.toLocaleString()} stations</Pill>
                )}
              </div>
            </Field>
            <Field label="EchoLink Callsign (-L / -R or Base)">
              <input type="text" className="inp mono" maxLength={16} placeholder="e.g. N0CALL-L" value={form.echolink_callsign || ""} onChange={(e) => setForm((p) => ({ ...p, echolink_callsign: e.target.value.toUpperCase().replace(/[^A-Z0-9-]/g, "") }))} disabled={!isAdmin} />
            </Field>
            <Field label="EchoLink Password (Write-Only)" hint={form.has_echolink_password ? "Stored securely in encrypted vault — leave blank to keep" : "Not yet configured"}>
              <input type="password" className="inp" maxLength={120} autoComplete="new-password" placeholder={form.has_echolink_password ? "•••••••• (encrypted — enter new to replace)" : "Enter EchoLink password"} value={elPw} onChange={(e) => setElPw(e.target.value)} disabled={!isAdmin} />
            </Field>
            <Field label="Directory Server">
              <input type="text" className="inp mono" maxLength={95} value={form.echolink_server || "servers.echolink.org"} onChange={(e) => setForm((p) => ({ ...p, echolink_server: e.target.value.replace(/[^A-Za-z0-9.:-]/g, "") }))} disabled={!isAdmin} />
            </Field>
            <Field label="Station Location / Banner">
              <input type="text" className="inp" maxLength={63} value={form.echolink_location || ""} onChange={(e) => setForm((p) => ({ ...p, echolink_location: e.target.value.replace(/[<>"'`\\$|;]/g, "") }))} placeholder="City, State · LibreNode Hotspot" disabled={!isAdmin} />
            </Field>
            {(form.echolink_mode === "proxy_manual") && (
              <>
                <Field label="Manual Proxy Host &amp; Port">
                  <div style={{ display: "flex", gap: 8, width: "100%" }}>
                    <input type="text" className="inp mono" maxLength={95} style={{ flex: "1 1 0", minWidth: 0 }} placeholder="proxy.example.org or IP" value={form.echolink_proxy_host || ""} onChange={(e) => setForm((p) => ({ ...p, echolink_proxy_host: e.target.value.replace(/[^A-Za-z0-9.:-]/g, "") }))} disabled={!isAdmin} />
                    <input type="number" className="inp mono" style={{ width: 90, flexShrink: 0 }} value={form.echolink_proxy_port || 8100} onChange={(e) => setForm((p) => ({ ...p, echolink_proxy_port: Number(e.target.value) || 8100 }))} disabled={!isAdmin} />
                  </div>
                </Field>
                <Field label="Proxy Password (Write-Only)" hint={form.has_echolink_proxy_password ? "Stored encrypted — leave blank to keep (or clear for PUBLIC)" : "Leave blank for PUBLIC"}>
                  <input type="password" className="inp" maxLength={63} autoComplete="new-password" placeholder={form.has_echolink_proxy_password ? "•••••••• (encrypted)" : "PUBLIC"} value={elProxyPw} onChange={(e) => setElProxyPw(e.target.value)} disabled={!isAdmin} />
                </Field>
              </>
            )}
          </div>
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", alignItems: "center", marginTop: 12, paddingTop: 10, borderTop: "1px solid var(--border)" }}>
            {status && status.echolink_proxy_connected && (
              <Pill tone="ok" dot>
                Proxy: {status.echolink_proxy_name} ({status.echolink_proxy_addr}{status.echolink_proxy_rtt_ms > 0 ? ` · ${status.echolink_proxy_rtt_ms} ms` : ""})
              </Pill>
            )}
            <button type="button" className="btn ghost sm" disabled={scanBusy} onClick={scanProxies}>
              {scanBusy || (status && status.echolink_proxy_scanning) ? "Probing Lowest-Ping Proxies..." : "Scan Public Proxies (Ping)"}
            </button>
            <button type="button" className="btn ghost sm" onClick={() => setShowProxies((v) => !v)}>
              {showProxies ? "Hide Proxy List" : `Browse Public Proxies${elProxyTotal > 0 ? ` (${elProxyTotal})` : ""}`}
            </button>
            {status && status.echolink_enabled && (
              <button
                type="button"
                className="btn ghost sm"
                disabled={busy}
                onClick={async () => {
                  setBusy(true);
                  try {
                    await fetch(aslApiBase() + "/api/allstar/echolink/reconnect", { method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true), body: "{}" });
                    setMsg("Triggered EchoLink proxy rotation & directory reconnect.");
                  } catch (e) {}
                  setBusy(false);
                }}
              >
                {form.echolink_mode === "proxy_auto" ? "Rotate Proxy & Reconnect" : "Reconnect EchoLink"}
              </button>
            )}
            {form.has_echolink_proxy_password && (
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => saveCreds({ clear_echolink_proxy_password: true })}>Reset Proxy PW to PUBLIC</button>
            )}
          </div>
          {showProxies && (
            <div style={{ marginTop: 12, maxHeight: 260, overflowY: "auto", border: "1px solid var(--border)", borderRadius: 8 }}>
              <table className="tbl" style={{ fontSize: "0.78rem" }}>
                <thead>
                  <tr>
                    <th>Public Proxy</th>
                    <th>Host:Port</th>
                    <th>Ping</th>
                    <th>Load / Notes</th>
                    {isAdmin && <th></th>}
                  </tr>
                </thead>
                <tbody>
                  {elProxies.length === 0 ? (
                    <tr><td colSpan={isAdmin ? 5 : 4} className="dim" style={{ textAlign: "center", padding: 12 }}>Click "Scan Public Proxies (Ping)" to interrogate live Ready proxies for lowest latency.</td></tr>
                  ) : elProxies.map((px, idx) => (
                    <tr key={`${px.host}:${px.port}:${idx}`}>
                      <td><b>{px.name}</b>{!px.allows_link && <span className="dim"> (users)</span>}</td>
                      <td className="mono">{px.host}:{px.port}</td>
                      <td className="mono">
                        {px.accessible === false ? (
                          <Pill tone="bad">{px.fail_reason || "Inaccessible"}</Pill>
                        ) : px.rtt_ms > 0 ? (
                          <Pill tone={px.rtt_ms < 80 ? "ok" : (px.rtt_ms < 160 ? "warn" : "muted")}>{px.rtt_ms} ms</Pill>
                        ) : (
                          <span className="dim">—</span>
                        )}
                      </td>
                      <td className="dim" style={{ maxWidth: 200, overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }} title={px.comment}>
                        {px.load_max > 0 ? `[${px.load_used}/${px.load_max} · ${px.load_pct}%] ` : ""}{px.comment || "Ready"}
                      </td>
                      {isAdmin && (
                        <td>
                          <button
                            type="button"
                            className="btn ghost sm"
                            disabled={busy}
                            onClick={() => {
                              setForm((p) => ({ ...p, echolink_mode: "proxy_manual", echolink_proxy_host: px.host, echolink_proxy_port: px.port }));
                              saveCreds({ echolink_mode: "proxy_manual", echolink_proxy_host: px.host, echolink_proxy_port: px.port, clear_echolink_proxy_password: true });
                            }}
                          >
                            Use
                          </button>
                        </td>
                      )}
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
        </Card>

        {isAdmin && (
          <Card title="Save &amp; Favorite Nodes" className="span-12">
            <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 14 }}>
              <button type="button" className="btn primary" disabled={busy} onClick={() => saveCreds()}>
                {busy ? "Encrypting & Saving..." : "Save AllStar & EchoLink Credentials"}
              </button>
              {form.has_allstar_password && (
                <button type="button" className="btn ghost sm" disabled={busy} onClick={() => saveCreds({ clear_allstar_password: true })}>Clear AllStar PW</button>
              )}
              {form.has_echolink_password && (
                <button type="button" className="btn ghost sm" disabled={busy} onClick={() => saveCreds({ clear_echolink_password: true })}>Clear EchoLink PW</button>
              )}
            </div>
            <div className="asl-connect-row" style={{ marginBottom: 10 }}>
              <select className="inp" style={{ width: 110 }} value={favNet} onChange={(e) => setFavNet(e.target.value)}>
                <option value="allstar">AllStar</option>
                <option value="echolink">EchoLink</option>
              </select>
              <input type="text" className="inp mono" maxLength={16} style={{ width: 120 }} placeholder="Node #" value={favNode} onChange={(e) => setFavNode(e.target.value.replace(/[^0-9]/g, ""))} />
              <input type="text" className="inp" maxLength={47} style={{ flex: 1, minWidth: 140 }} placeholder="Favorite Name" value={favLabel} onChange={(e) => setFavLabel(e.target.value.replace(/[<>"'`\\$|;]/g, ""))} />
              <button type="button" className="btn ghost" onClick={addFav}>+ Add Favorite</button>
            </div>
            <div style={{ display: "flex", gap: 8, flexWrap: "wrap" }}>
              {(form.favorites || []).map((fv, idx) => (
                <div key={idx} style={{ display: "inline-flex", alignItems: "center", gap: 6, padding: "5px 10px", borderRadius: 8, border: "1px solid var(--border)", fontSize: "0.82rem" }}>
                  <Pill tone={fv.network === "echolink" ? "warn" : "ok"}>{fv.network === "echolink" ? "EL" : "ASL"}</Pill>
                  <b>{fv.label}</b> <span className="mono dim">({fv.node})</span>
                  <button type="button" className="btn ghost sm" onClick={() => delFav(idx)}>×</button>
                </div>
              ))}
            </div>
            {msg && <div style={{ marginTop: 10 }}><Pill tone="ok" dot>{msg}</Pill></div>}
            {err && <div style={{ marginTop: 10 }}><Pill tone="bad" dot>{err}</Pill></div>}
          </Card>
        )}

        {/* USB Wi-Fi Dongle Helper */}
        <Card title="USB Wi-Fi Dongle (Portable Hotspot)" sub="Optional wlan0 adapter via SDR USB-OTG (RT5370 / RTL8192CU / RTL8188EU)" className="span-6">
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 10 }}>
            <Pill tone={wifi && wifi.present ? (wifi.state === "COMPLETED" ? "ok" : "warn") : "muted"} dot>
              {wifi && wifi.present ? `wlan0: ${wifi.state}${wifi.ssid ? ` (${wifi.ssid})` : ""}${wifi.ip ? ` · ${wifi.ip}` : ""}` : "No USB Wi-Fi dongle detected (using Ethernet / USB)"}
            </Pill>
          </div>
          <div className="dim" style={{ fontSize: "0.78rem", marginBottom: 10 }}>
            LibreSDR has no built-in Wi-Fi chip, and AD9363A cannot simultaneously tune 2.4 GHz Wi-Fi and 2m/70cm FM — plug any stock-supported USB Wi-Fi nano dongle (RT5370 / RTL8192CU / RTL8188EU) into USB-OTG for untethered portable operation.
          </div>
          {isAdmin && wifi && wifi.present && (
            <div className="asl-connect-row" style={{ marginBottom: 0 }}>
              <input type="text" className="inp" maxLength={32} style={{ flex: 1, minWidth: 120 }} placeholder="Wi-Fi SSID" value={wifiSsid} onChange={(e) => setWifiSsid(e.target.value.replace(/["\\`$;{}]/g, ""))} />
              <input type="password" className="inp" maxLength={63} style={{ flex: 1, minWidth: 120 }} placeholder="WPA2 Passphrase" value={wifiPsk} onChange={(e) => setWifiPsk(e.target.value)} />
              <button type="button" className="btn primary sm" disabled={busy || !wifiSsid} onClick={saveWifi}>Connect Wi-Fi</button>
            </div>
          )}
        </Card>
        <Card title="Ethernet DHCP Fallback &amp; RF IP Announcement" sub="Automatic static-IP to DHCP fallback on new LANs + RF IP query (*82 / *A1)" className="span-6">
          <div style={{ display: "grid", gap: 10 }}>
            <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", gap: 8, flexWrap: "wrap", padding: "8px 10px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)", fontSize: "0.82rem" }}>
              <div style={{ display: "flex", alignItems: "center", gap: 8, flexWrap: "wrap" }}>
                <span className="dim">Active IP:</span>
                <b className="mono">{(status && status.ip_addr) ? status.ip_addr : "—"}</b>
                {status && status.ip_iface && <span className="dim mono">({status.ip_iface})</span>}
                {status && status.dhcp_fallback && <Pill tone="warn" dot>DHCP Fallback Active</Pill>}
              </div>
              {isAdmin && (
                <button
                  type="button"
                  className="btn ghost sm"
                  disabled={busy}
                  onClick={async () => {
                    setBusy(true); setMsg(""); setErr("");
                    try {
                      const r = await fetch(aslApiBase() + "/api/allstar/announce_ip", { method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true), body: "{}" });
                      const j = await r.json().catch(() => ({}));
                      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
                      else setMsg(j.message || "Triggered RF IP announcement (*82).");
                    } catch (e) { setErr("Failed to announce IP."); }
                    finally { setBusy(false); }
                  }}
                >
                  Announce IP (*82)
                </button>
              )}
            </div>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, fontSize: "0.84rem", cursor: "pointer" }}>
              <input
                type="checkbox"
                checked={form.announce_ip_on_dhcp !== false}
                onChange={(e) => {
                  const val = e.target.checked;
                  setForm((p) => ({ ...p, announce_ip_on_dhcp: val }));
                  if (isAdmin) saveCreds({ announce_ip_on_dhcp: val });
                }}
                disabled={!isAdmin || busy}
              />
              <span><b>Auto-Announce IP over RF TX on DHCP Lease</b></span>
            </label>
            <div className="dim" style={{ fontSize: "0.76rem", lineHeight: 1.5 }}>
              Configure Ethernet DHCP / Static IP and Auto DHCP Fallback under <a href="#network" style={{ color: "var(--accent)" }}>Network &amp; IP</a>. When enabled above, LibreNode speaks the leased IPv4 address over RF TX on new DHCP leases. Dial <b className="mono">*82</b> or <b className="mono">*A1</b> on your handheld anytime to hear the current IP.
            </div>
          </div>
        </Card>
      </div>
    </div>
  );
}

// ============================================================================
// 4. Hardware DTMF Tone Actions & Custom Macro Editor
// ============================================================================
function AllstarDtmfPage({ isAdmin }) {
  const { cfg, setCfg, err: loadErr, loadConfig } = useAllstarState(0);
  const [form, setForm] = useAslS(null);
  const [pinInput, setPinInput] = useAslS("");
  const [newCode, setNewCode] = useAslS("*55");
  const [newLabel, setNewLabel] = useAslS("");
  const [newAction, setNewAction] = useAslS("connect_allstar");
  const [newTarget, setNewTarget] = useAslS("");
  const [busy, setBusy] = useAslS(false);
  const [msg, setMsg] = useAslS("");
  const [err, setErr] = useAslS("");

  useAslE(() => {
    if (cfg && !form) setForm({ ...cfg });
  }, [cfg]);

  if (!form) {
    return (
      <div className="page">
        <Card title="DTMF Commands &amp; Macros" className="span-12">
          <div style={{ display: "flex", alignItems: "center", gap: 12, flexWrap: "wrap" }}>
            <span className="dim">{loadErr ? `Failed to load DTMF config: ${loadErr}` : "Loading DTMF configuration..."}</span>
            {loadErr && <button type="button" className="btn ghost sm" onClick={loadConfig}>Retry</button>}
          </div>
        </Card>
      </div>
    );
  }

  const save = async (override = null) => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const payload = { ...(override || form) };
      if (pinInput) payload.dtmf_pin = pinInput;
      const r = await fetch(aslApiBase() + "/api/allstar/config", {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify(payload)
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else { setCfg(j); setForm({ ...j }); setPinInput(""); setMsg("Saved DTMF hardware decoder & macro actions."); }
    } catch (e) { setErr("Failed to save DTMF settings."); }
    finally { setBusy(false); }
  };

  const addMacro = () => {
    const code = newCode.trim().toUpperCase().replace(/[^0-9A-D*#]/g, "");
    if (!code) return;
    const next = [...(form.macros || []), {
      code, label: newLabel.trim() || `${code} ${newAction}`,
      action: newAction, target: newTarget.trim(), enabled: true
    }];
    const nf = { ...form, macros: next };
    setForm(nf); setNewLabel(""); setNewTarget("");
    save(nf);
  };

  const toggleMacro = (idx) => {
    const next = (form.macros || []).map((m, i) => i === idx ? { ...m, enabled: !m.enabled } : m);
    const nf = { ...form, macros: next };
    setForm(nf);
    save(nf);
  };

  const delMacro = (idx) => {
    const next = (form.macros || []).filter((_, i) => i !== idx);
    const nf = { ...form, macros: next };
    setForm(nf);
    save(nf);
  };

  return (
    <div className="page">
      <div className="grid">
        <Card title="Hardware DTMF Decoder &amp; Built-In SHARI / app_rpt Commands" sub="Decoded directly inside Zynq-7020 FPGA 8-tone Goertzel engine with audio muting gate" className="span-12">
          <div className="asl-quad-grid asl-check-grid">
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_en} onChange={(e) => setForm((p) => ({ ...p, dtmf_en: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <b>Enable FPGA Hardware DTMF Decoder</b>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_mute_audio} onChange={(e) => setForm((p) => ({ ...p, dtmf_mute_audio: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Mute DTMF Tones to AllStar Network</span>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_allow_connect} onChange={(e) => setForm((p) => ({ ...p, dtmf_allow_connect: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Allow Connect</span>
                <span className="mono asl-check-code">(*2 / *3 / *33xxxxxx)</span>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_allow_disconnect} onChange={(e) => setForm((p) => ({ ...p, dtmf_allow_disconnect: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Allow Disconnect</span>
                <span className="mono asl-check-code">(*1 / *73)</span>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_allow_parrot} onChange={(e) => setForm((p) => ({ ...p, dtmf_allow_parrot: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Allow RF Audio Parrot</span>
                <span className="mono asl-check-code">(*55)</span>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_allow_status} onChange={(e) => setForm((p) => ({ ...p, dtmf_allow_status: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Allow Status, Time, IP &amp; WX</span>
                <span className="mono asl-check-code">(*70 / *81 / *82 / *83)</span>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={!!form.dtmf_allow_cwid} onChange={(e) => setForm((p) => ({ ...p, dtmf_allow_cwid: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Allow Forced CW ID</span>
                <span className="mono asl-check-code">(*80)</span>
              </span>
            </label>
            <label className="asl-check-item">
              <input type="checkbox" checked={form.announce_ip_on_dhcp !== false} onChange={(e) => setForm((p) => ({ ...p, announce_ip_on_dhcp: e.target.checked }))} disabled={!isAdmin} />
              <span className="asl-check-text">
                <span>Auto-Announce IP over TX on DHCP Lease</span>
              </span>
            </label>
          </div>
          {isAdmin && (
            <div style={{ display: "flex", gap: 10, flexWrap: "wrap", alignItems: "flex-end", paddingTop: 10, borderTop: "1px solid var(--border)" }}>
              <Field label="Optional RF DTMF Security PIN Prefix (Write-Only)" hint={form.has_dtmf_pin ? "PIN active — all RF commands must start with PIN" : "None (open to local PL/RF users)"}>
                <input type="password" className="inp mono" maxLength={15} style={{ width: 220 }} placeholder={form.has_dtmf_pin ? "•••• (configured)" : "e.g. 99"} value={pinInput} onChange={(e) => setPinInput(e.target.value.replace(/[^0-9A-D*#]/g, ""))} />
              </Field>
              <button type="button" className="btn primary" disabled={busy} onClick={() => save()}>Save DTMF Settings</button>
              {form.has_dtmf_pin && (
                <button type="button" className="btn ghost" disabled={busy} onClick={() => save({ ...form, clear_dtmf_pin: true })}>Remove PIN</button>
              )}
            </div>
          )}
        </Card>

        <Card title="Custom DTMF Tone Actions &amp; Macros" sub="Map any RF DTMF sequence (e.g. *51, *60, #9) to 1-touch node links, presets, or controls" className="span-12">
          {isAdmin && (
            <div className="asl-connect-row">
              <input type="text" className="inp mono" maxLength={15} style={{ width: 95 }} placeholder="*51" value={newCode} onChange={(e) => setNewCode(e.target.value.toUpperCase().replace(/[^0-9A-D*#]/g, ""))} />
              <input type="text" className="inp" maxLength={47} style={{ flex: 1, minWidth: 150 }} placeholder="Action Description" value={newLabel} onChange={(e) => setNewLabel(e.target.value.replace(/[<>"'`\\$|;]/g, ""))} />
              <select className="inp" style={{ minWidth: 220 }} value={newAction} onChange={(e) => setNewAction(e.target.value)}>
                {ALLSTAR_MACRO_ACTIONS.map((a) => <option key={a.id} value={a.id}>{a.label}</option>)}
              </select>
              <input type="text" className="inp mono" maxLength={47} style={{ width: 130 }} placeholder="Target / Node #" value={newTarget} onChange={(e) => setNewTarget(e.target.value.replace(/[<>"'`\\$|;]/g, ""))} />
              <button type="button" className="btn primary" disabled={busy || !newCode.trim()} onClick={addMacro}>+ Add Macro</button>
            </div>
          )}

          <div className="asl-table-wrap">
            <table className="tbl" style={{ width: "100%", fontSize: "0.84rem" }}>
              <thead>
                <tr><th>DTMF Code</th><th>Description</th><th>Action</th><th>Target</th><th>Status</th><th></th></tr>
              </thead>
              <tbody>
                {(form.macros || []).map((m, idx) => (
                  <tr key={idx}>
                    <td className="mono"><b>{m.code}</b></td>
                    <td>{m.label}</td>
                    <td className="mono dim">{m.action}</td>
                    <td className="mono">{m.target || "—"}</td>
                    <td><Pill tone={m.enabled ? "ok" : "muted"} dot>{m.enabled ? "Enabled" : "Disabled"}</Pill></td>
                    <td style={{ textAlign: "right", whiteSpace: "nowrap" }}>
                      {isAdmin && (
                        <>
                          <button type="button" className="btn ghost sm" onClick={() => toggleMacro(idx)} style={{ marginRight: 6 }}>{m.enabled ? "Disable" : "Enable"}</button>
                          <button type="button" className="btn ghost sm" onClick={() => delMacro(idx)}>Delete</button>
                        </>
                      )}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
          {msg && <div style={{ marginTop: 10 }}><Pill tone="ok" dot>{msg}</Pill></div>}
          {err && <div style={{ marginTop: 10 }}><Pill tone="bad" dot>{err}</Pill></div>}
        </Card>
      </div>
    </div>
  );
}

// ============================================================================
// 5. Network, Ethernet DHCP / Static IP, Auto DHCP Fallback & USB Wi-Fi
// ============================================================================
function NetworkPage({ isAdmin }) {
  const [net, setNet] = useAslS(null);
  const [form, setForm] = useAslS(null);
  const [wifi, setWifi] = useAslS(null);
  const [wifiSsid, setWifiSsid] = useAslS("");
  const [wifiPsk, setWifiPsk] = useAslS("");
  const [busy, setBusy] = useAslS(false);
  const [msg, setMsg] = useAslS("");
  const [err, setErr] = useAslS("");

  const loadNet = async () => {
    try {
      const r = await fetch(aslApiBase() + "/api/admin/network", {
        cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false)
      });
      const j = await r.json().catch(() => ({}));
      if (r.ok && j.ok) {
        setNet(j);
        setForm({
          eth_mode: j.eth_mode || "dhcp",
          static_ip: j.static_ip || "",
          static_netmask: j.static_netmask || "255.255.255.0",
          static_gateway: j.static_gateway || "",
          hostname: j.hostname || "librenode",
          dhcp_fallback_en: j.dhcp_fallback_en !== false,
          announce_ip_on_dhcp: j.announce_ip_on_dhcp !== false,
          ip_voice_engine: j.ip_voice_engine || j.voice_engine || "tmc0281",
        });
        setErr("");
      } else {
        setErr(j.error || `HTTP ${r.status}`);
      }
    } catch (e) {
      setErr("Failed to load network settings.");
    }
  };

  const loadWifi = async () => {
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/wifi", {
        cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false)
      });
      const j = await r.json().catch(() => null);
      if (r.ok && j && j.ok) setWifi(j);
    } catch (e) {}
  };

  useAslE(() => { loadNet(); loadWifi(); }, []);

  if (!isAdmin) {
    return (
      <div className="page">
        <Card title="Network &amp; IP Configuration" className="span-12">
          <div className="dim">Administrator privileges are required to view or change Ethernet / DHCP / Static IP settings.</div>
        </Card>
      </div>
    );
  }

  if (!form) {
    return (
      <div className="page">
        <Card title="Network &amp; IP Configuration" className="span-12">
          <div style={{ display: "flex", alignItems: "center", gap: 12, flexWrap: "wrap" }}>
            <span className="dim">{err ? `Failed to load network settings: ${err}` : "Loading network configuration..."}</span>
            {err && <button type="button" className="btn ghost sm" onClick={loadNet}>Retry</button>}
          </div>
        </Card>
      </div>
    );
  }

  const saveNet = async (applyNow = false) => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const r = await fetch(aslApiBase() + "/api/admin/network", {
        method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true),
        body: JSON.stringify({ ...form, apply_now: applyNow })
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setErr(j.error || `HTTP ${r.status}`);
      } else {
        setMsg(applyNow
          ? "Network configuration saved & applying to eth0 now (reconnect at the new IP if changed)."
          : "Network configuration saved to persistent storage (Auto DHCP Fallback & RF Voice Announce updated immediately; Ethernet IP applies on next reboot or click Save & Apply Now).");
        if (!applyNow) loadNet();
      }
    } catch (e) {
      setErr("Failed to save network configuration.");
    } finally {
      setBusy(false);
    }
  };

  const announceIpNow = async () => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/announce_ip", {
        method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true), body: "{}"
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else setMsg(j.message || "Speaking current IPv4 address over RF TX (*82).");
    } catch (e) {
      setErr("Failed to trigger RF IP announcement.");
    } finally {
      setBusy(false);
    }
  };

  const saveWifi = async () => {
    setBusy(true); setMsg(""); setErr("");
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/wifi", {
        method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true),
        body: JSON.stringify({ ssid: wifiSsid, psk: wifiPsk })
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else { setWifi(j); setWifiPsk(""); setMsg("Updated USB Wi-Fi configuration."); }
    } catch (e) { setErr("Wi-Fi update failed."); }
    finally { setBusy(false); }
  };

  return (
    <div className="page">
      <div className="grid">
        <Card
          title="Live Network Status"
          sub="Active Ethernet / LAN IPv4 interface, link carrier, and RF voice IP query (*82 / *A1)"
          className="span-12"
          right={
            <div style={{ display: "flex", gap: 6, flexWrap: "wrap" }}>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={loadNet}>Refresh</button>
              <button type="button" className="btn primary sm" disabled={busy} onClick={announceIpNow}>Speak IP over RF (*82)</button>
            </div>
          }
        >
          <div className="asl-quad-grid" style={{ marginBottom: 0 }}>
            <div style={{ padding: "10px 12px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)" }}>
              <div className="dim" style={{ fontSize: "0.72rem" }}>Active IPv4 ({(net && net.active_iface) || "eth0"})</div>
              <div className="mono" style={{ fontSize: "1rem", fontWeight: 700, marginTop: 2 }}>{(net && net.active_ip) || "—"}</div>
            </div>
            <div style={{ padding: "10px 12px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)" }}>
              <div className="dim" style={{ fontSize: "0.72rem" }}>Subnet Mask / Gateway</div>
              <div className="mono" style={{ fontSize: "0.84rem", fontWeight: 600, marginTop: 4 }}>
                {(net && net.active_netmask) || "—"} · {(net && net.active_gateway) || "—"}
              </div>
            </div>
            <div style={{ padding: "10px 12px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)" }}>
              <div className="dim" style={{ fontSize: "0.72rem" }}>Ethernet Link &amp; MAC</div>
              <div style={{ display: "flex", alignItems: "center", gap: 6, flexWrap: "wrap", marginTop: 4 }}>
                <Pill tone={net && net.eth_carrier ? "ok" : "muted"} dot>{net && net.eth_carrier ? "Link Up" : "No Carrier"}</Pill>
                <span className="mono dim" style={{ fontSize: "0.75rem" }}>{(net && net.eth_mac) || "—"}</span>
              </div>
            </div>
            <div style={{ padding: "10px 12px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)" }}>
              <div className="dim" style={{ fontSize: "0.72rem" }}>Configured Mode</div>
              <div style={{ display: "flex", alignItems: "center", gap: 6, flexWrap: "wrap", marginTop: 4 }}>
                <Pill tone={net && net.dhcp_fallback_active ? "warn" : "ok"} dot>
                  {net && net.dhcp_fallback_active ? "DHCP Fallback Active" : (net && net.eth_mode === "static" ? "Static IP" : "DHCP")}
                </Pill>
              </div>
            </div>
          </div>
        </Card>

        <Card title="Ethernet (eth0) DHCP / Static IP &amp; Auto DHCP Fallback" sub="Persisted in U-Boot environment (ipaddr_eth / netmask_eth / gateway_eth) &amp; /boot/librenode/dhcp_fallback.conf" className="span-12">
          <div className="form-grid">
            <Field label="Ethernet IPv4 Mode" hint="Choose Automatic DHCP or Static IP">
              <select
                className="inp"
                value={form.eth_mode}
                onChange={(e) => setForm((p) => ({ ...p, eth_mode: e.target.value }))}
                disabled={busy}
              >
                <option value="dhcp">DHCP (Automatic IP from Router)</option>
                <option value="static">Static IPv4 Address</option>
              </select>
            </Field>
            <Field label="Device Hostname" hint="1–32 letters, digits, or hyphens">
              <input
                type="text"
                className="inp mono"
                maxLength={32}
                placeholder="librenode"
                value={form.hostname}
                onChange={(e) => setForm((p) => ({ ...p, hostname: e.target.value.replace(/[^A-Za-z0-9-]/g, "") }))}
                disabled={busy}
              />
            </Field>
            {form.eth_mode === "static" && (
              <>
                <Field label="Static IPv4 Address" hint="e.g. 192.168.1.50">
                  <input
                    type="text"
                    className="inp mono"
                    maxLength={15}
                    placeholder="192.168.1.50"
                    value={form.static_ip}
                    onChange={(e) => setForm((p) => ({ ...p, static_ip: e.target.value.replace(/[^0-9.]/g, "") }))}
                    disabled={busy}
                  />
                </Field>
                <Field label="Subnet Mask" hint="e.g. 255.255.255.0">
                  <input
                    type="text"
                    className="inp mono"
                    maxLength={15}
                    placeholder="255.255.255.0"
                    value={form.static_netmask}
                    onChange={(e) => setForm((p) => ({ ...p, static_netmask: e.target.value.replace(/[^0-9.]/g, "") }))}
                    disabled={busy}
                  />
                </Field>
                <Field label="Default Gateway" hint="Router IPv4 (used to verify LAN reachability for DHCP fallback)">
                  <input
                    type="text"
                    className="inp mono"
                    maxLength={15}
                    placeholder="192.168.1.1"
                    value={form.static_gateway}
                    onChange={(e) => setForm((p) => ({ ...p, static_gateway: e.target.value.replace(/[^0-9.]/g, "") }))}
                    disabled={busy}
                  />
                </Field>
              </>
            )}
          </div>

          <div style={{ display: "grid", gap: 10, marginTop: 14, padding: "12px 14px", borderRadius: 10, background: "var(--inset)", border: "1px solid var(--border)" }}>
            <label style={{ display: "inline-flex", alignItems: "flex-start", gap: 8, cursor: "pointer" }}>
              <input
                type="checkbox"
                style={{ marginTop: 3 }}
                checked={!!form.dhcp_fallback_en}
                onChange={(e) => setForm((p) => ({ ...p, dhcp_fallback_en: e.target.checked }))}
                disabled={busy}
              />
              <span>
                <b>Enable Automatic DHCP Fallback (when Static IP is configured)</b>
                <div className="dim" style={{ fontSize: "0.76rem", marginTop: 2 }}>
                  On boot or Ethernet cable replug, LibreNode checks whether your Static IP gateway responds (ICMP ping + ARP). If unreachable on a foreign LAN, it automatically acquires a DHCP lease — and if no DHCP server responds (e.g. direct laptop Ethernet cable), it cleanly restores your Static IP.
                </div>
              </span>
            </label>
            <label style={{ display: "inline-flex", alignItems: "flex-start", gap: 8, cursor: "pointer" }}>
              <input
                type="checkbox"
                style={{ marginTop: 3 }}
                checked={!!form.announce_ip_on_dhcp}
                onChange={(e) => setForm((p) => ({ ...p, announce_ip_on_dhcp: e.target.checked }))}
                disabled={busy}
              />
              <span>
                <b>Auto-Speak IP Address over RF TX on DHCP Lease</b>
                <div className="dim" style={{ fontSize: "0.76rem", marginTop: 2 }}>
                  Speaks the newly leased IPv4 address over RF TX whenever a new DHCP lease is obtained (and respects TX Inhibit). You can also dial <span className="mono"><b>*82</b></span> or <span className="mono"><b>*A1</b></span> on your handheld anytime to hear the active IP.
                </div>
              </span>
            </label>
            <div style={{ display: "flex", alignItems: "center", gap: 10, flexWrap: "wrap", paddingTop: 8, borderTop: "1px dashed var(--border)" }}>
              <span style={{ fontSize: "0.82rem", fontWeight: 600 }}>IP Voice Engine (*82 / DHCP):</span>
              <select
                className="inp"
                style={{ flex: "1 1 240px", maxWidth: 380 }}
                value={form.ip_voice_engine || "tmc0281"}
                onChange={(e) => setForm((p) => ({ ...p, ip_voice_engine: e.target.value }))}
                disabled={busy}
              >
                {ASL_VOICE_ENGINES.map((ve) => <option key={ve.id} value={ve.id}>{ve.label}</option>)}
              </select>
              <button
                type="button"
                className="btn ghost sm"
                disabled={busy}
                onClick={async () => {
                  await saveNet(false);
                  await announceIpNow();
                }}
              >
                Save &amp; Test IP (*82)
              </button>
            </div>
          </div>

          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginTop: 14, alignItems: "center" }}>
            <button type="button" className="btn primary" disabled={busy} onClick={() => saveNet(false)}>
              {busy ? "Saving..." : "Save Network Settings"}
            </button>
            <button type="button" className="btn ghost" disabled={busy} onClick={() => saveNet(true)}>
              Save &amp; Apply Live to eth0
            </button>
            <span className="dim" style={{ fontSize: "0.76rem" }}>
              Tip: NTP server configuration is under <a href="#security" style={{ color: "var(--accent)" }}>Security &amp; Logs</a>.
            </span>
          </div>
          {msg && <div style={{ marginTop: 10 }}><Pill tone="ok" dot>{msg}</Pill></div>}
          {err && <div style={{ marginTop: 10 }}><Pill tone="bad" dot>{err}</Pill></div>}
        </Card>

        <Card title="USB Wi-Fi Adapter (wlan0)" sub="Optional plug-in USB Wi-Fi dongle (WPA2) for portable hotspot operation" className="span-12">
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 10 }}>
            <Pill tone={wifi && wifi.present ? "ok" : "muted"} dot>{wifi && wifi.present ? "wlan0 Detected" : "No USB Wi-Fi Dongle"}</Pill>
            {wifi && wifi.ssid && <Pill tone="info">SSID: {wifi.ssid}</Pill>}
            {wifi && wifi.ip && <Pill tone="ok" className="mono">{wifi.ip}</Pill>}
          </div>
          <div className="asl-connect-row" style={{ marginBottom: 0 }}>
            <input type="text" className="inp" maxLength={32} style={{ flex: 1, minWidth: 140 }} placeholder="Wi-Fi SSID" value={wifiSsid} onChange={(e) => setWifiSsid(e.target.value.replace(/["\\`$;{}]/g, ""))} />
            <input type="password" className="inp" maxLength={63} style={{ flex: 1, minWidth: 140 }} placeholder="WPA2 Passphrase" value={wifiPsk} onChange={(e) => setWifiPsk(e.target.value)} />
            <button type="button" className="btn primary sm" disabled={busy || !wifiSsid} onClick={saveWifi}>Connect Wi-Fi</button>
          </div>
        </Card>
      </div>
    </div>
  );
}

// ============================================================================
// 6. Time, Weather & Speech Cadence Announcements (#announcements)
// ============================================================================
const ASL_VOICE_ENGINES = [
  { id: "tmc0281", label: "TalkiePCM TMS5220 (Retro Aviation / Speak & Spell)" },
  { id: "voice",   label: "Natural Spoken Voice (8 kHz G.711 µ-law)" },
  { id: "cw",      label: "Hardware Morse CW (FPGA)" },
];

const ASL_TZ_PRESETS = [
  { label: "UTC / Greenwich (UTC+0)", min: 0 },
  { label: "US Eastern — EDT (UTC-4)", min: -240 },
  { label: "US Eastern — EST / Central — CDT (UTC-5)", min: -300 },
  { label: "US Central — CST / Mountain — MDT (UTC-6)", min: -360 },
  { label: "US Mountain — MST / Pacific — PDT (UTC-7)", min: -420 },
  { label: "US Pacific — PST / Alaska — AKDT (UTC-8)", min: -480 },
  { label: "Alaska — AKST (UTC-9)", min: -540 },
  { label: "Hawaii — HST (UTC-10)", min: -600 },
  { label: "UK / BST or Central Europe CET (UTC+1)", min: 60 },
  { label: "Central Europe CEST (UTC+2)", min: 120 },
  { label: "Japan / Korea (UTC+9)", min: 540 },
  { label: "Australia Eastern AEST (UTC+10)", min: 600 },
];

function AnnouncementsPage({ isAdmin, canOperate }) {
  const { cfg, setCfg, err: loadErr, loadConfig } = useAllstarState(0);
  const [form, setForm] = useAslS(null);
  const [wx, setWx] = useAslS(null);
  const [busy, setBusy] = useAslS(false);
  const [wxBusy, setWxBusy] = useAslS(false);
  const [msg, setMsg] = useAslS("");
  const [err, setErr] = useAslS("");

  const loadWx = async () => {
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/weather", {
        cache: "no-store", credentials: "same-origin", headers: aslAuthHeaders(false)
      });
      const j = await r.json().catch(() => null);
      if (r.ok && j && j.ok) setWx(j);
    } catch (_) {}
  };

  useAslE(() => {
    loadWx();
    const t = setInterval(loadWx, 15000);
    return () => clearInterval(t);
  }, []);

  useAslE(() => {
    if (cfg && !form) {
      const defEng = cfg.voice_engine || "tmc0281";
      setForm({
        ip_voice_engine: cfg.ip_voice_engine || defEng,
        time_voice_engine: cfg.time_voice_engine || defEng,
        wx_voice_engine: cfg.wx_voice_engine || defEng,
        parrot_feedback_en: cfg.parrot_feedback_en !== false,
        parrot_voice_engine: cfg.parrot_voice_engine || "voice",
        voice_speed_pct: Number(cfg.voice_speed_pct || 105),
        voice_word_gap_ms: Number(cfg.voice_word_gap_ms || 55),
        time_announce_en: !!cfg.time_announce_en,
        time_announce_mode: cfg.time_announce_mode || "hourly",
        time_announce_minute: Number(cfg.time_announce_minute || 0),
        time_announce_interval_min: Number(cfg.time_announce_interval_min || 60),
        time_use_24h: !!cfg.time_use_24h,
        time_tz_offset_min: Number(cfg.time_tz_offset_min || 0),
        time_quiet_start_hr: Number(cfg.time_quiet_start_hr ?? 22),
        time_quiet_end_hr: Number(cfg.time_quiet_end_hr ?? 7),
        wx_announce_en: !!cfg.wx_announce_en,
        wx_with_time_en: cfg.wx_with_time_en !== false,
        wx_announce_interval_min: Number(cfg.wx_announce_interval_min || 60),
        wx_source: cfg.wx_source || "nws_metar",
        wx_station: cfg.wx_station || "KSEA",
        wx_lat: Number(cfg.wx_lat ?? 47.6062),
        wx_lon: Number(cfg.wx_lon ?? -122.3321),
        wx_custom_url: cfg.wx_custom_url || "",
        wx_metric: !!cfg.wx_metric,
      });
    }
  }, [cfg]);

  const buildPayload = (f) => ({
    ip_voice_engine: f.ip_voice_engine || "tmc0281",
    time_voice_engine: f.time_voice_engine || "tmc0281",
    wx_voice_engine: f.wx_voice_engine || "tmc0281",
    parrot_feedback_en: !!f.parrot_feedback_en,
    parrot_voice_engine: f.parrot_voice_engine || "voice",
    voice_speed_pct: Math.max(65, Math.min(150, Math.round(Number(f.voice_speed_pct || 105)))),
    voice_word_gap_ms: Math.max(15, Math.min(250, Math.round(Number(f.voice_word_gap_ms || 55)))),
    time_announce_en: !!f.time_announce_en,
    time_announce_mode: f.time_announce_mode || "hourly",
    time_announce_minute: Math.max(0, Math.min(59, Math.round(Number(f.time_announce_minute || 0)))),
    time_announce_interval_min: Math.max(5, Math.min(1440, Math.round(Number(f.time_announce_interval_min || 60)))),
    time_use_24h: !!f.time_use_24h,
    time_tz_offset_min: Math.max(-720, Math.min(840, Math.round(Number(f.time_tz_offset_min || 0)))),
    time_quiet_start_hr: Math.max(0, Math.min(23, Math.round(Number(f.time_quiet_start_hr ?? 22)))),
    time_quiet_end_hr: Math.max(0, Math.min(23, Math.round(Number(f.time_quiet_end_hr ?? 7)))),
    wx_announce_en: !!f.wx_announce_en,
    wx_with_time_en: !!f.wx_with_time_en,
    wx_announce_interval_min: Math.max(15, Math.min(1440, Math.round(Number(f.wx_announce_interval_min || 60)))),
    wx_source: f.wx_source || "nws_metar",
    wx_station: String(f.wx_station || "").trim(),
    wx_lat: Number(f.wx_lat || 0),
    wx_lon: Number(f.wx_lon || 0),
    wx_custom_url: String(f.wx_custom_url || "").trim(),
    wx_metric: !!f.wx_metric,
  });

  const saveAll = async (silent = false) => {
    if (!form || !isAdmin) return true;
    setBusy(true);
    if (!silent) { setMsg(""); setErr(""); }
    try {
      const r = await fetch(aslApiBase() + "/api/allstar/config", {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify(buildPayload(form))
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) { setErr(j.error || `HTTP ${r.status}`); return false; }
      setCfg(j);
      if (!silent) setMsg("Saved Time, Weather & Speech Cadence settings.");
      setTimeout(loadWx, 600);
      return true;
    } catch (_) {
      setErr("Failed to save announcement settings.");
      return false;
    } finally {
      setBusy(false);
    }
  };

  const refreshWxNow = async () => {
    setWxBusy(true); setMsg(""); setErr("");
    try {
      if (isAdmin && form) {
        const ok = await saveAll(true);
        if (!ok) { setWxBusy(false); return; }
      }
      const r = await fetch(aslApiBase() + "/api/allstar/weather/refresh", {
        method: "POST", credentials: "same-origin", headers: aslAuthHeaders(true), body: "{}"
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else {
        setWx(j);
        if (j.valid) setMsg(`Weather updated (${j.station || j.source_used}): ${j.summary}`);
        else setErr(j.error || "Weather fetch returned no data.");
      }
    } catch (_) { setErr("Failed to fetch weather."); }
    finally { setWxBusy(false); }
  };

  const triggerTest = async (endpoint, bodyObj, label) => {
    setBusy(true); setMsg(""); setErr("");
    try {
      if (isAdmin && form) {
        const ok = await saveAll(true);
        if (!ok) { setBusy(false); return; }
      }
      const r = await fetch(aslApiBase() + endpoint, {
        method: "POST", credentials: "same-origin",
        headers: aslAuthHeaders(true), body: JSON.stringify(bodyObj || {})
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) setErr(j.error || `HTTP ${r.status}`);
      else { setMsg(j.message || `Triggered ${label}.`); loadWx(); }
    } catch (_) { setErr(`Failed to trigger ${label}.`); }
    finally { setBusy(false); }
  };

  if (!form) {
    return (
      <div className="page">
        <Card title="Time, Weather &amp; Voice Announcements" className="span-12">
          <div style={{ display: "flex", alignItems: "center", gap: 12, flexWrap: "wrap" }}>
            <span className="dim">{loadErr ? `Failed to load announcement config: ${loadErr}` : "Loading announcement settings..."}</span>
            {loadErr && <button type="button" className="btn ghost sm" onClick={loadConfig}>Retry</button>}
          </div>
        </Card>
      </div>
    );
  }

  const fmtHour = (h) => `${String(h).padStart(2, "0")}:00`;
  const spdLabel = form.voice_speed_pct <= 85 ? "Slow" : form.voice_speed_pct <= 102 ? "Standard" : form.voice_speed_pct <= 118 ? "Crisp ATIS" : "Brisk";
  const tzMatched = ASL_TZ_PRESETS.some((p) => p.min === Number(form.time_tz_offset_min));
  const wxAgeMin = (wx && wx.fetched_ts > 0) ? Math.max(0, Math.round((Date.now() / 1000 - wx.fetched_ts) / 60)) : null;
  const engShort = (v) => v === "voice" ? "Natural Voice" : (v === "cw" ? "Morse CW" : "TalkiePCM");

  return (
    <div className="page">
      <div className="grid">
        {/* Card 1: Speech Cadence & Quick Tests (Independent Engines Configured Per Feature Below) */}
        <Card
          title="Speech Cadence &amp; Quick RF Tests"
          sub="Adjust speaking pace &amp; word pause for spoken engines — Time, Weather, and IP each have their own independent voice engine"
          className="span-12"
          right={(canOperate || isAdmin) ? (
            <div style={{ display: "flex", gap: 6, flexWrap: "wrap" }}>
              <button type="button" className="btn primary sm" disabled={busy} onClick={() => triggerTest("/api/allstar/announce_time", { include_weather: false }, "Time (*81)")}>
                Speak Time (*81)
              </button>
              <button type="button" className="btn primary sm" disabled={busy} onClick={() => triggerTest("/api/allstar/announce_weather", {}, "Weather (*83)")}>
                Speak Weather (*83)
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => triggerTest("/api/allstar/announce_time", { include_weather: true }, "Time + Weather")}>
                Time + Weather
              </button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={() => triggerTest("/api/allstar/announce_ip", {}, "IP (*82)")}>
                Speak IP (*82)
              </button>
            </div>
          ) : null}
        >
          {msg && <div style={{ marginBottom: 12 }}><Pill tone="ok" dot>{msg}</Pill></div>}
          {err && <div style={{ marginBottom: 12 }}><Pill tone="bad" dot>{err}</Pill></div>}
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 14 }}>
            <Pill tone="info" dot>Time Engine: {engShort(form.time_voice_engine)}</Pill>
            <Pill tone="info" dot>Weather Engine: {engShort(form.wx_voice_engine)}</Pill>
            <Pill tone={form.parrot_feedback_en ? "ok" : "muted"} dot>Parrot (*55): {form.parrot_feedback_en ? engShort(form.parrot_voice_engine) : "Muted"}</Pill>
            <Pill tone="muted" dot>IP Engine: {engShort(form.ip_voice_engine)}</Pill>
          </div>
          <div className="asl-form-grid">
            <Field label={`Speech Speed / Cadence: ${form.voice_speed_pct}% (${spdLabel})`} hint="65% slower/deliberate · 105% crisp ATIS · 150% rapid (pitch preserved)">
              <input
                type="range"
                min={65}
                max={150}
                step={5}
                value={form.voice_speed_pct}
                onChange={(e) => setForm((p) => ({ ...p, voice_speed_pct: Number(e.target.value) }))}
                disabled={!isAdmin || busy}
              />
              <div style={{ display: "flex", gap: 6, flexWrap: "wrap", marginTop: 8 }}>
                {[
                  ["Slow 80%", 80],
                  ["Normal 100%", 100],
                  ["Crisp 105%", 105],
                  ["Brisk 120%", 120],
                  ["Fast 135%", 135],
                ].map(([lbl, v]) => (
                  <button
                    key={v}
                    type="button"
                    className={`btn sm ${form.voice_speed_pct === v ? "primary" : "ghost"}`}
                    disabled={!isAdmin || busy}
                    onClick={() => setForm((p) => ({ ...p, voice_speed_pct: v }))}
                  >
                    {lbl}
                  </button>
                ))}
              </div>
            </Field>
            <Field label={`Word Pause Gap: ${form.voice_word_gap_ms} ms`} hint="Silence inserted between spoken words (15–250 ms)">
              <input
                type="range"
                min={15}
                max={250}
                step={5}
                value={form.voice_word_gap_ms}
                onChange={(e) => setForm((p) => ({ ...p, voice_word_gap_ms: Number(e.target.value) }))}
                disabled={!isAdmin || busy}
              />
              <div style={{ display: "flex", gap: 6, flexWrap: "wrap", marginTop: 8 }}>
                {[
                  ["Tight 25ms", 25],
                  ["Crisp 55ms", 55],
                  ["Relaxed 110ms", 110],
                  ["Deliberate 180ms", 180],
                ].map(([lbl, v]) => (
                  <button
                    key={v}
                    type="button"
                    className={`btn sm ${form.voice_word_gap_ms === v ? "primary" : "ghost"}`}
                    disabled={!isAdmin || busy}
                    onClick={() => setForm((p) => ({ ...p, voice_word_gap_ms: v }))}
                  >
                    {lbl}
                  </button>
                ))}
              </div>
            </Field>
          </div>
        </Card>

        {/* Card 2: Scheduled Time Announcements */}
        <Card title="Time Announcements (*81)" sub="Independent voice engine, schedule, clock format, timezone, and quiet hours" className="span-6">
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 12, alignItems: "center" }}>
            <Pill tone="info" dot>Node Clock: {(wx && wx.local_time) ? wx.local_time : "—"}</Pill>
            {wx && wx.in_quiet_hours && <Pill tone="warn" dot>Quiet Hours Active</Pill>}
          </div>

          <label style={{ display: "inline-flex", alignItems: "center", gap: 8, marginBottom: 14, cursor: "pointer" }}>
            <input
              type="checkbox"
              checked={!!form.time_announce_en}
              onChange={(e) => setForm((p) => ({ ...p, time_announce_en: e.target.checked }))}
              disabled={!isAdmin || busy}
            />
            <b>Enable Scheduled Time Announcements</b>
          </label>

          <div className="asl-field-full">
            <Field label="Time Voice Engine" hint="Standalone engine for Time (*81 &amp; scheduled) — completely separate from Weather &amp; IP">
              <select
                className="inp"
                value={form.time_voice_engine}
                onChange={(e) => setForm((p) => ({ ...p, time_voice_engine: e.target.value }))}
                disabled={!isAdmin || busy}
              >
                {ASL_VOICE_ENGINES.map((ve) => <option key={ve.id} value={ve.id}>{ve.label}</option>)}
              </select>
            </Field>
          </div>

          <div className="asl-form-grid">
            <Field label="When to Announce (Schedule)">
              <select
                className="inp"
                value={form.time_announce_mode}
                onChange={(e) => setForm((p) => ({ ...p, time_announce_mode: e.target.value }))}
                disabled={!isAdmin || busy}
              >
                <option value="hourly">Hourly at Specific Minute (:MM)</option>
                <option value="half_hourly">Half-Hourly (:00 and :30)</option>
                <option value="interval">Every N Minutes (Custom Interval)</option>
              </select>
            </Field>

            {form.time_announce_mode === "hourly" && (
              <Field label="Minute of Hour (0–59)" hint="0 = top of the hour (:00), 30 = bottom of the hour (:30)">
                <input
                  type="number"
                  className="inp mono"
                  min={0}
                  max={59}
                  value={form.time_announce_minute}
                  onChange={(e) => setForm((p) => ({ ...p, time_announce_minute: Number(e.target.value) }))}
                  disabled={!isAdmin || busy}
                />
              </Field>
            )}

            {form.time_announce_mode === "interval" && (
              <Field label="Repeat Every (Minutes)" hint="5 to 1440 minutes (e.g. 15, 30, 60, 120)">
                <input
                  type="number"
                  className="inp mono"
                  min={5}
                  max={1440}
                  value={form.time_announce_interval_min}
                  onChange={(e) => setForm((p) => ({ ...p, time_announce_interval_min: Number(e.target.value) }))}
                  disabled={!isAdmin || busy}
                />
              </Field>
            )}

            <Field label="Clock Format">
              <select
                className="inp"
                value={form.time_use_24h ? "24" : "12"}
                onChange={(e) => setForm((p) => ({ ...p, time_use_24h: e.target.value === "24" }))}
                disabled={!isAdmin || busy}
              >
                <option value="12">12-Hour (e.g. 6 05 PM / 7 O'Clock AM)</option>
                <option value="24">24-Hour Military (e.g. 18 05 Hours / Greenwich)</option>
              </select>
            </Field>

            <Field label="Timezone Preset">
              <div style={{ display: "flex", gap: 6, flexWrap: "wrap" }}>
                <select
                  className="inp"
                  style={{ flex: 1, minWidth: 180 }}
                  value={tzMatched ? String(form.time_tz_offset_min) : "custom"}
                  onChange={(e) => {
                    if (e.target.value !== "custom") {
                      setForm((p) => ({ ...p, time_tz_offset_min: Number(e.target.value) }));
                    }
                  }}
                  disabled={!isAdmin || busy}
                >
                  {ASL_TZ_PRESETS.map((z) => (
                    <option key={z.min} value={String(z.min)}>{z.label}</option>
                  ))}
                  {!tzMatched && <option value="custom">Custom ({form.time_tz_offset_min} min)</option>}
                </select>
                {isAdmin && (
                  <button
                    type="button"
                    className="btn ghost sm"
                    disabled={busy}
                    onClick={() => setForm((p) => ({ ...p, time_tz_offset_min: -(new Date().getTimezoneOffset()) }))}
                  >
                    Use My TZ
                  </button>
                )}
              </div>
            </Field>

            <Field label="Manual UTC Offset (minutes)" hint="e.g. -480 = UTC-8 (PST), -420 = UTC-7 (PDT), 0 = UTC">
              <input
                type="number"
                className="inp mono"
                min={-720}
                max={840}
                step={15}
                value={form.time_tz_offset_min}
                onChange={(e) => setForm((p) => ({ ...p, time_tz_offset_min: Number(e.target.value) }))}
                disabled={!isAdmin || busy}
              />
            </Field>

            <Field label="Quiet Hours Start" hint="Equal start &amp; end disables quiet hours">
              <select
                className="inp mono"
                value={form.time_quiet_start_hr}
                onChange={(e) => setForm((p) => ({ ...p, time_quiet_start_hr: Number(e.target.value) }))}
                disabled={!isAdmin || busy}
              >
                {Array.from({ length: 24 }, (_, h) => <option key={h} value={h}>{fmtHour(h)}</option>)}
              </select>
            </Field>

            <Field label="Quiet Hours End" hint="Announcements resume at this hour">
              <select
                className="inp mono"
                value={form.time_quiet_end_hr}
                onChange={(e) => setForm((p) => ({ ...p, time_quiet_end_hr: Number(e.target.value) }))}
                disabled={!isAdmin || busy}
              >
                {Array.from({ length: 24 }, (_, h) => <option key={h} value={h}>{fmtHour(h)}</option>)}
              </select>
            </Field>
          </div>
        </Card>

        {/* Card 3: Weather Announcements & Source Selector */}
        <Card title="Weather Announcements &amp; Source (*83 / *A2)" sub="Choose a built-in zero-key weather feed or enter a manual HTTP/HTTPS JSON/METAR source" className="span-6">
          <div style={{ padding: "10px 12px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)", marginBottom: 12 }}>
            <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", gap: 8, flexWrap: "wrap" }}>
              <div style={{ display: "flex", alignItems: "center", gap: 8, flexWrap: "wrap" }}>
                <Pill tone={wx && wx.valid ? "ok" : (wx && wx.error ? "bad" : "muted")} dot>
                  {wx && wx.valid ? `Live: ${wx.station || wx.source_used}` : (wx && wx.fetching ? "Fetching..." : "Not Fetched")}
                </Pill>
                {wxAgeMin !== null && wx && wx.valid && (
                  <span className="dim" style={{ fontSize: "0.75rem" }}>{wxAgeMin === 0 ? "Just now" : `${wxAgeMin}m ago`}</span>
                )}
              </div>
              {(canOperate || isAdmin) && (
                <button type="button" className="btn ghost sm" disabled={wxBusy || busy} onClick={refreshWxNow}>
                  {wxBusy ? "Fetching..." : "Fetch Weather Now"}
                </button>
              )}
            </div>
            <div className="mono" style={{ fontSize: "0.84rem", marginTop: 8 }}>
              {(wx && wx.valid && wx.summary) ? wx.summary : (wx && wx.error ? `Error: ${wx.error}` : "Click Fetch Weather Now or enable scheduled weather to pull live observations.")}
            </div>
          </div>

          <div style={{ display: "grid", gap: 8, marginBottom: 12 }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer" }}>
              <input
                type="checkbox"
                checked={!!form.wx_announce_en}
                onChange={(e) => setForm((p) => ({ ...p, wx_announce_en: e.target.checked }))}
                disabled={!isAdmin || busy}
              />
              <b>Enable Scheduled Weather Announcements</b>
            </label>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer" }}>
              <input
                type="checkbox"
                checked={!!form.wx_with_time_en}
                onChange={(e) => setForm((p) => ({ ...p, wx_with_time_en: e.target.checked }))}
                disabled={!isAdmin || busy || !form.wx_announce_en}
              />
              <span>Speak Weather right after Scheduled Time announcements</span>
            </label>
          </div>

          <div className="asl-field-full">
            <Field label="Weather Voice Engine" hint="Standalone engine for Weather (*83 / *A2 &amp; scheduled) — completely separate from Time &amp; IP">
              <select
                className="inp"
                value={form.wx_voice_engine}
                onChange={(e) => setForm((p) => ({ ...p, wx_voice_engine: e.target.value }))}
                disabled={!isAdmin || busy}
              >
                {ASL_VOICE_ENGINES.map((ve) => <option key={ve.id} value={ve.id}>{ve.label}</option>)}
              </select>
            </Field>
          </div>

          <div className="asl-form-grid">
            <Field label="Weather Source">
              <select
                className="inp"
                value={form.wx_source}
                onChange={(e) => setForm((p) => ({ ...p, wx_source: e.target.value }))}
                disabled={!isAdmin || busy}
              >
                <option value="nws_metar">AviationWeather.gov METAR (ICAO Airport)</option>
                <option value="open_meteo">Open-Meteo (Latitude / Longitude)</option>
                <option value="wttr">wttr.in (City Name or ZIP Code)</option>
                <option value="custom_url">Manual Custom URL (HTTP / HTTPS JSON or METAR)</option>
              </select>
            </Field>

            {form.wx_source === "nws_metar" && (
              <Field label="ICAO Airport Code" hint="4-letter ICAO station (e.g. KSEA, KORD, KJFK, EGLL)">
                <input
                  type="text"
                  className="inp mono"
                  maxLength={8}
                  placeholder="KSEA"
                  value={form.wx_station}
                  onChange={(e) => setForm((p) => ({ ...p, wx_station: e.target.value.toUpperCase().replace(/[^A-Z0-9]/g, "").slice(0, 8) }))}
                  disabled={!isAdmin || busy}
                />
              </Field>
            )}

            {form.wx_source === "wttr" && (
              <Field label="City or ZIP Code" hint="e.g. Seattle, 98101, Denver,CO">
                <input
                  type="text"
                  className="inp"
                  maxLength={31}
                  placeholder="Seattle"
                  value={form.wx_station}
                  onChange={(e) => setForm((p) => ({ ...p, wx_station: e.target.value.replace(/[^A-Za-z0-9 ,._+-]/g, "").slice(0, 31) }))}
                  disabled={!isAdmin || busy}
                />
              </Field>
            )}

            {form.wx_source === "open_meteo" && (
              <>
                <Field label="Latitude" hint="-90 to +90 (e.g. 47.6062)">
                  <input
                    type="number"
                    step="0.0001"
                    className="inp mono"
                    value={form.wx_lat}
                    onChange={(e) => setForm((p) => ({ ...p, wx_lat: Number(e.target.value) }))}
                    disabled={!isAdmin || busy}
                  />
                </Field>
                <Field label="Longitude" hint="-180 to +180 (e.g. -122.3321)">
                  <input
                    type="number"
                    step="0.0001"
                    className="inp mono"
                    value={form.wx_lon}
                    onChange={(e) => setForm((p) => ({ ...p, wx_lon: Number(e.target.value) }))}
                    disabled={!isAdmin || busy}
                  />
                </Field>
              </>
            )}

            <Field label="Units">
              <select
                className="inp"
                value={form.wx_metric ? "metric" : "imperial"}
                onChange={(e) => setForm((p) => ({ ...p, wx_metric: e.target.value === "metric" }))}
                disabled={!isAdmin || busy}
              >
                <option value="imperial">Imperial (°F / mph)</option>
                <option value="metric">Metric (°C / km/h)</option>
              </select>
            </Field>

            {(!form.wx_with_time_en || !form.time_announce_en) && (
              <Field label="Independent Weather Interval (min)" hint="15 to 1440 minutes">
                <input
                  type="number"
                  className="inp mono"
                  min={15}
                  max={1440}
                  value={form.wx_announce_interval_min}
                  onChange={(e) => setForm((p) => ({ ...p, wx_announce_interval_min: Number(e.target.value) }))}
                  disabled={!isAdmin || busy}
                />
              </Field>
            )}
          </div>
          {form.wx_source === "custom_url" && (
            <div className="asl-field-full" style={{ marginTop: 16, marginBottom: 0 }}>
              <Field label="Manual Weather Endpoint URL" hint="Returns JSON with temp_f/temp_c/temp, wind_mph, wind_deg, humidity, sky/cover, precip/wxString">
                <input
                  type="url"
                  className="inp mono"
                  maxLength={191}
                  placeholder="https://example.org/api/weather.json"
                  value={form.wx_custom_url}
                  onChange={(e) => setForm((p) => ({ ...p, wx_custom_url: e.target.value.replace(/[\s<>"'`\\|;]/g, "").slice(0, 191) }))}
                  disabled={!isAdmin || busy}
                />
              </Field>
            </div>
          )}
        </Card>

        {/* Card 4: Local Parrot (*55) 55553-Style Audio Feedback */}
        <Card
          title="Local Parrot (*55) Voice Feedback"
          sub="55553-style spoken audio level &amp; peak FM deviation report right after local parrot playback — toggle off for pure loopback"
          className="span-12"
          right={(canOperate || isAdmin) ? (
            <button type="button" className="btn ghost sm" disabled={busy} onClick={() => triggerTest("/api/allstar/dtmf", { digits: "*55" }, "Local Parrot (*55)")}>
              Arm Parrot (*55)
            </button>
          ) : null}
        >
          <label style={{ display: "inline-flex", alignItems: "center", gap: 8, marginBottom: 14, cursor: "pointer" }}>
            <input
              type="checkbox"
              checked={!!form.parrot_feedback_en}
              onChange={(e) => setForm((p) => ({ ...p, parrot_feedback_en: e.target.checked }))}
              disabled={!isAdmin || busy}
            />
            <b>Enable Voice Audio Report after Local Parrot Playback (uncheck for silent loopback only)</b>
          </label>
          <div className="asl-form-grid">
            <Field label="Parrot Feedback Voice Engine" hint="Completely independent from Time, Weather, and IP engines">
              <select
                className="inp"
                value={form.parrot_voice_engine}
                onChange={(e) => setForm((p) => ({ ...p, parrot_voice_engine: e.target.value }))}
                disabled={!isAdmin || busy || !form.parrot_feedback_en}
              >
                {ASL_VOICE_ENGINES.map((ve) => <option key={ve.id} value={ve.id}>{ve.label}</option>)}
              </select>
            </Field>
            <Field label="What It Evaluates" hint="Played seamlessly after your audio with no unkey/rekey gap">
              <div className="dim" style={{ fontSize: "0.8rem", lineHeight: 1.45, padding: "8px 10px", borderRadius: 8, background: "var(--inset)", border: "1px solid var(--border)" }}>
                Measures active speech RMS, clipping, and calibrated peak FM deviation: reports <b>No Audio</b>, <b>Very Low</b>, <b>Low</b>, <b>Good</b>, <b>High</b>, or <b>Too High / Clipping</b> plus peak deviation in kHz.
              </div>
            </Field>
          </div>
        </Card>

        {isAdmin && (
          <Card title="Apply &amp; Save" className="span-12">
            <div style={{ display: "flex", gap: 10, flexWrap: "wrap", alignItems: "center" }}>
              <button type="button" className="btn primary" disabled={busy} onClick={() => saveAll(false)}>
                {busy ? "Saving..." : "Save Time, Weather & Cadence Settings"}
              </button>
              <span className="dim" style={{ fontSize: "0.78rem" }}>
                Scheduled announcements wait for the RF &amp; AllStar channel to be idle and automatically honor Quiet Hours and TX Inhibit.
              </span>
            </div>
            {msg && <div style={{ marginTop: 10 }}><Pill tone="ok" dot>{msg}</Pill></div>}
            {err && <div style={{ marginTop: 10 }}><Pill tone="bad" dot>{err}</Pill></div>}
          </Card>
        )}
      </div>
    </div>
  );
}

Object.assign(window, { AllstarNodePage, AllstarRfPage, AllstarLinksPage, AllstarDtmfPage, NetworkPage, AnnouncementsPage });
