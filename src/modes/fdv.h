/* FreeDV 700D on the ARM (fdv.c): the mode dv_fdv (modes.h). */
#ifndef FDV_H
#define FDV_H
#include <stdint.h>
#include "modes.h"

/* how far ahead of the DMA its sound and signal are put (play_set_ahead):
 * a modem frame is computed in one go. In an emulated Cortex-A9 the worst one
 * took 17 million instructions, 43 ms at one a cycle; the ring takes 100 ms */
#define FDV_AHEAD_MS 85

struct fdv_stats {
    uint32_t frames, sync, speech, errors;      /* modem frames; in sync, with speech, with bit errors left */
    uint32_t calls, texts;                      /* overs, callsigns received */
    uint32_t gaps, drops;                       /* the speech ran out, had too much: samples off */
    uint32_t tx_starts, tx_frames;
    int snr_db10, foff_hz10;                    /* the last in sync, x 10 */
    int open_failed;                            /* codec2 did not start (its memory) */
    int tx_peak;                                /* the transmit audio's peak (Q15) since asked */
};
extern struct fdv_stats fdv_stats;

#endif
