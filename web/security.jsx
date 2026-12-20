// ============================================================================
// security.jsx — Login Gate, Remote Lockout, HTTPS/TLS, RBAC Users & Audit Log
// ============================================================================
const { useState: useSecS, useEffect: useSecE } = React;

function getAslAuthToken() {
  try { return localStorage.getItem("librenode_auth_token") || ""; } catch (e) { return ""; }
}
function setAslAuthToken(tok) {
  try {
    if (tok) localStorage.setItem("librenode_auth_token", tok);
    else localStorage.removeItem("librenode_auth_token");
  } catch (e) {}
}
function secHeaders(json = true) {
  const h = json ? { "Content-Type": "application/json" } : {};
  const t = getAslAuthToken();
  if (t) h.Authorization = "Bearer " + t;
  return h;
}

function RemoteLockedScreen() {
  return (
    <div style={{ minHeight: "100dvh", display: "flex", alignItems: "center", justifyContent: "center", padding: 16, background: "var(--bg)" }}>
      <div style={{ width: "100%", maxWidth: 460, background: "var(--panel)", border: "1px solid rgba(255,90,90,0.45)", borderRadius: 12, padding: 24, boxShadow: "0 12px 32px rgba(0,0,0,0.45)" }}>
        <div style={{ marginBottom: 10 }}><Pill tone="bad" dot>Remote Access Locked</Pill></div>
        <h2 style={{ margin: "0 0 8px", fontSize: "1.05rem" }}>Password Setup Required on LAN</h2>
        <p className="dim" style={{ margin: "0 0 12px", fontSize: "0.86rem", lineHeight: 1.5 }}>
          Password protection is not yet enabled on this LibreNode device. Remote access (WAN, reverse proxy, or tunnel) is automatically blocked on fresh installs.
        </p>
        <p className="dim" style={{ margin: "0 0 16px", fontSize: "0.84rem", lineHeight: 1.5 }}>
          Connect from your <b>local network (LAN)</b>, open <b>Security &amp; Logs</b>, enable password protection, and then reload this page.
        </p>
        <button type="button" className="btn primary" onClick={() => location.reload()}>Reload</button>
      </div>
    </div>
  );
}

function LoginGate({ allowRegister = true, onLoggedIn }) {
  const [tab, setTab] = useSecS("signin");
  const [user, setUser] = useSecS("");
  const [pass, setPass] = useSecS("");
  const [rem, setRem] = useSecS(true);
  const [regUser, setRegUser] = useSecS("");
  const [regCall, setRegCall] = useSecS("");
  const [regNote, setRegNote] = useSecS("");
  const [regPw, setRegPw] = useSecS("");
  const [regPw2, setRegPw2] = useSecS("");
  const [busy, setBusy] = useSecS(false);
  const [err, setErr] = useSecS("");
  const [okMsg, setOkMsg] = useSecS("");

  const submitLogin = async (e) => {
    e.preventDefault();
    setBusy(true); setErr(""); setOkMsg("");
    try {
      const r = await fetch("/api/auth/login", {
        method: "POST",
        credentials: "same-origin",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ username: user.trim(), password: pass, remember: rem }),
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setErr(j.error || "Invalid username or password");
      } else {
        setAslAuthToken(j.token || "");
        onLoggedIn();
      }
    } catch (ex) {
      setErr("Could not reach LibreNode authentication service.");
    } finally {
      setBusy(false);
    }
  };

  const submitReg = async (e) => {
    e.preventDefault();
    setErr(""); setOkMsg("");
    if (regPw !== regPw2) { setErr("Passwords do not match"); return; }
    setBusy(true);
    try {
      const r = await fetch("/api/auth/register", {
        method: "POST",
        credentials: "same-origin",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({
          username: regUser.trim(),
          callsign: regCall.trim(),
          note: regNote.trim(),
          password: regPw,
        }),
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setErr(j.error || "Registration request failed");
      } else {
        setOkMsg(j.message || "Access request submitted — awaiting administrator approval.");
        setRegUser(""); setRegCall(""); setRegNote(""); setRegPw(""); setRegPw2("");
      }
    } catch (ex) {
      setErr("Registration request failed — check network connection.");
    } finally {
      setBusy(false);
    }
  };

  return (
    <div style={{ minHeight: "100dvh", display: "flex", alignItems: "center", justifyContent: "center", padding: 16, background: "var(--bg)" }}>
      <div style={{ width: "100%", maxWidth: 400, background: "var(--panel)", border: "1px solid var(--border)", borderRadius: 12, padding: 24, boxShadow: "0 12px 32px rgba(0,0,0,0.45)" }}>
        <div style={{ display: "flex", alignItems: "center", gap: 10, marginBottom: 14 }}>
          <div className="brand-mark"><Icon name="headphone" size={20} /></div>
          <div>
            <div style={{ fontWeight: 700, fontSize: "1.05rem" }}>LibreNode</div>
            <div className="mono dim" style={{ fontSize: "0.78rem" }}>Sign in to continue</div>
          </div>
        </div>
        {allowRegister && (
          <div style={{ display: "flex", gap: 6, marginBottom: 14 }}>
            <button type="button" className={`btn ${tab === "signin" ? "primary" : "ghost"}`} style={{ flex: 1, justifyContent: "center" }} onClick={() => { setTab("signin"); setErr(""); setOkMsg(""); }}>Sign In</button>
            <button type="button" className={`btn ${tab === "register" ? "primary" : "ghost"}`} style={{ flex: 1, justifyContent: "center" }} onClick={() => { setTab("register"); setErr(""); setOkMsg(""); }}>Request Account</button>
          </div>
        )}
        {tab === "signin" ? (
          <form onSubmit={submitLogin} style={{ display: "flex", flexDirection: "column", gap: 12 }}>
            <Field label="Username">
              <input type="text" className="inp" maxLength={24} value={user} onChange={(e) => setUser(e.target.value.replace(/[^A-Za-z0-9_.-]/g, ""))} placeholder="Enter username" autoComplete="username" required />
            </Field>
            <Field label="Password">
              <input type="password" className="inp" maxLength={128} value={pass} onChange={(e) => setPass(e.target.value)} placeholder="••••••••" autoComplete="current-password" required />
            </Field>
            <label style={{ display: "flex", alignItems: "center", gap: 8, fontSize: "0.82rem", color: "var(--dim)", cursor: "pointer" }}>
              <input type="checkbox" checked={rem} onChange={(e) => setRem(e.target.checked)} />
              <span>Remember this browser (7 days)</span>
            </label>
            <button type="submit" className="btn primary" disabled={busy} style={{ width: "100%", justifyContent: "center", padding: "10px 14px" }}>
              {busy ? "Signing in..." : "Sign In"}
            </button>
          </form>
        ) : (
          <form onSubmit={submitReg} style={{ display: "flex", flexDirection: "column", gap: 10 }}>
            <Field label="Username (3–24 chars)">
              <input type="text" className="inp" maxLength={24} value={regUser} onChange={(e) => setRegUser(e.target.value.replace(/[^A-Za-z0-9_.-]/g, ""))} placeholder="e.g. n0call" autoComplete="username" required />
            </Field>
            <Field label="Callsign (required)">
              <input type="text" className="inp mono" maxLength={12} value={regCall} onChange={(e) => setRegCall(e.target.value.toUpperCase().replace(/[^A-Z0-9/-]/g, ""))} placeholder="e.g. N0CALL" required />
            </Field>
            <Field label="Operator Name / Note">
              <input type="text" className="inp" maxLength={64} value={regNote} onChange={(e) => setRegNote(e.target.value.replace(/[<>"'`\\$|;]/g, ""))} placeholder="Name or club" />
            </Field>
            <Field label="Password" hint="8+ chars with uppercase, lowercase, and a number">
              <input type="password" className="inp" maxLength={128} value={regPw} onChange={(e) => setRegPw(e.target.value)} autoComplete="new-password" required />
            </Field>
            <Field label="Confirm Password">
              <input type="password" className="inp" maxLength={128} value={regPw2} onChange={(e) => setRegPw2(e.target.value)} autoComplete="new-password" required />
            </Field>
            <button type="submit" className="btn primary" disabled={busy} style={{ width: "100%", justifyContent: "center" }}>
              {busy ? "Submitting..." : "Submit Access Request"}
            </button>
          </form>
        )}
        {err && <div style={{ marginTop: 12 }}><Pill tone="bad" dot>{err}</Pill></div>}
        {okMsg && <div style={{ marginTop: 12 }}><Pill tone="ok" dot>{okMsg}</Pill></div>}
      </div>
    </div>
  );
}

function SecurityPage({ auth, isAdmin, onAuthChanged }) {
  const [curPw, setCurPw] = useSecS("");
  const [newUser, setNewUser] = useSecS(auth.username || "admin");
  const [newPw, setNewPw] = useSecS("");
  const [confPw, setConfPw] = useSecS("");
  const [users, setUsers] = useSecS([]);
  const [allowReg, setAllowReg] = useSecS(!!auth.allowRegister);
  const [approveRoles, setApproveRoles] = useSecS({});
  const [httpsCfg, setHttpsCfg] = useSecS({ cert_present: !!auth.httpsCert, force_https: !!auth.forceHttps, https_port: auth.httpsPort || 443, is_https: !!auth.isHttps });
  const [ntpCfg, setNtpCfg] = useSecS({ synced: false, stratum: 0, ref_source: "", utc_time: "", servers: ["pool.ntp.org"] });
  const [ntpText, setNtpText] = useSecS("pool.ntp.org");
  const [showCustomCert, setShowCustomCert] = useSecS(false);
  const [certPem, setCertPem] = useSecS("");
  const [keyPem, setKeyPem] = useSecS("");
  const [logs, setLogs] = useSecS([]);
  const [logFilter, setLogFilter] = useSecS("");
  const [busy, setBusy] = useSecS(false);
  const [msg, setMsg] = useSecS("");
  const [err, setErr] = useSecS("");

  const loadAdminData = () => {
    if (!isAdmin) return;
    fetch("/api/auth/users", { cache: "no-store", credentials: "same-origin", headers: secHeaders(false) })
      .then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (j && j.ok) { setUsers(j.users || []); setAllowReg(!!j.allow_register); } })
      .catch(() => {});
    fetch("/api/admin/https", { cache: "no-store", credentials: "same-origin", headers: secHeaders(false) })
      .then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (j && j.ok) setHttpsCfg(j); })
      .catch(() => {});
    fetch("/api/admin/ntp", { cache: "no-store", credentials: "same-origin", headers: secHeaders(false) })
      .then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (j && j.ok) { setNtpCfg(j); setNtpText((j.servers || ["pool.ntp.org"]).join("\n")); } })
      .catch(() => {});
    fetch("/api/admin/access_log", { cache: "no-store", credentials: "same-origin", headers: secHeaders(false) })
      .then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (j && j.ok) setLogs(j.entries || []); })
      .catch(() => {});
  };

  useSecE(() => { loadAdminData(); }, [isAdmin]);

  const saveAuthCfg = async (wantEnabled) => {
    setErr(""); setMsg("");
    if (newPw && newPw !== confPw) { setErr("New passwords do not match"); return; }
    setBusy(true);
    try {
      const r = await fetch("/api/auth/config", {
        method: "POST", credentials: "same-origin", headers: secHeaders(true),
        body: JSON.stringify({ enabled: wantEnabled, username: newUser.trim() || "admin", current_password: curPw, new_password: newPw }),
      });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.ok) {
        setErr(j.error || `HTTP ${r.status}`);
      } else {
        if (j.token) setAslAuthToken(j.token);
        setCurPw(""); setNewPw(""); setConfPw("");
        setMsg(wantEnabled ? "Password protection enabled and saved." : "Password protection disabled (LAN only).");
        if (onAuthChanged) onAuthChanged();
        loadAdminData();
      }
    } catch (e) { setErr("Request failed"); }
    finally { setBusy(false); }
  };

  const toggleRegister = async (nextVal) => {
    setBusy(true); setErr(""); setMsg("");
    try {
      const r = await fetch("/api/auth/register_toggle", {
        method: "POST", credentials: "same-origin", headers: secHeaders(true),
        body: JSON.stringify({ allow_register: nextVal }),
      });
      const j = await r.json().catch(() => ({}));
      if (r.ok && j.ok) { setAllowReg(!!j.allow_register); setMsg(nextVal ? "Account requests enabled." : "Account requests disabled."); loadAdminData(); }
      else setErr(j.error || "Failed to update setting");
    } catch (e) { setErr("Request failed"); }
    finally { setBusy(false); }
  };

  const reviewUser = async (username, action, role) => {
    setBusy(true); setErr(""); setMsg("");
    try {
      const r = await fetch("/api/auth/users/review", {
        method: "POST", credentials: "same-origin", headers: secHeaders(true),
        body: JSON.stringify({ username, action, role }),
      });
      const j = await r.json().catch(() => ({}));
      if (r.ok && j.ok) { setMsg(`Updated user ${username} (${action}).`); if (onAuthChanged) onAuthChanged(); loadAdminData(); }
      else setErr(j.error || "User update failed");
    } catch (e) { setErr("Request failed"); }
    finally { setBusy(false); }
  };

  const updateHttps = async (payload, okText) => {
    setBusy(true); setErr(""); setMsg("");
    try {
      const r = await fetch("/api/admin/https", {
        method: "POST", credentials: "same-origin", headers: secHeaders(true),
        body: JSON.stringify(payload),
      });
      const j = await r.json().catch(() => ({}));
      if (r.ok && j.ok) {
        setHttpsCfg((prev) => ({ ...prev, ...j }));
        setCertPem(""); setKeyPem(""); setShowCustomCert(false);
        setMsg(okText || "HTTPS settings saved.");
        loadAdminData();
      } else setErr(j.error || "HTTPS update failed");
    } catch (e) { setErr("Request failed"); }
    finally { setBusy(false); }
  };

  const updateNtp = async (payload, okText) => {
    setBusy(true); setErr(""); setMsg("");
    try {
      const r = await fetch("/api/admin/ntp", {
        method: "POST", credentials: "same-origin", headers: secHeaders(true),
        body: JSON.stringify(payload),
      });
      const j = await r.json().catch(() => ({}));
      if (r.ok && j.ok) {
        if (j.servers) setNtpText(j.servers.join("\n"));
        setMsg(okText || "NTP servers saved and applied.");
        setTimeout(() => loadAdminData(), 1500);
      } else setErr(j.error || "NTP update failed");
    } catch (e) { setErr("Request failed"); }
    finally { setBusy(false); }
  };

  const clearLog = async () => {
    setBusy(true); setErr(""); setMsg("");
    try {
      const r = await fetch("/api/admin/access_log/clear", { method: "POST", credentials: "same-origin", headers: secHeaders(true), body: "{}" });
      if (r.ok) { setMsg("Audit log cleared."); loadAdminData(); }
    } catch (e) { setErr("Failed to clear log"); }
    finally { setBusy(false); }
  };

  if (!isAdmin) {
    return (
      <div className="page">
        <Card title="Security &amp; Access Control" className="span-12">
          <p className="dim" style={{ margin: 0 }}>
            Signed in as <b>{auth.username || "viewer"}</b> (<span className="mono">{auth.role}</span>). Administrator privileges are required to modify HTTPS, user accounts, or view audit logs.
          </p>
        </Card>
      </div>
    );
  }

  const pendingUsers = users.filter((u) => u.status === "pending");
  const managedUsers = users.filter((u) => u.status !== "pending");
  const filteredLogs = logFilter.trim()
    ? logs.filter((e) => JSON.stringify(e).toLowerCase().includes(logFilter.trim().toLowerCase()))
    : logs;

  return (
    <div className="page">
      <div className="grid">
        {msg && <div className="span-12"><Pill tone="ok" dot>{msg}</Pill></div>}
        {err && <div className="span-12"><Pill tone="bad" dot>{err}</Pill></div>}

        {/* HTTPS / TLS Options */}
        <Card
          title="HTTPS / TLS Security"
          sub="Auto-provisioned self-signed TLS (port 443 / 8489) or custom PEM certificate"
          className="span-6"
          right={<Pill tone={httpsCfg.cert_present ? "ok" : "warn"} dot>{httpsCfg.cert_present ? "TLS CERT READY" : "NO CERT"}</Pill>}
        >
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 14 }}>
            <Pill tone={location.protocol === "https:" || httpsCfg.is_https ? "ok" : "muted"} dot>
              Session: {location.protocol === "https:" || httpsCfg.is_https ? "HTTPS Encrypted" : "Plain HTTP"}
            </Pill>
            <Pill tone={httpsCfg.force_https ? "ok" : "muted"} dot>
              Force HTTPS: {httpsCfg.force_https ? "ON" : "OFF"}
            </Pill>
          </div>
          <div style={{ display: "grid", gap: 10, marginBottom: 14 }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer" }}>
              <input
                type="checkbox"
                checked={!!httpsCfg.force_https}
                disabled={busy || !httpsCfg.cert_present}
                onChange={(e) => updateHttps({ force_https: e.target.checked, https_port: httpsCfg.https_port || 443 }, e.target.checked ? "Force HTTPS redirect enabled." : "Force HTTPS redirect disabled.")}
              />
              <span><b>Force HTTPS Redirect</b> <span className="dim">(redirect plain HTTP requests to https://)</span></span>
            </label>
          </div>
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap" }}>
            <button type="button" className="btn ghost sm" disabled={busy} onClick={() => updateHttps({ regen_cert: true, common_name: location.hostname }, "Regenerated self-signed TLS certificate & reloaded HTTPS.")}>
              Regenerate Self-Signed Cert
            </button>
            {httpsCfg.cert_present && (
              <a className="btn ghost sm" href="/api/admin/https/cert" style={{ textDecoration: "none" }}>Download Cert (.crt)</a>
            )}
            <button type="button" className="btn ghost sm" onClick={() => setShowCustomCert((v) => !v)}>
              {showCustomCert ? "Hide Custom PEM" : "Upload Custom PEM"}
            </button>
          </div>
          {showCustomCert && (
            <div style={{ display: "grid", gap: 10, marginTop: 14, paddingTop: 12, borderTop: "1px solid var(--border)" }}>
              <Field label="Certificate PEM (-----BEGIN CERTIFICATE-----)">
                <textarea className="inp mono" rows={4} maxLength={16000} value={certPem} onChange={(e) => setCertPem(e.target.value)} placeholder="-----BEGIN CERTIFICATE-----" />
              </Field>
              <Field label="Private Key PEM (-----BEGIN PRIVATE KEY-----)">
                <textarea className="inp mono" rows={4} maxLength={16000} value={keyPem} onChange={(e) => setKeyPem(e.target.value)} placeholder="-----BEGIN PRIVATE KEY-----" />
              </Field>
              <button type="button" className="btn primary sm" disabled={busy || !certPem.trim() || !keyPem.trim()} onClick={() => updateHttps({ cert_pem: certPem, key_pem: keyPem }, "Installed custom PEM certificate & reloaded HTTPS.")}>
                Install Custom Certificate
              </button>
            </div>
          )}
        </Card>

        {/* Login & Password Protection */}
        <Card
          title="Login &amp; Password Protection"
          sub="10,000-iter salted SHA-256, brute-force rate limiting, CSRF protection &amp; remote lockout"
          className="span-6"
          right={<Pill tone={auth.enabled ? "ok" : "warn"} dot>{auth.enabled ? "LOGIN ENABLED" : "OPEN LAN ONLY"}</Pill>}
        >
          <div className="form-grid" style={{ marginBottom: 12 }}>
            <Field label="Admin Username">
              <input type="text" className="inp" maxLength={24} value={newUser} onChange={(e) => setNewUser(e.target.value.replace(/[^A-Za-z0-9_.-]/g, ""))} />
            </Field>
            {auth.enabled && (
              <Field label="Current Admin Password">
                <input type="password" className="inp" maxLength={128} value={curPw} onChange={(e) => setCurPw(e.target.value)} autoComplete="current-password" />
              </Field>
            )}
            <Field label="New Admin Password" hint="8+ chars, upper + lower + digit">
              <input type="password" className="inp" maxLength={128} value={newPw} onChange={(e) => setNewPw(e.target.value)} autoComplete="new-password" />
            </Field>
            <Field label="Confirm Password">
              <input type="password" className="inp" maxLength={128} value={confPw} onChange={(e) => setConfPw(e.target.value)} autoComplete="new-password" />
            </Field>
          </div>
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", alignItems: "center" }}>
            <button type="button" className="btn primary" disabled={busy} onClick={() => saveAuthCfg(true)}>
              {auth.enabled ? "Update Admin Password" : "Enable Login Protection"}
            </button>
            {auth.enabled && !auth.viaRemote && (
              <button type="button" className="btn ghost" disabled={busy} onClick={() => saveAuthCfg(false)}>Disable Login (LAN Only)</button>
            )}
          </div>
          <div style={{ marginTop: 12, paddingTop: 10, borderTop: "1px solid var(--border)" }}>
            <label style={{ display: "inline-flex", alignItems: "center", gap: 8, cursor: "pointer", fontSize: "0.84rem" }}>
              <input type="checkbox" checked={allowReg} disabled={busy} onChange={(e) => toggleRegister(e.target.checked)} />
              Allow new operators to submit account requests (requires admin approval)
            </label>
          </div>
        </Card>

        {/* System Time & NTP Servers */}
        <Card
          title="System Time &amp; NTP Servers"
          sub="Keeps audit logs, HTTPS certificates, and session expiry accurate (DHCP DNS + Quad9/Cloudflare fallback)"
          className="span-12"
          right={<Pill tone={ntpCfg.synced ? "ok" : "warn"} dot>{ntpCfg.synced ? `SYNCED (STRATUM ${ntpCfg.stratum})` : "SYNCING"}</Pill>}
        >
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginBottom: 12 }}>
            <Pill tone="muted" dot>UTC: {ntpCfg.utc_time || "—"}</Pill>
            {ntpCfg.ref_source && <Pill tone="ok" dot>Source: {ntpCfg.ref_source}</Pill>}
          </div>
          <Field label="NTP Server IPs or Hostnames (one per line or comma-separated, max 8)" hint="Supports pool hostnames (e.g. pool.ntp.org), public NTP servers, or local LAN NTP IPs">
            <textarea
              className="inp mono"
              rows={3}
              maxLength={1200}
              value={ntpText}
              onChange={(e) => setNtpText(e.target.value.replace(/[^A-Za-z0-9.:,\s-]/g, ""))}
              placeholder={"pool.ntp.org\ntime.cloudflare.com"}
              disabled={busy}
            />
          </Field>
          <div style={{ display: "flex", gap: 8, flexWrap: "wrap", marginTop: 10 }}>
            <button type="button" className="btn primary sm" disabled={busy} onClick={() => updateNtp({ servers: ntpText }, "NTP servers saved and chrony reloaded.")}>
              Save &amp; Apply NTP
            </button>
            <button type="button" className="btn ghost sm" disabled={busy} onClick={() => updateNtp({ sync_now: true }, "Triggered immediate NTP clock sync.")}>
              Sync Now
            </button>
            <button type="button" className="btn ghost sm" disabled={busy} onClick={() => updateNtp({ servers: "pool.ntp.org" }, "Reset NTP server to pool.ntp.org.")}>
              Reset to pool.ntp.org
            </button>
          </div>
        </Card>

        {/* Pending & Active Users (RBAC) */}
        <Card title="User Accounts &amp; Role-Based Access (RBAC)" sub="viewer (read-only), operator (links/DTMF/TX), admin (full RF &amp; security)" className="span-12">
          {pendingUsers.length > 0 && (
            <div style={{ marginBottom: 14 }}>
              <div style={{ fontWeight: 600, fontSize: "0.85rem", marginBottom: 8 }}>Pending Access Requests ({pendingUsers.length})</div>
              <div className="asl-table-wrap">
                <table className="tbl">
                  <thead>
                    <tr><th>User</th><th>Callsign</th><th>Note</th><th>Grant Role</th><th>Action</th></tr>
                  </thead>
                  <tbody>
                    {pendingUsers.map((u) => {
                      const selRole = approveRoles[u.username] || "operator";
                      return (
                        <tr key={u.username}>
                          <td className="mono"><b>{u.username}</b></td>
                          <td className="mono">{u.callsign || "—"}</td>
                          <td className="dim">{u.note || "—"}</td>
                          <td>
                            <select className="inp" style={{ width: "auto", padding: "4px 8px" }} value={selRole} onChange={(e) => setApproveRoles((p) => ({ ...p, [u.username]: e.target.value }))}>
                              <option value="viewer">viewer</option>
                              <option value="operator">operator</option>
                              <option value="admin">admin</option>
                            </select>
                          </td>
                          <td style={{ whiteSpace: "nowrap" }}>
                            <button type="button" className="btn primary sm" style={{ marginRight: 6 }} disabled={busy} onClick={() => reviewUser(u.username, "approve", selRole)}>Approve</button>
                            <button type="button" className="btn ghost sm" disabled={busy} onClick={() => reviewUser(u.username, "deny", "viewer")}>Deny</button>
                          </td>
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              </div>
            </div>
          )}
          <div className="asl-table-wrap">
            <table className="tbl">
              <thead>
                <tr><th>User</th><th>Callsign</th><th>Role</th><th>Status</th><th>Note</th><th></th></tr>
              </thead>
              <tbody>
                {managedUsers.length === 0 ? (
                  <tr><td colSpan={6} className="dim">No accounts configured yet — enable Login Protection above to create the primary admin account.</td></tr>
                ) : managedUsers.map((u) => (
                  <tr key={u.username}>
                    <td className="mono"><b>{u.username}</b></td>
                    <td className="mono">{u.callsign || "—"}</td>
                    <td>
                      <select className="inp" style={{ width: "auto", padding: "4px 8px" }} value={u.role} disabled={busy} onChange={(e) => reviewUser(u.username, "role", e.target.value)}>
                        <option value="viewer">viewer</option>
                        <option value="operator">operator</option>
                        <option value="admin">admin</option>
                      </select>
                    </td>
                    <td><Pill tone={u.status === "active" ? "ok" : "warn"} dot>{u.status}</Pill></td>
                    <td className="dim">{u.note || "—"}</td>
                    <td style={{ textAlign: "right", whiteSpace: "nowrap" }}>
                      {u.status === "active" ? (
                        <button type="button" className="btn ghost sm" style={{ marginRight: 6 }} disabled={busy} onClick={() => reviewUser(u.username, "disable", u.role)}>Disable</button>
                      ) : (
                        <button type="button" className="btn ghost sm" style={{ marginRight: 6 }} disabled={busy} onClick={() => reviewUser(u.username, "enable", u.role)}>Enable</button>
                      )}
                      <button type="button" className="btn ghost sm" disabled={busy} onClick={() => reviewUser(u.username, "delete", u.role)}>Delete</button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </Card>

        {/* Security & Operator Audit Log */}
        <Card
          title="Security &amp; Operator Audit Log"
          sub="Persistent ring-capped log (/boot/librenode/access.log, mode 0600) — logins, rate limits, RF/link/DTMF &amp; TLS events"
          className="span-12"
          right={
            <div style={{ display: "flex", gap: 6, flexWrap: "wrap" }}>
              <button type="button" className="btn ghost sm" onClick={loadAdminData}>Refresh</button>
              <button type="button" className="btn ghost sm" disabled={busy} onClick={clearLog}>Clear Log</button>
            </div>
          }
        >
          <div style={{ marginBottom: 10 }}>
            <input type="text" className="inp" maxLength={64} placeholder="Filter events (e.g. LOGIN, LINK, DTMF, HTTPS, RF_CONFIG, RATE_LIMITED)..." value={logFilter} onChange={(e) => setLogFilter(e.target.value.replace(/[<>"'`\\]/g, ""))} />
          </div>
          <div className="asl-table-wrap" style={{ maxHeight: 340, overflowY: "auto" }}>
            <table className="tbl">
              <thead>
                <tr><th>Time (UTC)</th><th>IP</th><th>User</th><th>Event</th><th>Detail</th></tr>
              </thead>
              <tbody>
                {filteredLogs.length === 0 ? (
                  <tr><td colSpan={5} className="dim">No security or operator events recorded yet.</td></tr>
                ) : filteredLogs.map((ev, i) => {
                  const tone = /FAIL|BLOCKED|LOCKED|RATE_LIMIT/.test(ev.event || "") ? "bad"
                    : /OK|HTTPS|CONFIG|APPROVE/.test(ev.event || "") ? "ok" : "muted";
                  const ts = ev.ts ? new Date(ev.ts * 1000).toISOString().replace("T", " ").slice(0, 19) : "—";
                  return (
                    <tr key={i}>
                      <td className="mono dim" style={{ whiteSpace: "nowrap" }}>{ts}</td>
                      <td className="mono">{ev.ip || "—"}</td>
                      <td className="mono">{ev.user || "lan-admin"}</td>
                      <td><Pill tone={tone}>{ev.event || "EVENT"}</Pill></td>
                      <td>{ev.detail || "—"}</td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        </Card>
      </div>
    </div>
  );
}

Object.assign(window, { getAslAuthToken, setAslAuthToken, secHeaders, RemoteLockedScreen, LoginGate, SecurityPage });
