#!/usr/bin/env python3
"""Compare the shipped C ABI with a local, unmodified aptx-adaptive-linux tree.

No vendor binaries or network are needed. Returns nonzero on any difference.
SDKROOT may be needed on macOS; --toolchain selects an installed Rust toolchain
new enough for the reference's edition (the port uses the default toolchain).
Build products and the temporary vector fixture layout stay under build/host.
"""
import argparse
import hashlib
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / "src/third_party/aptx_adaptive"


def run(args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def packets(path):
    data = path.read_bytes()
    pos, count = 32, 0
    while pos < len(data):
        size, = struct.unpack_from("<I", data, pos)
        pos += 24 + size
        count += 1
    assert pos == len(data)
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--toolchain", help="installed reference rustc, e.g. 1.98")
    parser.add_argument("--skip-unit-tests", action="store_true")
    parser.add_argument("--sanitize", action="store_true", help="instrument the C integration")
    args = parser.parse_args()
    reference = args.reference.resolve()
    encoder = reference / "crates/aptx-adaptive"
    caps = reference / "crates/spa-codec-aptx-adaptive/src/caps.rs"
    assert caps.is_file() and (reference / "tests/vectors").is_dir()
    print("reference:", subprocess.check_output(
        ["git", "-C", str(reference), "rev-parse", "HEAD"], text=True).strip(),
        flush=True)
    assert (PORT / "bundled_tables.rs").read_bytes() == (
        encoder / "bundled_tables.rs").read_bytes()
    print("bundled tables: byte-identical, SHA-256",
          hashlib.sha256((PORT / "bundled_tables.rs").read_bytes()).hexdigest(),
          flush=True)
    build = ROOT / "build/host"
    build.mkdir(parents=True, exist_ok=True)
    failures = []
    sanitize = (["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
                if args.sanitize else [])
    with tempfile.TemporaryDirectory(prefix="aptx-validation-", dir=build) as tmp:
        work = Path(tmp)
        if not args.skip_unit_tests:
            copy = work / "crates/aptx-adaptive"
            shutil.copytree(PORT, copy, ignore=shutil.ignore_patterns("target"))
            (work / "tests").symlink_to(reference / "tests", target_is_directory=True)
            run(["cargo", "test", "--release", "--manifest-path", copy / "Cargo.toml"])
        run(["cargo", "build", "--release", "--manifest-path", PORT / "Cargo.toml"])
        probe = work / "probe"
        run(["cc", "-std=c11", "-Wall", "-Wextra", "-O2"] + sanitize + [
             "-I" + str(ROOT / "src"),
             "-I" + str(ROOT / "src/a2dp"), ROOT / "tests/aptx_adaptive_probe.c",
             ROOT / "src/a2dp/aptx_adaptive.c",
             ROOT / "src/a2dp/aptx_adaptive_enc.c",
             PORT / "target/release/libaptx_adaptive_ps5.a", "-lm", "-o", probe])
        integration = work / "integration"
        sources = ["tests/aptx_adaptive_integration_probe.c", "tests/stub_log.c",
                   "src/a2dp/avdtp_media.c", "src/a2dp/aptx_adaptive.c",
                   "src/a2dp/aptx.c", "src/a2dp/ldac.c", "src/a2dp/lhdc.c",
                   "src/a2dp/lc3plus.c", "src/a2dp/faststream.c", "src/hsprefs.c"]
        run(["cc", "-std=c11", "-Wall", "-Wextra", "-O2"] + sanitize + ["-D_DEFAULT_SOURCE",
             "-DHB_AVDTP_MEDIA_TEST", "-ffunction-sections", "-fdata-sections",
             "-I" + str(ROOT / "src"), "-I" + str(ROOT / "src/a2dp"),
             "-I" + str(ROOT / "src/bt"),
             "-I" + str(ROOT / "src/third_party/lhdcv5/include"),
             "-I" + str(ROOT / "src/third_party/liblc3/include")] +
            [ROOT / p for p in sources] +
            (["-Wl,-dead_strip"] if sys.platform == "darwin" else ["-Wl,--gc-sections"]) +
            ["-lm", "-o", integration])
        integration_result = subprocess.run([str(integration)])
        assert integration_result.returncode in (0, 1, 2, 3)
        if integration_result.returncode & 1:
            failures.append("Adaptive negotiation/config storage/Auto priority")
            print("MISMATCH:", failures[-1], flush=True)
        if integration_result.returncode & 2:
            failures.append("Adaptive Set/GetConfiguration or RTP framing")
            print("MISMATCH:", failures[-1], flush=True)
        rustc = ["rustc"] + (["+" + args.toolchain] if args.toolchain else [])
        tables = work / "tables.rs"
        shutil.copyfile(encoder / "bundled_tables.rs", tables)
        env = dict(os.environ, OUT_DIR=str(work))
        run(rustc + ["--edition=2024", "-O", "--crate-name=aptx_adaptive",
                     "--crate-type=rlib", encoder / "src/lib.rs",
                     "-o", work / "libaptx_adaptive.rlib"], env=env)
        wrapper = work / "reference.rs"
        wrapper.write_text(
            '#[path = "' + str(caps) + '"] mod caps;\n' +
            'include!("' + str(ROOT / "tests/aptx_adaptive_reference.rs") + '");\n')
        ref = work / "reference"
        run(rustc + ["--edition=2024", "-O", "-Adead_code", wrapper,
                     "--extern", "aptx_adaptive=" + str(work / "libaptx_adaptive.rlib"),
                     "-o", ref])

        # Isolate capability length/selection from encoder input/framing.
        payload = bytearray(40)
        payload[:8] = bytes.fromhex("d7 00 00 00 ad 00 12 0a")
        payload[8:17] = bytes.fromhex("50 64 64 64 ff ff 00 00 aa")
        cap_input, got, want = (work / n for n in ("caps", "got", "want"))
        cap_env = dict(os.environ, APTX_ADAPTIVE_RATE_FILE=str(work / "absent"))
        cap_env.pop("APTX_ADAPTIVE_FORCE_RATE", None)
        good, bad_lengths = 0, []
        cases = []
        for level in (0, 1):
            for channels in (0, 1, 2, 8, 10):
                # The port deliberately has no resampler: do not compare
                # reference-only 44.1/96 kHz selections with a 48 kHz port.
                for rate in (0, 0x10, 0x12, 0x30, 0x70):
                    case = bytearray(payload)
                    case[7], case[6], case[15] = channels, rate, level
                    cases.append((f"R{level + 1}/ch{channels}/rate{rate:#x}", case))
        for length in range(40):
            cases.append((f"length={length}", payload[:length]))
        for name, case in cases:
            cap_input.write_bytes(case)
            c = subprocess.run([str(probe), "caps", str(cap_input), str(got)])
            r = subprocess.run([str(ref), "caps", str(cap_input), str(want)], env=cap_env)
            assert c.returncode in (0, 1) and r.returncode in (0, 1)
            equal = c.returncode == r.returncode and (
                c.returncode != 0 or got.read_bytes() == want.read_bytes())
            if equal:
                good += 1
            elif name.startswith("length="):
                bad_lengths.append(len(case))
            else:
                failures.append("caps " + name)
                print("MISMATCH:", failures[-1], flush=True)
        print(f"caps: {good}/{len(cases)} selections/rejections match", flush=True)
        if bad_lengths:
            failures.append("truncated capabilities accepted: " + str(bad_lengths))
            print("MISMATCH:", failures[-1], flush=True)

        # One second: silence, tone, both s16 extrema, and deterministic noise.
        pcm = []
        seed = 1
        for frame in range(48_000):
            seed = (1664525 * seed + 1013904223) & 0xffffffff
            if frame < 4800:
                left = right = 0
            elif frame < 24000:
                left = int(28000 * math.sin(2 * math.pi * 1000 * frame / 48000))
                right = -left
            elif frame < 25000:
                left, right = -32768, 32767
            else:
                left, right = (seed >> 16) - 32768, (seed & 65535) - 32768
            pcm.extend((left, right))
        input_file = work / "input.s16le"
        input_file.write_bytes(struct.pack("<" + "h" * len(pcm), *pcm))
        exact, comparisons, rejected = 0, 0, 0
        for profile in (0, 1):
            for level in (0, 1):
                label = f"{'HQ' if profile == 0 else 'LL'}/R{level + 1}"
                for mtu in (0, 12, 128, 359, 360, 399, 400, 500, 667, 668, 679, 1044):
                    for chunk in (48, 480, 672, 1024, 2048):
                        cfg = [str(profile), str(level), str(mtu), str(chunk)]
                        for schedule in ([], ["levels"]):
                            for mode, name in ((1, "s32"), (0, "s16"), (2, "capture adapter")):
                                r = subprocess.run([str(ref)] + cfg +
                                                   [str(input_file), str(want)] + schedule +
                                                   (["capture"] if mode == 2 else []))
                                assert r.returncode in (0, 1)
                                c = subprocess.run([str(probe)] + cfg +
                                                   [str(mode), "1", str(input_file), str(got)] +
                                                   schedule, capture_output=True, text=True)
                                if c.returncode not in (0, 1):
                                    print(c.stdout, c.stderr, flush=True)
                                    raise RuntimeError(f"probe failed: {c.returncode}")
                                comparisons += 1
                                equal = r.returncode == c.returncode and (
                                    r.returncode != 0 or got.read_bytes() == want.read_bytes())
                                if equal:
                                    if r.returncode:
                                        rejected += 1
                                    else:
                                        exact += 1
                                else:
                                    msg = f"{name} {label}/MTU{mtu}/chunk{chunk}/{schedule or 'fixed'}"
                                    failures.append(msg)
                                    print("MISMATCH:", msg, flush=True)
                                if not c.returncode:
                                    data = got.read_bytes()
                                    packet_bytes, = struct.unpack_from("<I", data)
                                    if packet_bytes + 12 > mtu:
                                        msg = f"{label}: codec {packet_bytes} + RTP 12 > MTU {mtu}"
                                        failures.append(msg)
                                        print("MISMATCH:", msg, flush=True)
                            if not r.returncode and mtu == 679 and chunk == 1024 and not schedule:
                                row = struct.unpack_from("<8I", want.read_bytes())
                                print(f"{label}: {row[3]} bps / {row[1]} ms / "
                                      f"{row[0]} B; capture adapter matches reference "
                                      f"({packets(want)} packets)", flush=True)
        print(f"reference parity: {exact} byte-exact streams + {rejected} matching "
              f"MTU rejections = {exact + rejected}/{comparisons}", flush=True)
        print("Compared s32, s16 and the console capture adapter, including "
              "packet timing metadata and quality changes.", flush=True)
    if failures:
        print(f"VALIDATION FAILED: {len(failures)} checks")
        return 1
    print("all reference validation checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
