#!/usr/bin/env python3
"""FreeDV 700D on the PC, against codec2's own programs.

    make -C src FDV=1 test-fdv      (or: python3 src/tests/test_fdv.py)

Needs codec2 in src/third_party (a build with FDV=1 fetches it), gcc with
32-bit support, cmake and numpy; about a minute. It builds codec2 as it is, for
its freedv_tx and freedv_rx: the reference; and tests/fdv_host.c: the
mode as in the radio (32 bits, the same codec2 options), with the SHARC's
modulator and receiver around it for the tests "air". The speech is a
recording that comes with codec2.

It says nothing about the radio's RF, levels and timing.
"""
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

SRC = Path(__file__).resolve().parents[1]
C2 = SRC / "third_party" / "codec2"
OUT = SRC / "build" / "test" / "fdv"
REF = OUT / "codec2"
HOST = OUT / "fdv_host"
SPEECH = C2 / "raw" / "ve9qrp_10s.raw"
CALL = "DL1ABC"

results = []


def run(*cmd, **kw):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit(f"{' '.join(map(str, cmd))}: {r.returncode}\n{r.stdout[-2000:]}{r.stderr[-2000:]}")
    return r.stdout + r.stderr


def check(name, ok, what):
    results.append(ok)
    print(f"{'ok    ' if ok else 'FAILED'} {name}: {what}", flush=True)


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    run("cmake", "-S", C2, "-B", REF, "-DUNITTEST=0", "-DCMAKE_BUILD_TYPE=Release")
    run("cmake", "--build", REF, "-j4", "--target", "freedv_tx", "freedv_rx")
    defs = ["-D__EMBEDDED__", '-DGIT_HASH="1.3.0"', "-DFREEDV_MODE_EN_DEFAULT=0", "-DFREEDV_MODE_700D_EN=1",
            "-DCODEC2_MODE_EN_DEFAULT=0", "-DCODEC2_MODE_700C_EN=1", "-DWITH_FDV",
            f"-I{C2}/src", f"-I{REF}", f"-I{REF}/src"]
    cc = ["gcc", "-m32", "-msse2", "-mfpmath=sse", "-O2", "-fno-math-errno", "-ffunction-sections", *defs]
    mk = (SRC / "Makefile").read_text()
    names = re.search(r"^FDV_CODEC2 := \$\(addprefix \$\(CODEC2\)/src/,(.*?)\)", mk, re.S | re.M)[1]
    theirs = [C2 / "src" / n for n in names.replace("\\", " ").split()]
    theirs += [REF / "src" / "codebooknewamp1.c", REF / "src" / "codebooknewamp1_energy.c"]
    run("cmake", "--build", REF, "-j4", "--target", "codec2")      # makes the codebooks
    objs = [OUT / (f.stem + ".o") for f in theirs]
    with ThreadPoolExecutor(4) as ex:
        list(ex.map(lambda fo: run(*cc, "-w", "-Dmalloc=fdv_malloc", "-Dcalloc=fdv_calloc", "-Dfree=fdv_free",
                                   "-c", fo[0], "-o", fo[1]), zip(theirs, objs)))
    ours = ["tests/fdv_host.c", "modes/fdv.c", "modes/dv_call.c", "fdv/fdv_core.c", "fdv/fdv_alloc.c",
            "fdv/fdv_dot.c", *(f"dsp/{n}.c" for n in ("armlink", "tx", "ssb", "agc", "filt", "fmath"))]
    print(run(*cc, "-Wall", "-Wextra", *(f"-I{SRC / d}" for d in ("fdv", "modes", "drivers", "rtos", "dsp")),
              *(SRC / f for f in ours), *objs, "-Wl,--gc-sections", "-lm", "-o", HOST), end="")


def load(p):
    return np.fromfile(p, "<i2").astype(float)


def alike(a, b):
    """the correlation of two recordings, one shifted to fit the other"""
    n = 1 << int(np.ceil(np.log2(len(a) + len(b))))
    c = np.fft.irfft(np.fft.rfft(a, n) * np.conj(np.fft.rfft(b, n)), n)
    k = int(np.argmax(c))
    k -= n if k > n // 2 else 0
    x, y = a[max(k, 0):], b[max(-k, 0):]
    m = min(len(x), len(y))
    return float(np.dot(x[:m], y[:m]) / np.sqrt(np.dot(x[:m], x[:m]) * np.dot(y[:m], y[:m]) + 1e-9))


def stats(text):
    line = [s for s in text.splitlines() if s.startswith("frames ")][-1].split()
    return {k: float(v) for k, v in zip(line[::2], line[1::2])}


def ref_rx(modem, speech):
    """codec2's own receiver, squelched as ours; its frames without bit errors"""
    r = run(REF / "src" / "freedv_rx", "700D", modem, speech, "--squelch", "-2", "--vv")
    return len(re.findall(r"rxst: -B", r))


def main():
    build()
    call = f'"{CALL}"'

    r = run(HOST, "same", SPEECH)
    check("transmitter = codec2's freedv_tx()", " 0 differ" in r, r.strip())

    # codec2 sends, we receive; the same signal through its own receiver
    ref_m, our_s, ref_s = OUT / "ref_modem.raw", OUT / "our_speech.raw", OUT / "ref_speech.raw"
    # (1.3.0's freedv_tx crashes with --reliabletext once all is sent: it frees
    # the text after the modem. The file then lacks its last part of a frame.)
    rc = subprocess.run([REF / "src" / "freedv_tx", "700D", SPEECH, ref_m, "--clip", "1", "--txbpf", "1",
                         "--reliabletext", CALL], capture_output=True).returncode
    if rc not in (0, -11) or ref_m.stat().st_size < 150000:
        sys.exit(f"freedv_tx: {rc}")
    r = run(HOST, "rx", ref_m, our_s)
    s = stats(r)
    check("codec2 sends, we receive", s["errors"] == 0 and s["speech"] >= 55 and call in r and s["gaps"] == 0,
          f"{s['speech']:.0f} frames, {s['errors']:.0f} with errors, callsign {'yes' if call in r else 'no'}")
    ref_rx(ref_m, ref_s)
    c = alike(load(our_s), load(ref_s))
    check("our speech = freedv_rx's", c > 0.999, f"correlation {c:.6f}")

    # we send, codec2 receives: the same speech as from its own transmitter,
    # given the level the mode gives the microphone's (half: modes/fdv.c)
    m, s1, s2 = OUT / "our_modem.raw", OUT / "ref_of_ours.raw", OUT / "ref_of_ref.raw"
    half, half_m = OUT / "half.raw", OUT / "half_modem.raw"
    x = np.fromfile(SPEECH, "<i2").astype(int)
    (np.sign(x) * (np.abs(x) // 2)).astype("<i2").tofile(half)
    run(REF / "src" / "freedv_tx", "700D", half, half_m, "--clip", "1", "--txbpf", "1")
    run(HOST, "tx", SPEECH, m, CALL)
    n = ref_rx(m, s1)
    ref_rx(half_m, s2)
    c = alike(load(s1), load(s2))
    check("we send, codec2 receives", c > 0.99 and n >= 58,
          f"{n} good frames, its speech against that of its own signal: correlation {c:.6f}")

    # the whole way, the SHARC's part too
    cases = [("USB", 0, 99), ("LSB", 0, 99), ("USB", 40, 10), ("USB", -40, 10), ("LSB", 40, 5), ("USB", 0, 3),
             ("USB", 20, 1), ("LSB", 0, 0)]

    def air(c):
        name = OUT / f"air_{c[0]}_{c[1]}_{c[2]}"
        return run(HOST, "air", SPEECH, f"{name}.raw", *c, CALL, f"{name}.iq", f"{name}.link")
    with ThreadPoolExecutor(4) as ex:
        texts = list(ex.map(air, cases))
    for c, r in zip(cases, texts):
        s = stats(r)
        # after the signal's end the modem holds on for some frames, all wrong
        good = s["speech"] - s["errors"]
        ref = ref_rx(OUT / f"air_{c[0]}_{c[1]}_{c[2]}.link", OUT / "x.raw")
        name = f"air {c[0]} {c[1]:+d} Hz, SNR {c[2] if c[2] < 99 else 'no noise'}"
        check(name, good >= ref - 5 and good >= (58 if c[2] > 2 else 40) and abs(s["foff"] - c[1] * (
                  1 if c[0] == "USB" else -1)) < 3 and s["failed"] == 0 and (call in r or c[2] < 3) and
              "off at the end" in r and s["gaps"] == 0 and s["drops"] == 0,
              f"{good:.0f} good frames of {s['tx_frames']:.0f} sent (freedv_rx: {ref}), offset seen {s['foff']:.1f} Hz, "
              f"callsign {'yes' if call in r else 'no'}, gaps {s['gaps']:.0f}, memory {s['memory']:.0f}")
    print("       " + texts[0].splitlines()[0])

    # what goes to the FPGA, received by numpy and codec2 only: the sideband
    # (the transmit IF is mirrored, dsp/tx.c), what is outside the channel
    for side, sign in (("USB", 1), ("LSB", -1)):
        iq = np.fromfile(OUT / f"air_{side}_0_99.iq", "<f4").reshape(-1, 2).astype(float)
        z = iq[:, 0] - 1j * iq[:, 1]
        f = np.fft.fft(z)
        hz = np.fft.fftfreq(len(z), 1 / 48000)
        p = np.abs(f) ** 2
        inside = (hz * sign > 900) & (hz * sign < 2100)
        far = (hz * sign < 0) | (hz * sign > 3000)
        out = 10 * np.log10(p[far].sum() / p[inside].sum())
        f[np.abs(hz) > 4000] = 0
        a = np.real(np.fft.ifft(f))[::6]
        (a * 8000 / np.abs(a).max()).astype("<i2").tofile(OUT / "if.raw")
        ref_rx(OUT / "if.raw", OUT / "if_speech.raw")
        c = alike(load(OUT / "if_speech.raw"), load(OUT / f"air_{side}_0_99.raw"))
        share = p[inside].sum() / p.sum()
        check(f"the {side} transmit signal", c > 0.99 and out < -50 and share > 0.99,
              f"codec2 receives it as we do (correlation {c:.6f}); {100 * share:.2f} % within 900..2100 Hz, "
              f"the other sideband and beyond 3 kHz {out:.0f} dB")

    print(f"{len(results)} checks, {results.count(False)} failed")
    return results.count(False) != 0


if __name__ == "__main__":
    sys.exit(main())
