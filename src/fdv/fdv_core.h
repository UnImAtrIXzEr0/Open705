/* SPDX-License-Identifier: LGPL-2.1-or-later
 * FreeDV 700D for modes/fdv.c, around codec2's freedv_api: one instance,
 * all its memory from one arena (fdv_alloc.c). Knows nothing of the radio,
 * so that tests/fdv_host.c runs the same code on the PC.
 * Stack: up to 18 KB receiving, 28 KB in fdv_modulate(). */
#ifndef FDV_CORE_H
#define FDV_CORE_H
#include <stddef.h>
#include <stdint.h>

/* 700D: a modem frame is 160 ms: 1280 samples of the modem's signal at
 * 8 kHz for 1280 of speech, four Codec 2 700C frames of 320 */
#define FDV_FRAME       1280
#define FDV_SUB         320             /* a Codec 2 frame's speech */
#define FDV_SUBS        4
#define FDV_NIN_MAX     1440            /* freedv_nin() at most (checked by fdv_open) */
#define FDV_PEAK        16384           /* the transmit signal's peak (codec2's OFDM_PEAK) */
#define FDV_ARENA       (128 * 1024)    /* bytes; the most used, 98 KB: fdv_arena_peak() */

struct fdv_status {
    int sync;                           /* the modem is in sync, no longer on trial */
    int speech;                         /* the last frame gave speech */
    int errors;                         /* ... with bit errors left after the LDPC */
    float snr_db;                       /* in 3 kHz */
    float foff_hz;                      /* the signal's frequency offset */
    char call[16];                      /* the last callsign received (FreeDV's "reliable text") */
    uint32_t call_n;                    /* callsigns received so far */
};

/* From the start, the memory of the last one given back: 0, or -1 (the
 * arena too small, or codec2 not as expected) */
int fdv_open(void);
size_t fdv_arena_peak(void);            /* bytes used at most since fdv_open() */

/* Receiving: exactly fdv_nin() samples in (it varies a little: the modem
 * follows the sender's clock); returns the speech samples out, FDV_FRAME
 * or 0 (no sync, or squelched) */
int fdv_nin(void);
int fdv_rx(const int16_t *modem, int16_t *speech);
const struct fdv_status *fdv_status(void);

/* Transmitting: four times a Codec 2 frame's speech, then the frame. The
 * same as codec2's freedv_tx(), whose work comes in five parts here. */
void fdv_set_call(const char *call);    /* up to 8 characters; "" none */
void fdv_encode(int sub, const int16_t speech[FDV_SUB]);
void fdv_modulate(int16_t modem[FDV_FRAME]);

#endif
