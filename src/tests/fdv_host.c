/* FreeDV 700D on the PC (tests/test_fdv.py runs it): modes/fdv.c and src/fdv
 * as the radio has them, and with "air" the SHARC's part too (dsp/tx.c,
 * ssb.c, armlink.c ...), from the microphone to the speaker over a made-up
 * channel. What it cannot show: the radio's RF, its levels, its timing.
 *
 *   fdv_host rx MODEM.raw SPEECH.raw            the mode's receiver
 *   fdv_host tx SPEECH.raw MODEM.raw [CALL]     the mode's transmitter
 *   fdv_host same SPEECH.raw                    fdv_core's transmitter against codec2's freedv_tx()
 *   fdv_host ptt SPEECH.raw                     short and long overs, turned round at once
 *   fdv_host air SPEECH.raw OUT.raw USB|LSB OFFSET_HZ SNR_DB [CALL [IQ.raw [LINK.raw]]]
 *
 * All 8 kHz, 16 bits, but IQ.raw (what goes to the FPGA): 48 kHz, two
 * floats a sample. LINK.raw: what the SHARC's receiver gives the ARM. SNR in 3 kHz against the mean power, 99 for no noise. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "call_rx.h"
#include "dv_call.h"
#include "fdv.h"
#include "fdv_core.h"
#include "fdv_alloc.h"
#include "freedv_api.h"
#include "reliable_text.h"
#include "settings.h"
/* the SHARC's */
#include "rx.h"
#include "armlink.h"
#include "tx.h"

int link_rate_word, link_play_word, link_out;   /* dsp/main.c's */
int keyer_on(void) { return 0; }
float keyer_env(void) { return 0.0f; }
void (*dv_voice)(int codec, const uint8_t *b, int n);
void (*dv_pcm)(const int16_t *x, int n);

static char my_call[9];
static FILE *f_out;
static long n_pcm;

void settings_get(struct settings *s)
{
    memset(s, 0, sizeof *s);
    strcpy(s->my_call, my_call);
}

void vAssertCalled(const char *file, int line)
{
    printf("assert %s %d\n", file, line);
    exit(3);
}

int call_rx_post(int type, const uint8_t *p, int n)
{
    static int begun;

    if (type == 1 && !begun)
        printf("call begins\n"), begun = 1;
    if (type == 2)
        printf("call ends\n"), begun = 0;
    if (type == 4)
        printf("call text %d \"%.*s\"\n", p[1], n - 2, (const char *)p + 2);
    return 1;
}

static void pcm_out(const int16_t *x, int n)
{
    fwrite(x, 2, (size_t)n, f_out);
    n_pcm += n;
}

static int16_t *load(const char *name, int *n)
{
    FILE *f = fopen(name, "rb");
    int16_t *x;
    long size;

    if (!f)
        exit((perror(name), 2));
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    x = malloc((size_t)size + 2);
    *n = (int)fread(x, 2, (size_t)size / 2, f);
    fclose(f);
    return x;
}

static void stats(void)
{
    printf("frames %u sync %u speech %u errors %u calls %u texts %u gaps %u drops %u snr %.1f foff %.1f "
           "played %ld tx_frames %u memory %u failed %d\n",
           (unsigned)fdv_stats.frames, (unsigned)fdv_stats.sync, (unsigned)fdv_stats.speech,
           (unsigned)fdv_stats.errors, (unsigned)fdv_stats.calls, (unsigned)fdv_stats.texts,
           (unsigned)fdv_stats.gaps, (unsigned)fdv_stats.drops, fdv_stats.snr_db10 / 10.0,
           fdv_stats.foff_hz10 / 10.0, n_pcm, (unsigned)fdv_stats.tx_frames, (unsigned)fdv_arena_peak(),
           fdv_stats.open_failed);
}

static void no_text(reliable_text_t t, const char *s, int n, void *ctx)
{
    (void)t, (void)s, (void)n, (void)ctx;
}

static int same(const char *in)
{
    static int16_t ours[1 << 21], ref[1 << 21];
    int n, frames, bad = 0;
    int16_t *x = load(in, &n);
    struct freedv *f;
    reliable_text_t t;

    frames = n / FDV_FRAME;
    if (frames > (1 << 21) / FDV_FRAME)
        frames = (1 << 21) / FDV_FRAME;
    fdv_open();
    for (int i = 0; i < frames; i++) {
        for (int s = 0; s < FDV_SUBS; s++)
            fdv_encode(s, x + i * FDV_FRAME + s * FDV_SUB);
        fdv_modulate(ours + i * FDV_FRAME);
    }
    fdv_arena_reset();                  /* its memory again: codec2's own way in it */
    f = freedv_open(FREEDV_MODE_700D);
    if (!f)
        return printf("no memory for the second one\n"), 1;
    freedv_set_eq(f, true);             /* as fdv_open() sets it up */
    freedv_set_clip(f, true);
    freedv_set_tx_bpf(f, 1);
    t = reliable_text_create();
    reliable_text_set_string(t, "", 0);
    reliable_text_use_with_freedv(t, f, no_text, 0);
    for (int i = 0; i < frames; i++)
        freedv_tx(f, ref + i * FDV_FRAME, x + i * FDV_FRAME);
    for (int i = 0; i < frames * FDV_FRAME; i++)
        bad += ours[i] != ref[i];
    printf("same: %d samples, %d differ\n", frames * FDV_FRAME, bad);
    return bad != 0;
}

/* ---- the whole way ---- */

static double gauss(void)
{
    double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = (rand() + 1.0) / (RAND_MAX + 2.0);

    return sqrt(-2.0 * log(u)) * cos(2.0 * M_PI * v);
}

static int air(int argc, char **argv)
{
    int n, len, pos = 0, on = 1, n_rx = 0, n_batch = 0, play_n = 0, going = 1;
    int16_t *x = load(argv[2], &n), batch[40];
    int mode = strcmp(argv[4], "LSB") ? RX_FDV : RX_FDVL;
    double offset = atof(argv[5]), snr = atof(argv[6]), power = 0.0, sigma, peak = 0.0;
    float *si, *sq;
    static int16_t ring[1 << 12];       /* play_tx.c's: the signal some ms late */
    unsigned wr = 480, rd = 0;
    FILE *iq = argc > 8 ? fopen(argv[8], "wb") : 0, *lk = argc > 9 ? fopen(argv[9], "wb") : 0;
    struct rx_setup setup = { mode, 0.0f, 3000.0f, 0.0f, 2.0f, 0.0f };

    if (argc > 7)
        strncpy(my_call, argv[7], 8);
    link_rate_word = (int)FDV_LINK_WORD;
    len = (n + 3 * FDV_FRAME) * 6 + 48000;
    si = calloc((size_t)len, sizeof *si);
    sq = calloc((size_t)len, sizeof *sq);

    /* the transmitter: a frame at 48 kHz, the ARM's part on each word 1E */
    dv_fdv.tx_start();
    tx_peak(0x6F000000 | 16384);        /* the ALC's peak at half scale */
    for (int t = 0; t < len; t++) {
        /* tx.c's MIC_GAIN is 10: the file's level becomes the audio's */
        float mic = pos < n ? (float)x[pos] / 327680.0f : 0.0f;

        if (t % 6 == 5 && pos < n)
            pos++;
        if (pos == n && going)
            dv_fdv.tx_stop(), going = 0;
        link_play_word = 0;
        if (++play_n == 6) {
            play_n = 0;
            link_play_word = (int)((unsigned)(ring[rd & 4095] & 0xFFFF) << 16) | LINK_PLAY_TX << 8;
            ring[rd++ & 4095] = 0;
        }
        tx_frame(on, mode, mic, &si[t], &sq[t]);
        if (link_out) {
            int16_t out[LINK_TX_PER];
            int more = dv_fdv.tx_sample((int16_t)(link_out >> 8), out);

            ring[wr++ & 4095] = out[0];
            if (!more && on > 0 && --n_batch < -520)    /* the ring sent on: off */
                on = 0;
            link_out = 0;
        }
        if (iq) {
            fwrite(&si[t], sizeof(float), 1, iq);
            fwrite(&sq[t], sizeof(float), 1, iq);
        }
        power += (double)si[t] * si[t] + (double)sq[t] * sq[t];
        if (hypot(si[t], sq[t]) > peak)
            peak = hypot(si[t], sq[t]);
    }
    power /= (double)fdv_stats.tx_frames * FDV_FRAME * 6;
    printf("tx: peak %.3f of the ALC's, mean %.1f dB under it, %s at the end\n", peak / 0.5,
           -10.0 * log10(power / 0.25), on ? "still on" : "off");

    /* the channel: the frequency @offset higher, noise. In the FPGA's
     * formats the spectrum is mirrored on both sides (dsp/tx.c, rx.h).
     * Weak as on the air: 60 dB down, so the AGC works */
    sigma = snr < 99.0 ? sqrt(power / 2.0 * pow(10.0, -snr / 10.0) * 48000.0 / 3000.0) : 0.0;
    dv_pcm = pcm_out;
    f_out = fopen(argv[3], "wb");
    dv_fdv.rx_start();
    link_out = 0;
    rx_fdv.reset(&setup);
    n_batch = 0;
    for (int t = 0; t < len; t++) {
        double a = -2.0 * M_PI * offset * t / 48000.0;
        double i = si[t] * cos(a) - sq[t] * sin(a) + sigma * gauss();
        double q = si[t] * sin(a) + sq[t] * cos(a) + sigma * gauss();
        struct rx_frame f = { (int)(i * 1e-3 * 2147483647.0), (int)(q * 1e-3 * 2147483647.0), 0, 0 };

        rx_fdv.frame(&f);
        if (link_out) {
            batch[n_batch++] = (int16_t)(link_out >> 8);
            if (abs(batch[n_batch - 1]) == 32767)
                n_rx++;
            link_out = 0;
            if (n_batch == 40) {
                if (lk)
                    fwrite(batch, 2, 40, lk);
                dv_fdv.rx_samples(batch, 40);
                n_batch = 0;
            }
        }
    }
    printf("rx: %d samples at full scale\n", n_rx);
    stats();
    return 0;
}

/* The PTT as nobody should press it: let go after n samples, received by
 * the same instance at once, again and again, and the mode left in the
 * middle of a call. How long the transmitter goes on after the PTT is let go
 * must stay under radio.c's limit, 800 ms. */
static int ptt(const char *in)
{
    static const int lens[] = { 0, 1, 319, 320, 321, 1279, 1280, 1281, 2560, 16000, 1, 0, 24000 };
    static int16_t sent[64000];
    int n, bad = 0, tail_max = 0;
    int16_t *x = load(in, &n), out[LINK_TX_PER];

    f_out = fopen("/dev/null", "wb");
    dv_pcm = pcm_out;
    for (int round = 0; round < 3; round++)
        for (unsigned k = 0; k < sizeof lens / sizeof lens[0]; k++) {
            int m = 0, i, good, want = (lens[k] + FDV_FRAME - 1) / FDV_FRAME;

            snprintf(my_call, sizeof my_call, "%s", k % 3 == 0 ? "" : k % 3 == 1 ? "DL1ABC/P" : "dl1abc");
            dv_fdv.tx_start();
            for (i = 0; ; i++) {
                if (i == lens[k])
                    dv_fdv.tx_stop();
                if (!dv_fdv.tx_sample(i < lens[k] ? x[i] : 0, out))
                    break;
                sent[m++] = out[0];
            }
            if (i - lens[k] > tail_max)
                tail_max = i - lens[k];
            memset(&fdv_stats, 0, sizeof fdv_stats);
            dv_fdv.rx_start();
            for (i = 0; i < m; i += 40)
                dv_fdv.rx_samples(sent + i, m - i < 40 ? m - i : 40);
            good = (int)fdv_stats.speech - (int)fdv_stats.errors;
            /* the modem needs some frames to find the signal; from then on
             * all must come, the last begun one too */
            if (fdv_stats.open_failed || (want >= 12 && good < want - 5))
                printf("over of %d samples: %d of %d frames received\n", lens[k], good, want), bad++;
        }
    dv_fdv.rx_start();                  /* and the mode left: any call ended */
    if (dv_call_active())
        printf("a call left over\n"), bad++;
    printf("ptt: %d bad, on for %d ms after the PTT at most, memory %u\n", bad, tail_max / 8,
           (unsigned)fdv_arena_peak());
    return bad || tail_max > 750 * 8;
}

/* The SHARC's part alone, for tools/sharc/test_fdv.py, which gives the
 * compiled program the same: files of 32-bit words, a line a 48 kHz frame.
 * rx: I, Q in; the word for the ARM out. tx: the microphone's word, the
 * ARM's word in; I, Q and the word for the ARM out. */
static int sharc(char **argv)
{
    int tx = !strcmp(argv[2], "tx"), mode = strcmp(argv[3], "LSB") ? RX_FDV : RX_FDVL, in[2], out[3];
    FILE *fi = fopen(argv[4], "rb"), *fo = fopen(argv[5], "wb");
    struct rx_setup setup = { mode, 0.0f, 3000.0f, 0.0f, 2.0f, 0.0f };

    if (!fi || !fo)
        return 2;
    link_rate_word = (int)FDV_LINK_WORD;
    if (!tx)
        rx_fdv.reset(&setup);
    else
        tx_peak(0x6F000000 | 16384);
    while (fread(in, 4, 2, fi) == 2) {
        link_out = 0;
        if (tx) {
            float si, sq;

            link_play_word = in[1];
            tx_frame(1, mode, (float)in[0] * (1.0f / 2147483648.0f), &si, &sq);
            out[0] = (int)(si * 2147483648.0f);
            out[1] = (int)(sq * 2147483648.0f);
            out[2] = link_out;
            fwrite(out, 4, 3, fo);
        } else {
            struct rx_frame f = { in[0], in[1], 0, 0 };

            rx_fdv.frame(&f);
            fwrite(&link_out, 4, 1, fo);
        }
    }
    fclose(fo);
    return 0;
}

int main(int argc, char **argv)
{
    int n;
    int16_t *x;

    setvbuf(stdout, 0, _IONBF, 0);
    if (argc >= 3 && !strcmp(argv[1], "same"))
        return same(argv[2]);
    if (argc >= 7 && !strcmp(argv[1], "air"))
        return air(argc, argv);
    if (argc >= 6 && !strcmp(argv[1], "sharc"))
        return sharc(argv);
    if (argc >= 3 && !strcmp(argv[1], "ptt"))
        return ptt(argv[2]);
    if (argc < 4)
        return 2;
    x = load(argv[2], &n);
    f_out = fopen(argv[3], "wb");
    dv_pcm = pcm_out;
    if (!strcmp(argv[1], "rx")) {
        dv_fdv.rx_start();
        for (int i = 0; i < n; i += 40)
            dv_fdv.rx_samples(x + i, n - i < 40 ? n - i : 40);
    } else {
        int16_t out[LINK_TX_PER];

        if (argc > 4)
            strncpy(my_call, argv[4], 8);
        dv_fdv.tx_start();
        for (int i = 0; ; i++) {
            if (i == n)
                dv_fdv.tx_stop();
            if (!dv_fdv.tx_sample(i < n ? x[i] : 0, out))
                break;
            fwrite(out, 2, 1, f_out);
        }
    }
    stats();
    fclose(f_out);
    return 0;
}
