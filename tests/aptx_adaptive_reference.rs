// Compiled against the unmodified reference encoder and caps.rs by the validator.
use aptx_adaptive::{Config, DecoderLevel, Encoder, Profile, Stream, MAX_PACKET};
use std::{env, fs, io::Write};

// caps.rs needs only these surrounding plugin types for this isolated probe.
mod ffi {
    pub const SPA_AUDIO_CHANNEL_FL: u32 = 3;
    pub const SPA_AUDIO_CHANNEL_FR: u32 = 4;
    pub const SPA_AUDIO_FORMAT_S24_32_LE: u32 = 263;
}
mod ids {
    pub const CAPS_LEN: usize = 40;
    pub const VENDOR_HEADER: [u8; 6] = [0xd7, 0, 0, 0, 0xad, 0];
}
mod pod {
    pub struct RawFormat {
        pub format: u32,
        pub rate: u32,
        pub positions: &'static [u32],
    }
}
mod session {
    pub fn st0_mode() -> bool { false }
}

fn word(out: &mut fs::File, value: u32) {
    out.write_all(&value.to_le_bytes()).unwrap();
}

fn main() {
    let args: Vec<String> = env::args().collect();
    if args[1] == "caps" {
        let input = fs::read(&args[2]).unwrap();
        match caps::select_config(&input, Some(48_000)) {
            Ok(config) => fs::write(&args[3], config).unwrap(),
            Err(_) => std::process::exit(1),
        }
        return;
    }
    let number = |i: usize| args[i].parse::<u32>().unwrap();
    let config = Config {
        profile: if number(1) == 0 { Profile::Hq } else { Profile::Ll },
        level: if number(2) == 0 { DecoderLevel::R1 } else { DecoderLevel::R2 },
        sample_rate: 48_000,
        channels: 2,
    };
    // Give the unmodified encoder a payload budget, not a link-specific MTU.
    // HearBridge's L2CAP MTU includes the complete 12-byte RTP header.
    let budget = (number(3) as usize).saturating_sub(12).min(MAX_PACKET);
    let mut stream = match Stream::<Encoder>::new(config, budget) {
        Ok(stream) => stream,
        Err(_) => std::process::exit(1),
    };
    let row = stream.row();
    let mut output = fs::File::create(&args[6]).unwrap();
    for v in [row.packet_bytes as u32, row.period_ms, row.samples_per_channel,
              row.bitrate, u32::from(row.cfg), number(1), number(2), 48_000] {
        word(&mut output, v);
    }
    let pcm: Vec<i32> = fs::read(&args[5]).unwrap().chunks_exact(2)
        .map(|b| i32::from(i16::from_le_bytes([b[0], b[1]])) * 256)
        .collect();
    let mut out = [0; 2048];
    let mut packets = 0;
    let capture = args.iter().any(|s| s == "capture");
    let levels = args.iter().any(|s| s == "levels");
    let chunk = if capture { 48 } else { number(4) as usize };
    for block in pcm.chunks(chunk * 2) {
        let mut row = stream.row();
        let mut packet = stream.push(block, &mut out).unwrap();
        while let Some(n) = packet {
            packets += 1;
            let level = if levels {
                match packets { 3 => 2, 9 => 4, 15 => 1, 21 => 3, _ => 0 }
            } else { 0 };
            let accepted = level != 0 && stream.request_level(level);
            word(&mut output, n as u32);
            word(&mut output, row.samples_per_channel);
            word(&mut output, row.period_ms);
            word(&mut output, row.bitrate);
            word(&mut output, level as u32);
            word(&mut output, u32::from(accepted));
            output.write_all(&out[..n]).unwrap();
            row = stream.row();
            packet = stream.push(&[], &mut out).unwrap();
        }
    }
}
