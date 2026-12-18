// ============================================================================
// app.jsx — SDR-AllStar Standalone Application Shell
// ============================================================================
const { useState: useA, useEffect: useAE } = React;

const NAV_SECTIONS = [
  {
    group: "AllStar Hotspot",
    items: [
      ["allstar_node",  "AllStar Node",       "headphone"],
      ["allstar_rf",    "RF & Audio",         "rf"],
      ["allstar_links", "AllStar & EchoLink", "network"],
      ["allstar_dtmf",  "DTMF Controls",      "sliders"],
    ],
  },
  {
    group: "Reference",
    items: [
      ["guide", "Quick Guide", "book"],
    ],
  },
];

const ROUTE_TITLES = {
  allstar_node:  "AllStar Node",
  allstar_rf:    "RF & Audio",
  allstar_links: "AllStar & EchoLink",
  allstar_dtmf:  "DTMF Controls",
  guide:         "Quick Guide",
};

function QuickGuidePage() {
  return (
    <div className="page">
      <div className="grid">
        <Card title="SDR-AllStar Quick Guide" sub="Standalone FPGA AllStarLink & EchoLink RF Hotspot for Zynq-7020 / AD936x SDRs" className="span-12">
          <div style={{ display: "grid", gap: 16, fontSize: "0.88rem", lineHeight: 1.6 }}>
            <div>
              <h3 style={{ margin: "0 0 6px", fontSize: "0.98rem" }}>Supported Hardware</h3>
              <p className="dim" style={{ margin: 0 }}>
                Designed for Zynq-7020 + AD9361/AD9363 SDR boards including LibreSDR, PlutoSky R2, and compatible
                Zynq-7020 transceivers. All FM modulation/demodulation, Low-IF (±192 kHz) mixing, CTCSS/DCS, 8-tone
                Goertzel DTMF decoding, courtesy beep, and Morse CW ID run directly in FPGA hardware — no Raspberry Pi,
                USB soundcard, or Asterisk installation required.
              </p>
            </div>
            <div>
              <h3 style={{ margin: "0 0 6px", fontSize: "0.98rem" }}>Audio Codecs (Quality Priority Order)</h3>
              <p className="dim mono" style={{ margin: 0, fontSize: "0.82rem" }}>
                SLIN (128 kbps) → ULAW (64 kbps) → ALAW (64 kbps) → G.726 (32 kbps) → G.726-AAL2 (32 kbps) → ADPCM (32 kbps) → GSM (13 kbps)
              </p>
              <p className="dim" style={{ margin: "6px 0 0" }}>
                Both outbound and inbound IAX2 links automatically negotiate the highest-quality shared codec. Live
                codec badges and connection/codec alert banners appear on the main AllStar Node dashboard.
              </p>
            </div>
            <div>
              <h3 style={{ margin: "0 0 6px", fontSize: "0.98rem" }}>Built-In RF DTMF Commands</h3>
              <div className="asl-table-wrap">
                <table className="tbl">
                  <thead>
                    <tr><th>DTMF</th><th>Action</th></tr>
                  </thead>
                  <tbody>
                    <tr><td className="mono"><b>*3&lt;node&gt;</b></td><td>Connect AllStar node (transceive)</td></tr>
                    <tr><td className="mono"><b>*2&lt;node&gt;</b></td><td>Monitor AllStar node (RX only)</td></tr>
                    <tr><td className="mono"><b>*1&lt;node&gt;</b></td><td>Disconnect specific node</td></tr>
                    <tr><td className="mono"><b>*73</b></td><td>Disconnect all active links</td></tr>
                    <tr><td className="mono"><b>*33&lt;6-digit&gt;</b></td><td>Connect EchoLink node</td></tr>
                    <tr><td className="mono"><b>*55</b></td><td>Arm local RF audio parrot (record &amp; play back)</td></tr>
                    <tr><td className="mono"><b>*80</b></td><td>Transmit hardware Morse CW station ID</td></tr>
                  </tbody>
                </table>
              </div>
            </div>
            <div>
              <h3 style={{ margin: "0 0 6px", fontSize: "0.98rem" }}>RF &amp; Bench Tips</h3>
              <ul className="dim" style={{ margin: "4px 0 0", paddingLeft: 20 }}>
                <li>Always connect a band-appropriate low-pass / bandpass filter and dummy load or antenna before transmitting.</li>
                <li>2m (144–148 MHz) and 1.25m (222–225 MHz) exhibit the lowest clock phase noise on AD936x boards; use a clean linear/low-noise 5V supply.</li>
                <li>Enable RX CTCSS (PL) gating to prevent local RF interference from keying the node, and leave TX PL off unless your handheld requires tone squelch.</li>
                <li>For inbound links from remote AllStar nodes, forward your configured IAX2 UDP port (default 4569) on your router and toggle <b>Inbound: ON</b>.</li>
              </ul>
            </div>
          </div>
        </Card>
      </div>
    </div>
  );
}

function Sidebar({ route, setRoute, collapsed, mobileOpen, onCloseMobile }) {
  const pickRoute = (r) => {
    setRoute(r);
    if (onCloseMobile) onCloseMobile();
  };
  return (
    <>
      {mobileOpen && <div className="sb-backdrop" onClick={onCloseMobile} />}
      <aside className={`sidebar ${collapsed ? "collapsed" : ""} ${mobileOpen ? "mobile-open" : ""}`}>
        <div className="brand-row">
          <a className="brand" href="https://github.com/ne0phaze/sdr-allstar" target="_blank" rel="noopener noreferrer">
            <div className="brand-mark"><Icon name="headphone" size={20} /></div>
            {(!collapsed || mobileOpen) && <div className="brand-text">SDR-AllStar<span>FPGA RF Hotspot</span></div>}
          </a>
          {mobileOpen && (
            <button type="button" className="icon-btn sb-mobile-close" onClick={onCloseMobile} aria-label="Close navigation">
              <span style={{ fontSize: 20, lineHeight: 1 }}>×</span>
            </button>
          )}
        </div>
        <nav className="nav">
          {NAV_SECTIONS.map((sec, i) => (
            <div key={i} className="nav-sec">
              {sec.group && (!collapsed || mobileOpen) && <div className="nav-group">{sec.group}</div>}
              {sec.items.map(([key, label, icon]) => (
                <button
                  key={key}
                  className={`nav-item ${route === key ? "active" : ""}`}
                  onClick={() => pickRoute(key)}
                  title={label}
                >
                  <Icon name={icon} size={20} />
                  {(!collapsed || mobileOpen) && <span>{label}</span>}
                  {route === key && <i className="nav-bar" />}
                </button>
              ))}
            </div>
          ))}
        </nav>
      </aside>
    </>
  );
}

function Topbar({ onMenu, route }) {
  return (
    <header className="topbar">
      <button className="icon-btn" onClick={onMenu} aria-label="Toggle menu"><Icon name="menu" size={20} /></button>
      <div className="crumb">
        <span className="dim crumb-root">SDR-AllStar</span>
        <span className="sep crumb-root">/</span>
        <b>{ROUTE_TITLES[route] || "AllStar Node"}</b>
      </div>
      <div className="topbar-title">
        SDR-AllStar
        <span className="topbar-sub">Zynq-7020 / AD936x FPGA AllStar &amp; EchoLink Node</span>
      </div>
      <div className="top-actions">
        <span className="mqtt-chip up mode-chip" style={{ borderColor: "#38bdf8", color: "#38bdf8", background: "rgba(56,189,248,0.12)" }}>
          <i style={{ background: "#38bdf8" }} />
          <span className="chip-full">ALLSTAR FPGA</span>
          <span className="chip-short">ALLSTAR</span>
        </span>
      </div>
    </header>
  );
}

function App() {
  const [route, setRoute] = useA(() => {
    const h = location.hash.replace("#", "");
    return ROUTE_TITLES[h] ? h : "allstar_node";
  });
  const [collapsed, setCollapsed] = useA(false);
  const [mobileNavOpen, setMobileNavOpen] = useA(false);
  const [isMobile, setIsMobile] = useA(() => (typeof window !== "undefined" ? window.innerWidth <= 820 : false));

  useAE(() => {
    location.hash = route;
  }, [route]);

  useAE(() => {
    const mq = window.matchMedia("(max-width: 820px)");
    const sync = () => {
      setIsMobile(mq.matches);
      if (!mq.matches) setMobileNavOpen(false);
    };
    sync();
    if (mq.addEventListener) mq.addEventListener("change", sync);
    else mq.addListener(sync);
    const onKey = (e) => { if (e.key === "Escape") setMobileNavOpen(false); };
    window.addEventListener("keydown", onKey);
    return () => {
      if (mq.removeEventListener) mq.removeEventListener("change", sync);
      else mq.removeListener(sync);
      window.removeEventListener("keydown", onKey);
    };
  }, []);

  const renderPage = () => {
    switch (route) {
      case "allstar_rf":    return <AllstarRfPage isAdmin={true} />;
      case "allstar_links": return <AllstarLinksPage isAdmin={true} />;
      case "allstar_dtmf":  return <AllstarDtmfPage isAdmin={true} />;
      case "guide":         return <QuickGuidePage />;
      default:              return <AllstarNodePage isAdmin={true} canOperate={true} />;
    }
  };

  return (
    <div className="app" data-density="regular">
      <Sidebar
        route={route}
        setRoute={setRoute}
        collapsed={isMobile ? false : collapsed}
        mobileOpen={isMobile && mobileNavOpen}
        onCloseMobile={() => setMobileNavOpen(false)}
      />
      <div className="main">
        <Topbar
          onMenu={() => (isMobile ? setMobileNavOpen((o) => !o) : setCollapsed((c) => !c))}
          route={route}
        />
        <div className="scroll" key={route}>{renderPage()}</div>
      </div>
    </div>
  );
}

ReactDOM.createRoot(document.getElementById("root")).render(<App />);
