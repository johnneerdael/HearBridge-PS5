//! C ABI for the PS5 payload.
//!
//! The A2DP glue in `src/a2dp/aptx_adaptive.c` creates one encoder per
//! stream, feeds interleaved s16 stereo and gets one byte-swapped aptX
//! Adaptive packet back. The RTP header and the A2DP capability bytes stay
//! in C; this module only wraps the codec core.
#![allow(unsafe_code)]

use alloc::boxed::Box;
use alloc::vec::Vec;
use core::alloc::{GlobalAlloc, Layout};
use core::panic::PanicInfo;
use core::slice;

use crate::{Config, DecoderLevel, Encoder, Profile, Stream};

extern "C" {
    fn malloc(size: usize) -> *mut u8;
    fn free(ptr: *mut u8);
}

struct Alloc;

unsafe impl GlobalAlloc for Alloc {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        unsafe { malloc(layout.size()) }
    }
    unsafe fn dealloc(&self, ptr: *mut u8, _layout: Layout) {
        unsafe { free(ptr) }
    }
    unsafe fn realloc(&self, ptr: *mut u8, layout: Layout, new_size: usize) -> *mut u8 {
        let new = unsafe { malloc(new_size) };
        if !new.is_null() {
            let n = core::cmp::min(layout.size(), new_size);
            unsafe {
                core::ptr::copy_nonoverlapping(ptr, new, n);
                free(ptr);
            }
        }
        new
    }
}

#[global_allocator]
static GLOBAL: Alloc = Alloc;

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {}
}

#[repr(C)]
pub struct HbAptxAdaptiveInfo {
    pub packet_bytes: u32,
    pub period_ms: u32,
    pub samples_per_channel: u32,
    pub bitrate: u32,
    pub config: u32,
    pub profile: u32,
    pub level: u32,
    pub sample_rate: u32,
}

pub struct Handle {
    stream: Stream<Encoder>,
    scratch: Vec<i32>,
}

fn config(profile: u32, level: u32, rate: u32) -> Option<Config> {
    Some(Config {
        profile: match profile {
            0 => Profile::Hq,
            1 => Profile::Ll,
            _ => return None,
        },
        sample_rate: rate,
        channels: 2,
        level: match level {
            0 => DecoderLevel::R1,
            1 => DecoderLevel::R2,
            _ => return None,
        },
    })
}

/// Create an encoder for `profile` (0 HQ, 1 LL), `level` (0 R1, 1 R2),
/// `rate`, and a peer link MTU. Returns NULL on an unsupported setup.
#[no_mangle]
pub extern "C" fn hb_aptx_adaptive_new(
    profile: u32,
    level: u32,
    rate: u32,
    mtu: u32,
) -> *mut Handle {
    let Some(cfg) = config(profile, level, rate) else {
        return core::ptr::null_mut();
    };
    // Unlike the reference link abstraction (8 bytes), HearBridge's peer
    // MTU includes the full 12-byte RTP header. Never clamp a tiny MTU up.
    let Some(budget) = (mtu as usize).checked_sub(12) else {
        return core::ptr::null_mut();
    };
    let budget = budget.min(crate::MAX_PACKET);
    let stream = match Stream::new(cfg, budget) {
        Ok(stream) => stream,
        Err(_) => return core::ptr::null_mut(),
    };
    Box::into_raw(Box::new(Handle {
        stream,
        scratch: Vec::with_capacity(2 * 9600),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_free(handle: *mut Handle) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// Fill `info` with the selected row. Returns 0 on success, -1 on error.
#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_info_get(
    handle: *const Handle,
    info: *mut HbAptxAdaptiveInfo,
) -> i32 {
    if handle.is_null() || info.is_null() {
        return -1;
    }
    let h = unsafe { &*handle };
    let row = h.stream.row();
    let cfg = h.stream.config();
    unsafe {
        *info = HbAptxAdaptiveInfo {
            packet_bytes: row.packet_bytes as u32,
            period_ms: row.period_ms,
            samples_per_channel: row.samples_per_channel,
            bitrate: row.bitrate,
            config: u32::from(row.cfg),
            profile: cfg.profile.index() as u32,
            level: match cfg.level {
                DecoderLevel::R1 => 0,
                DecoderLevel::R2 => 1,
            },
            sample_rate: cfg.sample_rate,
        };
    }
    0
}

/// Feed interleaved signed 24-bit PCM in i32 stereo. `frames` is per channel. Returns packet
/// bytes written to `out`, 0 if more input is needed, or -1 on error.
#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_encode(
    handle: *mut Handle,
    pcm: *const i32,
    frames: u32,
    out: *mut u8,
    out_cap: u32,
) -> i32 {
    if handle.is_null() || pcm.is_null() || out.is_null() {
        return -1;
    }
    let h = unsafe { &mut *handle };
    let pcm = unsafe { slice::from_raw_parts(pcm, frames as usize * 2) };
    let out = unsafe { slice::from_raw_parts_mut(out, out_cap as usize) };
    match h.stream.push(pcm, out) {
        Ok(Some(n)) => n as i32,
        Ok(None) => 0,
        Err(_) => -1,
    }
}


/// Feed interleaved s16 stereo. `frames` is per channel. This is the path the
/// HearBridge packer uses; `hb_aptx_adaptive_encode` keeps the s32 form for
/// host tests. `consumed` receives the input frames accepted (zero on error).
/// Push zero frames to drain complete buffered packets; this does not pad.
#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_encode_s16(
    handle: *mut Handle,
    pcm: *const i16,
    frames: u32,
    out: *mut u8,
    out_cap: u32,
    consumed: *mut u32,
) -> i32 {
    if !consumed.is_null() {
        unsafe { *consumed = 0 };
    }
    if handle.is_null() || pcm.is_null() || out.is_null() {
        return -1;
    }
    let h = unsafe { &mut *handle };
    // Stream::push checks this before accepting any PCM. Do the same before
    // converting input so a failed call is safe to retry.
    if (out_cap as usize) < h.stream.row().packet_bytes {
        return -1;
    }
    let n = frames as usize * 2;
    if h.scratch.len() < n {
        h.scratch.resize(n, 0);
    }
    let input = unsafe { slice::from_raw_parts(pcm, n) };
    for (dst, &src) in h.scratch[..n].iter_mut().zip(input) {
        *dst = i32::from(src) * 256;
    }
    let out = unsafe { slice::from_raw_parts_mut(out, out_cap as usize) };
    match h.stream.push(&h.scratch[..n], out) {
        Ok(packet) => {
            if !consumed.is_null() {
                unsafe { *consumed = frames };
            }
            packet.unwrap_or(0) as i32
        }
        Err(_) => -1,
    }
}

#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_set_bitrate(handle: *mut Handle, bps: u32) {
    if !handle.is_null() {
        unsafe { (*handle).stream.set_bitrate(bps) };
    }
}

/// Ask for a table level 1..=7. Returns 1 when accepted.
#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_request_level(
    handle: *mut Handle,
    level: u32,
) -> i32 {
    if handle.is_null() || level > u8::MAX as u32 {
        return 0;
    }
    unsafe { i32::from((*handle).stream.request_level(level as u8)) }
}

#[no_mangle]
pub unsafe extern "C" fn hb_aptx_adaptive_apply_level(handle: *mut Handle) -> i32 {
    if handle.is_null() {
        return 0;
    }
    unsafe { i32::from((*handle).stream.apply_level_now()) }
}
