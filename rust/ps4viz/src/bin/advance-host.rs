//! Runs U4 EX's show logic (analysis and `advance`, no drawing) over minutes of the test signal on the PC, printing each
//! scene change: to catch a scene that never returns from `advance`.
use proviz::analysis::Reader;
use proviz::audio::FFT_SIZE;
use proviz::u4ex::{Quality, U4Ex};

fn main() {
    let minutes: u32 = std::env::args().nth(1).and_then(|s| s.parse().ok()).unwrap_or(10);
    let mut show = U4Ex::new(0x2545f491, Quality::from_setting(0), -1, 0);
    let mut reader = Reader::default();
    let mut window = [0.0f32; FFT_SIZE];
    let mut noise = 1u32;
    let hop = (ps4viz::RATE / 60) as usize;
    let mut sample = 0u32;
    let mut last = String::new();
    for frame in 0..minutes * 60 * 60 {
        window.copy_within(hop.., 0);
        for k in FFT_SIZE - hop..FFT_SIZE {
            window[k] = ps4viz::signal(sample, &mut noise);
            sample += 1;
        }
        let a = reader.read(&window, 1.0 / 60.0, None);
        show.advance(&a, 1.0 / 60.0, 16.0 / 9.0);
        if show.name() != last {
            last = show.name().to_string();
            println!("{:7.1} s  {}", frame as f32 / 60.0, last);
        }
    }
    println!("done");
}
