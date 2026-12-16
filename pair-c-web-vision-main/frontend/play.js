"use strict";
/*
  play.js - PLAY tab (Tab 1): the player's arcade game. Loaded after app.js and uses its helpers
  ($, snap, isLive, showView, connectWs, render, openDashboard, getStarted).

  The Pico owns the game: per-column counts, the 3-per-column limit, and the 9/9 -> 5 s -> HOME
  run (auto_rail.game in the telemetry). This page only shows that state and asks for one action
  at a time. Only ONE phone (the "player phone" session) may send game actions; the backend
  enforces it. The browser keeps no counters: only UI choices (which tab, "PLAY" pressed).
*/

const TAB_KEY = "pairc_tab";
const RAIL_BUSY = ["DEADTIME", "MOVING", "APPROACHING", "STOPPING", "VERIFY", "SENSOR_PAUSE", "PAUSE",
                   "DROP_WAIT", "TIMED_DEADTIME", "TIMED_MOVING", "HOME_CHECK"];
// PLAY refused because the Pico needs a fresh HOME check by the ride operator: keep waiting.
const PLAY_WAIT_REASONS = ["ASK_THE_OPERATOR_TO_CONFIRM_HOME", "GAME_START_REQUIRES_CONFIRMED_POSITION_USE_ADMIN"];
const OPERATOR_WAIT_TEXT = "The ride operator is checking the carriage is at HOME. Your round starts right after!";
const PLAY_TEXT = {
  ASK_THE_OPERATOR_TO_CONFIRM_HOME: OPERATOR_WAIT_TEXT,
  GAME_START_REQUIRES_CONFIRMED_POSITION_USE_ADMIN: OPERATOR_WAIT_TEXT,
  PUZZLE_CHECK_NOT_FINISHED: "Wait a moment, the camera is still checking your puzzle.",
  PUZZLE_ALREADY_CLEARING: "The puzzle is being cleared. Stand clear of the gate!",
  ROUND_NOT_COMPLETE: "The round is not finished yet.",
  CARRIAGE_NOT_RESTING_AT_HOME: "The carriage must be resting at HOME first. Ask the ride operator.",
  RESET_TEST_SAFETY_INTERLOCK: "The safety check said not now. The ride operator will take a look.",
  RESET_CYCLE_DID_NOT_FINISH: "Clearing the puzzle did not finish. Ask the ride operator.",
  GAME_NOT_ACTIVE_ASK_THE_OPERATOR: "The round hasn't started yet. Ask the ride operator!",
  RAIL_BUSY_WAIT: "Hold on, the ride is still moving.",
  RAIL_RETURNING_HOME: "The rail is heading HOME. Stand clear!",
  COLUMN_FULL_CHOOSE_ANOTHER: "That column is full! Pick another column.",
  GAME_COLUMN_FULL_CHOOSE_ANOTHER: "That column is full! Pick another column.",
  ALREADY_AT_THIS_COLUMN: "You're already here. Press DROP when ready!",
  TIMED_TARGET_EQUALS_MANUAL_REFERENCE: "You're already here. Press DROP when ready!",
  GAME_DROP_REQUIRES_CARRIAGE_AT_A_COLUMN: "Ride to a column first, then DROP.",
  GAME_DROP_SAFETY_INTERLOCK: "The safety check said not now. The ride operator will take a look.",
  TIMED_MOVE_SAFETY_INTERLOCK: "The safety check said not now. The ride operator will take a look.",
  GAME_DROP_REFUSED_OR_ABORTED: "That drop didn't go through. Try DROP again.",
  GAME_AUTO_HOME_COUNTDOWN_WAIT: "The rail is about to go HOME. Stand clear!",
  BUSY: "One moment, still working on your last request.",
  RATE_LIMIT: "Easy, champ! Wait a second and try again.",
  LIVE_PICO_REQUIRED: "The ride is offline right now.",
  REAL_PICO_REQUIRED: "The ride is offline right now.",
  NOT_THE_PLAYER_PHONE: "This phone is not the controller any more.",
  PICO_REPLY_TIMEOUT: "The ride didn't answer. Try again.",
  STOP_COMMAND_FROM_LINK: "Rail stopped. The ride operator will restart the round.",
};

let isPlayer = false;       // this browser session holds the one player-phone lock (backend says)
let lockHeld = false;       // some session holds it
let lastLockHeld = null;
let playEntered = false;    // the player is inside the running round (UI only)
let playWaiting = false;    // PLAY pressed; enter the round as soon as the Pico reports it active
let playPending = false;
let playMsg = "";
let playMsgAt = 0;
let opPending = false;
let opMsg = "";
let countdownEnd = null;    // display only: the Pico alone decides when the rail moves
let countdownTimer = null;

function friendly(reason) {
  if (!reason) return "";
  return PLAY_TEXT[reason] || String(reason).replace(/_/g, " ").toLowerCase();
}
function getTab() { try { return sessionStorage.getItem(TAB_KEY); } catch (e) { return null; } }
function setTab(t) { try { sessionStorage.setItem(TAB_KEY, t); } catch (e) { /* private mode */ } }
function newRequestId() {
  if (window.crypto && crypto.randomUUID) return crypto.randomUUID();
  // iOS < 15.4 has no randomUUID: build a v4 UUID from getRandomValues.
  const b = crypto.getRandomValues(new Uint8Array(16));
  b[6] = (b[6] & 0x0f) | 0x40; b[8] = (b[8] & 0x3f) | 0x80;
  const h = Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
  return h.slice(0, 8) + "-" + h.slice(8, 12) + "-" + h.slice(12, 16) + "-" + h.slice(16, 20) + "-" + h.slice(20);
}

// ------------------------------------------------------------------ tabs and the player lock
async function refreshRole() {
  try {
    const r = await fetch("/api/game/me", { cache: "no-store", credentials: "same-origin" });
    if (r.status === 200) {
      const j = await r.json();
      isPlayer = j.player === true;
      lockHeld = j.held === true;
    }
  } catch (e) { /* keep the last answer */ }
  $("tab-admin").hidden = isPlayer;       // the player phone never sees the admin page
  if (isPlayer && !playOpen && !$("tabs").hidden) selectTab("play");
}

async function enterApp() {
  await refreshRole();
  selectTab(isPlayer ? "play" : (getTab() === "admin" ? "admin" : "play"));
}

function selectTab(name) {
  if (name === "admin" && isPlayer) name = "play";
  setTab(name);
  $("tab-play").setAttribute("aria-selected", name === "play" ? "true" : "false");
  $("tab-admin").setAttribute("aria-selected", name === "admin" ? "true" : "false");
  if (name === "play") {
    dashboardOpen = false;
    playOpen = true;
    showView("view-play");
    connectWs();
    render();
  } else {
    playOpen = false;
    if (getStarted()) openDashboard(); else { showView("view-welcome"); $("start").focus(); }
  }
}
$("tab-play").addEventListener("click", () => selectTab("play"));
$("tab-admin").addEventListener("click", () => selectTab("admin"));

$("play-claim-btn").addEventListener("click", async () => {
  $("play-claim-msg").textContent = "";
  try {
    const r = await fetch("/api/game/claim", { method: "POST", cache: "no-store", credentials: "same-origin" });
    const j = await r.json();
    if (!j.ok) $("play-claim-msg").textContent = j.reason === "ANOTHER_PHONE_IS_PLAYING" ?
      "Another phone is already the controller." : friendly(j.reason);
  } catch (e) { $("play-claim-msg").textContent = "Cannot reach the laptop."; }
  await refreshRole();
  renderPlay();
});
// PLAY / PLAY AGAIN: enter a running round, or ask the Pico to start one. If the Pico has no
// fresh confirmed position the operator panel is told and the phone waits (no player override).
// "again" (result page): the laptop clears the puzzle with the reset servo first, then starts the round.
async function pressPlay(kind) {
  const g = snap && snap.state && snap.state.auto_rail ? snap.state.auto_rail.game : null;
  if (g && g.active === true) { playEntered = true; renderPlay(); return; }
  playWaiting = true;
  const j = await sendPlay(kind === "again" ? "again" : "start");
  if (j && j.reason === "GAME_ALREADY_ACTIVE") { playEntered = true; playMsg = ""; }
  else if (!j || (!j.accepted && !PLAY_WAIT_REASONS.includes(j.reason))) playWaiting = false;
  renderPlay();
}
$("play-start").addEventListener("click", () => pressPlay("start"));
$("play-again").addEventListener("click", () => pressPlay("again"));

// ------------------------------------------------------------------ player actions (one at a time)
async function sendPlay(action) {
  if (playPending || !isPlayer || !isLive()) return null;
  let j = null;
  playPending = true;
  playMsg = "";
  renderPlay();
  try {
    const r = await fetch("/api/game", {
      method: "POST", headers: { "Content-Type": "application/json" },
      credentials: "same-origin", cache: "no-store",
      body: JSON.stringify({ action, request_id: newRequestId() }),
    });
    j = await r.json();
    playMsg = j.accepted ? "" : friendly(j.reason);
    if (j.reason === "NOT_THE_PLAYER_PHONE") await refreshRole();
  } catch (e) {
    playMsg = "Cannot reach the laptop. Try again.";
  } finally {
    playMsgAt = Date.now();
    playPending = false;
    renderPlay();
  }
  return j;
}
for (const n of [1, 2, 3]) $("play-col-" + n).addEventListener("click", () => sendPlay("c" + n));
$("play-drop").addEventListener("click", () => sendPlay("drop"));
$("play-stop").addEventListener("click", () => sendPlay("stop"));

// ------------------------------------------------------------------ operator (any non-player session)
async function sendOperator(action) {
  if (opPending) return;
  opPending = true;
  opMsg = "Sending…";
  renderPlay();
  try {
    let r;
    if (action === "release") {
      r = await fetch("/api/game/release", { method: "POST", cache: "no-store", credentials: "same-origin" });
    } else {
      r = await fetch("/api/hardware-test", {
        method: "POST", headers: { "Content-Type": "application/json" },
        credentials: "same-origin", cache: "no-store",
        body: JSON.stringify({ action, request_id: newRequestId(),
                               confirmed_rail: action === "rail_game_start" && $("op-confirm").checked }),
      });
    }
    const j = await r.json();
    opMsg = action === "release" ? (j.ok ? "Player phone released." : friendly(j.reason)) :
      (j.accepted ? "OK: " : "Refused: ") + (j.reason || "") ;
    if (action === "rail_game_start" && j.accepted) $("op-confirm").checked = false;
  } catch (e) {
    opMsg = "Backend disconnected.";
  } finally {
    opPending = false;
    await refreshRole();
    renderPlay();
  }
}
$("op-start").addEventListener("click", () => sendOperator("rail_game_start"));
$("op-end").addEventListener("click", () => sendOperator("rail_game_end"));
$("op-stop").addEventListener("click", () => sendOperator("rail_stop"));
$("op-release").addEventListener("click", () => sendOperator("release"));
$("op-win").addEventListener("click", () => sendOperator("buzz_win"));
$("op-lose").addEventListener("click", () => sendOperator("buzz_lose"));
$("op-confirm").addEventListener("change", () => renderPlay());

// Result page, laptop only: Clear Puzzle (reset servo, one tick) and Check again.
async function sendResultOp(path, body) {
  if (opPending) return;
  opPending = true;
  clearMsg = "Sending…";
  renderPlay();
  try {
    const r = await fetch(path, { method: "POST", headers: { "Content-Type": "application/json" },
                                  credentials: "same-origin", cache: "no-store", body: JSON.stringify(body) });
    const j = await r.json();
    clearMsg = j.accepted ? (j.reason === "PUZZLE_CLEARED" ? "Puzzle cleared. The player can press PLAY AGAIN." :
                             "Checking the puzzle again…") : "Refused: " + (j.reason || "");
    if (j.accepted) $("op-clear-confirm").checked = false;
  } catch (e) {
    clearMsg = "Backend disconnected.";
  } finally {
    opPending = false;
    renderPlay();
  }
}
$("op-clear").addEventListener("click", () =>
  sendResultOp("/api/game/clear", { request_id: newRequestId(), confirmed_gate: $("op-clear-confirm").checked }));
$("op-recheck").addEventListener("click", () => sendResultOp("/api/game/check", {}));
$("op-clear-confirm").addEventListener("change", () => renderPlay());

// The live camera picture on the laptop's result page (the phone never asks for it).
let clearMsg = "";
let camTimer = null;
let camLoading = false;
function camRefresh() {
  if (camLoading) return;
  camLoading = true;
  $("play-cam").src = "/api/camera.jpg?t=" + Date.now();
}
$("play-cam").addEventListener("load", () => {
  camLoading = false; $("play-cam").hidden = false; $("play-cam-off").hidden = true;
});
$("play-cam").addEventListener("error", () => {
  camLoading = false; $("play-cam").hidden = true; $("play-cam-off").hidden = false;
  $("play-cam-off").textContent = "Live camera picture: not available (camera off or busy).";
});
function camShow(on) {
  if (on && camTimer === null) { camRefresh(); camTimer = setInterval(camRefresh, 500); }
  if (!on && camTimer !== null) { clearInterval(camTimer); camTimer = null; camLoading = false; }
}

const RESULT_TEXT = {
  IDLE: ["9 / 9 !", "Amazing drop skills! The carriage is back at HOME."],
  CHECKING: ["CHECKING…", "The laptop camera is looking at your puzzle. Hold still!"],
  valid: ["CONGRATULATIONS!", "Every piece is in the right place. You rebuilt the picture!"],
  invalid: ["SO CLOSE!", "Some pieces are in the wrong place. Clear the puzzle and try again!"],
  error: ["HMM…", "The camera couldn't read the puzzle clearly. The ride operator can check again."],
};
let resultCells = null;

// ------------------------------------------------------------------ drawing
function stopIndex(label) { return { HOME: 0, C1: 1, C2: 2, C3: 3 }[label]; }
function columnName(label) {
  return label === "HOME" ? "HOME" : /^C[123]$/.test(label || "") ? "Column " + label[1] :
    label === "PAST_C3" ? "Past column 3" : label === "BETWEEN_COLUMNS" ? "Between columns" : "Unknown";
}

function tickCountdown() {
  const el = $("play-count");
  if (countdownEnd === null) { el.textContent = ""; return; }
  const left = Math.max(0, countdownEnd - performance.now());
  el.textContent = left > 0 ? String(Math.ceil(left / 1000)) : "GO";
}

function renderPlay() {
  const held = !!(snap && snap.player_lock && snap.player_lock.held);
  if (snap && snap.player_lock && held !== lastLockHeld) {
    lastLockHeld = held;
    refreshRole().then(renderPlayBody);       // the operator claimed / released a phone
  }
  renderPlayBody();
}

// Result page (round complete): the laptop camera's answer for this round, PLAY AGAIN on the phone,
// the live camera picture + Clear Puzzle + Check again on the laptop.
function renderResult(shown, live, busy, waitingOp, recentMsg) {
  const gc = snap && snap.game_check ? snap.game_check : null;
  const key = !gc ? "IDLE" : gc.state === "DONE" ? gc.result : gc.state;
  const text = RESULT_TEXT[key] || RESULT_TEXT.IDLE;
  const wrong = gc && gc.result === "invalid" ? gc.wrong_cells || [] : [];
  $("play-done-title").firstElementChild.textContent = text[0];
  $("play-done-text").textContent = wrong.length ?
    (wrong.length === 1 ? "Piece " + wrong[0] + " is" : "Pieces " + wrong.slice(0, -1).join(", ") + " and " +
     wrong[wrong.length - 1] + " are") + " in the wrong place. Clear the puzzle and try again!" : text[1];
  if (!resultCells) {
    resultCells = [];
    for (let i = 1; i <= 9; i++) {
      const li = document.createElement("li");
      li.textContent = String(i);
      $("play-result-cells").append(li);
      resultCells.push(li);
    }
  }
  const judged = gc && gc.state === "DONE" && (gc.result === "valid" || gc.result === "invalid");
  $("play-result-cells").hidden = !judged;
  resultCells.forEach((li, i) => li.classList.toggle("is-wrong", wrong.includes(i + 1)));

  const checking = !gc || gc.state !== "DONE";
  const clearing = !!(gc && gc.clear === "RUNNING");
  // Phone: PLAY AGAIN = Clear Puzzle (reset servo, like the ADMIN test) then a new round.
  $("play-again").hidden = !isPlayer;
  $("play-again").disabled = !live || playPending || busy || checking || clearing;
  const againText = clearing ? "Clearing the puzzle… stand clear of the reset gate!" :
    playPending ? "Starting your round…" :
    waitingOp ? OPERATOR_WAIT_TEXT :
    recentMsg ? recentMsg :
    gc && gc.clear === "FAILED" ? "The puzzle was not cleared: " + friendly(gc.clear_reason) :
    checking ? "" :
    gc && gc.clear === "DONE" ? "Puzzle cleared! Press PLAY AGAIN for a new round." :
    "PLAY AGAIN clears the puzzle (the reset gate opens), then starts a new round.";
  $("play-again-msg").hidden = !isPlayer || againText === "";
  $("play-again-msg").textContent = againText;

  // Laptop: camera picture, details, Clear Puzzle (one tick), Check again.
  $("play-done-op").hidden = isPlayer;
  camShow(shown && !isPlayer && !!(gc && gc.camera));
  if (!(gc && gc.camera)) {
    $("play-cam").hidden = true;
    $("play-cam-off").hidden = false;
    $("play-cam-off").textContent = "Live camera picture: off (start the backend without --no-vision).";
  }
  $("play-check-reason").textContent = !gc ? "" : gc.state === "CHECKING" ? "Camera check running…" :
    gc.state !== "DONE" ? "No camera check for this round yet." :
    "Camera: " + gc.result + " at " + gc.at + (gc.reason ? " · " + gc.reason : "") +
    (gc.mirrored === true ? " · picture mirrored" : "") +
    (gc.verified === false ? " · thresholds NOT VERIFIED yet (Youssef's provisional values)" : "") +
    (gc.tone ? " · buzzer: " + gc.tone : "");
  const doneClear = !!(gc && gc.clear === "DONE");
  $("op-clear").disabled = opPending || !live || checking || clearing || doneClear || !$("op-clear-confirm").checked;
  $("op-recheck").disabled = opPending || !live || checking || clearing || doneClear;
  $("op-clear-msg").textContent = clearing ? "Clearing: reset servo cycle running (GP14)…" :
    doneClear ? "Puzzle cleared. The player can press PLAY AGAIN." :
    gc && gc.clear === "FAILED" ? "Clear Puzzle did not finish: " + (gc.clear_reason || "") : clearMsg;
}

function renderPlayBody() {
  const st = snap ? snap.state : null;
  const rail = st && st.auto_rail ? st.auto_rail : null;
  const game = rail && rail.game ? rail.game : null;
  const live = isLive();
  const state = game ? game.state : "NONE";
  const active = !!(game && game.active === true);
  const per = game && game.per_column ? game.per_column : 3;
  const counts = game && Array.isArray(game.counts) ? game.counts : [0, 0, 0];
  const phase = rail ? rail.phase : null;
  const busy = RAIL_BUSY.includes(phase);
  const position = rail ? rail.position : null;
  const moving = phase === "TIMED_DEADTIME" || phase === "TIMED_MOVING";
  const target = rail ? rail.column : 0;

  let banner = "";
  if (!wsOpen) banner = "Connection to the laptop lost. Reconnecting…";
  else if (snap && !live) banner = "The ride controller is offline. Please wait…";
  else if (rail && !game) banner = "The Pico firmware has no game mode yet: flash the new UF2.";
  $("play-banner-text").textContent = banner;
  $("play-banner").hidden = banner === "";

  if (active && playWaiting) { playEntered = true; playWaiting = false; playMsg = ""; }   // round started
  if (!active) playEntered = false;
  const operatorWait = !!(snap && snap.player_lock && snap.player_lock.waiting);
  const homing = state === "HOMING_COUNTDOWN" || state === "RETURNING_HOME";
  const done = state === "COMPLETE_HOME_ESTIMATED";
  const screen = homing ? "homing" : done ? "done" :
    (active && (playEntered || !isPlayer)) || (!isPlayer && game && state !== "NONE") ? "game" : "welcome";

  $("play-claim").hidden = isPlayer || lockHeld;
  $("play-welcome").hidden = screen !== "welcome" || (!isPlayer && lockHeld);
  $("play-game").hidden = screen !== "game";
  $("play-homing").hidden = screen !== "homing";
  $("play-done").hidden = screen !== "done";
  $("play-operator").hidden = isPlayer;
  $("view-play").classList.toggle("is-stale", !live);

  // Welcome / round complete: PLAY (player phone only)
  const waitingOp = isPlayer && !active && playWaiting && operatorWait;
  const recentMsg = playMsg && Date.now() - playMsgAt < 8000 ? playMsg : "";
  const playText = !isPlayer ? "Controls appear on the player phone." :
    playPending ? "Starting your round…" :
    waitingOp ? OPERATOR_WAIT_TEXT :
    recentMsg ? recentMsg :
    state.startsWith("ABORTED") ? "The round was stopped for safety. Press PLAY to try again." :
    state === "AUTO_HOME_REFUSED_USE_ADMIN" ? "The ride operator is bringing the carriage HOME." : "";
  const playOff = !live || playPending || busy;   // waiting: PLAY stays pressable to retry
  $("play-start").hidden = !isPlayer;
  $("play-start").disabled = playOff;
  $("play-start").textContent = "PLAY";
  $("play-wait").hidden = playText === "";
  $("play-wait").textContent = playText;
  renderResult(screen === "done", live, busy, waitingOp, recentMsg);

  // Game board
  const total = counts.reduce((a, b) => a + (Number(b) || 0), 0);
  $("play-total").textContent = total + " / " + per * 3;
  $("play-where").textContent = moving ? "Riding to " + columnName(target === 0 ? "HOME" : "C" + target) + "…" :
    phase === "DROP_WAIT" ? "Dropping at " + columnName(position) : columnName(position);
  const cart = $("play-cart");
  const at = moving ? stopIndex(target === 0 ? "HOME" : "C" + target) : stopIndex(position);
  cart.hidden = at === undefined;
  if (at !== undefined) cart.style.setProperty("--stop", String(at));
  cart.classList.toggle("is-moving", moving);

  const canAct = isPlayer && live && active && state === "PLAYING" && !busy && !playPending;
  for (const n of [1, 2, 3]) {
    const b = $("play-col-" + n);
    const c = Number(counts[n - 1]) || 0;
    const full = c >= per;
    const here = !moving && position === "C" + n;
    b.querySelectorAll(".bulbs i").forEach((bulb, k) => bulb.classList.toggle("on", k < c));
    b.classList.toggle("is-full", full);
    b.classList.toggle("is-here", here);
    b.classList.toggle("is-target", moving && target === n);
    b.querySelector(".col-tag").textContent = full ? "FULL" : moving && target === n ? "GOING…" : here ? "YOU ARE HERE" : "";
    b.disabled = !canAct || full || here;
  }
  const hereCol = /^C[123]$/.test(position || "") && !moving ? Number(position[1]) : 0;
  const hereCount = hereCol ? Number(counts[hereCol - 1]) || 0 : 0;
  // DROP appears only once the carriage rests at a column with room for a piece.
  $("play-drop").hidden = !isPlayer || !(hereCol && hereCount < per);
  $("play-drop").disabled = !(canAct && hereCol && hereCount < per);
  $("play-pick").textContent = moving ? "Riding to your column…" :
    hereCol && hereCount < per ? "Put the puzzle piece in, then press DROP" : "Which column do we need?";
  $("play-stop").hidden = !isPlayer;
  $("play-stop").disabled = !isPlayer || !live || playPending;

  let status;
  if (playPending) status = "Sending…";
  else if (playMsg && Date.now() - playMsgAt < 8000) status = playMsg;
  else if (moving) status = "Riding to " + columnName(target === 0 ? "HOME" : "C" + target) + "… hold on!";
  else if (phase === "DROP_WAIT") status = "Dropping your piece…";
  else if (!active) status = state.startsWith("ABORTED") ? "Round stopped for safety. Ask the ride operator." : "Waiting for the next round.";
  else if (game && game.reason === "GAME_DROP_REFUSED_OR_ABORTED") status = friendly(game.reason);
  else if (hereCol && hereCount >= per) status = "Column " + hereCol + " is full! Pick another column.";
  else if (hereCol) status = "Column " + hereCol + ": put the puzzle piece in, then press DROP! (" + hereCount + " of " + per + " here)";
  else status = "Which column do we need? Tap it and the carriage rides there.";
  $("play-status").textContent = status;

  // 9/9 warning countdown (display only)
  if (state === "HOMING_COUNTDOWN" && typeof game.home_in_ms === "number") {
    countdownEnd = performance.now() + game.home_in_ms;
    if (countdownTimer === null) countdownTimer = setInterval(tickCountdown, 200);
  } else if (state !== "HOMING_COUNTDOWN") {
    countdownEnd = null;
    if (countdownTimer !== null) { clearInterval(countdownTimer); countdownTimer = null; }
  }
  tickCountdown();
  $("play-count").hidden = state !== "HOMING_COUNTDOWN";
  $("play-homing-text").textContent = state === "RETURNING_HOME" ?
    "The carriage is driving HOME now. Hands away from the rail!" :
    "Hands away from the rail. All " + per * 3 + " pieces are in!";

  // Operator panel
  setText("op-game", game ? state + (active ? " (active)" : "") : "firmware without game mode");
  setText("op-counts", game ? counts.join(" / ") + "  (total " + total + ")" : null);
  setText("op-reason", game ? game.reason : null);
  setText("op-position", rail ? position + " · " + phase : null);
  setText("op-player", !lockHeld ? "none yet: open PLAY on the phone and tap THIS PHONE PLAYS" :
    operatorWait ? "PLAYER PRESSED PLAY: check the carriage is at HOME, tick the box, press Start new game" :
    "connected" + (snap && snap.player_lock && snap.player_lock.since ? " since " + snap.player_lock.since : ""));
  $("op-start").classList.toggle("arcade-pulse", operatorWait && !active);
  $("op-start").disabled = opPending || !live || !game || active || !$("op-confirm").checked;
  $("op-end").disabled = opPending || !live || !game || !(active || state === "HOMING_COUNTDOWN");
  $("op-stop").disabled = opPending || !live;
  $("op-release").disabled = opPending || !lockHeld;
  $("op-win").disabled = opPending || !live;
  $("op-lose").disabled = opPending || !live;
  $("op-msg").textContent = opMsg;
}
