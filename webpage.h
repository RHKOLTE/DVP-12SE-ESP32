#pragma once
/*
  webpage.h
  ---------
  The main control-panel page, served at GET /. Same layout/behavior as
  dvp_modbus_ui.py: connection bar, X/Y read-only indicator panels,
  M writable checkboxes, D writable registers, poll-status line, and a
  notify banner for the PLC -> app D216 handshake.

  Every data call the page makes is device-key-gated on the ESP32 side
  (see checkDeviceKey() in web_server.h). The page keeps the key in the
  browser's localStorage, prompts for it the first time (or after a
  rejection), and attaches it as an "X-Device-Key" header on every call.
*/

const char MAIN_PAGE_HTML[] PROGMEM = R"HTMLPAGE(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>DVP-12SE Modbus TCP Panel</title>
<style>
  :root {
    --ok: #4caf50; --off: #cccccc; --err: #ff9800; --na: #eeeeee;
    --accent: #0d6efd; --text: #222; --muted: #666;
  }
  * { box-sizing: border-box; }
  body { font-family: -apple-system, Segoe UI, Roboto, Arial, sans-serif; margin: 0; padding: 12px; color: var(--text); background: #fafafa; }
  h1 { font-size: 1.2rem; margin: 0 0 10px 0; }
  .bar { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; background: #fff; border: 1px solid #ddd; border-radius: 8px; padding: 10px; margin-bottom: 8px; }
  .bar label { font-size: 0.85rem; color: var(--muted); }
  .bar input[type=text] { width: 130px; padding: 5px; }
  .bar input[type=number] { width: 70px; padding: 5px; }
  button { padding: 6px 14px; border: 1px solid var(--accent); background: var(--accent); color: #fff; border-radius: 6px; cursor: pointer; font-size: 0.9rem; }
  button.secondary { background: #fff; color: var(--accent); }
  button:disabled { opacity: 0.5; cursor: default; }
  .status { font-weight: 600; }
  .status.connected { color: var(--ok); }
  .status.disconnected { color: #c0392b; }
  .pollstatus { color: #b45f06; font-size: 0.82rem; min-height: 1.1em; margin: 2px 2px 10px; }
  .grid { display: grid; grid-template-columns: repeat(4, minmax(150px, 1fr)); gap: 10px; }
  @media (max-width: 900px) { .grid { grid-template-columns: repeat(2, 1fr); } }
  .panel { background: #fff; border: 1px solid #ddd; border-radius: 8px; padding: 10px; }
  .panel h2 { font-size: 0.9rem; margin: 0 0 8px 0; color: var(--muted); }
  .row { display: flex; align-items: center; gap: 6px; padding: 2px 0; font-size: 0.85rem; }
  .row .lbl { width: 42px; }
  .indicator { display: inline-block; width: 26px; text-align: center; padding: 1px 0; border-radius: 3px; background: var(--off); border: 1px solid #999; font-size: 0.8rem; }
  .row input[type=text] { width: 62px; padding: 3px; }
  .row .cur { width: 62px; padding: 3px; background: #f0f0f0; border: 1px solid #ccc; text-align: right; }
  .row button.write { padding: 3px 8px; font-size: 0.78rem; }
  .footnote { color: var(--muted); font-size: 0.78rem; margin-top: 10px; }
  .notify { display: none; background: #fff3cd; border: 1px solid #ffe08a; border-radius: 8px; padding: 10px; margin-bottom: 8px; white-space: pre-wrap; font-size: 0.85rem; }
  .notify.show { display: block; }
  .notify button { margin-top: 6px; }
  a.cfg { font-size: 0.8rem; color: var(--muted); text-decoration: none; margin-left: auto; }
</style>
</head>
<body>
  <h1>DVP-12SE Modbus TCP Panel <a class="cfg" href="/config">settings</a></h1>

  <div class="bar">
    <label>PLC IP</label>
    <input type="text" id="ip" value="__PLC_IP__">
    <label>Port</label>
    <input type="number" id="port" value="__PLC_PORT__">
    <button id="btnConnect" onclick="doConnect()">Connect</button>
    <button id="btnDisconnect" class="secondary" onclick="doDisconnect()">Disconnect</button>
    <span id="status" class="status disconnected">Disconnected</span>
  </div>
  <div id="pollstatus" class="pollstatus"></div>

  <div id="notify" class="notify">
    <div id="notifyText"></div>
    <button onclick="dismissNotify()">Dismiss</button>
  </div>

  <div class="grid">
    <div class="panel">
      <h2>X (inputs, read-only)</h2>
      <div id="xPanel"></div>
    </div>
    <div class="panel">
      <h2>Y (outputs, read-only)</h2>
      <div id="yPanel"></div>
    </div>
    <div class="panel">
      <h2>M (aux relay, writable)</h2>
      <div id="mPanel"></div>
    </div>
    <div class="panel">
      <h2>D (registers, writable)</h2>
      <div id="dPanel"></div>
      <div class="footnote">D216 is watched as the PLC-&gt;app notify flag.</div>
    </div>
  </div>

  <div class="footnote">
    The DVP-12SE has 8 built-in inputs (X0-X7) and 4 built-in outputs (Y0-Y3).
    X10-X16 and Y4-Y16 only exist with I/O expansion modules attached --
    otherwise those points show ERR (orange), which is expected, not a bug.
  </div>

<script>
const X_LABELS = ["X0","X1","X2","X3","X4","X5","X6","X7","X10","X11","X12","X13","X14","X15","X16"];
const Y_LABELS = ["Y0","Y1","Y2","Y3","Y4","Y5","Y6","Y7","Y10","Y11","Y12","Y13","Y14","Y15","Y16"];
const M_LABELS = Array.from({length:17}, (_,i)=>"M"+i);
const D_LABELS = Array.from({length:17}, (_,i)=>"D"+(200+i));

let lastSeenNotifySeq = 0;
let dWriteFocused = {}; // don't clobber a field the user is typing into

// --- device key handling ---------------------------------------------
function getDeviceKey() { return localStorage.getItem("dvp_device_key") || ""; }
function setDeviceKey(k) { localStorage.setItem("dvp_device_key", k); }
function promptForKey(message) {
  const k = prompt(message || "Enter device key (default is 123456420 on a new device):");
  if (k !== null && k.trim() !== "") { setDeviceKey(k.trim()); return true; }
  return false;
}
function attachKey(baseUrl, baseOptions) {
  // Attach the device key as a normal request parameter (query string for
  // GET, form body for POST) rather than only a header -- ESP32's
  // WebServer library silently drops arbitrary headers unless the sketch
  // explicitly asks it to keep them, so a header-only approach is fragile.
  const options = Object.assign({}, baseOptions || {});
  const method = (options.method || "GET").toUpperCase();
  const key = getDeviceKey();
  let url = baseUrl;
  if (method === "GET" || method === "HEAD") {
    url += (url.indexOf("?") === -1 ? "?" : "&") + "key=" + encodeURIComponent(key);
  } else {
    let body = options.body || "";
    body += (body.length ? "&" : "") + "key=" + encodeURIComponent(key);
    options.body = body;
    options.headers = Object.assign({ "Content-Type": "application/x-www-form-urlencoded" }, options.headers);
  }
  return { url, options };
}
async function authFetch(baseUrl, baseOptions) {
  let { url, options } = attachKey(baseUrl, baseOptions);
  let resp = await fetch(url, options);
  if (resp.status === 401) {
    if (promptForKey("Device key rejected. Enter the correct device key:")) {
      ({ url, options } = attachKey(baseUrl, baseOptions));
      resp = await fetch(url, options);
    }
  }
  return resp;
}

function buildIndicatorPanel(containerId, labels) {
  const el = document.getElementById(containerId);
  el.innerHTML = labels.map(l =>
    `<div class="row"><span class="lbl">${l}</span><span class="indicator" id="ind_${l}">0</span></div>`
  ).join("");
}

function buildMPanel() {
  const el = document.getElementById("mPanel");
  el.innerHTML = M_LABELS.map(l =>
    `<div class="row"><label style="width:auto"><input type="checkbox" id="chk_${l}" onchange="onMToggle('${l}')"> ${l}</label></div>`
  ).join("");
}

function buildDPanel() {
  const el = document.getElementById("dPanel");
  el.innerHTML = D_LABELS.map(l => `
    <div class="row">
      <span class="lbl">${l}</span>
      <input class="cur" type="text" id="cur_${l}" readonly value="0">
      <input type="text" id="new_${l}" placeholder="new"
             onfocus="dWriteFocused['${l}']=true" onblur="dWriteFocused['${l}']=false"
             onkeydown="if(event.key==='Enter') writeD('${l}')">
      <button class="write" onclick="writeD('${l}')">Write</button>
    </div>`).join("");
}

function setIndicator(label, val) {
  const el = document.getElementById("ind_" + label);
  if (!el) return;
  if (val === -2) { el.textContent = "ERR"; el.style.background = "#ff9800"; }
  else if (val === -1) { el.textContent = "-"; el.style.background = "#eeeeee"; }
  else if (val === 1) { el.textContent = "1"; el.style.background = "#4caf50"; }
  else { el.textContent = "0"; el.style.background = "#cccccc"; }
}

function doConnect() {
  const ip = document.getElementById("ip").value.trim();
  const port = document.getElementById("port").value.trim();
  document.getElementById("status").textContent = "Connecting...";
  authFetch("/connect", { method: "POST", headers: {"Content-Type":"application/x-www-form-urlencoded"},
                           body: "ip=" + encodeURIComponent(ip) + "&port=" + encodeURIComponent(port) });
}

function doDisconnect() {
  authFetch("/disconnect", { method: "POST" });
}

function onMToggle(label) {
  const checked = document.getElementById("chk_" + label).checked;
  authFetch("/write_m", { method: "POST", headers: {"Content-Type":"application/x-www-form-urlencoded"},
                           body: "label=" + label + "&value=" + (checked ? "1" : "0") });
}

function writeD(label) {
  const input = document.getElementById("new_" + label);
  const raw = input.value.trim();
  if (raw === "") { alert(label + ": enter a value to write first."); return; }
  const value = parseInt(raw, 10);
  if (isNaN(value) || value < 0 || value > 65535) { alert(label + ": enter an integer 0-65535."); return; }
  authFetch("/write_d", { method: "POST", headers: {"Content-Type":"application/x-www-form-urlencoded"},
                           body: "label=" + label + "&value=" + value });
  input.value = "";
}

function dismissNotify() {
  document.getElementById("notify").classList.remove("show");
}

function refresh() {
  authFetch("/data").then(r => r.json()).then(d => {
    const statusEl = document.getElementById("status");
    statusEl.textContent = d.status;
    statusEl.className = "status " + (d.connected ? "connected" : "disconnected");
    document.getElementById("btnConnect").disabled = d.connected;
    document.getElementById("btnDisconnect").disabled = !d.connected;
    document.getElementById("pollstatus").textContent = d.pollStatus || "";

    X_LABELS.forEach((l, i) => setIndicator(l, d.x[i]));
    Y_LABELS.forEach((l, i) => setIndicator(l, d.y[i]));
    if (d.mValid) {
      M_LABELS.forEach((l, i) => {
        const cb = document.getElementById("chk_" + l);
        if (cb && document.activeElement !== cb) cb.checked = !!d.m[i];
      });
    }
    if (d.dValid) {
      D_LABELS.forEach((l, i) => {
        const cur = document.getElementById("cur_" + l);
        if (cur) cur.value = d.d[i];
      });
    }
    if (d.notifySeq && d.notifySeq !== lastSeenNotifySeq) {
      lastSeenNotifySeq = d.notifySeq;
      let lines = D_LABELS.map((l, i) => l + " = " + d.notifySnapshot[i]).join("\n");
      document.getElementById("notifyText").textContent =
        "Message from PLC (D216 = " + d.notifySnapshot[16] + ")\n\nCurrent D200-D216:\n" + lines;
      document.getElementById("notify").classList.add("show");
    }
  }).catch(() => {});
}

if (!getDeviceKey()) promptForKey();
buildIndicatorPanel("xPanel", X_LABELS);
buildIndicatorPanel("yPanel", Y_LABELS);
buildMPanel();
buildDPanel();
setInterval(refresh, 700);
refresh();
</script>
</body>
</html>
)HTMLPAGE";

const char CONFIG_PAGE_HTML[] PROGMEM = R"CFGPAGE(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Settings</title>
<style>
  body { font-family: -apple-system, Segoe UI, Roboto, Arial, sans-serif; margin: 0; padding: 16px; max-width: 420px; }
  h1 { font-size: 1.1rem; }
  label { display:block; font-size: 0.85rem; color:#666; margin-top: 10px; }
  input { width: 100%; padding: 6px; margin-top: 4px; }
  button { margin-top: 16px; padding: 8px 14px; border-radius: 6px; border: 1px solid #0d6efd; background:#0d6efd; color:#fff; cursor:pointer; }
  button.danger { border-color:#c0392b; background:#c0392b; }
  .box { border:1px solid #ddd; border-radius:8px; padding:14px; margin-bottom:14px; }
  a { color:#0d6efd; }
  code { background:#f0f0f0; padding:1px 4px; border-radius:3px; }
</style>
</head>
<body>
  <h1>Settings</h1>
  <p><a href="/">&larr; back to panel</a></p>

  <div class="box">
    <h2 style="font-size:1rem;margin:0 0 4px">Default PLC address</h2>
    <label>PLC IP</label>
    <input type="text" id="ip" value="__PLC_IP__">
    <label>Port</label>
    <input type="number" id="port" value="__PLC_PORT__">
    <button onclick="saveCfg()">Save</button>
    <span id="saveMsg"></span>
  </div>

  <div class="box">
    <h2 style="font-size:1rem;margin:0 0 4px">Device key</h2>
    <p style="font-size:0.85rem;color:#666">
      Required for Wi-Fi/PLC changes, serial <code>SET_DT</code> commands, and
      the REST API. Default on a new device is <code>123456420</code>.
    </p>
    <label>Current key</label>
    <input type="text" id="curKey">
    <label>New key (min 4 characters)</label>
    <input type="text" id="newKey">
    <button onclick="changeKey()">Change device key</button>
    <span id="keyMsg"></span>
  </div>

  <div class="box">
    <h2 style="font-size:1rem;margin:0 0 4px">Wi-Fi</h2>
    <p style="font-size:0.85rem;color:#666">
      Device IP: __DEVICE_IP__ &middot; Wi-Fi SSID: __WIFI_SSID__
    </p>
    <p style="font-size:0.85rem;color:#666">
      Resetting Wi-Fi erases the saved network and reboots into setup mode:
      connect to the "DVP-ESP32-Setup" access point to choose a new network.
    </p>
    <button class="danger" onclick="resetWifi()">Reset Wi-Fi settings</button>
  </div>

<script>
function getDeviceKey() { return localStorage.getItem("dvp_device_key") || ""; }
function setDeviceKey(k) { localStorage.setItem("dvp_device_key", k); }
function promptForKey(message) {
  const k = prompt(message || "Enter device key (default is 123456420 on a new device):");
  if (k !== null && k.trim() !== "") { setDeviceKey(k.trim()); return true; }
  return false;
}
function attachKey(baseUrl, baseOptions) {
  // Attach the device key as a normal request parameter (query string for
  // GET, form body for POST) rather than only a header -- ESP32's
  // WebServer library silently drops arbitrary headers unless the sketch
  // explicitly asks it to keep them, so a header-only approach is fragile.
  const options = Object.assign({}, baseOptions || {});
  const method = (options.method || "GET").toUpperCase();
  const key = getDeviceKey();
  let url = baseUrl;
  if (method === "GET" || method === "HEAD") {
    url += (url.indexOf("?") === -1 ? "?" : "&") + "key=" + encodeURIComponent(key);
  } else {
    let body = options.body || "";
    body += (body.length ? "&" : "") + "key=" + encodeURIComponent(key);
    options.body = body;
    options.headers = Object.assign({ "Content-Type": "application/x-www-form-urlencoded" }, options.headers);
  }
  return { url, options };
}
async function authFetch(baseUrl, baseOptions) {
  let { url, options } = attachKey(baseUrl, baseOptions);
  let resp = await fetch(url, options);
  if (resp.status === 401) {
    if (promptForKey("Device key rejected. Enter the correct device key:")) {
      ({ url, options } = attachKey(baseUrl, baseOptions));
      resp = await fetch(url, options);
    }
  }
  return resp;
}

function saveCfg() {
  const ip = document.getElementById("ip").value.trim();
  const port = document.getElementById("port").value.trim();
  authFetch("/connect", { method: "POST", headers: {"Content-Type":"application/x-www-form-urlencoded"},
                           body: "ip=" + encodeURIComponent(ip) + "&port=" + encodeURIComponent(port) + "&save_only=1" })
    .then(() => { document.getElementById("saveMsg").textContent = " Saved."; });
}

function changeKey() {
  const cur = document.getElementById("curKey").value.trim();
  const nk = document.getElementById("newKey").value.trim();
  if (!cur || !nk) { document.getElementById("keyMsg").textContent = " Enter both fields."; return; }
  // Uses the current key directly as the auth token for this one call --
  // deliberate, so changing the key doesn't depend on what's cached in
  // this browser.
  fetch("/api/change_key", { method: "POST", headers: {"Content-Type":"application/x-www-form-urlencoded"},
                             body: "key=" + encodeURIComponent(cur) + "&newkey=" + encodeURIComponent(nk) })
    .then(r => r.json()).then(d => {
      if (d.ok) { setDeviceKey(nk); document.getElementById("keyMsg").textContent = " Changed."; }
      else { document.getElementById("keyMsg").textContent = " " + (d.error || "failed"); }
    });
}

function resetWifi() {
  if (!confirm("This will erase the saved Wi-Fi network and reboot. Continue?")) return;
  authFetch("/resetwifi", { method: "POST" }).then(() => {
    alert("Rebooting into setup mode. Connect to the DVP-ESP32-Setup access point.");
  });
}
</script>
</body>
</html>
)CFGPAGE";
