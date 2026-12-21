"use strict";

const endpoint = "/api/v1/windlass";
const directions = document.querySelectorAll(".move");
const status = document.querySelector("#status");
const chainLength = document.querySelector("#chain-length");
const login = document.querySelector("#login");
const key = document.querySelector("#key");
const labels = { stop: "Stopped", up: "Raise command active", down: "Lower command active" };
const metres = new Intl.NumberFormat("en", {
  style: "unit", unit: "meter", minimumFractionDigits: 2, maximumFractionDigits: 2,
});

let state;
let hold;
let refreshing = false;
let stopping = false;
let connecting = false;
let canMove = false;

async function request(path, { body, keepalive = false, timeout = 400 } = {}) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeout);
  try {
    const response = await fetch(path, {
      method: body === undefined ? "GET" : "POST",
      headers: body === undefined ? {} : { "Content-Type": "application/json" },
      body: body === undefined ? undefined : JSON.stringify(body),
      credentials: "same-origin",
      cache: "no-store",
      keepalive,
      signal: controller.signal,
    });
    if (!response.ok) throw new Error(String(response.status));
    return response.status === 204 ? undefined : await response.json();
  } finally {
    clearTimeout(timer);
  }
}

function render(message) {
  canMove = !message && !!state?.ready && !stopping;
  for (const button of directions) {
    button.disabled = !canMove;
    button.toggleAttribute("data-active", !message && state?.direction === button.dataset.direction);
  }
  const lengthLabel = Number.isFinite(state?.lengthM) ? metres.format(state.lengthM) : "—";
  if (chainLength.textContent !== lengthLabel) chainLength.textContent = lengthLabel;
  const label = message || (stopping ? "Stop requested…" :
    !state?.enabled ? "Enable windlass control in Config → Windlass relays, then restart HALMET." :
    !state.keyConfigured ? "Set an API key in Config → HTTP server." :
    !state.ready ? "Windlass control is temporarily locked." : labels[state.direction]);
  if (status.textContent !== label) status.textContent = label;
}

function showError(error, moving = false) {
  if (error.message === "401") {
    state = undefined;
    login.hidden = false;
    render("Log in to control the windlass.");
  } else {
    if (!moving && state) state = { ...state, lengthM: null };
    render(moving ? "Command interrupted. Release the button and try again." : "Unable to connect to HALMET.");
  }
}

async function refresh() {
  if (refreshing || hold || stopping || connecting || document.hidden) return;
  refreshing = true;
  try {
    const next = await request(endpoint);
    if (hold || stopping || connecting) return;
    state = next;
    login.hidden = true;
    render();
  } catch (error) {
    if (!hold && !stopping && !connecting) showError(error);
  } finally {
    refreshing = false;
  }
}

async function stop() {
  const previous = hold;
  hold = undefined;
  clearTimeout(previous?.timer);
  if (!previous?.sent || stopping) return;

  stopping = true;
  render();
  try {
    await request(endpoint, { body: "stop", keepalive: true });
    if (state) state = { ...state, direction: "stop" };
    stopping = false;
    render();
  } catch (error) {
    showError(error, true);
  } finally {
    stopping = false;
    void refresh();
  }
}

async function renew(active) {
  try {
    const next = await request(endpoint);
    if (hold !== active) return;
    if (!next.ready || (active.epoch === undefined && next.direction !== "stop") ||
        (active.epoch !== undefined && next.epoch !== active.epoch)) {
      throw new Error("lease changed");
    }
    active.epoch = next.epoch;
    active.sent = true;
    await request(endpoint, { body: {
      direction: active.direction, epoch: active.epoch, untilMs: next.clockMs + 600,
    } });
    if (hold !== active) return;
    state = { ...next, direction: active.direction };
    render();
    active.timer = setTimeout(() => void renew(active), 160);
  } catch (error) {
    if (hold === active) {
      void stop();
      showError(error, true);
    }
  }
}

function begin(button, gesture) {
  if (!canMove || hold || stopping || document.hidden) return false;
  hold = { direction: button.dataset.direction, button, gesture };
  void renew(hold);
  return true;
}

for (const button of directions) {
  button.addEventListener("pointerdown", (event) => {
    if (event.button !== 0 || !event.isPrimary) return;
    event.preventDefault();
    if (!begin(button, event.pointerId)) return;
    try {
      button.setPointerCapture(event.pointerId);
    } catch {
      void stop();
    }
  });
  button.addEventListener("pointermove", (event) => {
    if (hold?.button !== button || hold.gesture !== event.pointerId) return;
    const bounds = button.getBoundingClientRect();
    if (event.clientX < bounds.left || event.clientX > bounds.right ||
        event.clientY < bounds.top || event.clientY > bounds.bottom) void stop();
  });
  for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) {
    button.addEventListener(type, (event) => {
      if (hold?.button === button && hold.gesture === event.pointerId) void stop();
    });
  }
  button.addEventListener("contextmenu", (event) => { event.preventDefault(); void stop(); });
  button.addEventListener("keydown", (event) => {
    if (event.key !== " " && event.key !== "Enter") return;
    event.preventDefault();
    if (!event.repeat) begin(button, event.key);
  });
  button.addEventListener("keyup", (event) => {
    if (hold?.button === button && hold.gesture === event.key) void stop();
  });
  button.addEventListener("blur", () => {
    if (hold?.button === button) void stop();
  });
}

window.addEventListener("blur", () => void stop());
window.addEventListener("pagehide", () => void stop());
document.addEventListener("visibilitychange", () => {
  if (document.hidden) void stop();
  else void refresh();
});

login.addEventListener("submit", async (event) => {
  event.preventDefault();
  if (connecting) return;
  connecting = true;
  const body = { key: key.value };
  key.value = "";
  try {
    await request("/api/v1/auth/login", { body, timeout: 3000 });
    login.hidden = true;
    connecting = false;
    await refresh();
  } catch (error) {
    render(error.message === "401" ? "Incorrect API key." :
      error.message === "429" ? "Too many attempts. Wait before trying again." : "Unable to log in.");
  } finally {
    connecting = false;
  }
});

void refresh();
setInterval(() => { if (login.hidden) void refresh(); }, 1000);
