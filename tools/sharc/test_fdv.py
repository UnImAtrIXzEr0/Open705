#!/usr/bin/env python3
"""Run FreeDV's part of our compiled DSPPROG.BIN in the SHARC simulator and
compare it with the same C code on the PC.

    python3 tools/sharc/test_fdv.py [rx USB] [rx LSB] [tx USB] [tx LSB]

After src/tests/test_fdv.py, which builds src/tests/fdv_host.c and leaves its
modem signals, and tools/sharc/build_dsp.py. All four at once without
arguments; some 4 minutes on 4 cores.

The program boots as in test_dsp_boot.py and gets the words the ARM sends
for the mode (drivers/radio.c). Receiving, SPORT4A brings a modem signal
with noise, and the words for the ARM in SPORT6B's slot 0 must be those of
the PC's. Transmitting, SPORT5B brings the ARM's modem signal and SPORT3B a
tone for the microphone; the IF on SPORT2A and the microphone's words must be
the PC's. "The same": as far as float rounding goes, and at a fixed delay.

It also counts the instructions a frame takes: at 246 MHz a 48 kHz frame has
5100 cycles.
"""
import os
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_dsp_boot as T        # noqa: E402  (the simulator and its links)

S = T.S
REPO = os.path.join(HERE, '..', '..')
DSP = os.path.join(REPO, 'src', 'build', 'dsp')
HOST = os.path.join(REPO, 'src', 'build', 'test', 'fdv')
QUIET, DATA = 600, 3600         # frames: silence first, then the signal

WORDS = {'USB': (0x11000000, 0x20828078, 0x22272713), 'LSB': (0x11000000, 0x20828078, 0x22282813)}
RATES, AGC_2S, ALC_HALF, TX_ON = 0x73060606, 0x23000007, 0x6F004000, 0x00800000


class Sharc(T.Sharc):
    """and EMUCLK, by which the program times its frames: here a count of
    instructions"""
    def get_ureg(self, c):
        return self.cycles & 0xFFFFFFFF if c == 0x69 else super().get_ureg(c)


class Dma(T.FrameDma):
    """and SPORT5B, the ARM's DCR_PLAY. Frames as far apart as on the chip:
    with less, a transmit frame's work does not fit and the loop falls behind"""
    PERIOD = 5100

    def tick(self, sim):
        fire = self.n + 1 >= self.PERIOD
        super().tick(sim)
        if not fire:
            return
        R, d = sim.iop_regs, 0x800 + 0x4C
        ctl = R.get(0x801, 0)
        if not (ctl >> 24 & 1 and ctl >> 20 & 1):
            return
        if (5, 'B') not in self.live:
            self.load(sim, d, R.get(d + 3, 0))
            self.live.add((5, 'B'))
        for _ in range(2):
            k = self.count.get((5, 'B'), 0)
            self.count[5, 'B'] = k + 1
            sim.wr(0x80000 + (R[d] & 0x7FFFF), self.source(5, 'B', k))
            R[d] = (R[d] + S.s32(R[d + 1])) & 0xFFFFFFFF
            R[d + 2] -= 1
            if R[d + 2] == 0:
                self.load(sim, d, R[d + 3])


def u32(x):
    return int(x) & 0xFFFFFFFF


def signals(tx, side):
    """what goes in, two words a frame: the IQ, or the microphone and the ARM"""
    if tx:
        x = np.fromfile(os.path.join(HOST, 'our_modem.raw'), '<i2')[4000:4000 + DATA // 6]
        play = np.zeros(DATA, np.int64)
        play[::6] = (x.astype(np.int64) & 0xFFFF) << 16 | 2 << 8
        t = np.arange(DATA) / 48000
        mic = np.round(0.02 * np.sin(2 * np.pi * 700 * t) * 2 ** 31).astype(np.int64) & ~0xFF
        return np.stack([mic, play], 1)
    iq = np.fromfile(os.path.join(HOST, f'air_{side}_0_99.iq'), '<f4').reshape(-1, 2)[60000:60000 + DATA]
    r = np.random.default_rng(1)
    z = (iq + r.normal(0, 0.15, iq.shape)) * 1e-3
    return np.round(z * 2 ** 31).astype(np.int64) & ~0xFF


def simulate(tx, side, sig):
    """-> the outputs, two words a frame, SPORT2A and 6B, from the first
    frame of sig on; instructions a frame: mean and most"""
    syms = {f[2]: int(f[0], 16) for f in (l.split() for l in open(os.path.join(DSP, 'dsp.dump')))
            if len(f) == 3 and f[1] == 's'}
    raw = bytes(T.REV[b] for b in open(os.path.join(DSP, 'DSPPROG.BIN'), 'rb').read())
    words = [int.from_bytes(raw[i:i + 4], 'little') for i in range(0, len(raw), 4)]
    sim = Sharc()
    for k, w in enumerate(words[:384]):
        sim.p_set(2 * (0x92000 + k), w & 0xFFFF)
        sim.p_set(2 * (0x92000 + k) + 1, w >> 16)
    sim.goto(0x8C004)
    sim.iop[0x1000] = T.SpiDma(words)
    sim.iop[0x4400] = S.Twi()
    sim.iop[0x1C32] = S.Dpi()
    spib = T.BootSpib(words)
    sim.iop[0x2800] = spib
    start = [None]              # the frame sig starts with
    got = {(2, 'A'): [], (6, 'B'): []}
    use = {(3, 'B'), (5, 'B')} if tx else {(4, 'A')}

    def source(x, ch, k):
        n, slot = divmod(k, 2)
        if start[0] is None or (x, ch) not in use or not 0 <= n - start[0] < len(sig):
            return 0
        if tx:
            return u32(sig[n - start[0]][0 if x == 3 else 1])
        return u32(sig[n - start[0]][slot])

    dma = Dma(source, lambda x, ch, w: got[x, ch].append(w) if (x, ch) in got else None)
    sim.tickers.append(dma)

    def frames(n):
        end = len(got[6, 'B']) + 2 * n
        while len(got[6, 'B']) < end:
            sim.step()

    frames(64)
    for w in (*WORDS[side], RATES, AGC_2S, ALC_HALF, *((TX_ON,) if tx else ())):
        for k in (24, 16, 8, 0):
            spib.xfer(sim, w >> k & 0xFF)
            for _ in range(60):
                sim.step()
        for _ in range(6000):
            sim.step()
    frames(QUIET)
    for k in range(5):
        sim.wr(syms['_prof_max'] + k, 0)
    sync0 = sim.rd(syms['_resyncs'])
    start[0] = dma.count[4, 'A'] // 2 + 8
    at = {k: len(v) for k, v in got.items()}
    frames(len(sig) + 700)
    cost = sim.rd(syms['_prof_avg']), sim.rd(syms['_prof_max'])
    return {k: np.array(v[at[k]:], np.int64).reshape(-1, 2) for k, v in got.items()}, cost, \
        sim.rd(syms['_resyncs']) - sync0


def host(tx, side, sig, shift):
    """the PC's, with shift frames of silence more before: which of the 6
    frames of an 8 kHz sample the signal starts at is by chance"""
    a = os.path.join(HOST, f'sharc_{tx}_{side}_{shift}')
    pad = np.zeros((QUIET + shift, 2), np.int64)
    np.concatenate([pad, sig, np.zeros((700, 2), np.int64)]).astype(np.uint32).astype('<u4').tofile(a + '.in')
    subprocess.run([os.path.join(HOST, 'fdv_host'), 'sharc', 'tx' if tx else 'rx', side, a + '.in', a + '.out'],
                   check=True)
    out = np.fromfile(a + '.out', '<i4').astype(np.int64)
    return out.reshape(-1, 3 if tx else 1)[QUIET + shift:]


def samples(w, tag):
    """the ARM's words with this tag -> their samples"""
    w = np.asarray(w) & 0xFFFFFFFF
    w = w[w >> 24 == tag]
    return (((w >> 8 & 0xFFFF) ^ 0x8000) - 0x8000).astype(float)


def nearest(a, b, lags):
    """b against a at the best delay: (largest difference / b's peak, delay)"""
    best = (9.0, 0)
    for lag in lags:
        x, y = (a[lag:], b) if lag >= 0 else (a, b[-lag:])
        n = min(len(x), len(y))
        best = min(best, (float(np.max(np.abs(x[:n] - y[:n])) / np.max(np.abs(b))), lag))
    return best


def one(case):
    way, side = case
    tx = way == 'tx'
    sig = signals(tx, side)
    got, (mean, most), resyncs = simulate(tx, side, sig)
    hosts = [host(tx, side, sig, k) for k in range(6)]
    tag = 0x1E if tx else 0x1D
    ours = samples(got[6, 'B'][:, 0], tag)
    err, lag = min(nearest(ours, samples(h[:, -1], tag), range(-20, 120)) for h in hosts)
    res = [(err < 1e-3, f'{way} {side}: the {len(ours)} words {tag:02X} for the ARM = the PC\'s, '
                        f'{lag} samples later (largest difference {err:.1e} of the peak)')]
    if tx:
        z = ((got[2, 'A'] ^ 0x80000000) - 0x80000000) / 2 ** 31
        h = hosts[0][:, :2] / 2 ** 31
        err, lag = nearest(z[:, 0] + 1j * z[:, 1], h[:, 0] + 1j * h[:, 1], range(0, 600))
        res.append((err < 1e-3, f'tx {side}: the IF = the PC\'s, {lag} frames later (largest difference '
                                f'{err:.1e} of the peak {np.max(np.abs(z)):.3f})'))
    res.append((most < 5100 and resyncs == 0, f'{way} {side}: {mean} instructions a frame, {most} at most, of '
                                              f'5100 cycles; {resyncs} resyncs'))
    return res


def main():
    a = sys.argv[1:]
    cases = list(zip(a[::2], a[1::2])) or [(w, s) for w in ('rx', 'tx') for s in ('USB', 'LSB')]
    ok = True
    with ProcessPoolExecutor(os.cpu_count()) as ex:
        for res in ex.map(one, cases):
            for good, what in res:
                print(('ok   ' if good else 'FAIL ') + what, flush=True)
                ok &= good
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
