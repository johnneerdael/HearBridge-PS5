# liblc3 (vendored)

Google's [liblc3](https://github.com/google/liblc3), commit `f9c127f`,
Apache-2.0 (see `LICENSE`). Only the library sources and public headers are
vendored here; the upstream tools, tests, Python wrapper and build files are
left out.

HearBridge builds this copy with:

```text
-DLC3_PLUS=1 -DLC3_PLUS_HR=0 -O3 -ffast-math
```

`LC3_PLUS=1` enables the 2.5 ms and 5 ms LC3plus frame durations used by the
A2DP LC3plus vendor codec; `LC3_PLUS_HR=0` leaves out the 96 kHz HR mode
because HearBridge captures 48 kHz and the A2DP path here only offers 48 kHz.
The 10 ms mode is plain LC3.

The encoder is used through `src/a2dp/lc3plus.c`. It needs no platform
libraries beyond `malloc`, `free`, `memcpy`, `memmove` and `memset`, all of
which are already in the PS5 payload import allowlist.
