/* SPDX-License-Identifier: MPL-2.0 */
/* FM-FAM's own exports for its browser pages (app.h APP_WEB): fm1-base's web/emu/emu_web.c takes this in after the
 * whole app (host/plat_host.c, app.c), so it reaches the app's own state. Render Audio (fam/web/emu/render.js, on the
 * player and the mirror page) runs a copy of the app in a worker (render_worker.js): it chooses a pattern, what is
 * heard, and how many 16ths, then asks for audio (web_render) until the sequencer stops by itself. Never on the FM-1. */

#define WEB_EXPORT __attribute__((used, visibility("default")))

WEB_EXPORT int fam_npat(void) { return NPAT; }
WEB_EXPORT int fam_pat_cur(void) { return sq.cur; }
WEB_EXPORT int fam_bpm(void) { return sd.bpm; }
WEB_EXPORT float fam_step_len(void) { return sq.len; }          /* one 16th, in samples (44.1 kHz) */
WEB_EXPORT int fam_running(void) { return sq.running; }

/* 1: pattern pi has a step on, the synth's or the kick's */
WEB_EXPORT int fam_pat_used(int pi)
{
    int s;
    if (pi < 0 || pi >= NPAT)
        return 0;
    for (s = 0; s < NSTEP; s++)
        if ((pats[pi].trig[s] && pats[pi].vel[s]) || pats[pi].ktrig[s])
            return 1;
    return 0;
}

/* a render from the first step: pattern pi (-1 the one playing), what 0 all, 1 the synth's sequence only, 2 the kick
 * only, for steps 16ths. The sound starts from silence (the effects too) on the app's own tempo, the pattern alone
 * (no song, no clock from outside); what was already made and not yet asked for is dropped */
WEB_EXPORT int fam_render_begin(int what, int pi, int steps)
{
    seq_stop();
    xs.on = 0;
    xs.live = 0;
    sd.song_on = 0;
    sq.queued = -1;
    if (pi >= 0 && pi < NPAT && pi != sq.cur) {    /* as when the sequencer moves to another pattern */
        snd_sync_to(sq.cur);
        sq.cur = (uint8_t)pi;
        snd_pull(pi);
    }
    sq.mute_k = (uint8_t)(what == 1);
    sq.mute_s = (uint8_t)(what == 2);
    dsp_init();
    publish();
    tempo_set();
    sq.dur = sq.len;
    seq_start();
    web_steps = steps > 0 ? steps : -1;
    ring_r = ring_w;
    return sq.cur;
}

/* the USB stick's MIDI file player (fm1.toml usb_host, msc: the part "stick" of the player's page). The emulator's
 * port starts as a device, as the FM-1's does; fam_stick_port(1) asks for the host, as the page's own part does, and
 * a virtual stick inserted from the browser (the part's messages) mounts and lists as usb_stick.c would. The state,
 * the list and the playback are what app.c's own page (M_SET's second MIDI page) shows */
WEB_EXPORT int fam_stick_state(void) { return stick_state(); }
WEB_EXPORT int fam_stick_port_on(void) { return stick_port_on(); }
WEB_EXPORT int fam_stick_count(void) { return (int)stick_count(); }
WEB_EXPORT int fam_stick_more(void) { return (int)stick_more(); }
WEB_EXPORT int fam_stick_page(void) { return (int)stick_page(); }
WEB_EXPORT int fam_stick_sel(void) { return sp.sel; }
WEB_EXPORT int fam_stick_playing(void) { return sp.playing; }
WEB_EXPORT int fam_stick_events(void) { return (int)sp.events; }
WEB_EXPORT int fam_stick_notes(void) { return (int)sp.notes; }
WEB_EXPORT int fam_stick_kicks(void) { return (int)sp.kicks; }
WEB_EXPORT int fam_stick_is_midi(uint32_t k) { return stick_is_midi(k); }
WEB_EXPORT void fam_stick_port(int on) { stick_port(on != 0); }
WEB_EXPORT void fam_stick_list(void) { stick_list(); }
WEB_EXPORT void fam_stick_up(void) { stick_up(); stick_list(); sp.sel = sp.pg = 0; }
WEB_EXPORT void fam_stick_next(void) { if (stick_more()) { stick_next(); sp.sel = 0; } }
WEB_EXPORT int fam_stick_start(uint32_t k) { return sp_start(k); }
WEB_EXPORT void fam_stick_stop(void) { sp_stop(); }
WEB_EXPORT const char *fam_stick_name(uint32_t k) { return stick_name(k); }
