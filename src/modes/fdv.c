/* FreeDV 700D on the ARM: digital voice in an SSB channel. The modem (17
 * OFDM carriers, 1 to 2 kHz of the audio), its LDPC code and the vocoder
 * (Codec 2 700C) are codec2's (src/fdv); this is what they need here.
 *
 * Unlike the other digital modes it is not FM: the SHARC (dsp/armlink.c)
 * sends the SSB receiver's audio at 8 kHz, and what comes back is the
 * audio for its SSB modulator, at 8 kHz too (modes.h, FDV_LINK_WORD).
 *
 * Receiving: a modem frame (160 ms) at a time to fdv_rx(), which gives its
 * 160 ms of speech at once. The speech goes through a queue and out a
 * sample for each one received, so the SHARC's clock paces it. The modem's
 * frames vary by some samples as it follows the sender's clock, so an over
 * starts with SLACK of silence; if the queue runs dry all the same, SLACK
 * again, and if it grows past SLACK twice over, the excess is dropped.
 *
 * A call (drivers/call_rx.c: the caller on the screen, the RX LED) starts
 * with the first speech and ends when the modem loses sync. The callsign
 * comes from FreeDV's text channel, over some seconds.
 *
 * Transmitting: the speech of a modem frame is encoded as it comes, 40 ms
 * at a time, the frame made with its last sample and sent while the next
 * one is spoken. At the end (fdv_tx_stop()) the frame begun is filled with
 * silence and sent, then a silent one: the receiver's modem gives a frame
 * only once it has the start of the next. */
#include <string.h>
#include "fdv.h"
#include "fdv_core.h"
#include "dv_call.h"
#include "settings.h"

#define SLACK   320                     /* samples: 40 ms */
#define QUEUE   4096                    /* a power of 2 */
/* The transmit audio, about +-1 at full level (Q15 here), to the peak
 * codec2 wants its speech at, 16384 or more */
#define MIC_NUM 1
#define MIC_DEN 2

struct fdv_stats fdv_stats;

static int ready;                       /* fdv_open() went well */

/* ---- receiving ---- */

static int16_t modem[FDV_NIN_MAX], speech[FDV_NIN_MAX];
static int n_modem;
static int16_t queue[QUEUE];
static uint32_t q_wr, q_rd;
static uint32_t samples;                /* received since the start: the clock */
static uint32_t texts_seen;
static int snr_sent;

static void put(const int16_t *x, int n)        /* x 0: silence */
{
    for (int i = 0; i < n; i++)
        queue[q_wr++ & (QUEUE - 1)] = x ? x[i] : 0;
}

static void frame(void)
{
    const struct fdv_status *st = fdv_status();
    int n = fdv_rx(modem, speech), snr;

    fdv_stats.frames++;
    if (st->sync) {
        fdv_stats.sync++;
        fdv_stats.snr_db10 = (int)(st->snr_db * 10.0f);
        fdv_stats.foff_hz10 = (int)(st->foff_hz * 10.0f);
    }
    if (n > 0) {
        int over;

        fdv_stats.speech++;
        fdv_stats.errors += (uint32_t)st->errors;
        if (!dv_call_active()) {
            dv_call_begin(DV_MODE_FDV);
            fdv_stats.calls++;
            snr_sent = -100;
            q_rd = q_wr;
            put(0, SLACK);
        } else if (q_wr == q_rd) {
            put(0, SLACK);
        }
        put(speech, n);
        over = (int)(q_wr - q_rd) - n - 2 * SLACK;
        if (over > 0) {
            q_rd += (uint32_t)over;
            fdv_stats.drops += (uint32_t)over;
        }
    } else if (!st->sync) {
        dv_call_end();
    }
    if (!dv_call_active())
        return;
    if (st->call_n != texts_seen) {
        texts_seen = st->call_n;
        fdv_stats.texts++;
        dv_call_text(DV_T_SRC, st->call, (int)strlen(st->call));
    }
    /* the SNR, dB + 128, in the message the other modes send their IDs in */
    snr = (int)(st->snr_db + (st->snr_db < 0.0f ? -0.5f : 0.5f));
    if (st->sync && snr != snr_sent) {
        snr_sent = snr;
        dv_call_ids(0, 0, 0, snr + 128, 0);
    }
}

static void fdv_rx_start(void)
{
    ready = fdv_open() == 0;
    if (!ready)
        fdv_stats.open_failed++;
    dv_call_end();
    n_modem = 0;
    q_wr = q_rd = 0;
    samples = texts_seen = 0;
}

static void fdv_rx_samples(const int16_t *x, int n)
{
    int16_t out[64];

    if (!ready)
        return;
    for (int i = 0; i < n; i++) {
        modem[n_modem++] = x[i];
        if (n_modem >= fdv_nin()) {
            n_modem = 0;
            frame();
        }
    }
    samples += (uint32_t)n;
    dv_call_tick(samples / (FDV_RATE / 1000));
    while (n > 0 && (q_wr != q_rd || dv_call_active())) {
        int m = n < 64 ? n : 64;

        for (int i = 0; i < m; i++) {
            if (q_wr != q_rd) {
                out[i] = queue[q_rd++ & (QUEUE - 1)];
            } else {
                out[i] = 0;
                fdv_stats.gaps += (uint32_t)dv_call_active();
            }
        }
        if (dv_pcm)
            dv_pcm(out, m);
        n -= m;
    }
}

/* ---- transmitting ---- */

static int16_t mic_in[FDV_SUB];         /* the Codec 2 frame being spoken */
static int16_t air[FDV_FRAME];          /* the modem frame being sent */
static int n_mic, sub, pos;
static int sending;                     /* air[] holds a frame */
static int ending, done;                /* fdv_tx_stop() asked; all sent */
static int tail;                        /* frames still to be made once ending */

static void fdv_tx_start(void)
{
    struct settings s;                  /* who we are: SET > My Station */

    ready = fdv_open() == 0;
    if (!ready)
        fdv_stats.open_failed++;
    settings_get(&s);
    fdv_set_call(s.my_call);
    n_mic = sub = pos = 0;
    sending = ending = done = 0;
    tail = 0;
    fdv_stats.tx_starts++;
}

static void fdv_tx_stop(void)
{
    ending = 1;
    tail = n_mic || sub ? 2 : 1;        /* the one begun, and a silent one */
}

/* a modem frame's speech is in: the next one to send, or the end */
static void next_frame(void)
{
    pos = 0;
    if (ending && tail-- == 0) {
        sending = 0;
        done = 1;
        return;
    }
    fdv_modulate(air);
    sending = 1;
    fdv_stats.tx_frames++;
}

/* The audio in and the modem's signal out run on one clock, so a frame is
 * always sent when the next one's speech is in. out: one sample. */
static int fdv_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    int a = mic < 0 ? -mic : mic;

    if (a > fdv_stats.tx_peak)
        fdv_stats.tx_peak = a;
    if (done || !ready) {
        out[0] = 0;
        return ready ? 0 : !ending;
    }
    out[0] = sending ? air[pos++] : 0;
    mic_in[n_mic++] = ending ? 0 : (int16_t)(mic * MIC_NUM / MIC_DEN);
    if (n_mic == FDV_SUB) {
        n_mic = 0;
        fdv_encode(sub, mic_in);
        if (++sub == FDV_SUBS) {
            sub = 0;
            next_frame();
        }
    }
    return !done;
}

const struct dv_mode dv_fdv = {
    "FreeDV 700D", fdv_rx_start, fdv_rx_samples, fdv_tx_start, fdv_tx_sample, fdv_tx_stop
};
