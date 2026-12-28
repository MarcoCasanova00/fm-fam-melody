/* SPDX-License-Identifier: MPL-2.0 */
/* A tiny Standard MIDI File reader: format 0/1, running status, tempo, note-on/off and the few controllers we use.
 * The reader is storage-agnostic: the caller supplies a blocking random read and receives timed MIDI messages. */
#pragma once
#include <stdint.h>

typedef int (*mf_read_fn)(uint32_t pos, uint8_t *buf, uint32_t n);   /* 0: n bytes read */
typedef void (*mf_event_fn)(uint8_t kind, uint8_t status, uint8_t d1, uint8_t d2, uint32_t value, uint32_t ms);

enum { MF_CHAN = 1, MF_TEMPO = 2, MF_OTHER = 3 };   /* kind: MF_TEMPO's d1..d2 hold 24-bit us per quarter */

int  mf_open(uint32_t size, mf_read_fn read);       /* 0: a playable file; -1: not */
void mf_close(void);
int  mf_active(void);
int  mf_poll(uint32_t now_ms, mf_event_fn event);   /* emits every event due at now_ms; 0 when the file ends */
uint32_t mf_ppq(void);
uint32_t mf_tempo(void);                            /* microseconds per quarter */
