"use strict";
(() => {
  const canvas = document.getElementById("screen"), ctx = canvas.getContext("2d"), status = document.getElementById("status");
  const image = ctx.createImageData(256, 240), pixels = new Uint32Array(image.data.buffer);
  const BUTTON = {};
  for (const b of ["A", "B", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT"]) BUTTON[b] = jsnes.Controller["BUTTON_" + b];

  const nes = new jsnes.NES({
    emulateSound: false,
    onAudioSample() {},
    onFrame(f) { // 0xBBGGRR
      for (let i = 0; i < pixels.length; i++) pixels[i] = 0xff000000 | f[i];
    },
  });

  // Each input (a key, a finger, a gamepad) holds buttons down by itself; a button is up when none holds it.
  // The changes go to the NES in order and three frames apart, so that it sees even the quickest taps.
  const held = {}, queue = [];
  let wait = 0;
  const hold = (b, by, on) => {
    const s = (held[b] ??= new Set()), before = s.size;
    if (on) s.add(by); else s.delete(by);
    if (!before !== !s.size) queue.push([s.size ? "buttonDown" : "buttonUp", BUTTON[b]]);
  };
  const releaseAll = () => { for (const b in held) for (const by of [...held[b]]) hold(b, by, false); };
  const buttons = () => {
    if (wait) wait--;
    else if (queue.length) { const [what, b] = queue.shift(); nes[what](1, b); wait = 2; }
  };

  const KEYS = { ArrowUp: "UP", ArrowDown: "DOWN", ArrowLeft: "LEFT", ArrowRight: "RIGHT", KeyX: "A", Space: "A", KeyZ: "B",
    Enter: "START", ShiftLeft: "SELECT", ShiftRight: "SELECT" };
  addEventListener("keydown", e => {
    const b = KEYS[e.code];
    if (!b || e.ctrlKey || e.metaKey || e.altKey || e.target.closest("a, button")) return;
    e.preventDefault();
    if (!e.repeat) hold(b, e.code, true);
  });
  addEventListener("keyup", e => { if (KEYS[e.code]) hold(KEYS[e.code], e.code, false); });
  addEventListener("blur", releaseAll);

  for (const el of document.querySelectorAll("#pad button")) {
    const set = on => { hold(el.dataset.b, "touch", on); el.classList.toggle("on", on); };
    el.addEventListener("pointerdown", e => { e.preventDefault(); el.setPointerCapture(e.pointerId); set(true); });
    for (const t of ["pointerup", "pointercancel", "lostpointercapture"]) el.addEventListener(t, () => set(false));
    el.addEventListener("contextmenu", e => e.preventDefault());
  }

  // Gamepads: the standard layout, or a cheap USB pad's (vendor 0079: B 1, A 2, Select 8, Start 9).
  const STANDARD = { A: [0], B: [1, 2], SELECT: [8], START: [9], UP: [12], DOWN: [13], LEFT: [14], RIGHT: [15] };
  const USB = { A: [2], B: [1], SELECT: [8], START: [9] };
  const gamepads = () => {
    for (const g of navigator.getGamepads?.() ?? []) {
      if (!g) continue;
      const map = g.mapping === "standard" ? STANDARD : /0079|^79-/.test(g.id) ? USB : STANDARD;
      const pairs = g.mapping === "standard" ? [[0, 1]] : [[0, 1], [3, 4]];
      const axis = (n, sign) => pairs.some(p => { const v = (g.axes[p[n]] ?? 0) * sign; return v > 0.5 && v <= 1.01; });
      const dir = { LEFT: axis(0, -1), RIGHT: axis(0, 1), UP: axis(1, -1), DOWN: axis(1, 1) };
      for (const b in BUTTON) hold(b, "pad" + g.index, !!dir[b] || (map[b] ?? []).some(i => g.buttons[i]?.pressed));
    }
  };
  addEventListener("gamepaddisconnected", e => { for (const b in BUTTON) hold(b, "pad" + e.gamepad.index, false); });

  // The NES runs at 60.1 frames a second, whatever the display does; after a pause it does not catch up.
  const MS = 1000 / 60.0988;
  let last = 0, owed = 0;
  const loop = now => {
    requestAnimationFrame(loop);
    owed = Math.min(owed + now - last, 100);
    last = now;
    gamepads();
    if (owed < MS) return;
    for (; owed >= MS; owed -= MS) { buttons(); nes.frame(); }
    ctx.putImageData(image, 0, 0);
  };

  fetch("nes-chess.nes")
    .then(r => { if (!r.ok) throw new Error("HTTP " + r.status); return r.arrayBuffer(); })
    .then(b => {
      nes.loadROM(new TextDecoder("x-user-defined").decode(b).replace(/[\uf780-\uf7ff]/g, c => String.fromCharCode(c.charCodeAt(0) & 255)));
      status.textContent = "";
      requestAnimationFrame(t => { last = t; loop(t); });
    })
    .catch(e => { status.textContent = "The game did not load (" + e.message + "). Try reloading the page."; });
})();
