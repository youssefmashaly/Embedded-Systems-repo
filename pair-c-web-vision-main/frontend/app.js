"use strict";
/*
  app.js - Pair C dashboard (plain JavaScript, no build step).

  The page ONLY DISPLAYS what the backend reports:
    - the WebSocket is used to RECEIVE snapshots; this file never sends anything over it
    - the button flags are read-only indicators, not buttons
    - no machine state is stored in the browser: after a refresh it all comes again from the backend
  The only things kept in the browser are UI choices: "the user pressed Start" (sessionStorage, which view
  to show) and the light/dark theme (localStorage). Neither is machine data.
*/

const VIEWS = ["view-loading", "view-noconfig", "view-login", "view-welcome", "view-dashboard"];
const RECONNECT_MS = 1000;
const WS_CLOSE_NOT_LOGGED_IN = 4401;      // same number as in backend/app.py
const STARTED_KEY = "pairc_started";
const THEME_KEY = "pairc_theme";
const TITLE = "Pair C Dashboard";
const RING_LEN = 263.9;                   // circumference of the progress ring (r = 42)

let source = null;          // "pico" or "sim" (from the backend)
let snap = null;            // latest snapshot from /ws
let ws = null;
let wsOpen = false;
let reconnectTimer = null;
let dashboardOpen = false;
let prevCounts = null;      // to animate a slot only when a piece is newly counted
let board = null;           // DOM references of the picture board (built once)
let flagEls = null;         // DOM references of the six read-only button flags

// What each Pico phase looks like. step = position in the game stepper (-1 = none).
// Text for the phase itself comes from the backend (snap.phase_text); these are only icon / colour / hint.
const PHASE_META = {
  IDLE:          { icon: "pause",        tone: "neutral", step: 0, hint: "Waiting for a button press on the machine." },
  MOVING:        { icon: "move",         tone: "info",    step: 0, hint: "The carriage is moving to the selected column." },
  READY:         { icon: "check-circle", tone: "ok",      step: 0, hint: "Aligned. Waiting for Drop on the machine." },
  DROP_OPENING:  { icon: "drop",         tone: "info",    step: 0, hint: "A piece is being released." },
  DROP_HOLDING:  { icon: "drop",         tone: "info",    step: 0, hint: "A piece is being released." },
  DROP_CLOSING:  { icon: "drop",         tone: "info",    step: 0, hint: "A piece is being released." },
  FULL:          { icon: "grid",         tone: "ok",      step: 1, hint: "All nine pieces are in. Waiting for Confirm." },
  VALIDATING:    { icon: "camera",       tone: "info",    step: 2, hint: "The laptop camera is comparing the picture with the reference." },
  WIN:           { icon: "check-circle", tone: "ok",      step: 3, hint: "The camera check said the picture is correct." },
  CAMERA_ERROR:  { icon: "alert",        tone: "err",     step: 3, hint: "The camera check could not give an answer." },
  RESET_OPENING: { icon: "rotate",       tone: "warn",    step: 0, hint: "Releasing the pieces." },
  RESET_HOLDING: { icon: "rotate",       tone: "warn",    step: 0, hint: "Releasing the pieces." },
  RESET_CLOSING: { icon: "rotate",       tone: "warn",    step: 0, hint: "Releasing the pieces." },
  FAULT:         { icon: "alert",        tone: "err",     step: -1, hint: "The controller reported a hardware error." },
};
const PHASE_UNKNOWN = { icon: "activity", tone: "neutral", step: -1, hint: "" };

// ------------------------------------------------------------------ small helpers
function $(id) { return document.getElementById(id); }

function setText(id, value) {
  const empty = value === null || value === undefined || value === "";
  $(id).textContent = empty ? "--" : String(value);
}

function setIcon(useId, name) { $(useId).setAttribute("href", "#i-" + name); }

function yesNo(v) { return v === true ? "yes" : v === false ? "no" : null; }

function cm(v) { return typeof v === "number" ? v.toFixed(1) + " cm" : "--"; }   // null -> "--"

function openClosed(v) { return v === true ? "open" : v === false ? "closed" : null; }

// chip colour: "ok" | "warn" | "err" | "info" | "" (neutral)
function setChip(el, tone) {
  el.classList.remove("is-ok", "is-warn", "is-err", "is-info");
  if (tone) el.classList.add("is-" + tone);
}

function showView(name) {
  for (const v of VIEWS) $(v).hidden = (v !== name);
  $("logout").hidden = !(name === "view-welcome" || name === "view-dashboard");
  $("view-loading").setAttribute("aria-busy", name === "view-loading" ? "true" : "false");
}

function getStarted() {
  try { return sessionStorage.getItem(STARTED_KEY) === "1"; } catch (e) { return false; }
}
function setStarted(on) {
  try { if (on) sessionStorage.setItem(STARTED_KEY, "1"); else sessionStorage.removeItem(STARTED_KEY); }
  catch (e) { /* private mode etc.: the user just presses Start again */ }
}

// True only if fresh data from the controller is arriving right now.
function isLive() { return wsOpen && snap !== null && snap.connected === true && snap.state !== null; }

// ------------------------------------------------------------------ theme (UI preference only)
function applyTheme(theme) {
  document.documentElement.dataset.theme = theme;
  const toLight = theme === "dark";                       // the button offers the OTHER theme
  setIcon("theme-icon", toLight ? "sun" : "moon");
  const label = toLight ? "Switch to light theme" : "Switch to dark theme";
  $("theme").setAttribute("aria-label", label);
  $("theme").setAttribute("title", label);
}
$("theme").addEventListener("click", () => {
  const next = document.documentElement.dataset.theme === "dark" ? "light" : "dark";
  applyTheme(next);
  try { localStorage.setItem(THEME_KEY, next); } catch (e) { /* ignore */ }
});
applyTheme(document.documentElement.dataset.theme === "light" ? "light" : "dark");

// ------------------------------------------------------------------ start-up
async function boot() {
  let auth;
  try {
    const r = await fetch("/api/auth", { cache: "no-store" });
    auth = await r.json();
  } catch (e) {
    showView("view-login");
    $("login-msg").textContent = "Cannot reach the laptop backend. Is 'python -m backend.app' running?";
    return;
  }
  source = auth.source;
  renderBadge();
  if (!auth.configured) { showView("view-noconfig"); return; }
  if (!auth.logged_in) { showView("view-login"); $("code").focus(); return; }
  if (getStarted()) openDashboard(); else { showView("view-welcome"); $("start").focus(); }
}

// ------------------------------------------------------------------ access code
function setLoginBusy(busy) {
  $("login-btn").disabled = busy;
  $("login-btn").setAttribute("aria-busy", busy ? "true" : "false");
  $("login-spin").hidden = !busy;
  $("login-label").textContent = busy ? "Checking…" : "Enter";
}

function loginError(text) {
  const msg = $("login-msg");
  msg.textContent = text;
  const form = $("login-form");
  form.classList.remove("shake");
  void form.offsetWidth;                                  // restart the animation
  form.classList.add("shake");
}

$("login-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const code = $("code").value;
  if (code === "") { loginError("Type the access code first."); $("code").focus(); return; }
  $("login-msg").textContent = "";
  setLoginBusy(true);
  let r;
  try {
    r = await fetch("/api/login", {
      method: "POST", cache: "no-store",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ code: code }),
    });
  } catch (e) {
    setLoginBusy(false);
    loginError("Cannot reach the laptop backend.");
    return;
  }
  setLoginBusy(false);
  $("code").value = "";
  if (r.status === 200) { $("login-msg").textContent = ""; showView("view-welcome"); $("start").focus(); }
  else if (r.status === 503) { showView("view-noconfig"); }
  else { loginError("Wrong access code."); $("code").focus(); }
});

$("toggle-code").addEventListener("click", () => {
  const input = $("code");
  const show = input.type === "password";
  input.type = show ? "text" : "password";
  $("toggle-code").setAttribute("aria-pressed", show ? "true" : "false");
  $("toggle-code").setAttribute("aria-label", show ? "Hide access code" : "Show access code");
  setIcon("toggle-code-icon", show ? "eye-off" : "eye");
  input.focus();
});

function capsHint(ev) {
  if (typeof ev.getModifierState !== "function") return;
  $("caps-hint").hidden = !ev.getModifierState("CapsLock");
}
$("code").addEventListener("keydown", capsHint);
$("code").addEventListener("keyup", capsHint);
$("code").addEventListener("blur", () => { $("caps-hint").hidden = true; });

$("copy-cmd").addEventListener("click", async () => {
  const label = $("copy-cmd-text");
  try {
    await navigator.clipboard.writeText($("noconfig-cmd").textContent);
    label.textContent = "Copied";
  } catch (e) {
    label.textContent = "Select and copy by hand";
  }
  setTimeout(() => { label.textContent = "Copy"; }, 2000);
});

$("logout").addEventListener("click", async () => {
  try { await fetch("/api/logout", { method: "POST", cache: "no-store" }); } catch (e) { /* ignore */ }
  setStarted(false);
  closeDashboard();
  showView("view-login");
  $("code").focus();
});

// ------------------------------------------------------------------ Welcome / Start
// UNCONFIRMED (protocol question 6.3): Start only opens the dashboard in this browser.
// It sends NOTHING to the Pico; the physical buttons work regardless.
$("start").addEventListener("click", () => { setStarted(true); openDashboard(); });

// ------------------------------------------------------------------ WebSocket
function openDashboard() {
  dashboardOpen = true;
  showView("view-dashboard");
  render();
  connectWs();
}

function closeDashboard() {
  dashboardOpen = false;
  clearTimeout(reconnectTimer);
  if (ws) { ws.onclose = null; ws.close(); ws = null; }
  wsOpen = false;
  snap = null;
  prevCounts = null;
  document.title = TITLE;
  renderBadge();
}

function connectWs() {
  if (ws || !dashboardOpen) return;
  const proto = location.protocol === "https:" ? "wss" : "ws";
  ws = new WebSocket(proto + "://" + location.host + "/ws");
  ws.onopen = () => { wsOpen = true; render(); };
  ws.onmessage = (ev) => {
    let msg;
    try { msg = JSON.parse(ev.data); } catch (e) { return; }
    if (msg && msg.type === "snapshot") {
      snap = msg;
      source = msg.source;
      render();
    }
  };
  ws.onclose = (ev) => {
    ws = null;
    wsOpen = false;
    if (ev.code === WS_CLOSE_NOT_LOGGED_IN) {      // e.g. the backend was restarted
      closeDashboard();
      showView("view-login");
      $("login-msg").textContent = "Please enter the access code again.";
      return;
    }
    render();
    if (dashboardOpen) reconnectTimer = setTimeout(connectWs, RECONNECT_MS);
  };
}

// ------------------------------------------------------------------ drawing
function render() {
  renderBadge();
  if (dashboardOpen) renderDashboard();
}

function renderBadge() {
  const b = $("badge");
  let text, cls;
  if (source === "pico") { text = "LIVE · real Pico"; cls = "badge-live"; }
  else if (source === "sim") { text = "SIMULATED · no Pico"; cls = "badge-sim"; }
  else { text = "SOURCE UNKNOWN"; cls = "badge-unknown"; }
  if (dashboardOpen && !isLive()) { text += " · DISCONNECTED"; cls += " badge-down"; }
  $("badge-text").textContent = text;
  b.className = "badge " + cls;
}

function renderDashboard() {
  const st = snap ? snap.state : null;
  const last = snap && snap.validation ? snap.validation.last : null;

  // Banner: say clearly when the values are NOT live.
  let banner = "";
  if (!wsOpen) banner = "No connection to the laptop backend. Reconnecting every second… Values below are the LAST KNOWN, not live.";
  else if (!snap) banner = "Waiting for data from the backend…";
  else if (!st) banner = "Waiting for the first state from the controller (link: " + snap.link + ").";
  else if (!snap.connected) banner = "Controller DISCONNECTED: no state for 3 s. Values below are the LAST KNOWN, not live. (link: " + snap.link + ")";
  $("banner-text").textContent = banner;
  $("banner").hidden = banner === "";
  $("banner").classList.toggle("is-info", wsOpen && (!snap || !st));
  setIcon("banner-icon", wsOpen && (!snap || !st) ? "loader" : "wifi-off");
  $("view-dashboard").classList.toggle("is-stale", !isLive());

  renderHero(st, last);
  renderBoard(st, last);

  setText("message", st ? st.message : null);
  setText("error", st ? st.error : null);
  setText("blocked", st ? st.blocked : null);

  renderFlags(st);
  renderMotion(st);
  renderCamera(last);

  setText("c-ws", wsOpen ? "connected" : "reconnecting…");
  setText("c-connected", snap ? (snap.connected ? "connected" : "DISCONNECTED") : null);
  setText("c-age", snap && snap.last_state_age_s !== null ? snap.last_state_age_s + " s ago" : null);
  setText("c-link", snap ? snap.link : null);
  setText("c-source", snap ? (snap.source === "pico" ? "pico (real)" : "sim (simulator)") : null);
  setText("c-board", snap && snap.hello ? snap.hello.board : null);
  setText("c-fw", snap && snap.hello ? snap.hello.fw : null);
  setText("c-boot", snap ? snap.boot_id : null);

  const stats = snap ? snap.stats : null;
  setText("d-malformed", stats ? stats.malformed : null);
  setText("d-last-malformed", stats ? stats.last_malformed : null);
  setText("d-stale", stats ? stats.stale : null);
  setLog("d-events", snap ? snap.events : []);
  setLog("d-lines", snap ? snap.debug_lines : []);
}

// Keep the scroll position at the newest line only if the reader was already at the bottom.
function setLog(id, lines) {
  const el = $(id);
  const text = lines.join("\n");
  if (el.textContent === text) return;
  const atBottom = el.scrollHeight - el.scrollTop - el.clientHeight < 24;
  el.textContent = text;
  if (atBottom) el.scrollTop = el.scrollHeight;
}

// ---- hero: phase, progress ring, stepper, result
function renderHero(st, last) {
  const meta = (st && PHASE_META[st.phase]) || PHASE_UNKNOWN;
  const phaseText = snap ? snap.phase_text : null;

  setText("phase-text", phaseText);
  setText("phase-raw", st ? st.phase : null);
  $("phase-icon").className = "icon-bubble icon-bubble-lg tone-" + meta.tone;
  setIcon("phase-icon-use", meta.icon);
  let sub = meta.hint;
  if (st && st.phase === "CAMERA_ERROR") {
    sub = (last && last.result === "error" && last.reason) || st.error || meta.hint;
  } else if (st && st.phase === "FAULT" && st.error) {
    sub = st.error;
  } else if (st && st.phase === "FULL" && last && last.result === "invalid") {
    sub = "The last camera check did not match.";
  }
  setText("phase-sub", st ? sub : "Nothing received from the controller yet.");

  // pieces ring
  const total = st && typeof st.total === "number" ? st.total : null;
  setText("total", total);
  $("ring-bar").style.strokeDashoffset = String(RING_LEN * (1 - (total === null ? 0 : Math.min(total, 9) / 9)));
  $("ring-bar").parentElement.parentElement.classList.toggle("is-full", total === 9);
  $("ring-bar").parentElement.parentElement.setAttribute("aria-label",
    total === null ? "Pieces placed: unknown" : "Pieces placed: " + total + " of 9");

  renderStepper(st, last, meta);
  renderResult(st, last);

  // tab title: readable from a background tab
  document.title = st && phaseText ? phaseText + " · " + total + "/9 · " + TITLE : TITLE;
}

function renderStepper(st, last, meta) {
  const steps = $("stepper").children;
  const invalid = !!(st && st.phase === "FULL" && last && last.result === "invalid");
  let current = st ? meta.step : -1;
  if (invalid) current = 3;
  $("stepper").classList.toggle("is-off", current < 0);
  for (let i = 0; i < steps.length; i++) {
    const li = steps[i];
    li.className = "step";
    li.removeAttribute("aria-current");
    if (current < 0) continue;
    if (i < current) li.classList.add("is-done");
    else if (i === current) {
      li.setAttribute("aria-current", "step");
      if (st.phase === "WIN") li.classList.add("is-ok");
      else if (st.phase === "CAMERA_ERROR") li.classList.add("is-err");
      else if (invalid) li.classList.add("is-warn");
      else li.classList.add("is-current");
    }
  }
  const total = st ? st.total : null;
  setText("step-sub-0", total === null ? null : total + " of 9 pieces");
  setText("step-sub-3", !st ? null : st.phase === "WIN" ? "correct" : st.phase === "CAMERA_ERROR" ? "error"
    : invalid ? "no match" : "waiting");
}

// The big result box, driven by the Pico phase + the last validation.
function renderResult(st, last) {
  let cls = "", title = "", text = "", icon = "info";
  if (st && st.phase === "VALIDATING") {
    cls = "busy"; icon = "loader"; title = "Validating image...";
    text = "The laptop is checking the camera picture.";
  } else if (st && st.phase === "WIN") {
    cls = "win"; icon = "check-circle"; title = "You Win!";
    text = "The camera check said the picture is correct.";
  } else if (st && st.phase === "CAMERA_ERROR") {
    cls = "error"; icon = "alert"; title = "Camera / validation error";
    const reason = (last && last.result === "error" && last.reason) || st.error || "no reason given";
    text = "Reason: " + reason;
  } else if (st && st.phase === "FULL" && last && last.result === "invalid") {
    // UNCONFIRMED: what the Pico does after "invalid" is a guess (the simulator goes back to FULL).
    cls = "invalid"; icon = "alert"; title = "Picture does not match";
    text = Array.isArray(last.wrong_cells) && last.wrong_cells.length
      ? "Wrong cells (1-9, row by row): " + last.wrong_cells.join(", ") + " - marked in red on the board."
      : (last.reason || "The list of wrong cells comes with the camera check (Phase 3).");
  }
  $("result").hidden = title === "";
  if ($("result").className !== "result " + cls) $("result").className = "result " + cls;
  setIcon("result-icon-use", icon);
  $("result-title").textContent = title;
  $("result-text").textContent = text;
}

// ---- picture board: built once, then only updated (so the "piece lands" animation plays once)
function buildBoard() {
  const box = $("columns");
  box.replaceChildren();
  board = [];
  for (let c = 0; c < 3; c++) {
    const root = document.createElement("div");
    root.className = "column";
    root.setAttribute("role", "group");

    const head = document.createElement("div");
    head.className = "col-head";
    const title = document.createElement("span");
    title.className = "col-title";
    title.textContent = "Column " + (c + 1);
    const count = document.createElement("span");
    count.className = "col-count";
    head.append(title, count);

    const slotsBox = document.createElement("div");
    slotsBox.className = "slots";
    const slots = [];
    for (let r = 0; r < 3; r++) {                          // r = 0 is the TOP row
      const s = document.createElement("div");
      s.className = "slot";
      s.setAttribute("aria-hidden", "true");
      const n = document.createElement("span");
      n.className = "slot-n";
      n.textContent = String(r * 3 + c + 1);               // cell number 1-9, row by row
      const x = document.createElementNS("http://www.w3.org/2000/svg", "svg");
      x.setAttribute("class", "icon slot-x");
      const use = document.createElementNS("http://www.w3.org/2000/svg", "use");
      use.setAttribute("href", "#i-x");
      x.append(use);
      s.append(n, x);
      s.addEventListener("animationend", () => s.classList.remove("pop"));
      slotsBox.append(s);
      slots.push(s);
    }
    root.append(head, slotsBox);
    box.append(root);
    board.push({ root, count, slots });
  }
}

function renderBoard(st, last) {
  if (!board) buildBoard();
  const wrong = new Set(last && last.result === "invalid" && Array.isArray(last.wrong_cells) ? last.wrong_cells : []);
  const sel = st ? st.selected_column : null;
  const m = (st && st.motion) || {};

  for (let c = 0; c < 3; c++) {
    const b = board[c];
    const n = st ? st.counts[c] : null;
    const before = prevCounts ? prevCounts[c] : null;
    b.root.classList.toggle("selected", sel === c + 1);
    b.root.classList.toggle("is-full", n === 3);
    b.root.setAttribute("aria-label", "Column " + (c + 1) + ": " + (n === null ? "unknown" : n + " of 3 pieces")
      + (sel === c + 1 ? ", selected" : ""));
    b.count.textContent = n === null ? "--" : n + " / 3";
    for (let r = 0; r < 3; r++) {
      const need = 3 - r;                                  // the bottom slot is filled first
      const filled = n !== null && n >= need;
      const s = b.slots[r];
      s.classList.toggle("filled", filled);
      s.classList.toggle("wrong", filled && wrong.has(r * 3 + c + 1));
      if (filled && before !== null && before < need) s.classList.add("pop");
    }
  }
  if (st) prevCounts = st.counts.slice();

  setText("selected", st ? (sel ? sel : "none") : null);

  // pointer above the selected column (shows the TARGET; it does not claim a measured position)
  const pointer = $("pointer");
  if (st && sel >= 1 && sel <= 3) {
    pointer.hidden = false;
    $("rail").style.setProperty("--i", String(sel - 1));
    let cls = "pointer", text = "Column " + sel + " selected", icon = "arrow-down";
    if (m.fault === true) { cls += " is-fault"; text = "Fault"; icon = "alert"; }
    else if (m.moving === true) { cls += " is-moving"; text = "Heading to " + sel; icon = "arrow-down"; }
    else if (m.aligned === true) { cls += " is-aligned"; text = "Aligned"; icon = "check"; }
    pointer.className = cls;
    setIcon("pointer-icon", icon);
    $("pointer-text").textContent = text;
  } else {
    pointer.hidden = true;
  }

  // gates (reported by the Pico; null if an older firmware does not send them)
  const dg = st ? st.drop_gate_open : null, rg = st ? st.reset_gate_open : null;
  $("gate-drop").textContent = "Drop gate: " + (openClosed(dg) || "--");
  $("gate-reset").textContent = "Reset gate: " + (openClosed(rg) || "--");
  setChip($("gate-drop"), dg === true ? "warn" : "");
  setChip($("gate-reset"), rg === true ? "warn" : "");
}

// ---- read-only button flags (spans, NOT buttons)
function buildFlags() {
  const box = $("flags");
  box.replaceChildren();
  flagEls = [];
  for (const name of ["Column 1", "Column 2", "Column 3", "Drop", "Confirm", "Start Over"]) {
    const pill = document.createElement("span");
    pill.className = "flag";
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("class", "icon");
    svg.setAttribute("aria-hidden", "true");
    const use = document.createElementNS("http://www.w3.org/2000/svg", "use");
    svg.append(use);
    const label = document.createElement("span");
    label.textContent = name;
    const state = document.createElement("span");
    state.className = "sr-only";
    pill.append(svg, label, state);
    box.append(pill);
    flagEls.push({ pill, use, state, name });
  }
}

function renderFlags(st) {
  if (!flagEls) buildFlags();
  const ce = (st && st.col_enabled) || [];
  const values = [ce[0], ce[1], ce[2], st ? st.drop_enabled : null,
                  st ? st.confirm_enabled : null, st ? st.start_over_enabled : null];
  flagEls.forEach((f, i) => {
    const on = values[i];
    f.pill.classList.toggle("on", on === true);
    f.use.setAttribute("href", on === true ? "#i-unlock" : "#i-lock");
    f.state.textContent = ": " + (on === true ? "allowed" : on === false ? "not allowed" : "unknown");
  });
}

// ---- motion
function setTile(id, v, onTone) {
  const tile = $(id);
  tile.classList.remove("is-info", "is-ok", "is-err");
  if (v === true) tile.classList.add("is-" + onTone);
}

function renderMotion(st) {
  const m = (st && st.motion) || {};
  setText("m-moving", yesNo(m.moving));
  setText("m-aligned", yesNo(m.aligned));
  setText("m-fault", yesNo(m.fault));
  setTile("tile-moving", m.moving, "info");
  setTile("tile-aligned", m.aligned, "ok");
  setTile("tile-fault", m.fault, "err");
  setText("m-distance", cm(m.distance_cm));
  setText("m-target", cm(m.target_cm));
}

// ---- camera check
function renderCamera(last) {
  const v = snap ? snap.validation : null;
  const busy = v && v.busy_request !== null;
  setText("v-busy", v && v.busy_request !== null ? "request " + v.busy_request : "no");
  setText("v-queued", v && v.queued_request !== null ? "request " + v.queued_request : "no");

  const state = $("v-state");
  state.textContent = busy ? "Checking…" : (v && v.queued_request !== null ? "Queued" : "Idle");
  setChip(state, busy ? "info" : "");

  setText("v-last-id", last ? last.request_id : null);
  const res = $("v-last-result");
  res.textContent = last && last.result ? String(last.result).toUpperCase() : "--";
  setChip(res, !last ? "" : last.result === "valid" ? "ok" : last.result === "invalid" ? "warn" : "err");
  setText("v-last-reason", last ? last.reason : null);
  setText("v-last-cells", last && Array.isArray(last.wrong_cells) && last.wrong_cells.length
    ? last.wrong_cells.join(", ") + "  (1-9, row by row)" : null);
  setText("v-last-sent", last ? yesNo(last.sent) : null);
}

boot();
