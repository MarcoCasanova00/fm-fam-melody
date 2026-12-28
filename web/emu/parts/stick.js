// SPDX-License-Identifier: MPL-2.0
// Emulator part "stick": a virtual USB stick with MIDI files on the FM-FAM player's page. The worklet's side is
// stick_worklet.js; the app's own page (M_SET's second MIDI page) shows the same state. The page's side: a
// "USB stick" button toggles USB host mode (the app asks for the stick, as its own K4 does), and shows what the
// stick is doing (off, looking for a drive, ready with its files, no file system) and whether a MIDI file plays.

let post = () => {}, say = () => {};
let status = null, play = null;

export function attach(ctx) {
  post = ctx.post;
  say = ctx.status || (() => {});
  if (!ctx.bar) return;
  const box = document.createElement("span");
  const btn = document.createElement("button");
  btn.type = "button";
  btn.textContent = "USB stick";
  btn.title = "Toggle USB host mode for the virtual stick";
  btn.addEventListener("click", () => post({ cmd: "toggle" }));
  const stat = document.createElement("span");
  stat.setAttribute("role", "status");
  stat.textContent = "Stick: off";
  const playState = document.createElement("span");
  box.append(btn, stat, playState);
  const anchor = ctx.bar.querySelector("#reset");
  ctx.bar.insertBefore(box, anchor);
  status = stat;
  play = playState;
}

export function message(m) {
  if (m.stick) {
    const s = m.stick, st = s.state | 0;
    status.textContent = st === 2 ? `Stick: ${s.count} file(s)` : st === 1 ? "Stick: looking" : st === 3 ? "Stick: no file system" : "Stick: off";
    if (play) play.textContent = s.playing ? "Playing" : "";
  }
}
