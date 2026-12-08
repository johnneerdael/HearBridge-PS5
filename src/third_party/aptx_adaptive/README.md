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
  PS5 import), panic handler, and s16/s32 encode entry points.

Build:

```sh
rustup target add x86_64-unknown-none
cargo build --target x86_64-unknown-none --release
```

The staticlib is `target/x86_64-unknown-none/release/libaptx_adaptive_ps5.a`.

For the upstream parity tests, the AMD64 host build can run:

```sh
SDKROOT=/Library/Developer/CommandLineTools/SDKs/MacOSX15.4.sdk cargo test --release
```

The test vectors are not committed; the upstream `tests/vectors` tree is
needed at `../../tests/vectors`. The result observed here was **93 passed,
0 failed**, including the R1/R2 parity vectors.

License: MIT, see `LICENSE`. aptX is a Qualcomm trademark; patent terms are
separate from the source license.
