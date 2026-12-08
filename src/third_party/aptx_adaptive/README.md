# aptx-adaptive-ps5

No-std port of the MIT `aptx-adaptive` encoder from
[AKS-LOGIC/aptx-adaptive-linux](https://github.com/AKS-Logic/aptx-adaptive-linux),
commit `f21ecec`. Only `crates/aptx-adaptive` is vendored here; the
PipeWire plugin, `aptx-native` and the helper/replay machinery are not.

Changes from upstream:

- `#![no_std]` + `alloc` for the non-test build;
- `std::fmt` -> `core::fmt`, `std::mem` -> `core::mem`;
- absolute `::alloc` paths for `Vec` where a local `alloc` module shadows it;
- `let` chains rewritten for the installed stable Rust;
- `codec/tables.rs` includes `bundled_tables.rs` instead of the build-script
  generated table;
- `src/ps5.rs`: C ABI, `malloc`/`free` allocator, local `realloc` (no new
  PS5 import), panic handler, and s16/s32 encode entry points. s16 is promoted
  to the core's signed 24-bit range; the payload budget reserves all 12 RTP
  bytes from the peer MTU.

Build:

```sh
rustup target add x86_64-unknown-none
cargo build --target x86_64-unknown-none --release
```

The staticlib is `target/x86_64-unknown-none/release/libaptx_adaptive_ps5.a`.

From the repository root, run the C ABI, capture and negotiation tests:

```sh
make test-aptx-adaptive
```

For differential validation against a local reference checkout:

```sh
make test-aptx-adaptive-reference APTX_ADAPTIVE_REFERENCE=../aptx-adaptive-linux
# If the reference needs a newer installed compiler, for example:
# APTX_ADAPTIVE_VALIDATION_ARGS="--toolchain 1.98 --sanitize"
```

On this macOS host, set
`SDKROOT=/Library/Developer/CommandLineTools/SDKs/MacOSX15.4.sdk` for host
linking. The reference checkout must contain `tests/vectors`; the validator
creates a temporary fixture layout under `build/host`, without adding
vectors to this repository or modifying the reference.

The suite runs all **93** vendored core tests against the reference vectors,
then compares negotiation and capabilities plus s32, s16 and the exact
capture adapter used by `src/main.c`. It checks packet bytes, timing metadata,
quality requests and MTU rejection boundaries. The capture adapter in
`src/a2dp/aptx_adaptive_enc.c` buffers 48-frame (1 ms) blocks across capture
calls and drains complete packets; it never pads a partial final period.

Default 48 kHz rows (quality 3):

| Decoder | Profile | Bitrate | Period | Payload |
| --- | --- | --- | --- | --- |
| R1 | HQ | 364 kbps | 14 ms | 656 bytes |
| R2 | HQ | 270 kbps | 19 ms | 656 bytes |
| R1 | LL | 265 kbps | 10 ms | 348 bytes |
| R2 | LL | 270 kbps | 10 ms | 348 bytes |

These are code-level checks, not headset validation. PS5/headset hardware
compatibility remains unverified.

License: MIT, see `LICENSE`. aptX is a Qualcomm trademark; patent terms are
separate from the source license.
