"use strict";
/*
  app.js - Pair C dashboard (plain JavaScript, no build step).

  WebSocket receives authoritative state. Six buttons POST logical requests to the backend.
  No machine counters or positions are maintained in the browser.
  The only things kept in the browser are UI choices: "the user pressed Start" (sessionStorage, which view
  to show) and the light/dark theme (localStorage). Neither is machine data.
*/

const VIEWS = ["view-loading", "view-noconfig", "view-login", "view-welcome", "view-dashboard", "view-play"];
const RECONNECT_MS = 1000;
// GP14 energized blocks the rail, except when it only holds the verified CLOSED pulse after a
// reset cycle (firmware reset_test.holding_closed; the Pico enforces the same rule).
function resetBlocksRail(st) {
  const r = st?.reset_test;
  return r?.pwm_active === true && r?.holding_closed !== true;
}

// Request ids. crypto.randomUUID exists only in a "secure context" (https or localhost): on a phone
// opening the page by the laptop LAN IP over plain http it is undefined, the call threw and admin buttons silently did
// nothing. getRandomValues works everywhere, so fall back to a v4 UUID built from it.
function adminRequestId() {
  if (window.crypto && typeof crypto.randomUUID === "function") return crypto.randomUUID();
  const b = crypto.getRandomValues(new Uint8Array(16));
  b[6] = (b[6] & 0x0f) | 0x40; b[8] = (b[8] & 0x3f) | 0x80;
  const h = Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
  return h.slice(0, 8) + "-" + h.slice(8, 12) + "-" + h.slice(12, 16) + "-" + h.slice(16, 20) + "-" + h.slice(20);
}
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
let playOpen = false;       // PLAY tab (play.js) is showing; it also needs the live WebSocket
let prevCounts = null;      // to animate a slot only when a piece is newly counted
let prevBoardMode = null;   // reset animation baseline when switching game/bench counters
let board = null;           // DOM references of the picture board (built once)
let flagEls = null;         // DOM references of the six game controls
let controlPending = false;
let localControlResult = null;
let hardwarePending = false;
let localHardwareResult = null;
let lastBootId = null;
let lastTimedTerminalKey = null;

// What each Pico phase looks like. step = position in the game stepper (-1 = none).
// Text for the phase itself comes from the backend (snap.phase_text); these are only icon / colour / hint.
const PHASE_META = {
  HOMING:        { icon: "activity",     tone: "warn",    step: -1, hint: "Manual HOME and column survey required. Motor stays disabled." },
  IDLE:          { icon: "pause",        tone: "neutral", step: 0, hint: "Choose a column when the Pico enables it." },
  MOVING:        { icon: "move",         tone: "info",    step: 0, hint: "The carriage is moving to the selected column." },
  READY:         { icon: "check-circle", tone: "ok",      step: 0, hint: "Aligned. Press Drop when enabled." },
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
function cm2(v) { return typeof v === "number" && Number.isFinite(v) ? v.toFixed(2) + " cm" : "--"; }
function deltaCm(v) { return typeof v === "number" && Number.isFinite(v) ?
  (v >= 0 ? "+" : "") + v.toFixed(2) + " cm" : "--"; }
function picoFault(st) {
  const m = st?.motion || {};
  return st?.phase === "FAULT" || m.fault === true ||
    (Number.isInteger(m.fault_bits) && m.fault_bits !== 0);
}

function openClosed(v) { return v === true ? "open" : v === false ? "closed" : null; }

// chip colour: "ok" | "warn" | "err" | "info" | "" (neutral)
function setChip(el, tone) {
  el.classList.remove("is-ok", "is-warn", "is-err", "is-info");
  if (tone) el.classList.add("is-" + tone);
}

function showView(name) {
  for (const v of VIEWS) $(v).hidden = (v !== name);
  const inApp = name === "view-welcome" || name === "view-dashboard" || name === "view-play";
  $("logout").hidden = !inApp;
  $("tabs").hidden = !inApp;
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
  enterApp();   // play.js: tabs (PLAY = game, ADMIN = this dashboard)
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
  if (r.status === 200) { $("login-msg").textContent = ""; enterApp(); }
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
  playOpen = false;
  clearTimeout(reconnectTimer);
  if (ws) { ws.onclose = null; ws.close(); ws = null; }
  wsOpen = false;
  snap = null;
  prevCounts = null;
  prevBoardMode = null;
  document.title = TITLE;
  renderBadge();
}

function connectWs() {
  if (ws || !(dashboardOpen || playOpen)) return;
  const proto = location.protocol === "https:" ? "wss" : "ws";
  ws = new WebSocket(proto + "://" + location.host + "/ws");
  ws.onopen = () => { wsOpen = true; render(); };
  ws.onmessage = (ev) => {
    let msg;
    try { msg = JSON.parse(ev.data); } catch (e) { return; }
    if (msg && msg.type === "snapshot") {
      if (lastBootId !== null && msg.boot_id !== lastBootId) localControlResult = null;
      lastBootId = msg.boot_id;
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
    if (dashboardOpen || playOpen) reconnectTimer = setTimeout(connectWs, RECONNECT_MS);
  };
}

// ------------------------------------------------------------------ drawing
function render() {
  renderBadge();
  if (dashboardOpen) renderDashboard();
  if (playOpen) renderPlay();
}

function renderBadge() {
  const b = $("badge");
  let text, cls;
  if (source === "pico") { text = "LIVE · real Pico · " + (snap?.transport === "wifi" ? "WI-FI" : "USB"); cls = "badge-live"; }
  else if (source === "sim") { text = "SIMULATED · no Pico"; cls = "badge-sim"; }
  else { text = "SOURCE UNKNOWN"; cls = "badge-unknown"; }
  if ((dashboardOpen || playOpen) && !isLive()) { text += " · DISCONNECTED"; cls += " badge-down"; }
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
  renderHardware(st);
  renderCamera(last);
  renderLiveCamera();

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
  const shownCounts = boardCounts(st);
  const manual = source === "pico" && (st?.manual_demo?.active === true || st?.auto_rail?.subsystem_mode === true);
  const total = shownCounts ? shownCounts.reduce((sum, n) => sum + n, 0) : null;
  setText("total", total);
  setText("ring-count-label", manual ? "of 9 BENCH drops" : "of 9 pieces");
  $("ring-bar").style.strokeDashoffset = String(RING_LEN * (1 - (total === null ? 0 : Math.min(total, 9) / 9)));
  $("ring-bar").parentElement.parentElement.classList.toggle("is-full", total === 9);
  $("ring-bar").parentElement.parentElement.setAttribute("aria-label",
    total === null ? "Counts unknown" : (manual ? "Manual demo bench drops: " : "Pieces placed: ") + total + " of 9");

  renderStepper(st, last, meta);
  renderResult(st, last);

  // tab title: readable from a background tab
  document.title = st && phaseText ? phaseText +
    (st?.auto_rail?.subsystem_mode ? " · AUTO SUBSYSTEM " : manual ? " · MANUAL DEMO " : " · ") +
    total + "/9 · " + TITLE : TITLE;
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
  const counts = boardCounts(st);
  const total = counts ? counts.reduce((sum, n) => sum + n, 0) : null;
  setText("step-sub-0", total === null ? null : total + (source === "pico" &&
    (st?.manual_demo?.active || st?.auto_rail?.subsystem_mode) ? " of 9 BENCH drops" : " of 9 pieces"));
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
function boardCounts(st) {
  if (!st) return null;
  const manual = source === "pico" && (st.manual_demo?.active === true || st.auto_rail?.subsystem_mode === true);
  const counts = manual ? st.manual_demo.counts : st.counts;
  return Array.isArray(counts) && counts.length === 3 &&
    counts.every(n => Number.isInteger(n) && n >= 0 && n <= 3) ? counts : null;
}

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
  const demo = st?.manual_demo;
  const autoSub = source === "pico" && st?.auto_rail?.subsystem_mode === true;
  const manual = source === "pico" && (demo?.active === true || autoSub);
  const mode = autoSub ? "auto-sub" : manual ? "manual" : "game";
  const counts = boardCounts(st);
  if (mode !== prevBoardMode) { prevCounts = null; prevBoardMode = mode; }
  document.querySelector(".board-card").classList.toggle("is-manual", manual);
  $("board-mode").textContent = autoSub ? "AUTO SUBSYSTEM · BENCH COUNTS" : manual ? "MANUAL DEMO · BENCH COUNTS" : "GAME COUNTS";
  const wrong = new Set(!manual && last && last.result === "invalid" && Array.isArray(last.wrong_cells) ? last.wrong_cells : []);
  const sel = st ? (autoSub ? st.auto_rail.column : demo?.active ? demo.selected_column : st.selected_column) : null;
  const m = (st && st.motion) || {};

  for (let c = 0; c < 3; c++) {
    const b = board[c];
    const n = counts ? counts[c] : null;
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
  prevCounts = counts ? counts.slice() : null;

  setText("selected", st ? (sel ? sel : "none") : null);

  // pointer above the selected column (shows the TARGET; it does not claim a measured position)
  const pointer = $("pointer");
  if (st && sel >= 1 && sel <= 3) {
    pointer.hidden = false;
    $("rail").style.setProperty("--i", String(sel - 1));
    let cls = "pointer", text = "Column " + sel + " selected", icon = "arrow-down";
    if (picoFault(st)) { cls += " is-fault"; text = m.gp18_high ? "Pico fault · GP18 HIGH" :
      (m.fault_bits & 1) ? "Pico fault · GP18 far limit latched" :
      "Pico fault" + (Number.isInteger(m.fault_bits) ? " · bits 0x" + m.fault_bits.toString(16) : ""); icon = "alert"; }
    else if (m.moving === true) { cls += " is-moving"; text = "Heading to " + sel; icon = "arrow-down"; }
    else if (demo?.active && demo.aligned === true) { cls += " is-aligned"; text = "Manual echo aligned"; icon = "check"; }
    else if (demo?.active && st?.manual_demo_detail?.witness === "SENSOR_UNSTABLE") {
      cls += " is-moving"; text = "Sensor unstable · Drop blocked"; icon = "alert";
    }
    else if (m.aligned === true && !demo?.active) { cls += " is-aligned"; text = "Aligned"; icon = "check"; }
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

// ---- web game controls; the Pico's enable flags govern availability
function buildFlags() {
  const box = $("flags");
  box.replaceChildren();
  flagEls = [];
  const actions = ["column_1", "column_2", "column_3", "drop", "confirm", "start_over"];
  for (const [i, name] of ["Column 1", "Column 2", "Column 3", "Drop", "Confirm", "Start Over"].entries()) {
    const pill = document.createElement("button");
    pill.type = "button";
    pill.className = "flag game-control";
    pill.dataset.action = actions[i];
    pill.addEventListener("click", () => sendControl(actions[i]));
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
    flagEls.push({ pill, use, state, label, name });
  }
}

function renderFlags(st) {
  if (!flagEls) buildFlags();
  const demo = (st && st.manual_demo) || {};
  const detail = (st && st.manual_demo_detail) || {};
  const manual = isLive() && source === "pico" && demo.active === true;
  const resetBusy = ["STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING"].includes(st?.reset_test?.phase);
  const ce = (st && st.col_enabled) || [];
  const values = [ce[0], ce[1], ce[2], st ? st.drop_enabled : null,
                  st ? st.confirm_enabled : null, st ? st.start_over_enabled : null];
  flagEls.forEach((f, i) => {
    const on = manual ? (i <= 2 ? demo.drop_running !== true && (demo.counts?.[i] ?? 0) < 3 :
      i === 3 ? demo.aligned === true && demo.drop_running !== true &&
        (demo.counts?.[(demo.selected_column || 0) - 1] ?? 3) < 3 : false) : values[i];
    f.pill.disabled = !isLive() || !snap.control_ready || controlPending || hardwarePending || resetBusy || on !== true ||
      picoFault(st) || st?.motion?.gp18_high === true || (manual && i === 0 && !st?.manual_demo_detail);
    f.pill.classList.toggle("on", on === true);
    f.pill.classList.toggle("manual-selected", manual && i <= 2 && demo.selected_column === i + 1);
    f.pill.setAttribute("aria-pressed", manual && i <= 2 && demo.selected_column === i + 1 ? "true" : "false");
    f.label.textContent = manual && i <= 2 && demo.selected_column === i + 1 ? f.name + " · SELECTED" : f.name;
    f.use.setAttribute("href", on === true ? "#i-unlock" : "#i-lock");
    f.state.textContent = ": " + (on === true ? "allowed" : on === false ? "not allowed" : "unknown");
  });
  $("control-mode").textContent = source === "pico" ? (snap?.transport === "wifi" ? "LIVE WI-FI" : "LIVE USB") : source === "sim" ? "SIMULATED" : "--";
  $("manual-demo-toggle").textContent = manual ? "END MANUAL SONAR DEMO" : "ENABLE MANUAL SONAR DEMO";
  $("manual-demo-toggle").disabled = !isLive() || source !== "pico" || !snap.control_ready || hardwarePending || resetBusy ||
    (manual ? demo.drop_running === true : !$("manual-demo-confirm").checked);
  $("manual-demo-confirm").disabled = manual;
  $("manual-demo-state").textContent = !manual ? "Manual demo OFF. Normal game counters remain separate." :
    "MANUAL SONAR DEMO · MOTOR PWM LOCKED OFF · BENCH drops C1=" + (demo.counts?.[0] ?? 0) +
    ", C2=" + (demo.counts?.[1] ?? 0) + ", C3=" + (demo.counts?.[2] ?? 0) +
    ". Selected C" + (demo.selected_column || "–") + "; " +
    (demo.drop_running ? "real gate cycle running" : demo.aligned ?
    "stable echo confirmed; DROP permitted" : "move by hand to target; await 3 fresh stable echoes") +
    ". Last Pico: " + (demo.last_reason || "NONE") + ". Manual travel is never automatic movement.";
  const motion = (st && st.motion) || {};
  const target = Number.isFinite(detail.target_cm) ? detail.target_cm : null;
  const error = Number.isFinite(detail.error_cm) ? detail.error_cm : null;
  const current = motion.sonar_valid && Number.isFinite(motion.sonar_filtered_cm) ? motion.sonar_filtered_cm : null;
  const witness = detail.witness || "WAITING_FOR_POSITION";
  setText("manual-demo-position", !manual ? "Select a column to see its physical target." :
    target === null ? "SELECT C1, C2 OR C3 · carriage moved by hand only" :
    (picoFault(st) ? "FAULT — " + (motion.gp18_high ? "GP18 HIGH (pressed or disconnected)" :
       (motion.fault_bits & 1) ? "GP18 far limit latched; move away and use guarded recovery" :
       "Pico latched fault" + (Number.isInteger(motion.fault_bits) ? " bits 0x" + motion.fault_bits.toString(16) : "")) :
     motion.gp18_high === true ? "GP18 HIGH — DROP BLOCKED" :
     demo.aligned ? "ALIGNED — DROP READY" : witness === "SENSOR_UNSTABLE" ? "SENSOR UNSTABLE — DROP BLOCKED" :
      witness === "ALIGNING" ? "ALIGNING — " + (demo.stable || 0) + "/3 fresh echoes" :
      "WAITING FOR POSITION — MOVE CARRIAGE MANUALLY TO " + target.toFixed(2) + " CM") +
    " · target " + target.toFixed(2) + " cm" +
    (Number.isFinite(detail.band_min_cm) && Number.isFinite(detail.band_max_cm) ?
      " · allowed " + detail.band_min_cm.toFixed(2) + "–" + detail.band_max_cm.toFixed(2) + " cm" : "") +
    " · actual " + (current === null ? "--" : current.toFixed(2) + " cm") +
    " · signed error " + (error === null ? "--" : error.toFixed(2) + " cm") +
    " · stable " + (demo.stable || 0) + "/3");
  setText("manual-demo-drop-phase", "Physical Drop cycle: " + (manual ? detail.drop_phase || "IDLE" : "IDLE") +
    " · bench count changes after Pico reports closure; servo angle is unmeasured");
  const last = localControlResult || (snap && snap.last_control);
  $("control-result").textContent = controlPending ? "Waiting for Pico acknowledgment…" :
    last ? (last.accepted ? "Accepted by " + (source === "sim" ? "simulator" : "Pico") + ": " + last.action +
      ". Execution continues in the controller." : "Rejected: " + last.reason) : "No action sent yet.";
}

async function sendControl(action) {
  if (controlPending || !isLive()) return;
  const demo = snap?.state?.manual_demo;
  if (source === "pico" && demo?.active) {
    const mapped = {column_1: "demo_select_1", column_2: "demo_select_2", column_3: "demo_select_3", drop: "demo_drop"}[action];
    if (mapped) { await sendHardwareTest(mapped); renderFlags(snap?.state); return; }
    return;
  }
  controlPending = true;
  localControlResult = null;
  renderFlags(snap.state);
  try {
    const requestId = adminRequestId();
    const response = await fetch("/api/control", {
      method: "POST", headers: { "Content-Type": "application/json" },
      credentials: "same-origin", cache: "no-store",
      body: JSON.stringify({ action, request_id: requestId })
    });
    localControlResult = await response.json();
  } catch (e) {
    localControlResult = { accepted: false, reason: "Backend disconnected; action unconfirmed" };
  } finally {
    controlPending = false;
    renderFlags(snap ? snap.state : null);
  }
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
  setText("m-fault", st ? picoFault(st) ?
    "YES" + (Number.isInteger(m.fault_bits) ? " · bits 0x" + m.fault_bits.toString(16) : "") : "no" : null);
  setTile("tile-moving", m.moving, "info");
  setTile("tile-aligned", m.aligned, "ok");
  setTile("tile-fault", st ? picoFault(st) : null, "err");
  setText("m-distance", cm(m.distance_cm) + (m.position_estimated ? " (estimate)" : ""));
  setText("m-sonar-raw", isLive() && m.sonar_valid ? cm(m.sonar_raw_cm) : "--");
  setText("m-sonar-filtered", isLive() && m.sonar_valid ? cm(m.sonar_filtered_cm) : "--");
  setText("m-target", cm(m.target_cm) + (typeof m.target_cm === "number" &&
          typeof m.tolerance_cm === "number" ? " ± " + cm(m.tolerance_cm) : ""));
  setText("m-position-status", m.home_estimated ? "HOME_ESTIMATED by sonar; no HOME switch" :
          m.position_estimated ? "Sonar position; verify physical alignment" :
          st && m.distance_cm !== null && m.distance_cm !== undefined ? "Operator reference" : "Unreferenced");
}

// ---- real Pico bench checks and unreferenced sonar (never game controls)
const SONAR_TARGETS = [["HOME", 2.30, 0.10], ["C1", 2.90, 0.10],
                       ["C2", 9.90, 0.50], ["C3", 16.20, 0.10]];
let jogHold = null, jogTimer = null, jogRenewInFlight = false, jogLastRequest = null;
function renderHardware(st) {
  const m = (st && st.motion) || {};
  const livePico = isLive() && source === "pico" && snap.control_ready;
  const safe = (snap && snap.motor_safety) || {};
  const reset = (snap && snap.reset_status) || {};
  const resetTest = (st && st.reset_test) || {};
  const resetRunning = ["STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING"].includes(resetTest.phase);
  const bench = snap && snap.last_hardware_test;
  const dropCycleActive = bench && bench.action === "drop" && ["sent", "queued", "accepted"].includes(bench.status);
  const dropAllowed = st && ["HOMING", "IDLE"].includes(st.phase) && st.total === 0 &&
    m.moving === false && m.fault === false && m.pwm_pct === 0;
  $("test-buzzer").disabled = !livePico || hardwarePending || dropCycleActive;
  $("test-drop").disabled = !livePico || hardwarePending || dropCycleActive || resetRunning || !dropAllowed;
  if (st?.manual_demo?.active) $("test-drop").disabled = true;
  $("test-reset-status").disabled = !livePico || hardwarePending || dropCycleActive;
  $("test-reset").textContent = resetTest.ready === true ? "TEST RESET SERVO" : "TEST RESET SERVO · NOT READY";
  $("test-reset").disabled = !livePico || hardwarePending || resetTest.ready !== true ||
    !$("test-reset-confirm").checked || resetRunning || dropCycleActive;
  $("test-reset-stop").disabled = !livePico || (!resetRunning && resetTest.pwm_active !== true && resetTest.calibration_active !== true);
  const resetCalSafe = livePico && Number.isInteger(resetTest.calibration_seq) && !hardwarePending && !dropCycleActive && !resetRunning &&
    !st?.manual_demo?.active && m.moving === false && m.pwm_pct === 0 && m.fault === false &&
    m.gp18_high === false && ["HOMING", "IDLE"].includes(st?.phase) && st?.total === 0;
  $("reset-cal-start").disabled = !resetCalSafe || resetTest.calibration_active === true ||
    resetTest.pwm_active === true || !$("reset-cal-confirm").checked;
  $("reset-step-down").disabled = !resetCalSafe || resetTest.calibration_active !== true ||
    resetTest.pwm_active !== true || !Number.isInteger(resetTest.pulse_us) || resetTest.pulse_us <= 500;
  $("reset-step-up").disabled = !resetCalSafe || resetTest.calibration_active !== true ||
    resetTest.pwm_active !== true || !Number.isInteger(resetTest.pulse_us) || resetTest.pulse_us >= 1150;
  const resetMissing = [];
  if (m.moving || m.pwm_pct !== 0) resetMissing.push("motor is not stopped at PWM 0");
  if (m.gp18_high !== false) resetMissing.push("GP18 HIGH or unknown");
  if (picoFault(st)) resetMissing.push("Pico fault latched");
  if (st && !["HOMING", "IDLE"].includes(st.phase)) resetMissing.push("normal FSM is busy");
  if (st?.manual_demo?.drop_running) resetMissing.push("manual DROP cycle is running");
  if (resetTest.pwm_active && resetTest.pulse_us !== 1150) resetMissing.push("GP14 is not at 1150 µs CLOSED");
  if (!resetMissing.length) resetMissing.push("Pico gate, USB or other safety interlock not clear");
  setText("ht-reset-test-ready", !livePico ? "No live Pico" : resetTest.ready ?
    "READY FOR SUPERVISED TEST · 500 µs DOWN observed; full return not yet physically verified" :
    "NOT READY · " + resetMissing.join("; "));
  const resetSteps = Number.isInteger(resetTest.pulse_us) && resetTest.pulse_us >= 500 &&
    resetTest.pulse_us <= 1150 ? (1150 - resetTest.pulse_us) / 5 : null;
  const resetProgress = resetRunning && resetSteps !== null ?
    " · " + (resetTest.phase === "CLOSING" ? "return step " + (120 - resetSteps) :
              "down step " + resetSteps) + "/120" : "";
  setText("ht-reset-test-phase", livePico ? (resetTest.phase || "IDLE") + resetProgress +
    " · " + (resetTest.last_reason || "no Pico result") : "--");
  setText("ht-reset-test-pulse", livePico ? resetTest.pwm_active ?
    String(resetTest.pulse_us) + " µs · PWM ACTIVE (physical angle unmeasured)" : "PWM OFF · SIO LOW" : "--");
  const benchArmed = m.bench_armed === true;
  const benchRunning = m.bench_running === true;
  const strength = Number($("motor-strength").value);
  const benchSettings = {1: [10, 150], 2: [20, 250], 3: [30, 300]};
  const benchResultNames = ["NONE", "ARMED", "STARTED_A", "STARTED_B", "COMPLETED", "STOPPED",
    "REFUSED_INTERLOCK", "REFUSED_NOT_ARMED", "REFUSED_BUSY", "REFUSED_DEADTIME",
    "REFUSED_LEVEL", "REFUSED_ESCALATION", "ABORTED_FAULT", "ARM_EXPIRED"];
  const firmwareBenchReady = snap && snap.hello && snap.hello.bench_proto === 2;
  $("motor-strength").disabled = benchArmed || benchRunning || hardwarePending;
  $("motor-status").disabled = !livePico || hardwarePending;
  $("motor-arm").disabled = !livePico || !firmwareBenchReady || hardwarePending || !$("motor-unloaded-confirm").checked ||
    resetRunning ||
    st?.manual_demo?.active === true ||
    (strength > 1 && (!$("motor-no-movement-confirm").checked || (m.bench_completed_level || 0) < strength - 1)) ||
    benchRunning || m.gp18_high !== false || m.fault !== false ||
    !st || !["HOMING", "IDLE"].includes(st.phase) || st.total !== 0;
  $("motor-a").disabled = !livePico || hardwarePending || !benchArmed || benchRunning || m.bench_level !== strength;
  $("motor-b").disabled = !livePico || hardwarePending || !benchArmed || benchRunning || m.bench_level !== strength;
  $("motor-stop").disabled = !livePico;
  setText("motor-bench-mode", !livePico ? "DISCONNECTED" : benchRunning ? "RUNNING · bounded pulse" : benchArmed ? "ARMED · one pulse" : "DISARMED");
  setText("motor-bench-dir", livePico && benchRunning ? "GP17=" + m.bench_dir : "OFF / last level unknown");
  setText("motor-bench-duty", livePico && typeof m.pwm_pct === "number" ? m.pwm_pct + "%" : "--");
  setText("motor-bench-request", benchSettings[strength][0] + "% for " + benchSettings[strength][1] + " ms");
  setText("motor-bench-result", !livePico ? "--" : !firmwareBenchReady ? "New bench UF2 required" :
    (benchResultNames[m.bench_last_result] || "UNKNOWN") + " · seq " + (m.bench_result_seq ?? "--") +
    "; physical rotation requires visual confirmation");
  setText("motor-bench-limit", !livePico ? "--" : m.gp18_high === true ? "FAIL · HIGH (pressed/wire open)" :
    m.gp18_high === false ? "PASS · LOW (released)" : "UNKNOWN · no trusted reading");

  const jog = st?.manual_jog || {};
  const jogRunning = jog.phase === "MOVING";
  if (jogHold && (jog.result_seq ?? 0) > jogHold.baselineSeq &&
      ["REFUSED", "FAULT", "STOPPED", "SETTLING"].includes(jog.phase)) releaseJog();
  const jogStartAllowed = livePico && !hardwarePending && !jogHold &&
    $("jog-confirm").checked && m.moving === false && m.pwm_pct === 0 &&
    m.fault === false && m.gp18_high === false && m.sonar_valid === true &&
    Number.isFinite(m.sonar_filtered_cm) && m.sonar_filtered_cm >= 7 && m.sonar_filtered_cm <= 12 &&
    !st?.manual_demo?.active && !resetRunning && !benchRunning;
  $("jog-a").disabled = jogHold ? jogHold.letter !== "a" : !jogStartAllowed;
  $("jog-b").disabled = jogHold ? jogHold.letter !== "b" : !jogStartAllowed;
  $("jog-duty").disabled = !!jogHold || jogRunning;
  $("jog-stop").disabled = !livePico;
  setText("jog-phase", livePico ? jog.phase || "NO FIRMWARE JOG STATUS" : "DISCONNECTED");
  setText("jog-pwm", livePico ? (jog.requested_pwm_pct ?? 0) + "% requested / " +
    (m.pwm_pct ?? jog.actual_pwm_pct ?? 0) + "% actual" : "--");
  setText("jog-sonar", livePico ? cm(m.sonar_raw_cm) + " raw / " + cm(m.sonar_filtered_cm) + " filtered" : "--");
  setText("jog-start-end", livePico && jog.start_cm > 0 ? cm(jog.start_cm) + " / " + cm(jog.end_cm) : "--");
  setText("jog-delta", livePico && jog.start_cm > 0 ? (jog.delta_cm >= 0 ? "+" : "") + cm(jog.delta_cm) : "--");
  setText("jog-gp18", !livePico ? "--" : m.gp18_high ? "HIGH · STOP / WIRE OPEN" : "LOW · released");
  setText("jog-result", !livePico ? "No live Pico" : (jog.reason || "No Pico result") +
    " · seq " + (jog.result_seq ?? "--") +
    (jogLastRequest ? " · request " + jogLastRequest.status + "/" + jogLastRequest.reason : ""));

  const raw = livePico && m.sonar_valid ? m.sonar_raw_cm : null;
  const filtered = livePico && m.sonar_valid ? m.sonar_filtered_cm : null;
  setText("ht-sonar-raw", cm(raw));
  setText("ht-sonar-filtered", cm(filtered));
  setText("ht-sonar-health", !livePico ? "No live Pico reading" :
    m.sonar_valid ? "VALID · age " + m.sonar_age_ms + " ms" : "INVALID / STALE — check echo and reflector");
  const near = typeof filtered === "number" ? SONAR_TARGETS.filter(([name, target, tol]) =>
    name === "HOME" ? filtered >= 2.00 && filtered <= 2.30 :
    name === "C3" ? filtered >= 16.00 && filtered <= 16.30 : Math.abs(filtered - target) <= tol) : [];
  setText("ht-sonar-near", filtered === null ? "No valid echo" :
    near.length ? near.map(([name]) => name).join(", ") + " (echo only; GP18 must remain LOW)" : "No target band matched");
  setText("ht-reset-pwm", !livePico ? "No live Pico status" :
    reset.pwm ? reset.pwm + (reset.pulse_us ? " · " + reset.pulse_us + " µs" : "") : "Press TEST RESET STATUS");
  setText("ht-reset-cal", !livePico ? "--" : resetTest.calibration_active ?
    "ACTIVE · manual 50 µs steps; 500–999 µs EXPERIMENTAL" : "INACTIVE · first 1150 µs pulse can still jump");

  const reported = snap && snap.last_hardware_test;
  const result = reported && (reported.status === "completed" || reported.status === "refused" ||
    !localHardwareResult || reported.action === localHardwareResult.action) ? reported : localHardwareResult;
  setText("hardware-test-result", hardwarePending ? "Request sent to backend; awaiting the real Pico reply…" :
    !result ? "No bench command sent." : result.status === "sent" ?
    "Sent to Pico; no command acknowledgement yet." : result.status === "queued" ?
    "Pico queued " + result.action + ". Physical result not yet verified." :
    result.status === "accepted" && result.action?.startsWith("reset_") && result.action !== "reset_test" ?
      "Pico accepted " + result.action + ": " + result.detail + ". Actual gate angle is unmeasured." :
    result.status === "accepted" && result.action?.startsWith("demo_select_") ?
      "Pico accepted " + result.action + ". Move the carriage by hand; await 3 fresh sonar readings." :
    result.status === "accepted" ? "Pico accepted " + result.action + ". Await live sonar and terminal result." :
    result.status === "completed" ? "Pico reported COMPLETE: " + result.reason + ". " +
      (result.action?.startsWith("sub_") ? "Bench count follows Pico gate-closure report; inspect the real gate." :
       result.reason === "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED" ?
         "Only the timed PWM run completed. Check actual carriage position; DROP remains blocked." :
       ["MANUAL_HOME_OPERATOR_CONFIRMED_POSITION_UNVERIFIED",
        "MANUAL_COLUMN_OPERATOR_CONFIRMED_POSITION_UNVERIFIED"].includes(result.reason) ?
         "Starting position is operator-confirmed only; the Pico did not measure or prove it." :
       result.action?.startsWith("rail_") ? "Arrival is sonar-confirmed; inspect the real rail." :
       "Verify the gate physically returned CLOSED.") :
    result.status === "aborted" ? "Pico ABORTED: " + result.reason + ". Motor PWM commanded OFF; inspect the mechanism." :
    "Refused or unconfirmed: " + result.reason + (result.detail ? " · " + result.detail : ""));

  setText("safe-pwm", livePico && typeof m.pwm_pct === "number" ? m.pwm_pct + "%" : "--");
  setText("safe-gp18", livePico ? (m.gp18_high === true ? "HIGH — pressed or wire open" :
    m.gp18_high === false ? "LOW — released" : "unknown") : "--");
  const flag = v => v === true ? "YES" : v === false ? "NO" : "awaiting Pico diagnostic";
  setText("safe-direction", flag(livePico ? safe.direction_verified : undefined));
  setText("safe-home-end", flag(livePico ? safe.end_protection_verified : undefined));
  setText("safe-sonar", flag(livePico ? safe.sonar_targets_verified : undefined));
  setText("safe-gates", flag(livePico ? safe.gates_closed : undefined));
  const reasons = [];
  if (!livePico) reasons.push("live Pico state unavailable");
  if (st && st.phase === "HOMING") reasons.push("FSM HOMING: reference/survey incomplete");
  if (livePico && safe.direction_verified === false) reasons.push("motor direction unverified");
  if (livePico && safe.end_protection_verified === false) reasons.push("HOME-end protection unverified");
  if (livePico && safe.sonar_targets_verified === false) reasons.push("sonar targets unverified");
  if (livePico && safe.home_c1_auto_blocked === true) reasons.push("HOME/C1 near-range auto travel blocked");
  if (livePico && safe.gates_closed === false) reasons.push("gate readiness interlock open");
  if (livePico && m.sonar_valid === false) reasons.push("sonar invalid or stale");
  if (livePico && m.gp18_high === true) reasons.push("GP18 HIGH");
  if (livePico && picoFault(st)) reasons.push("Pico fault latched" +
    (Number.isInteger(m.fault_bits) ? " bits 0x" + m.fault_bits.toString(16) : ""));
  setText("safe-reason", reasons.length ? reasons.join("; ") :
    !snap || !snap.motor_safety ? "Awaiting Pico motion status" : "Refer to Pico FSM enable flags");
  const rail = st?.auto_rail || {};
  if (livePico && rail.move_id > 0 && ["TIMED_DONE", "FAULT", "STOPPED"].includes(rail.phase)) {
    const key = String(st?.boot_id) + ":" + String(rail.move_id);
    if (key !== lastTimedTerminalKey) {
      lastTimedTerminalKey = key;
      $("rail-home-confirm").checked = false;
      $("rail-column-confirm").checked = false;
      $("rail-confirm").checked = false;
      $("rail-retreat-confirm").checked = false;
    }
  }
  const railRunning = ["DEADTIME", "MOVING", "APPROACHING", "SENSOR_PAUSE", "STOPPING", "VERIFY", "PAUSE", "DROP_WAIT", "TIMED_DEADTIME", "TIMED_MOVING"].includes(rail.phase);
  const calibration = Array.isArray(rail.calibration) ? rail.calibration : [];
  const calLeftReady = calibration[1]?.[3] === 1;
  const calBothReady = calLeftReady && calibration[3]?.[3] === 1;
  const singleFar = rail.limit_mode === "SINGLE_FAR_LIMIT";
  const refPositions = [2.30, 2.90, 9.90, 16.20];
  const refValid = rail.manual_ref_valid === true;
  const refColumn = Number.isInteger(rail.manual_ref_column) ? rail.manual_ref_column : 0;
  // The firmware computes every timed route from the current (confirmed or tracked)
  // position with its own timing model (auto_rail.c); the page only displays it.
  const routeMs = Array.isArray(rail.route_ms) ? rail.route_ms : null;
  const posName = c => c === 0 ? "HOME" : "C" + c;
  const timedPlan = targetColumn => {
    if (!refValid) return {reason: "Confirm a physical starting reference with 12 V OFF"};
    if (!routeMs) return {reason: "Firmware update required (no route plans in telemetry)"};
    const milliseconds = routeMs[targetColumn];
    if (!(milliseconds > 0)) return {reason: ((rail.route_block || [])[targetColumn] || "ROUTE_UNAVAILABLE")};
    const adjustment = (rail.route_adj_ms || [])[targetColumn] || 0;
    const level = (rail.route_dir || [])[targetColumn];
    const profile = calibration[1];
    const travel = refColumn >= 0 && refColumn <= 3 ? Math.abs(refPositions[targetColumn] - refPositions[refColumn]) : null;
    return {level, travel, baseMilliseconds: milliseconds - adjustment, adjustment,
            adjustmentText: (adjustment < 0 ? "− " + (-adjustment) : "+ " + adjustment), milliseconds,
            duty: Array.isArray(profile) ? profile[0] : "--", mirror: targetColumn === 0 && level === 1};
  };
  const railBasicReady = (singleFar || rail.home_limit_installed === true && rail.gp20_high === false) &&
    (rail.home_witnessed === true || refValid) && rail.direction_verified === true &&
    m.gp18_high === false && (refValid || m.sonar_valid === true) && m.fault === false &&
    m.pwm_pct === 0 && st?.manual_demo?.active !== true && !resetBlocksRail(st) &&
    st?.auto_drop?.running !== true;
  const railReady = railBasicReady && !refValid && rail.home_witnessed === true && rail.end_verified === true &&
    rail.targets_verified === true && rail.coast_verified === true && calBothReady;
  $("rail-reference").disabled = !livePico || hardwarePending || railRunning ||
    !$("rail-home-confirm").checked || m.moving !== false || m.pwm_pct !== 0 ||
    m.gp18_high !== false || m.fault !== false || st?.manual_demo?.active === true ||
    resetBlocksRail(st) || st?.auto_drop?.running === true;
  for (const id of ["rail-manual-c1", "rail-manual-c2", "rail-manual-c3"])
    $(id).disabled = !livePico || hardwarePending || railRunning ||
      !$("rail-column-confirm").checked || m.moving !== false || m.pwm_pct !== 0 ||
      m.gp18_high !== false || m.fault !== false || st?.manual_demo?.active === true ||
      resetBlocksRail(st) || st?.auto_drop?.running === true;
  $("rail-arm").disabled = !livePico || hardwarePending || !railBasicReady || !$("rail-confirm").checked || railRunning;
  $("rail-arm").title = !refValid ? "Confirm the physical starting reference with motor 12 V OFF" :
    m.gp18_high ? "GP18 HIGH: limit pressed or NC wire open" :
    m.fault ? "Clear the Pico's latched fault" :
    st?.manual_demo?.active ? "Turn MANUAL SONAR DEMO OFF" :
    !$("rail-confirm").checked ? "Confirm clear rail and accessible 12 V cutoff" :
    "Arm one timed movement from the confirmed reference";
  const railSession = rail.phase === "ARMED" || (rail.phase === "ARRIVED" && rail.left_only === true);
  for (const [id, targetColumn] of [["rail-c1", 1], ["rail-c2", 2], ["rail-c3", 3], ["rail-home", 0]]) {
    const plan = timedPlan(targetColumn);
    const timed = refValid && (rail.timed_only === true || ["IDLE", "TIMED_DONE", "REFUSED"].includes(rail.phase));
    $(id).disabled = !livePico || hardwarePending || (timed ?
      !["IDLE", "ARMED", "TIMED_DONE", "REFUSED"].includes(rail.phase) ||
      !$("rail-confirm").checked || !!plan.reason || m.gp18_high !== false ||
      m.fault !== false || m.pwm_pct !== 0 || st?.manual_demo?.active === true ||
      resetBlocksRail(st) || st?.auto_drop?.running === true :
      !railSession || !railReady || (targetColumn <= 1 && rail.near_verified !== true));
    $(id).title = timed ? (plan.reason || "GP17=" + plan.level + " · " + plan.duty +
      "% · base " + plan.baseMilliseconds + " ms " + plan.adjustmentText +
      " ms = " + plan.milliseconds + " ms; position unverified") :
      "Confirm a physical reference and arm timed mode; full sonar route requires commissioning";
  }
  const reverseMs = rail.last_home_c2_on_ms || 0;
  const rightCal = calibration[3];
  const reverseBlock = !livePico ? "Live Pico disconnected" :
    rail.end_verified !== true ? "Independent HOME-end motor cutoff not verified" :
    rail.reverse_c2_ready !== true ? "Complete a timed HOME→C2 move first; then physically check C2" :
    !Array.isArray(rightCal) || rightCal[3] !== 1 ? "Measured RIGHT cruise profile required" :
    reverseMs <= 0 || reverseMs > 9000 ? "Outbound time exceeds 9,000 ms RIGHT watchdog" :
    Math.abs(Number(rightCal[1]) * reverseMs / 1000 + Number(rightCal[2]) - 7.60) > 0.10 ?
      "Equal-time RIGHT profile does not predict a HOME stop" :
    !$("rail-reverse-confirm").checked ? "Confirm the carriage is physically at C2 and the cutoff is accessible" :
    !$("rail-confirm").checked ? "Confirm GP18, clear rail and accessible 12 V cutoff" :
    m.gp18_high !== false || m.fault !== false || m.pwm_pct !== 0 ||
    st?.manual_demo?.active === true || resetBlocksRail(st) ||
    st?.auto_drop?.running === true ? "Motor or actuator safety interlock" : "";
  $("rail-reverse-c2").disabled = !!reverseBlock || hardwarePending || railRunning;
  $("rail-reverse-c2").title = reverseBlock || "GP17=1 RIGHT for " + reverseMs + " ms PWM-on; HOME position unverified";
  setText("rail-reverse-reason", "REVERSE C2: " + (reverseBlock ||
    "READY TO REQUEST") + " · last HOME→C2 PWM-on " + reverseMs +
    " ms · RIGHT limit 9,000 ms · equal time does not verify HOME arrival");
  for (const id of ["rail-sequence", "rail-full"])
    $(id).disabled = !livePico || hardwarePending || rail.phase !== "ARMED" || !railReady;
  setText("rail-plan-preview", !livePico ? "No live Pico" : refValid ?
    (rail.position_tracked === true ? "TRACKED POSITION " : "OPERATOR REFERENCE ") + (rail.position || posName(refColumn)) +
      " (time estimate, not sensor-verified) · " +
    [1, 2, 3, 0].map(c => {
      const plan = timedPlan(c);
      return (c ? "C" + c : "HOME") + ": " + (plan.reason ||
        "GP17=" + plan.level + " · " + plan.duty + "% · " + (plan.travel === null ? "" : cm(plan.travel) + " · ") +
        " · base " + plan.baseMilliseconds + " ms " + plan.adjustmentText +
        " ms = " + plan.milliseconds + " ms PWM-on");
    }).join(" | ") : "Confirm a physical reference to preview timed movement.");
  const gp18Return = rail.gp18_return || {};
  const gp18Text = gp18Return.state && gp18Return.state !== "NONE" ?
    " · GP18 AUTO-RETURN: " + gp18Return.state + " (tripped near " + (gp18Return.trip_at || "?") +
    (gp18Return.past_c3_ms > 0 ? ", " + gp18Return.past_c3_ms + " ms past C3" : "") +
    ", RIGHT " + (gp18Return.return_ms || 0) + " ms; fault stays latched until you clear it)" : "";
  setText("rail-timed-readiness", !livePico ? "No live Pico" : !refValid ?
    "AUTO WAITING: confirm the carriage position (HOME/C1/C2/C3) with 12 V OFF; await Pico confirmation. " +
    (rail.reason || "") + gp18Text :
    "Pico position: " + (rail.position || posName(refColumn)) + (rail.position_tracked === true ? " (tracked)" : " (operator)") +
    [0, 1, 2, 3].filter(c => c !== refColumn).map(c => " · " + (c === 0 ? "RETURN HOME" : "AUTO C" + c) + ": " +
      (timedPlan(c).reason || "READY")).join("") +
    " · no HOME-end switch: hold the 12 V cutoff · GP18/STOP and motor interlocks still apply" + gp18Text);
  // LEFT RETREAT: firmware plan from the known position -> LEFT past C3 onto GP18, then the
  // automatic RIGHT return (C3->HOME time + measured time past C3).
  const seekMs = rail.seek_ms > 0 ? rail.seek_ms : 0;
  const seekBlock = !livePico ? "Live Pico disconnected" :
    !refValid ? "Confirm or reach a known position (HOME/C1/C2/C3) first" :
    !("seek_ms" in rail) ? "Firmware update required (no LEFT RETREAT plan in telemetry)" :
    !seekMs ? (rail.seek_block || "LEFT RETREAT unavailable") :
    !["IDLE", "ARMED", "TIMED_DONE", "REFUSED"].includes(rail.phase) ? "Rail busy or faulted" :
    m.gp18_high !== false ? "GP18 HIGH: release the switch / check the NC wire" :
    m.fault !== false ? "Clear the Pico's latched fault" :
    m.pwm_pct !== 0 || st?.manual_demo?.active === true || resetBlocksRail(st) ||
    st?.auto_drop?.running === true ? "Motor or actuator safety interlock" :
    !$("rail-confirm").checked ? "Confirm clear rail and accessible 12 V cutoff" :
    !$("rail-retreat-confirm").checked ? "Confirm the GP18 LEFT RETREAT checkbox" : "";
  $("rail-retreat").disabled = !!seekBlock || hardwarePending;
  $("rail-retreat").title = seekBlock || "GP17=0 LEFT from " + (rail.position || posName(refColumn)) +
    " for at most " + seekMs + " ms (to C3 + ≤6000 ms search) until GP18; then RIGHT C3→HOME + time past C3";
  setText("rail-retreat-reason", "LEFT RETREAT: " + (seekBlock || "READY") +
    (seekMs ? " · from " + (rail.position || posName(refColumn)) + " LEFT ≤ " + seekMs +
      " ms until GP18, then automatic RIGHT C3→HOME + measured time past C3 (fault stays latched)" : "") +
    (rail.seeking === true ? " · SEEKING GP18 NOW" : ""));
  $("rail-stop").disabled = !livePico;
  const jogForCal = st?.manual_jog || {};
  const calBlocks = [];
  if (!livePico) calBlocks.push("live Pico disconnected");
  if (!$("rail-confirm").checked) calBlocks.push("confirm GP18, clear rail and accessible 12 V cutoff");
  if (railRunning) calBlocks.push("rail movement active");
  if (st?.manual_demo?.active) calBlocks.push("turn manual sonar demo off");
  if (m.pwm_pct !== 0) calBlocks.push("motor PWM must be zero");
  if (m.gp18_high !== false) calBlocks.push("GP18 must be LOW");
  if (m.fault !== false) calBlocks.push("clear the actual Pico fault");
  if (m.sonar_valid !== true) calBlocks.push("fresh valid sonar required");
  const calReady = calBlocks.length === 0 && !hardwarePending;
  $("rail-cal-guide").disabled = !calReady;
  const calSaveBlocks = [];
  if (!livePico) calSaveBlocks.push("live Pico disconnected");
  if (!$("rail-confirm").checked) calSaveBlocks.push("confirm physical cutoff and clear rail");
  if (hardwarePending || railRunning) calSaveBlocks.push("wait for active command or rail movement");
  if (m.pwm_pct !== 0 || jogForCal.phase === "MOVING" || jogForCal.phase === "SETTLING")
    calSaveBlocks.push("motor output and jog must be stopped");
  if (m.gp18_high !== false) calSaveBlocks.push("GP18 must be LOW");
  if (m.fault !== false) calSaveBlocks.push("clear the actual Pico fault");
  if (st?.auto_drop?.running || ["OPENING", "HOLDING", "CLOSING"].includes(st?.reset_test?.phase))
    calSaveBlocks.push("wait for actuator cycle to finish");
  if (!calibration.some(c => c?.[3] === 1)) calSaveBlocks.push("measured speed profile required");
  if (rail.calibration_saved === true) calSaveBlocks.push("profile already saved");
  $("rail-cal-save").disabled = calSaveBlocks.length !== 0;
  $("rail-cal-save").title = calSaveBlocks.length ? calSaveBlocks.join("; ") : "Save measured speed to Pico flash";
  const jogCapture = jogForCal.phase === "STOPPED" ?
    "Last settled jog: GP17=" + jogForCal.dir_level + ", " + (jogForCal.motor_on_ms ?? 0) +
    " ms, " + deltaCm(jogForCal.delta_cm) + ", " + (jogForCal.settle_echoes ?? 0) +
    " settled echoes, spread " + cm2(jogForCal.settle_spread_cm) + ". " : "";
  setText("rail-cal-eligibility", calBlocks.length ? "CALIBRATION BLOCKED: " + calBlocks.join("; ") :
    (rail.calibration_armed ? "CAPTURE ARMED. " : "Capture disarmed. ") + jogCapture +
    "Pico: " + (rail.calibration_reason || "NO_MEASURED_JOG") +
    (rail.calibration_saved ? " · SAVED IN FLASH" : " · UNSAVED"));
  $("rail-cal-eligibility").textContent += calSaveBlocks.length ?
    " | SAVE BLOCKED: " + calSaveBlocks.join("; ") : " | SAVE READY";
  setText("rail-phase", livePico ? rail.phase || "--" : "DISCONNECTED");
  setText("rail-distance", livePico && m.sonar_valid ? cm(m.sonar_filtered_cm) : "--");
  setText("rail-target", livePico && rail.target_cm > 0 ? cm(rail.target_cm) + " ± " + cm(rail.tolerance_cm) : "--");
  setText("rail-error", livePico && rail.target_cm > 0 && m.sonar_valid ? cm(rail.error_cm) : "--");
  setText("rail-output", livePico ? (m.pwm_pct ? "GP17=" + (m.direction > 0 ? "1 RIGHT" : "0 LEFT") : "OFF") +
    " · " + (m.pwm_pct ?? 0) + "%" : "--");
  const railMissing = [];
  if (!singleFar && !rail.home_limit_installed) railMissing.push("GP20 missing in TWO LIMIT mode");
  if (!rail.home_witnessed) railMissing.push("fresh HOME sonar witness missing");
  if (!rail.direction_verified) railMissing.push("rail direction unverified");
  if (!rail.end_verified) railMissing.push("independent end cutoff unverified");
  if (!rail.targets_verified) railMissing.push("sonar targets unverified");
  if (!rail.coast_verified) railMissing.push("stopping distance unverified");
  if (!rail.near_verified) railMissing.push("HOME/C1 near-range stopping unverified");
  if (!calLeftReady) railMissing.push("measured LEFT cruise time calibration missing");
  if (!calBothReady) railMissing.push("full route also needs measured RIGHT speed calibration");
  const requestedFullRoute = ["rail_sequence", "rail_full",
    "rail_retreat", "sub_arm", "sub_c1", "sub_c2", "sub_c3",
    "sub_sequence", "sub_full"].includes(snap?.last_hardware_test?.action);
  const railArmMissing = [];
  if (st?.manual_demo?.active) railArmMissing.push("turn MANUAL SONAR DEMO OFF");
  if (resetBlocksRail(st)) railArmMissing.push("disarm GP14 reset calibration after its test");
  if (st?.auto_drop?.running) railArmMissing.push("wait for DROP closure");
  if (m.pwm_pct !== 0) railArmMissing.push("motor PWM must be zero");
  setText("rail-reason", livePico ? (rail.reason || "IDLE") +
    (railArmMissing.length ? " · ARM BLOCKED: " + railArmMissing.join("; ") : "") +
    (requestedFullRoute && railMissing.length ? " · FULL ROUTES BLOCKED: " + railMissing.join("; ") : "") : "No live Pico");
  setText("rail-home-switch", !livePico ? "--" : singleFar ? "SINGLE FAR LIMIT · GP18 only" :
    rail.gp20_high ? "TWO LIMITS · GP20 HIGH" : "TWO LIMITS · GP20 LOW");
  setText("rail-home-ref", !livePico ? "--" : refValid ?
    "MANUALLY CONFIRMED " + (refColumn ? "C" + refColumn : "HOME") +
    " at nominal " + cm(refPositions[refColumn]) + " (not sensor-verified); one timed move only" : rail.home_witnessed ?
    "SONAR WITNESSED " + cm(rail.home_ref_cm) + " · accepted HOME band 2.00–2.30 cm (not switch confirmed)" :
    "NOT RECORDED · accepted HOME band 2.00–2.30 cm");
  setText("rail-coast", livePico && Number.isFinite(rail.post_stop_change_cm) ?
    cm(rail.post_stop_change_cm) + " (includes sonar noise; measure repeatedly)" : "--");
  const sonar = st?.sonar_detail || {};
  setText("rail-sonar-quality", livePico ?
    (sonar.status || "UNKNOWN") + " · raw " + cm2(sonar.raw_cm) +
    " / filtered " + cm2(sonar.filtered_cm) + " · age " +
    (Number.isFinite(sonar.age_ms) ? sonar.age_ms + " ms" : "--") : "--");
  setText("rail-home-window", livePico ?
    "baseline " + cm2(sonar.home_baseline_cm) + " · " +
    (rail.home_inliers ?? 0) + "/" + (rail.home_samples ?? 0) +
    " inliers · spread " + cm2(rail.home_spread_cm) : "--");
  const origin = !rail.last_reason ? "NONE" : rail.last_reason === "STOP_COMMAND_FROM_LINK" ?
    "LINK STOP (operator or backend; see web request)" : rail.last_reason === "FAR_LIMIT_TRIGGERED" ?
    "GP18 LIMIT" : ["MOVE_TIMEOUT"].includes(rail.last_reason) ? "MOTOR WATCHDOG" :
    /SONAR|DIRECTION|PROGRESS/.test(rail.last_reason) ? "SONAR / MOTION SAFETY" : "AUTO RAIL";
  setText("rail-last-move", livePico && rail.move_id ?
    "Pico #" + rail.move_id + " C" + rail.column + " · " +
    (rail.move_start_cm > 0 ? cm2(rail.move_start_cm) : "sonar unavailable") +
    " → " + (rail.move_end_cm > 0 ? cm2(rail.move_end_cm) : "sonar unavailable") +
    " (" + (rail.move_start_cm > 0 && rail.move_end_cm > 0 ? deltaCm(rail.move_delta_cm) : "change unavailable") + ") · target " +
    cm2(rail.target_cm) + " · GP17=" + rail.move_dir_gp17 + " · " +
    (rail.last_phase || "--") + " / " + (rail.last_reason || "IN PROGRESS") +
    " · " + origin : "No automatic move yet");
  setText("rail-duty-history", livePico ?
    "cruise " + (rail.cruise_pwm_pct ?? "--") + "% / approach " +
    (rail.approach_pwm_pct ?? "--") + "% · max actual " +
    (rail.max_actual_pwm_pct ?? "--") + "% · motor on " +
    (rail.motor_on_ms ?? "--") + " ms" : "--");
  setText("rail-time-position", livePico ?
    "REAL " + (m.sonar_valid ? cm2(m.sonar_filtered_cm) : "UNAVAILABLE") +
    " / TIME ESTIMATE " + cm2(rail.estimated_time_position_cm) +
    " (unverified estimate)" + (rail.timed_only || rail.phase === "TIMED_DONE" ?
      " | TIME-ONLY TRIAL; position unverified; no DROP" : "") : "--");
  setText("rail-time-plan", livePico ?
    "travel " + cm2(rail.planned_travel_cm) + " · base " + (rail.planned_cruise_ms ?? "--") +
    " ms · approach " + (rail.planned_approach_ms ?? "--") +
    " ms · ramp reserve " + (rail.planned_ramp_ms ?? "--") +
    " ms · adjustment +" + (rail.planned_adjustment_ms ?? "--") +
    " ms = " + (rail.planned_motor_on_ms ?? "--") + " ms / watchdog " +
    (rail.watchdog_ms ?? "--") + " ms; actual " + (rail.motor_on_ms ?? "--") +
    " ms; coast " + cm2(rail.planned_coast_cm) +
    (rail.timed_only || rail.phase === "TIMED_DONE" ?
      " · ramp included in measured effective speed" :
      rail.approach_profile_used ? " · measured approach profile" :
      " · measured cruise duty throughout") : "--");
  setText("rail-calibration", livePico ? [0, 1].map(level =>
    "GP17=" + level + " " + ["approach", "cruise"].map(role => {
      const c = calibration[level * 2 + (role === "cruise" ? 1 : 0)];
      return role + " " + (Array.isArray(c) && c[3] === 1 ? c[0] + "% / " + c[1].toFixed(2) +
        " cm/s / coast " + cm2(c[2]) : "UNMEASURED");
    }).join(", ")).join(" · ") + (rail.calibration_saved ? " · SAVED FLASH" : " · UNSAVED") +
    " · single-run estimates; repeat to check consistency" : "--");
  const webRail = snap?.last_hardware_test;
  setText("rail-web-request", livePico && webRail?.action?.startsWith("rail_") ?
    (webRail.request_id || "no browser ID") + " · " + (webRail.source || "BACKEND") +
    " · " + (webRail.reason || webRail.status || "--") : "--");
  $("sub-arm").disabled = !livePico || hardwarePending || !railReady || !$('rail-confirm').checked || railRunning;
  for (const id of ["sub-c1", "sub-c2", "sub-c3", "sub-sequence", "sub-full"])
    $(id).disabled = !livePico || hardwarePending || rail.phase !== "ARMED" ||
      (["sub-c1", "sub-full"].includes(id) && rail.near_verified !== true);
  $("sub-stop").disabled = !livePico;
  setText("sub-phase", livePico ? rail.phase || "IDLE" : "DISCONNECTED");
  setText("sub-progress", livePico ? (rail.sequence_step || 0) + " / " + (rail.sequence_kind === 4 ? 5 : rail.sequence_kind === 3 ? 3 : 1) : "--");
  setText("sub-drop", livePico ? (st?.auto_drop?.running ? st.auto_drop.phase : st?.auto_drop?.ok ? "CLOSED AND COUNTED" : st?.auto_drop?.reason || "IDLE") : "--");
  setText("sub-sonar", livePico ? cm(m.sonar_filtered_cm) + " / " + cm(rail.target_cm) + " ± " + cm(rail.tolerance_cm) : "--");
  setText("sub-output", livePico ? (m.pwm_pct ? "GP17=" + (m.direction > 0 ? "1 RIGHT" : "0 LEFT") : "OFF") + " · " + (m.pwm_pct ?? 0) + "%" : "--");
  setText("sub-reason", livePico ? rail.reason || "IDLE" : "No live Pico");
}

async function sendHardwareTest(action) {
  if ((hardwarePending && action !== "motor_stop" && action !== "reset_stop" && action !== "rail_stop" && action !== "sub_stop") || !isLive() || source !== "pico") return;
  const requestTicket = {};
  hardwarePending = requestTicket;
  localHardwareResult = null;
  renderHardware(snap.state);
  renderFlags(snap.state);
  try {
    const response = await fetch("/api/hardware-test", {
      method: "POST", headers: { "Content-Type": "application/json" },
      credentials: "same-origin", cache: "no-store",
      body: JSON.stringify({ action, request_id: adminRequestId(), strength: Number($("motor-strength").value),
        confirmed_unloaded: action === "motor_arm" && $("motor-unloaded-confirm").checked,
        confirmed_no_movement: action === "motor_arm" && $("motor-no-movement-confirm").checked,
        confirmed_manual: action === "demo_on" && $("manual-demo-confirm").checked,
        confirmed_reset: action === "reset_test" ? $("test-reset-confirm").checked :
          action === "reset_cal_start" && $("reset-cal-confirm").checked,
        confirmed_rail: (action === "rail_reference" || action === "rail_manual_home") ? $("rail-home-confirm").checked :
          (["rail_manual_c1", "rail_manual_c2", "rail_manual_c3"].includes(action) ?
            $("rail-column-confirm").checked :
          ((action === "rail_arm" || action === "rail_c1" || action === "rail_c2" ||
            action === "rail_c3" || action === "rail_home" || action === "sub_arm" ||
            action === "rail_reverse_c2" && $("rail-reverse-confirm").checked ||
            action === "rail_cal_approach" || action === "rail_cal_cruise" ||
            action === "rail_calibrate" || action === "rail_cal_save") && $("rail-confirm").checked ||
           action === "rail_retreat" && $("rail-retreat-confirm").checked && $("rail-confirm").checked)) })
    });
    const result = await response.json();
    if (hardwarePending === requestTicket) localHardwareResult = result;
  } catch (e) {
    if (hardwarePending === requestTicket)
      localHardwareResult = { action, accepted: false, status: "unconfirmed", reason: "Backend disconnected" };
  } finally {
    if (hardwarePending === requestTicket) hardwarePending = false;
    renderHardware(snap ? snap.state : null);
    renderFlags(snap ? snap.state : null);
  }
}
$("test-buzzer").addEventListener("click", () => sendHardwareTest("buzzer"));
$("test-drop").addEventListener("click", () => sendHardwareTest("drop"));
$("test-reset").addEventListener("click", () => sendHardwareTest("reset_test"));
$("test-reset-stop").addEventListener("click", () => sendHardwareTest("reset_stop"));
$("test-reset-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("test-reset-status").addEventListener("click", () => sendHardwareTest("reset_status"));
$("reset-cal-start").addEventListener("click", () => sendHardwareTest("reset_cal_start"));
$("reset-step-down").addEventListener("click", () => sendHardwareTest("reset_step_down"));
$("reset-step-up").addEventListener("click", () => sendHardwareTest("reset_step_up"));
$("reset-cal-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("motor-unloaded-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("motor-no-movement-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("motor-strength").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("motor-status").addEventListener("click", () => sendHardwareTest("motor_status"));
$("motor-arm").addEventListener("click", () => sendHardwareTest("motor_arm"));
$("motor-a").addEventListener("click", () => sendHardwareTest("motor_a"));
$("motor-b").addEventListener("click", () => sendHardwareTest("motor_b"));
$("motor-stop").addEventListener("click", () => sendHardwareTest("motor_stop"));
async function postJog(action, hold, duty = 0, confirmed = false) {
  try {
    const response = await fetch("/api/jog", { method: "POST", credentials: "same-origin",
      cache: "no-store", keepalive: action === "stop" || action === "release",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({action, hold_id: hold, duty, confirmed}) });
    const result = await response.json();
    jogLastRequest = result;
    renderHardware(snap ? snap.state : null);
    return result;
  } catch (_) {
    jogLastRequest = {status: "unconfirmed", reason: "BACKEND_UNREACHABLE"};
    renderHardware(snap ? snap.state : null);
    return jogLastRequest;
  }
}
function releaseJog() {
  const hold = jogHold;
  if (jogTimer) { clearInterval(jogTimer); jogTimer = null; }
  jogHold = null;
  if (hold) void postJog("release", hold.id);
  renderHardware(snap ? snap.state : null);
}
async function beginJog(letter, event) {
  const button = $("jog-" + letter);
  if (button.disabled || jogHold) return;
  event.preventDefault();
  button.setPointerCapture(event.pointerId);
  const hold = {id: adminRequestId(), letter, duty: Number($("jog-duty").value),
    baselineSeq: snap?.state?.manual_jog?.result_seq ?? 0};
  jogHold = hold;
  renderHardware(snap ? snap.state : null);
  const started = await postJog("start_" + letter, hold.id, hold.duty, $("jog-confirm").checked);
  if (jogHold !== hold) { void postJog("release", hold.id); return; }
  if (started.status !== "sent") { releaseJog(); return; }
  jogTimer = setInterval(async () => {
    if (jogHold !== hold || jogRenewInFlight) return;
    jogRenewInFlight = true;
    const renewed = await postJog("renew", hold.id);
    jogRenewInFlight = false;
    if (jogHold === hold && renewed.status !== "sent" && renewed.status !== "throttled") releaseJog();
  }, 80);
}
for (const letter of ["a", "b"]) {
  $("jog-" + letter).addEventListener("pointerdown", event => void beginJog(letter, event));
  for (const name of ["pointerup", "pointercancel", "lostpointercapture"])
    $("jog-" + letter).addEventListener(name, releaseJog);
}
$("jog-stop").addEventListener("click", () => {
  const hold = jogHold;
  if (jogTimer) { clearInterval(jogTimer); jogTimer = null; }
  jogHold = null;
  void postJog("stop", hold?.id || adminRequestId());
  renderHardware(snap ? snap.state : null);
});
$("jog-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
window.addEventListener("blur", releaseJog);
window.addEventListener("pagehide", releaseJog);
document.addEventListener("visibilitychange", () => { if (document.hidden) releaseJog(); });
$("rail-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("rail-reverse-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("rail-home-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("rail-column-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
$("rail-retreat-confirm").addEventListener("change", () => renderHardware(snap ? snap.state : null));
for (const [id, action] of [["rail-arm", "rail_arm"], ["rail-c1", "rail_c1"],
                           ["rail-cal-guide", "rail_calibrate"],
                           ["rail-cal-save", "rail_cal_save"],
                           ["rail-c2", "rail_c2"], ["rail-reverse-c2", "rail_reverse_c2"], ["rail-c3", "rail_c3"],
                           ["rail-sequence", "rail_sequence"], ["rail-stop", "rail_stop"],
                           ["rail-reference", "rail_manual_home"], ["rail-home", "rail_home"],
                           ["rail-manual-c1", "rail_manual_c1"], ["rail-manual-c2", "rail_manual_c2"],
                           ["rail-manual-c3", "rail_manual_c3"],
                           ["rail-full", "rail_full"], ["rail-retreat", "rail_retreat"]])
  $(id).addEventListener("click", () => sendHardwareTest(action));
for (const [id, action] of [["sub-arm", "sub_arm"], ["sub-c1", "sub_c1"],
                           ["sub-c2", "sub_c2"], ["sub-c3", "sub_c3"],
                           ["sub-sequence", "sub_sequence"], ["sub-full", "sub_full"],
                           ["sub-stop", "sub_stop"]])
  $(id).addEventListener("click", () => sendHardwareTest(action));
$("manual-demo-confirm").addEventListener("change", () => renderFlags(snap ? snap.state : null));
$("manual-demo-toggle").addEventListener("click", () => sendHardwareTest(snap?.state?.manual_demo?.active ? "demo_off" : "demo_on"));

// ---- camera check
function renderCamera(last) {
  const v = snap ? snap.validation : null;
  setText("v-ready", !snap ? null : snap.camera_readiness === "DISABLED" ?
          "Camera disabled; validation returns ERROR" :
          snap.camera_readiness === "NOT_VERIFIED" ? "Real camera calibration not verified" : snap.camera_readiness);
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

// play.js loads after this file; start once both are in.
window.addEventListener("DOMContentLoaded", boot);

// ---- live camera (backend/camera_watch.py). Display only: the machine gets its answer from the camera check.
const LIVE_STATE = {
  CORRECT:      ["Puzzle looks CORRECT", "ok"],
  NOT_CORRECT:  ["Puzzle is NOT correct", "warn"],
  UNCERTAIN:    ["Not sure", ""],
  CAMERA_ERROR: ["Camera problem", "err"],
};
const LIVE_CELL = { pass: ["right card", "is-pass"], wrong: ["wrong or missing", "is-wrong"], uncertain: ["not sure", "is-unsure"] };
let liveCells = null;

function renderLiveCamera() {
  const v = wsOpen && snap ? snap.vision : null;             // no connection: show nothing old
  if (!liveCells) {
    liveCells = [];
    for (let i = 1; i <= 9; i++) {
      const li = document.createElement("li");
      const n = document.createElement("b");
      const t = document.createElement("span");
      n.textContent = String(i);
      li.append(n, t);
      $("lv-cells").append(li);
      liveCells.push({ li, t });
    }
  }
  const cam = $("lv-camera");
  cam.textContent = !wsOpen ? "no connection" : !snap ? "--" : !v ? "live camera off"
    : v.camera === "LIVE" ? "camera live" : "camera " + v.camera.toLowerCase();
  setChip(cam, !v ? "" : v.camera === "LIVE" ? "ok" : v.camera === "OPENING" ? "info" : "err");
  $("lv-unverified").hidden = !v || v.verified === true;
  const meta = (v && LIVE_STATE[v.state]) || ["--", ""];
  $("lv-state").textContent = meta[0];
  $("lv-state").className = "live-state" + (meta[1] ? " is-" + meta[1] : "");
  setText("lv-reason", v ? v.reason : null);
  const covered = v ? v.cells.filter(c => c.visible < 0.75).map(c => c.cell + " (" + Math.round(100 * (1 - c.visible)) + "% covered)") : [];
  $("lv-glare").hidden = !(v && v.glare);
  $("lv-glare-text").textContent = "Strong reflection on cell " + covered.join(", ");
  setText("lv-mirrored", !v || v.mirrored === null ? null : yesNo(v.mirrored));
  setText("lv-speed", !v || !v.fps ? null : v.fps + " per second, " + v.ms_per_picture + " ms each");
  for (let i = 0; i < 9; i++) {
    const c = v ? v.cells.find(x => x.cell === i + 1) : null;
    const m = (c && LIVE_CELL[c.status]) || ["--", ""];
    liveCells[i].li.className = m[1];
    liveCells[i].li.title = c ? c.reason : "";
    liveCells[i].t.textContent = m[0];
  }
}
