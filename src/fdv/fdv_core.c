/* SPDX-License-Identifier: LGPL-2.1-or-later
 * fdv_core.h, on codec2's freedv_api. */
#include <string.h>
#include "fdv_core.h"
#include "fdv_alloc.h"
#include "codec2.h"
#include "freedv_api.h"
#include "reliable_text.h"
/* codec2's own, for what its API does not give in 700D: the frequency offset,
 * the LDPC decoder's iterations */
#include "freedv_api_internal.h"
#include "ofdm_internal.h"
#include "mpdecode_core.h"

/* dB: below it a frame is not decoded. FreeDV GUI's default for 700D. */
#define SQUELCH_DB (-2.0f)

/* The LDPC decoder's iterations at most, as codec2 has them on a PC. Its
 * __EMBEDDED__ build stops at 10, which lost frames that more would have
 * saved: 6 % at 8 dB with fading, 18 % at -1 dB without (tests/test_fdv.py).
 * It stops by itself once a frame is right, so only bad ones take them all. */
#define LDPC_ITER 100

#define CODEC_BITS 28                   /* a Codec 2 700C frame */

static struct freedv *fdv;
static reliable_text_t text;
static struct fdv_status st;
static uint8_t payload[(FDV_SUBS * CODEC_BITS + 7) / 8];        /* the frame's bits, packed */

static void on_text(reliable_text_t rt, const char *s, int n, void *ctx)
{
    (void)ctx;
    if (n < 0)
        n = 0;
    if (n > (int)sizeof st.call - 1)
        n = sizeof st.call - 1;
    memcpy(st.call, s, (size_t)n);
    st.call[n] = 0;
    st.call_n++;
    reliable_text_reset(rt);
}

int fdv_open(void)
{
    fdv = 0;
    text = 0;
    memset(&st, 0, sizeof st);
    memset(payload, 0, sizeof payload);
    fdv_arena_reset();
    if (fdv_arena_failed())
        return -1;
    fdv = freedv_open(FREEDV_MODE_700D);
    if (!fdv || fdv_arena_failed() ||
        freedv_get_n_speech_samples(fdv) != FDV_FRAME ||
        freedv_get_n_tx_modem_samples(fdv) != FDV_FRAME ||
        freedv_get_n_max_modem_samples(fdv) > FDV_NIN_MAX ||
        freedv_get_n_max_speech_samples(fdv) > FDV_NIN_MAX ||
        freedv_get_bits_per_codec_frame(fdv) != CODEC_BITS) {
        fdv = 0;
        return -1;
    }
    /* as FreeDV GUI: the speech's equaliser, the transmit signal clipped
     * (more average power for the same peak), its band-pass after it */
    freedv_set_eq(fdv, true);
    freedv_set_clip(fdv, true);
    freedv_set_tx_bpf(fdv, 1);
    freedv_set_squelch_en(fdv, true);
    fdv->ldpc->max_iter = LDPC_ITER;
    freedv_set_snr_squelch_thresh(fdv, SQUELCH_DB);
    text = reliable_text_create();
    if (!text || fdv_arena_failed()) {
        fdv = 0;
        return -1;
    }
    reliable_text_set_string(text, "", 0);
    reliable_text_use_with_freedv(text, fdv, on_text, 0);
    return 0;
}

int fdv_nin(void)
{
    return fdv ? freedv_nin(fdv) : FDV_FRAME;
}

int fdv_rx(const int16_t *modem, int16_t *speech)
{
    int n, s;

    if (!fdv)
        return 0;
    n = freedv_rx(fdv, speech, (short *)modem);
    s = freedv_get_rx_status(fdv);
    st.sync = (s & FREEDV_RX_SYNC) && !(s & FREEDV_RX_TRIAL_SYNC);
    st.speech = n > 0;
    st.errors = (s & FREEDV_RX_BIT_ERRORS) != 0;
    freedv_get_modem_stats(fdv, 0, &st.snr_db);
    st.foff_hz = fdv->ofdm->foff_est_hz;
    return n;
}

const struct fdv_status *fdv_status(void)
{
    return &st;
}

void fdv_set_call(const char *call)
{
    int n = (int)strlen(call);

    if (text)
        reliable_text_set_string(text, call, n > 8 ? 8 : n);
}

void fdv_encode(int sub, const int16_t speech[FDV_SUB])
{
    uint8_t b[(CODEC_BITS + 7) / 8];

    if (!fdv)
        return;
    codec2_encode(freedv_get_codec2(fdv), b, (short *)speech);
    for (int i = 0; i < CODEC_BITS; i++) {      /* its 28 bits after the last one's */
        int k = sub * CODEC_BITS + i, m = 0x80 >> (k & 7);

        if (b[i >> 3] & 0x80 >> (i & 7))
            payload[k >> 3] |= (uint8_t)m;
        else
            payload[k >> 3] &= (uint8_t)~m;
    }
}

void fdv_modulate(int16_t modem[FDV_FRAME])
{
    if (fdv)
        freedv_rawdatatx(fdv, modem, payload);
    else
        memset(modem, 0, FDV_FRAME * sizeof modem[0]);
}
