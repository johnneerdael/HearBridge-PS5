# Protocol expansion: LC3, LC3plus, aptX Adaptive, BlueCaster, BlueALSA

Exploration of the sibling projects, with build/run evidence and what can
realistically be added to HearBridge's classic A2DP source.

Date: 2026-12-08. HearBridge tree: release `1.7.0`, with the new LC3plus
and FastStream sources in this branch.

## Short answer

| Project | Codec / stack | License | PS5 fit | What to do |
|---|---|---|---|---|
| `../liblc3` | LC3 / LC3plus (C) | Apache-2.0 | Builds for PS5 as-is; no new imports | **LC3plus A2DP added** here. Plain LC3 is still LE Audio only. |
| `../bluez-alsa` | BlueALSA daemon + A2DP codecs (C) | MIT | Linux/ALSA, not linkable | **Reference** for LC3plus, Opus, FastStream and AAC. LC3plus and FastStream are now implemented; Opus/AAC remain candidates. |
| `../aptx-adaptive-linux` | aptX Adaptive (pure Rust) | MIT (clean-room; patent caveat) | **Ported here as a no_std PS5 staticlib** | HQ/LL have host/reference validation; hardware validation pending. aptX LL was already supported. |
| `../BlueCaster` | 13 codecs + LE Audio stack | Apache-2.0/MIT own code; BTstack non-commercial | Windows/Rust, not directly linkable | **Reference** for aptX Adaptive framing, LC3/LE Audio, Opus/SSC/FastStream. Do not copy BTstack. |

The cheapest classic-A2DP additions are now **LC3plus** and **FastStream**
(both done), then **Opus** (libopus, BSD), then **SSC** (BSD C). aptX
Adaptive remains the expensive one.

## 1. LC3 (`../liblc3`)

Upstream: Google `liblc3`, commit `f9c127f`; Apache-2.0; 12 C sources plus
`include/lc3.h`, tools and tests.

What it is:

- LC3 is the Bluetooth LE Audio codec. The README states it is designed for
  LE Audio transport; 7.5/10 ms frames, 8–48 kHz, fixed bytes per frame.
- LC3plus adds 2.5/5 ms and 96 kHz high-resolution modes; `LC3_PLUS=0
  LC3_PLUS_HR=0` gives the Bluetooth LC3 subset.
- It is **not an A2DP codec**. BlueCaster's own docs say the same: LC3 is
  sent over ISO/CIS as LE Audio, not over A2DP.

Build evidence (host, Bluetooth subset):

```text
$ make -j8 LC3_PLUS=0 LC3_PLUS_HR=0
  CC ...  LD liblc3.so
$ ls -l bin
liblc3.so  157496 bytes
```

PS5 cross-build (ps5-payload-sdk v0.50, LLVM 18):

```text
$ prospero-clang -std=c11 -O3 -Isrc -Iinclude \
    -DLC3_PLUS=0 -DLC3_PLUS_HR=0 -c src/*.c
$ llvm-ar rcs liblc3.a *.o
liblc3.a  217 KB
```

A test ELF using `lc3_setup_encoder`/`lc3_encode` links and imports only:

```text
malloc
free
memcpy
memmove
memset
```

All are already in HearBridge's PS5 import allowlist. Host round-trip:

```text
$ elc3 -b 96000 lc3_in.wav lc3.bin
$ dlc3 lc3.bin lc3_out.wav
samples 192000, encoded bytes 24540, SNR 19.38 dB
```

Conclusion: LC3 itself is ready for PS5, but there is nothing to hook it to in
classic A2DP. Adding LC3 support means adding LE Audio:

- HCI ISO data on the ACL bulk endpoints (LE Read Buffer Size v2,
  `LE_ENABLE_ISOCHRONOUS_STREAMS`, CIG/CIS create/connect).
- BAP unicast client: PACS/ASCS discovery and configuration, ASE state
  machine, presets, CIS/SDU plan.
- LC3 per channel, SDU framing, presentation delay, jitter buffer.

BlueCaster's LE Audio implementation is ~12,000 lines across
`le-audio/` and `pipeline/le.rs` before any UI or BTstack glue. That is a
separate project, not a codec PR.

## 2. aptX Adaptive (`../aptx-adaptive-linux`)

Upstream: `AKS-LOGIC/aptx-adaptive-linux`, commit `f21ecec`; MIT; clean-room
statement in `LEGAL.md`. It is a pure-Rust encoder plus PipeWire/BlueZ
patches, not a standalone C library.

What it provides:

- `crates/aptx-adaptive`: encoder, packetiser, HQ and LL profiles,
  R1/R2 decoder levels, 48/44.1/96 kHz, levels/bitrate table, ABR.
- `crates/aptx-native`: a larger native-Rust rebuild with a C ABI
  (`capi.rs`), still Rust.
- 48 kHz stereo: HQ 318/364/427 kbps (16/14/12 ms), LL 265 kbps / 10 ms /
  348-byte packets. R2 HQ adds 96 kHz and a 646 kbps row.
- RTP framing (BlueCaster's adapter documents it): plain 12-byte RTP header,
  no A2DP media payload header, one codec packet per media packet, 16-bit
  words byte-swapped. RTP SSRC carries the latency mode (`0xA3` HQ, `0xA1`
  LL), timestamp is the packet's samples per channel, or a piconet time for
  source-timed sinks.

Build/test evidence:

```text
$ cargo +1.98 test --release -p aptx-adaptive --ignore-rust-version
test result: ok. 93 passed; 0 failed
test result: ok. 2 passed; 0 failed
test result: ok. 3 passed; 0 failed
```

The reference declares `rust-version = 1.100`; this checkout was tested with
the installed 1.98 compiler using `--ignore-rust-version`. The no-std port
builds with the installed 1.89 compiler. The failure seen without `SDKROOT` was the local
macOS 27 SDK/linker issue, not the codec. Setting
`SDKROOT=MacOSX15.4.sdk` makes the tests pass.

PS5 port:

- The encoder is now vendored as `src/third_party/aptx_adaptive`, with the
  crate switched to `no_std` + `alloc` and built for
  `x86_64-unknown-none`. `src/ps5.rs` provides the C ABI and a global
  allocator backed by PS5 `malloc`/`free`; `realloc` is implemented locally so
  the ELF adds no new dynamic import.
- A C ABI wrapper exposes create/info/encode-s16/set-bitrate/level/free. The
  C glue in `src/a2dp/aptx_adaptive.c` builds the 40-byte vendor capability
  payload (44-byte service element); `avdtp_media.c` builds the RTP framing.
  The capture adapter in `aptx_adaptive_enc.c` preserves 48-frame boundaries
  across 1024-frame capture calls and drains complete packets.
- Upstream tests pass unchanged in spirit: `cargo test --release` runs
  **93 passed, 0 failed**, including the parity vectors. The C ABI test
  verifies the R1 HQ row (364 kbps, 14 ms, 656 bytes), R1 LL (265 kbps,
  10 ms, 348 bytes), and the RTP timestamp/SSRC. R2 defaults are HQ
  270 kbps / 19 ms / 656 bytes and LL 270 kbps / 10 ms / 348 bytes.
  `make test-aptx-adaptive-reference` additionally compares the C ABI and
  production capture adapter byte-for-byte against the local reference,
  including timing metadata, quality changes and MTU boundaries.
- `aptx-native` still gives a C ABI, but the implementation remains Rust;
  it is not a C library.
- Included on `main` in the 1.8.0 release. The 1.7.0 release contains
  LC3plus and FastStream, not aptX Adaptive. Real-headset validation of
  aptX Adaptive is still pending.

aptX LL is already supported in HearBridge 1.6.x through
`src/a2dp/aptx.c` + libfreeaptx:

```text
src/a2dp/aptx.c: HB_APTX_LL_VENDOR_ID / HB_APTX_LL_CODEC_ID
src/hsprefs.h:  HB_CODEC_APTX_LL = 7
tests/test_aptx.c: aptX LL capability, pick and 4-byte block path
```

So the only missing aptX family member was **Adaptive**; it is now ported.

### The Arch package is Rust too

AUR `aptx-adaptive-linux-git` (version `0.1.0.r181.f21ecec-1`, maintainer
`flyn`) is not a C library. Its `PKGBUILD`:

- depends on `pipewire`, `pipewire-audio`, `wireplumber`, `bluez`, `glibc`;
- has `cargo`, `git` and `pkgconf` as make dependencies;
- builds with `cargo build --frozen --release -p spa-codec-aptx-adaptive`;
- installs `libspa_codec_aptx_adaptive.so` as
  `libspa-codec-bluez5-aptx.so` under `/usr/lib/aptx-adaptive/spa-0.2`;
- adds a WirePlumber guard and systemd environment for `SPA_PLUGIN_DIR`,
  `APTX_ADAPTIVE_SLOT=aptx`, `APTX_ADAPTIVE_DEFAULT_MODE=ll`,
  `APTX_ADAPTIVE_START_LOW=1` and `APTX_ADAPTIVE_HEADROOM_DB=1`.

The workspace is Rust:

```text
crates/aptx-adaptive              pure-Rust encoder and RTP stream
crates/aptx-native                Rust rebuild with a C ABI (not C source)
crates/spa-codec-aptx-adaptive    Rust cdylib, the PipeWire plugin
```

The `aptx-native` C ABI is still an implementation in Rust. The AUR package
targets PipeWire's ABI (patching 1.6 to 17/16) and x86_64 Arch; it is not a
generic PS5 codec library. A PS5 path still needs a Rust staticlib built for
the PS5 or a C port.

## 3. BlueCaster

Upstream: `SeiyaFunaokaJP/BlueCaster`, `develop-v3.x`, commit `1c4b62cf`.
Own code Apache-2.0 OR MIT; distributed binaries bundle BTstack, whose license
is personal/non-commercial only. That is a hard blocker for reusing its
runtime or shipping its binary, but its docs and own codec adapters are a good
reference.

Codec inventory (`app/src/crates/codec/`):

| Codec | Transport | Reusable for HearBridge? |
|---|---|---|
| LHDC V5 | A2DP vendor | Already added (same AOSP encoder; `extern/lhdcv5-enc` is the same commit `3f9d1980…`). |
| LDAC | A2DP vendor | Already added. |
| aptX / HD / LL | A2DP vendor | Already added (libfreeaptx). |
| aptX Adaptive | A2DP vendor | **Ported here** from the MIT Rust crate; R1/R2 HQ and LL at 48 kHz. |
| Opus | A2DP vendor (Google `0x00E0/0x0001`) | libopus BSD; C; good next candidate. RTP + 1-byte media header, 20 ms frames. |
| SSC | A2DP vendor (Samsung `0x0075/0x0103`) | BSD C encoder; 864-sample frames, no media payload header; Galaxy Buds only. |
| AAC | A2DP | fdk-aac license is not free for arbitrary redistribution; avoid. |
| FastStream | A2DP vendor (CSR `0x000A/0x0001`) | **Added here**: reuses our SBC encoder, 16 blocks/8 subbands, bitpool 29, 72-byte padded frames, 3 per packet, no RTP header. Never Auto. |
| LC3 | LE Audio only | Not A2DP; see §1. |
| LC3plus | A2DP vendor (`0x08A9/0x0001`) | Added here with Google liblc3; 48 kHz, 10/5/2.5 ms. See §4. |
| LC3plus HR | 96 kHz high-resolution option | Not used; HearBridge captures 48 kHz. |
| G.722 | ASHA (hearing aids) | Not A2DP. |

Important BlueCaster details for a future aptX Adaptive port:

- `app/src/crates/codec/src/aptx_adaptive.rs` (757 lines) is the adapter:
  encoder window, RTP writer, source-timed mode, ABR (queue depth, 3 packets
  down / 30 calls up), and comments on levels for R1/R2 and 48/96 kHz.
- `app/src/crates/codec/src/lc3.rs` is explicit: "Not an A2DP codec: no
  CodecKind, no Encoder"; LE Audio drives it through `pipeline/le.rs`.
- `app/src/crates/codec/src/opus.rs` documents Android's A2DP Opus vendor ID
  and framing, and points at AOSP `a2dp_vendor_opus*`.
- `extern/` submodules are uninitialized in this checkout (git submodule
  status shows `-`), so nothing was built from BlueCaster here. Its Windows
  build also needs Visual Studio and BTstack.

## 4. LC3plus and BlueALSA (`../bluez-alsa`)

BlueALSA is the important correction to the first pass: **LC3plus is a classic
A2DP vendor codec**, not only an LE Audio feature. Its `src/a2dp-lc3plus.c`
uses:

- company id `BT_COMPID_FRAUNHOFER_IIS` = `0x08A9`, codec id `0x0001`;
- 48 or 96 kHz, mono/stereo, 2.5/5/10 ms frames;
- a 14-byte Media Codec element and a 1-byte media payload header
  (`frame_count` in bits 3:0, fragmentation in bits 7:4);
- a 96 kHz RTP timestamp clock, even for 48 kHz PCM;
- up to 15 frames and 20 ms of audio per RTP packet, with optional
  fragmentation for an oversized payload. We never fragment.

BlueALSA itself is MIT and C, but its LC3plus backend calls Fraunhofer's
`libLC3plus` (`lc3plus_enc24`, `lc3plus_dec24`), not Google's `liblc3`.
That library is not a drop-in PS5 component. Google `liblc3` has the same
LC3plus 2.5/5/10 ms modes under `-DLC3_PLUS=1`, so this branch uses it with
the 96 kHz HR mode disabled:

```text
LC3_PLUS=1 LC3_PLUS_HR=0
```

Implementation in this tree:

- `src/third_party/liblc3/` - vendored Apache-2.0 encoder/decoder;
- `src/a2dp/lc3plus.c` / `.h` - AVDTP caps, config, two mono `liblc3`
  encoders for stereo, whole-frame packetizer, 96 kHz RTP clock;
- `src/a2dp/avdtp.c` / `avdtp_media.c` - discovery, SetConfiguration,
  Auto priority, media header;
- `src/main.c` - encoder/packer branch, status and cleanup;
- `src/hsprefs.*` and the web page - the `lc3plus` codec id and picker;
- `tests/test_lc3plus.c` - bits, caps, 10/5 ms packet counts, 96 kHz clock.

Host test:

```text
$ SDKROOT=... make test-lc3plus
all LC3plus tests passed
```

Console build:

```text
$ make ps5 PS5_PAYLOAD_SDK=...
check_imports: 71 imports, NEEDED ... within 1.0.2: ok
```

So LC3plus is a real, buildable A2DP addition; hardware validation is still
pending because an LC3plus A2DP headset is not in this lab.

BlueALSA also carries **Opus** (`a2dp-opus.c`), **FastStream**
(`a2dp-faststream.c`, SBC-derived), **AAC** (`a2dp-aac.c`, fdk-aac) and
**MPEG** (`a2dp-mpeg.c`). Those are the next candidates. Its code is useful as
wire-format reference but cannot be linked into the payload: it is built
around BlueZ, D-Bus, ALSA and pthreads.

## 5. FastStream

FastStream is CSR/Qualcomm vendor codec `0x000A/0x0001`. It is not a new
DSP: it is SBC with fixed parameters. BlueALSA and BlueCaster agree on the
music direction:

- 48 kHz (44.1 kHz also allowed by the spec, but HearBridge has no resampler);
- joint stereo, 16 blocks, 8 subbands, loudness allocation, bitpool 29;
- each 71-byte SBC frame padded with zero to 72 bytes;
- three frames per L2CAP packet, 216 bytes total;
- **no RTP header and no media payload header**;
- no voice backchannel in this implementation.

The Media Codec element is 12 bytes:

```text
07 0A 00 FF 0A 00 00 00 01 00 01 01
│  │  │  │  └── vendor 0x0000000A ──┘ │  │  │
│  │  │  │        codec 0x0001 ────────┘  │  │
│  │  │  └─ non-A2DP                       │  │
│  │  └─ audio                            │  │
│  └─ length 10                           │  │
└─ Media Codec                          music  48 kHz
```

Implementation in this tree:

- `src/a2dp/faststream.c` / `.h` - caps, fixed config, SBC wrapper,
  padding and 3-frame packetizer;
- `src/a2dp/avdtp.c` / `avdtp_media.c` - explicit codec selection and the
  raw media path;
- `src/main.c` - encoder branch, packet pacing and status;
- `src/hsprefs.*` and the web page - `faststream` codec id and picker;
- `tests/test_faststream.c` - exact caps, SBC headers, padding and raw
  packets.

FastStream is **never Auto's pick** (the same choice BlueCaster and PipeWire
make). It is only used when the user selects it and the headset advertises
the music direction at 48 kHz.

## 6. Runtime codec files from `/data`?

Yes, technically, but only with a HearBridge-owned ABI and PS5-built files.
The SDK includes `dlfcn.h`, `libdl.a` (an empty archive) and a static
`dlopen`/`dlsym` implementation in `libc.a`; the `hello_dlfcn` sample links
those into the ELF, so a payload can load a `.so` at run time without adding
a new dynamic import. HearBridge already uses the kernel's dynamic-module
helpers in `src/dynmod.c` for system SPRX modules.

What a safe feature would look like:

1. `/data/hearbridge/codecs/<name>.so` with a versioned header
   (`HB_CODEC_PLUGIN_V1`) and a small ops table: codec id, A2DP capability
   builder, encoder open/feed/close, frame geometry.
2. The ELF must be built for PS5/FreeBSD (proSPERO), not Linux/Android.
   Prebuilt Linux `libopus.so` or `libLC3plus.so` will not load.
3. The UI lists what is present and what the connected headset advertises;
   it enables a codec only when both match. A missing/failed plugin is a
   greyed-out row with the reason, never a crash or a silent fallback.
4. License and patent compliance stays with the user for Fraunhofer LC3plus,
   fdk-aac and similar files. HearBridge can ship the loader, not those
   binaries.
5. A plugin can crash the payload. Load it in a controlled startup path,
   validate the ABI/version and keep the encoder call boundary small.

This is a separate feature from LC3plus itself: the LC3plus path above uses
the vendored `liblc3` and needs no `/data` file. A plugin loader makes sense
after the Opus/FastStream/AAC adapters exist, so each plugin has a stable
interface to implement.

## Recommendation

1. **LC3plus and FastStream are added.** LC3plus uses the already-proven
   `liblc3`; FastStream reuses the SBC encoder. Both add no new runtime
   imports. Hardware validation is the remaining step.
2. **aptX Adaptive is ported.** `src/third_party/aptx_adaptive` is a
   `no_std`/`alloc` Rust staticlib built for `x86_64-unknown-none`; the C
   glue adds the A2DP caps and RTP framing. HQ and LL are selectable; Auto
   uses HQ. Hardware validation is still pending.
3. **Quick wins after LC3plus/FastStream:** Opus (libopus BSD) fits the
   existing packer/AVDTP model, but libopus must be cross-built for the PS5.
   SSC is BSD C but Galaxy-Buds-only. AAC is blocked on fdk-aac licensing.
4. **aptX LL is done.** No further work; it shipped in 1.6.0 and has host
   coverage. aptX Adaptive LL is the separate adaptive LL profile.
5. **BlueCaster and BlueALSA are reference only.** Do not copy BTstack or
   ship their binaries; reuse the Apache/MIT codec adapter logic and the
   documented framing.
6. **Do not add plain LC3 to the A2DP picker.** It is still LE Audio only.
   LC3plus is the A2DP codec.

## Legal notes

- `liblc3`: Apache-2.0; safe to vendor with `LICENSE`/`NOTICE`.
- `bluez-alsa`: MIT; its codec backends keep their own licenses. The LC3plus
  backend needs Fraunhofer `libLC3plus`; AAC uses fdk-aac; Opus uses BSD
  libopus.
- `aptx-adaptive-linux`: MIT, but its `LEGAL.md` says tables were reconstructed
  from shipped binaries/on-air captures; aptX is a Qualcomm trademark and may
  be patent-encumbered in some jurisdictions. The same caveat applies to
  libfreeaptx and aptX LL.
- BlueCaster: own code Apache-2.0/MIT; BTstack in the distributed binary is
  personal/non-commercial only; fdk-aac has its own restrictive license.
- LC3/LC3plus: Apache-2.0 implementation; LC3plus may have ETSI licensing
  terms separate from the Apache code.
