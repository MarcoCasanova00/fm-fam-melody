# Handoff Note: FM-FAM USB-MSC MIDI File Playback + Web Emulator

**Date**: 2026-12-22  
**Branch**: `acid-usb-midi` (fork of fm-fam-melody at /tmp/opencode/fm-fam)

---

## What's Done ✅

### 1. Acid Lead Voice (`fam/dsp.c`, `fam/dsp.h`)
- Fixed `LEAD_P` patch: sub-octave square (wave 8), longer glide (`P_GLD=105`), accent filter boost via `accenv`
- `dsp_lead_on/off` with sustain/legato/accent
- `dsp_panic()` resets lead state (`ly.accenv=0`, `ly.hold=0`)

### 2. SMF Parser (`fam/midi_file.c`, `fam/midi_file.h`)
- Storage-agnostic SMF reader (format 0/1, running status, tempo, note-on/off, controllers)
- `mf_open(size, read_fn)`, `mf_poll(now_ms, event_fn)`, `mf_close()`, `mf_active()`, `mf_tempo()`, `mf_ppq()`
- Added to `o2 = ["dsp.c", "midi_file.c"]` in `fm1.toml`

### 3. SiZhu USB-MSC Host Stack (BSP submodule)
- `bsp/chip/usb_stick.c` – FatFs glue: `disk_read/ioctl`, folder listing (`.WAV .MID .MIDI .SMF .KAR`), `stick_poll()`, `stick_enter/up/list/next`
- `bsp/fatfs/` – FatFs R0.16 (ff.c, ffunicode.c, ffconf.h)
- `bsp/chip/usb_host.c` – USB host controller + MSC class driver
- `bsp/chip/usb_host_desc.h` – descriptors
- ISR entry in `bsp/chip/fm1_isr.S` → `fm1_usb_irq()`
- Compiled into `device/unity.c` after `usb.c` under `FELUCCA_USB_HOST_MSC`

### 4. Build Config (`fam/fm1.toml`)
```
usb_host = true
msc = true
o2 = ["dsp.c", "midi_file.c"]
```

### 5. Device Build Verified
- Image: 286 KB
- SRAM: 432 KB / 475 KB (pool 344 KB, free 43 KB)
- Build passes

---

## What's Broken / Half-Finished ⚠️

### 1. `app_loop()` declaration mismatch
- `fam/app.h:58` declares `void app_loop(void);` (non-static)
- `fam/app.c:1657` defines `static void app_loop(void)` → **link error** (already fixed in working tree, need to remove `static` in .c)

### 2. Missing includes in `fam/app.c`
`app_loop()` uses:
- `usb_host_task` – declared in BSP (available via `device/unity.c` include chain)
- `mf_active`, `plat_midi_in` – need `#include "midi_file.h"` and `plat.h` already included
- `dsp_kick_hit`, `dsp_lead_on/off`, `midi_lead_note` – in `dsp.h` / `app.c` scope

**Action**: Add at top of `fam/app.c` (after existing includes):
```c
#include "midi_file.h"
```

### 3. USB stick file-open/read/close helpers missing
`bsp/chip/usb_stick.c` has **no** `f_open`/`f_read`/`f_close`/`f_lseek`/`f_size` wrappers for opening a specific `.mid` file from the FatFs listing. Need to add static functions:
- `stick_file_open(uint32_t entry_idx)` – opens `stk_path/stk_name[k]`
- `stick_file_read(uint32_t pos, uint8_t *buf, uint32_t n)` – `f_lseek` + `f_read`
- `stick_file_close()` – `f_close`
- `stick_file_size()` – `f_size(&fil)`

### 4. Host-side virtual stick (`host/plat_host.c`)
- Must declare **static** stick API (matching `usb_stick.c`) **before** `#include "app.c"` at line ~1662
- Simulate USB-MSC: virtual file list, `usbh_drive_read`, script commands (`usbh plug DRIVE`, `usbh midi`, `usbh clock`)
- Extend `uhs` struct with MSC state

### 5. Web emulator parts missing
- `fam/fm1.toml` needs `emu = ["stick", "resample"]` (add `stick` part)
- Create `web/emu/parts/stick.js` + `stick_worklet.js`:
  - Page side: file input → load `.mid` into virtual stick → drive UI
  - Worklet side: receive MIDI bytes from virtual stick → `web_midi_in(PORT_USB, pkt)`
- Export in `fam/web.c` (WEB_EXPORT): `fam_stick_load(file)`, `fam_stick_play()`, `fam_stick_stop()`, `fam_stick_state()`
- `web/emu/emu_web.c` already includes `fam/web.c` under `APP_WEB`

### 6. Tests must stay green
- `fam/tests/v027a.txt` expects ENV pages 0..4, `SP_MIDI2` K1/K2/K3, no page 6
- UI must extend `SP_MIDI2` (K4 and/or white keys) without changing page count
- Host test script needs new commands: `usbh plug DRIVE`, `usbh unplug`, `expect stk_*`

---

## Next Steps (Priority Order)

1. **Fix `app_loop()`** – remove `static`, add `#include "midi_file.h"` in `fam/app.c`
2. **Add file I/O to `usb_stick.c`** – `stick_file_open/read/close/size` using `FIL` from FatFs
3. **Wire playback in `app_loop()`** – open selected file, `mf_open(size, stick_file_read)`, `mf_poll(plat_ms() - start_ms, event_fn)`, route ch 9 → `dsp_kick_hit`, others → `dsp_lead_on/off`
4. **Host virtual stick** – static API in `host/plat_host.c` before `app.c` include, script commands, `expect stk_*`
5. **Web part `stick`** – JS page + worklet, `fam/web.c` exports, add to `fm1.toml emu`
6. **Run tests** – `python3 tools/build.py fam --host && ./fam/build/host/fm-fam_host fam/tests/v027a.txt`
7. **Build web** – `python3 tools/build.py fam --web && sh fam/tools/play.sh`
8. **Rebuild device** – `python3 tools/build.py fam` → verify SRAM/stack

---

## Key Files to Edit

| File | Purpose |
|------|---------|
| `fam/app.c` | `app_loop()` implementation, playback logic |
| `fam/app.h` | `APP_LOOP`, `app_loop()` declaration |
| `bsp/chip/usb_stick.c` | File I/O helpers (`stick_file_*`) |
| `host/plat_host.c` | Virtual stick API, `uhs` MSC state, script commands |
| `fam/web.c` | `WEB_EXPORT` stick functions |
| `web/emu/parts/stick.js` / `stick_worklet.js` | Web emulator UI + MIDI routing |
| `fam/fm1.toml` | Add `emu = ["stick", "resample"]` |
| `fam/tests/v027a.txt` | (Only if intentionally changing page count – **don't**) |

---

## Reference: Current Git State

```
 m bsp                  # BSP submodule: usb_host.c, usb_stick.c, fatfs/, fm1_isr.S
 M device/unity.c       # Includes usb_stick.c under FELUCCA_USB_HOST_MSC
 M fam/app.c            # app_loop() (needs fix), acid lead calls
 M fam/app.h            # APP_LOOP + app_loop() declaration added
 M fam/dsp.c            # LEAD_P patch, accenv, dsp_panic
 M fam/fm1.toml         # usb_host, msc, o2 += midi_file.c
?? fam/midi_file.c/h    # SMF parser (new)
?? fam/web/words/       # screen reader words (generated)
```

Device build: `JIELI_TOOLCHAIN=/home/maltomare/.jieli/jieli-linux-toolchains-20260730.1 AC79_SDK=/home/maltomare/fw-AC79_AIoT_SDK python3 /home/maltomare/fm-fam-melody/tools/build.py /home/maltomare/fm-fam-melody/fam`

---

## Notes for Next Session

- The `app_loop()` in `fam/app.c` is currently **broken** (static vs non-static). Fix that first.
- `usb_stick.c` uses `STK_POOL` section for FatFs objects – keep file I/O static there.
- Host build compiles `plat_host.c` + `app.c` as **one TU** – all `static stick_*` functions must be declared before the `#include "app.c"`.
- Web build uses `tools/build.py --web` → `web/emu/emu_web.c` includes `plat_host.c` + `fam/web.c`.
- Don't add a 6th ENV page – `v027a.txt` / `readme.txt` tests will fail.
- Use `SP_MIDI2` K4 (currently `"-" dim`) or `M_SET` white keys for USB playback UI.

Good luck!