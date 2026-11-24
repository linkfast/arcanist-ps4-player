//! The show on the PS4: audio in, PRO'VIZ's analysis, then a show's clock and picture as a GS list (`proviz::gs`):
//! steps that clear or draw into the screen or the show's own pictures. The C program runs the list on the GPU (src/gs_run.c).
//! Two shows: Pulse (`proviz::pulse` + `proviz::gs::pulse`) and U4 EX (`proviz::u4ex` + `proviz::gs::u4ex`).
//!
//! What it listens to: the music the player plays (`ps4viz_viz_listen`, the last samples heard, from C) or, while
//! nothing has played, the self-test's signal (a kick at 120 BPM, a hi-hat, a tone), made as time goes by: the demo.
use crate::{signal, RATE};
use proviz::analysis::{Analysis, Reader};
use proviz::audio::FFT_SIZE;
use proviz::gs::pulse::PulseGs;
use proviz::gs::u4ex::{self as u4gs, U4Gs, SCENES_DRAWN};
use proviz::gs::{List, Op, Screen, Target, Vertex};
use proviz::pulse::{Frame, Pulse};
use proviz::u4ex::{Quality, U4Ex};

/// The demo's signal is made once, a second of it, and played in a loop: a second holds whole beats (0.5 s) and
/// whole periods of its tone (440 Hz). Made as it plays, it cost more than the analysis (sinf, expf a sample).
const DEMO_LOOP: u32 = RATE;

pub const SHOW_PULSE: u32 = 0;
pub const SHOW_U4EX: u32 = 1;

enum Show {
    Pulse { pulse: Pulse, gs: PulseGs, frame: Frame },
    U4 { show: Box<U4Ex>, gs: Box<U4Gs>, targets: [Target; 5] },
}

pub struct Viz {
    reader: Box<Reader>,
    show: Show,
    list: List,
    screen: Screen,
    window: Box<[f32; FFT_SIZE]>,
    sample: u32,
    owed: f32,
    times: Times,
    demo: Vec<f32>,
    /// The player's audio is in `window` (set by C before each frame), not the demo.
    live: bool,
    /// The last frame's lists, for C.
    parts: Vec<FramePart>,
}

/// Where a frame's time goes, summed until printed (every 120 frames, on the console).
#[derive(Default)]
struct Times {
    analysis: u64,
    show: u64,
    draw: u64,
    frames: u32,
}

impl Times {
    fn add(&mut self, analysis: u64, show: u64, draw: u64) {
        self.analysis += analysis;
        self.show += show;
        self.draw += draw;
        self.frames += 1;
        if self.frames == 120 {
            let n = self.frames as u64;
            eprintln!("ps4viz: a frame: analysis {} us, show {} us, drawing {} us", self.analysis / n, self.show / n, self.draw / n);
            let parts: Vec<String> = proviz::gs::profile::take()
                .iter()
                .zip(proviz::gs::profile::NAMES)
                .filter(|(t, _)| **t > 0)
                .map(|(t, name)| format!("{name} {}", *t as u64 / n))
                .collect();
            eprintln!("ps4viz: drawing (us): {}", parts.join(", "));
            *self = Times::default();
        }
    }
}

impl Viz {
    /// `show`: SHOW_PULSE or SHOW_U4EX. `scene`: U4 EX's scene to stay on (0..7), or -1 for its rotation (of the scenes
    /// the GS draws so far).
    pub fn new(screen: Screen, seed: u32, show: u32, scene: i32) -> Self {
        // PRO'VIZ's profiler counts in 32-bit microseconds (wrapping).
        proviz::gs::profile::set_clock(|| crate::clock_us() as u32);
        let show = if show == SHOW_U4EX {
            // Low: the share of particles the Xenon has time for while they also build the triangles.
            let start = crate::viz::now_ms();
            eprintln!("ps4viz: building U4 EX (scene {scene})");
            let u = U4Ex::new(seed, Quality::Low, scene, 1);
            eprintln!("ps4viz: U4 EX built in {} ms: {}", crate::viz::now_ms() - start, u.name());
            Show::U4 { show: Box::new(u), gs: Box::default(), targets: u4gs::targets(screen) }
        } else {
            Show::Pulse { pulse: Pulse::new(seed), gs: PulseGs::new(), frame: Frame::default() }
        };
        let mut viz = Viz { reader: Box::default(), show, list: List::default(), screen, window: Box::new([0.0; FFT_SIZE]), sample: 0, owed: 0.0, times: Times::default(), demo: Vec::new(), live: false, parts: Vec::new() };
        let mut noise = 1;
        viz.demo = (0..DEMO_LOOP).map(|i| signal(i, &mut noise)).collect();
        viz.skip_undrawn();
        viz
    }

    /// U4 EX's scenes the GS doesn't draw yet leave the rotation.
    fn skip_undrawn(&mut self) {
        if let Show::U4 { show, .. } = &mut self.show {
            while !SCENES_DRAWN.contains(&show.index) {
                if !show.leave_out() {
                    break;
                }
            }
        }
    }

    /// The show's own pictures, besides the screen (ids from `proviz::gs::FIRST_TARGET`, in order).
    pub fn targets(&self) -> &[Target] {
        match &self.show {
            Show::U4 { targets, .. } => targets,
            Show::Pulse { .. } => &[],
        }
    }

    /// The demo's audio for `dt` seconds, into the analysis window.
    fn feed_demo(&mut self, dt: f32) {
        self.owed += dt * RATE as f32;
        let n = (self.owed as usize).min(FFT_SIZE);
        self.owed -= n as f32;
        self.window.copy_within(n.., 0);
        for k in FFT_SIZE - n..FFT_SIZE {
            self.window[k] = self.demo[self.sample as usize];
            self.sample = (self.sample + 1) % DEMO_LOOP;
        }
    }

    /// The player's last FFT_SIZE samples (mono, oldest first) for the next frame; `None` back to the demo.
    pub fn listen(&mut self, window: Option<&[f32]>) {
        match window {
            Some(w) if w.len() >= FFT_SIZE => {
                self.window.copy_from_slice(&w[w.len() - FFT_SIZE..]);
                self.live = true;
            }
            _ => self.live = false,
        }
    }

    /// The next frame, `dt` seconds after the last, as one list (previews).
    pub fn frame(&mut self, dt: f32) -> &List {
        self.frame_parts(dt);
        &self.list
    }

    /// The next frame as the lists C runs one after the other (U4 EX's are not joined: copying them costs time).
    /// For the previews, `self.list` holds them joined.
    pub fn frame_parts(&mut self, dt: f32) -> &[FramePart] {
        let t0 = crate::clock_us();
        if !self.live {
            self.feed_demo(dt);
        }
        let a = self.reader.read(&self.window, dt, None);
        let t1 = crate::clock_us();
        match &mut self.show {
            Show::Pulse { pulse, gs, frame } => {
                *frame = pulse.advance(a, dt);
                let t2 = crate::clock_us();
                gs.draw(frame, a, self.screen, &mut self.list);
                self.times.add(t1 - t0, t2 - t1, crate::clock_us() - t2);
                self.parts.clear();
                self.parts.push(FramePart::of(&self.list));
            }
            Show::U4 { show, gs, .. } => {
                show.advance(a, dt, self.screen.aspect as proviz::real::Real);
                if show.changed {
                    while !SCENES_DRAWN.contains(&show.index) && show.leave_out() {}
                }
                let t2 = crate::clock_us();
                let parts = gs.frame(show, a, dt, self.screen);
                self.times.add(t1 - t0, t2 - t1, crate::clock_us() - t2);
                self.parts.clear();
                self.parts.extend(parts.iter().map(|l| FramePart::of(l)));
                // The previews look at the frame as one list; the console never does.
                if !cfg!(target_vendor = "ps4") {
                    self.list.clear();
                    for l in parts {
                        self.list.append(l);
                    }
                }
            }
        }
        &self.parts
    }

    /// The last frame's analysis.
    pub fn analysis(&self) -> &Analysis {
        &self.reader.a
    }

    /// Pulse's last frame (previews).
    pub fn pulse_frame(&self) -> Option<Frame> {
        match &self.show {
            Show::Pulse { frame, .. } => Some(*frame),
            _ => None,
        }
    }

    /// U4 EX's scene on screen: its index and name.
    pub fn scene(&self) -> Option<(usize, &'static str)> {
        match &self.show {
            Show::U4 { show, .. } => Some((show.index, show.name())),
            _ => None,
        }
    }

    /// Pulse's frame drawn with another look (previews): `look_b` and `fade` for a dissolve.
    pub fn redraw(&mut self, look_a: u32, look_b: u32, fade: f32) -> &List {
        if let Show::Pulse { gs, frame, .. } = &mut self.show {
            let mut f = *frame;
            f.look_a = look_a as f32;
            f.look_b = look_b as f32;
            f.fade = fade;
            gs.draw(&f, &self.reader.a, self.screen, &mut self.list);
        }
        &self.list
    }
}

/// One of a frame's lists for C: its steps and their vertices, valid until the next frame.
#[repr(C)]
pub struct FramePart {
    pub ops: *const Op,
    pub op_count: u32,
    pub vertices: *const Vertex,
    pub vertex_count: u32,
}

impl FramePart {
    fn of(list: &List) -> Self {
        FramePart { ops: list.ops.as_ptr(), op_count: list.ops.len() as u32, vertices: list.vertices.as_ptr(), vertex_count: list.vertices.len() as u32 }
    }
}

/// A frame for C: its lists, run in order.
#[repr(C)]
pub struct FrameList {
    pub parts: *const FramePart,
    pub part_count: u32,
    pub vertex_count: u32,
}

/// A new show for a screen `width`×`height` pixels shown at `aspect`: `show` 0 Pulse, 1 U4 EX; `scene`
/// U4 EX's scene to stay on, or -1.
#[no_mangle]
pub extern "C" fn ps4viz_viz_new(width: f32, height: f32, aspect: f32, seed: u32, show: u32, scene: i32) -> *mut Viz {
    Box::into_raw(Box::new(Viz::new(Screen { width, height, aspect }, seed, show, scene)))
}

/// The show's own pictures: `*count` of them, ids from 2 in this order. Asked once, before the first frame.
#[no_mangle]
pub extern "C" fn ps4viz_viz_targets(viz: *const Viz, count: *mut u32) -> *const Target {
    let Some(viz) = (unsafe { viz.as_ref() }) else {
        return std::ptr::null();
    };
    let targets = viz.targets();
    if !count.is_null() {
        unsafe { *count = targets.len() as u32 };
    }
    targets.as_ptr()
}

/// The next frame, `dt` seconds after the last.
#[no_mangle]
pub extern "C" fn ps4viz_viz_frame(viz: *mut Viz, dt: f32, out: *mut FrameList) {
    let (Some(viz), Some(out)) = (unsafe { viz.as_mut() }, unsafe { out.as_mut() }) else {
        return;
    };
    let parts = viz.frame_parts(dt);
    *out = FrameList { parts: parts.as_ptr(), part_count: parts.len() as u32, vertex_count: parts.iter().map(|p| p.vertex_count).sum() };
}

/// What the next frame listens to: `count` mono samples at 44.1 kHz, oldest first (the last 1024 are used), the
/// music as it is heard; NULL (or too few) for the demo signal.
#[no_mangle]
pub extern "C" fn ps4viz_viz_listen(viz: *mut Viz, samples: *const f32, count: u32) {
    let Some(viz) = (unsafe { viz.as_mut() }) else {
        return;
    };
    if samples.is_null() || (count as usize) < FFT_SIZE {
        viz.listen(None);
    } else {
        viz.listen(Some(unsafe { std::slice::from_raw_parts(samples, count as usize) }));
    }
}

/// What is on screen, for the console: Pulse's look (halo, tunnel, waves, plasma) or U4 EX's scene, as text.
#[no_mangle]
pub extern "C" fn ps4viz_viz_name(viz: *const Viz) -> *const u8 {
    const LOOKS: [&[u8]; 4] = [b"halo\0", b"tunnel\0", b"waves\0", b"plasma\0"];
    const SCENES: [&[u8]; 8] = [b"light tunnel\0", b"black hole\0", b"hyperspace\0", b"particle galaxy\0", b"logo show\0", b"sound scope 3d\0", b"kaleidoscope\0", b"chrome horizon\0"];
    match unsafe { viz.as_ref() } {
        Some(Viz { show: Show::U4 { show, .. }, .. }) => SCENES[show.index.min(7)].as_ptr(),
        Some(Viz { show: Show::Pulse { frame, .. }, .. }) => LOOKS[(if frame.fade > 0.0 { frame.look_b } else { frame.look_a } as usize).min(3)].as_ptr(),
        None => b"\0".as_ptr(),
    }
}

/// Milliseconds on the show's clock (for the console's timings).
pub fn now_ms() -> u64 {
    crate::clock_us() / 1000
}

/// Frees a show made by `ps4viz_viz_new`.
#[no_mangle]
pub extern "C" fn ps4viz_viz_free(viz: *mut Viz) {
    if !viz.is_null() {
        drop(unsafe { Box::from_raw(viz) });
    }
}
