// SPDX-License-Identifier: MPL-2.0
// Emulator part "stick" (fm1.toml emu = ["stick"]), the worklet's side: the virtual USB stick's state on the page's
// side: { state: 0 off, 1 looking, 2 ready, 3 no file system }, count (the files in the folder listed), more (the
// files on the pages after this one), page (the folder's page listed), sel (the list's selection, sp.sel), and
// playing (1: a MIDI file is playing), the events/notes/kicks the file has given. The page's side is stick.js.

let ex = null;

function snap() {
  const s = {
    state: ex.fam_stick_state(),
    count: ex.fam_stick_count(),
    more: ex.fam_stick_more(),
    page: ex.fam_stick_page(),
    sel: ex.fam_stick_sel(),
    playing: ex.fam_stick_playing(),
    events: ex.fam_stick_events(),
    notes: ex.fam_stick_notes(),
    kicks: ex.fam_stick_kicks()
  };
  return s;
}

let last = null;
fm1Part({
  name: "stick",
  load(fm1) { ex = fm1.ex; },
  message(fm1, m) {
    if (m.cmd === "toggle") ex.fam_stick_port(1 - ex.fam_stick_port_on());
  },
  process(fm1) {
    if (!ex) return;
    const s = snap();
    if (JSON.stringify(s) !== JSON.stringify(last)) {
      last = s;
      fm1.part("stick", { stick: s });
    }
  }
});
