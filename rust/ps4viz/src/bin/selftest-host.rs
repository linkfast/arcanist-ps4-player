//! The self-test on the computer that builds, to compare with the PS4's numbers (build/selftest-host.txt).
fn main() {
    let r = ps4viz::self_test();
    println!(
        "host: frames {} beats {} period {:.4} bass {:.4} mid {:.4} treble {:.4} level {:.4} energy {:.4} spectrum {:.1} analysis {} us (worst {} us)",
        r.frames, r.beats, r.period, r.bass, r.mid, r.treble, r.level, r.energy, r.spectrum, r.analysis_us, r.worst_frame_us
    );
}
