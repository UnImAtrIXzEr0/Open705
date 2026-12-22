# FreeDV 700D (build with `FDV=1`)

Around [codec2](https://github.com/drowe67/codec2) 1.3.0, unchanged: the
last release with the 700D mode. `src/Makefile` fetches it into
`src/third_party/codec2` at a fixed commit, only for a build with `FDV=1`.

| File | |
|---|---|
| `fdv_core.c` | receive and transmit, on codec2's `freedv_api` |
| `fdv_alloc.c` | codec2's heap: a fixed arena |
| `fdv_dot.c` | the two CMSIS-DSP products its `__EMBEDDED__` build wants |
| `fdv_libc.c` | the few C library names it wants |

The mode itself is `src/modes/fdv.c`.

**Licence:** codec2 is LGPL-2.1; the files here are LGPL-2.1-or-later. An
`APP.BIN` built with `FDV=1` contains codec2: whoever passes one on also
offers its source, all of Open705's and codec2's, and says how it is built
(`NOTICE.md`). The build without `FDV=1` has none of it.

## Tests

`make -C src FDV=1 test-fdv` runs it on the PC against codec2's own
`freedv_tx` and `freedv_rx`; after it, `python3 tools/sharc/test_fdv.py`
the compiled SHARC program in the simulator. The mode has not been on a radio yet: transmit
first into a dummy load, at low power.

To test with another station: the FreeDV program 2.4.x. Version 3.0
no longer has 700D.
