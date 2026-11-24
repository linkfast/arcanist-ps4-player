//! PRO'VIZ on the PS4: what the C program calls.
//! - `viz`: the show (Pulse or U4 EX as `proviz::gs` lists), a frame's triangles at a time.
//! - the self-test: PRO'VIZ's own analysis (`proviz::analysis::Reader`, the `getAnalysis()` numbers) over a fixed test
//!   signal, so the PS4 and a PC (and the PS2) can be compared.
//!
//! The target is a custom one, `rust/x86_64-ps4-orbis.json` (the Jaguar's x86-64, std over OpenOrbis' musl
//! through std's "zkvm" platform layer, src/sys.c); code meant only for the PS4 checks `target_vendor = "ps4"`.

use proviz::analysis::Reader;
use proviz::audio::FFT_SIZE;

pub mod viz;

#[cfg(target_vendor = "ps4")]
mod orbis {
    //! musl's allocator (OpenOrbis' libc): std's own for the zkvm platform layer never frees.
    use std::alloc::{GlobalAlloc, Layout};

    extern "C" {
        fn aligned_alloc(align: usize, size: usize) -> *mut u8;
        fn free(p: *mut u8);
    }

    struct Musl;

    unsafe impl GlobalAlloc for Musl {
        unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
            let a = layout.align().max(16);
            aligned_alloc(a, (layout.size() + a - 1) & !(a - 1))
        }
        unsafe fn dealloc(&self, p: *mut u8, _layout: Layout) {
            free(p)
        }
    }

    #[global_allocator]
    static ALLOC: Musl = Musl;
}

pub const RATE: u32 = 44_100;
pub const FPS: u32 = 60;
pub const SECONDS: u32 = 20;

/// What the self-test found; the same struct in C (`ps4viz.h`).
#[repr(C)]
#[derive(Default, Debug, Clone, Copy)]
pub struct SelfTest {
    pub frames: u32,
    pub beats: u32,
    pub bass: f32,
    pub mid: f32,
    pub treble: f32,
    pub level: f32,
    pub energy: f32,
    pub spectrum: f32,
    pub period: f32,
    /// Time spent in PRO'VIZ's analysis (`Reader::read`) for all frames, and in the slowest frame, in microseconds.
    pub analysis_us: u32,
    pub worst_frame_us: u32,
}

/// A microsecond clock: sceKernelGetProcessTime on the PS4 (`ps4viz_clock_us` in src/sys.c), the system's elsewhere.
#[cfg(target_vendor = "ps4")]
pub(crate) fn clock_us() -> u64 {
    extern "C" {
        fn ps4viz_clock_us() -> u64;
    }
    unsafe { ps4viz_clock_us() }
}

#[cfg(not(target_vendor = "ps4"))]
pub(crate) fn clock_us() -> u64 {
    use std::sync::OnceLock;
    use std::time::Instant;
    static START: OnceLock<Instant> = OnceLock::new();
    START.get_or_init(Instant::now).elapsed().as_micros() as u64
}

/// The test signal: a kick at 120 BPM, an off-beat hi-hat and a quiet 440 Hz tone, all deterministic (the PS2
/// player's, so the numbers compare).
pub fn signal(i: u32, noise: &mut u32) -> f32 {
    let t = i as f32 / RATE as f32;
    let beat = 0.5;
    let in_beat = t % beat;
    let kick = (2.0 * core::f32::consts::PI * 55.0 * in_beat).sin() * (-in_beat * 18.0).exp();
    *noise = noise.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
    let white = (*noise >> 8) as f32 / (1u32 << 24) as f32 * 2.0 - 1.0;
    let in_half = (t + beat / 2.0) % beat;
    let hat = white * (-in_half * 60.0).exp() * 0.3;
    let tone = (2.0 * core::f32::consts::PI * 440.0 * t).sin() * 0.1;
    (kick * 0.8 + hat + tone) * 0.9
}

/// Runs PRO'VIZ's analysis over `SECONDS` of the test signal at `FPS`, as a visualizer would. The signal is made first,
/// so only the analysis is timed.
pub fn self_test() -> SelfTest {
    let hop = (RATE / FPS) as usize;
    let frames = (FPS * SECONDS) as usize;
    let mut noise = 1u32;
    let signal: Vec<f32> = (0..(frames * hop) as u32).map(|i| signal(i, &mut noise)).collect();

    let mut reader = Box::new(Reader::default());
    let mut window = Box::new([0.0f32; FFT_SIZE]);
    let mut out = SelfTest::default();
    for frame in 0..frames {
        window.copy_within(hop.., 0);
        window[FFT_SIZE - hop..].copy_from_slice(&signal[frame * hop..(frame + 1) * hop]);
        let start = clock_us();
        let a = reader.read(&window, 1.0 / FPS as f32, None);
        let took = (clock_us() - start) as u32;
        out.analysis_us += took;
        out.worst_frame_us = out.worst_frame_us.max(took);
        out.frames += 1;
        out.bass += a.bass;
        out.mid += a.mid;
        out.treble += a.treble;
        out.level += a.level;
        out.energy += a.energy;
        out.spectrum += a.spectrum.iter().sum::<f32>();
        out.beats = a.beats;
        out.period = a.period;
    }
    out
}

#[no_mangle]
pub extern "C" fn ps4viz_self_test(out: *mut SelfTest) {
    let r = self_test();
    if !out.is_null() {
        unsafe { *out = r };
    }
}

/// U4 EX's show logic alone (analysis and `advance`, no drawing) over `seconds` of the test signal, each scene change
/// logged: the console's run against the PC's (bin/advance-host.rs). `real` > 0: `samples` (count of them, the music as
/// it was heard) instead of the test signal, looped.
#[no_mangle]
pub extern "C" fn ps4viz_advance_test(seconds: u32, samples: *const f32, count: u32) {
    use proviz::u4ex::{Quality, U4Ex};
    let mut show = U4Ex::new(0x2545f491, Quality::from_setting(0), -1, 0);
    let mut reader = Reader::default();
    let mut window = [0.0f32; FFT_SIZE];
    let mut noise = 1u32;
    let hop = (RATE / 60) as usize;
    let real = (!samples.is_null() && count > 0).then(|| unsafe { std::slice::from_raw_parts(samples, count as usize) });
    let mut sample = 0u32;
    let mut last = String::new();
    for frame in 0..seconds * 60 {
        window.copy_within(hop.., 0);
        for k in FFT_SIZE - hop..FFT_SIZE {
            window[k] = match real {
                Some(r) => r[sample as usize % r.len()],
                None => signal(sample, &mut noise),
            };
            sample += 1;
        }
        let a = reader.read(&window, 1.0 / 60.0, None);
        if frame % 60 == 0 {
            eprintln!("advance test {:.0} s: {} level {:.3} beats {}", frame as f32 / 60.0, show.name(), a.level, a.beats);
        }
        show.advance(&a, 1.0 / 60.0, 16.0 / 9.0);
        if show.name() != last {
            last = show.name().to_string();
            eprintln!("advance test {:.1} s: now {}", frame as f32 / 60.0, last);
        }
    }
    eprintln!("advance test: done");
}

