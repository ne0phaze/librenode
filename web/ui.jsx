// ============================================================================
// ui.jsx — Minimal Shared UI Primitives for LibreNode
// ============================================================================
function Card({ title, sub, right, children, className = "", style }) {
  return (
    <section className={`card ${className}`} style={style}>
      {(title || right) && (
        <header className="card-head">
          <div className="card-titles">
            {title && <h2>{title}</h2>}
            {sub && <span className="card-sub">{sub}</span>}
          </div>
          {right}
        </header>
      )}
      <div className="card-body">{children}</div>
    </section>
  );
}

function Pill({ tone = "muted", dot = false, children, title, className = "", style }) {
  const cls = tone === "muted" ? "neutral" : tone;
  return (
    <span className={`pill pill-${cls}${className ? ` ${className}` : ""}`} title={title} style={style}>
      {dot && <span className="pill-dot" />}
      {children}
    </span>
  );
}

function Field({ label, hint, children, className = "", style }) {
  return (
    <div className={`field${className ? ` ${className}` : ""}`} style={style}>
      {label && <label className="field-label">{label}</label>}
      {children}
      {hint && <span className="field-hint">{hint}</span>}
    </div>
  );
}

Object.assign(window, { Card, Pill, Field });
