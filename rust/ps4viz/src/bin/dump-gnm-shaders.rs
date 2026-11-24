//! Writes every PRO'VIZ program as the PS4 compiles it (proviz::u4ex::gnm_glsl): `<dir>/<name>.vert` and `.frag` (Vulkan
//! GLSL), and `<dir>/programs.txt`, a line a program: its name and how many textures it binds (bindings 1…).
//! tools/gnm-compile.sh compiles them with Mesa's RADV into the GCN code the app carries.
use proviz::u4ex::gnm_glsl::programs;

fn main() {
    let dir = std::env::args().nth(1).unwrap_or_else(|| "build/gnm".into());
    std::fs::create_dir_all(&dir).expect("the folder");
    let mut list = String::new();
    for p in programs() {
        std::fs::write(format!("{dir}/{}.vert", p.name), &p.vert).expect("vertex shader");
        std::fs::write(format!("{dir}/{}.frag", p.name), &p.frag).expect("fragment shader");
        let mut textures = 0;
        while p.layout.sampler_name(textures).is_some() {
            textures += 1;
        }
        list.push_str(&format!("{} {}\n", p.name, textures));
    }
    std::fs::write(format!("{dir}/programs.txt"), list).expect("the list");
    println!("{} programs in {dir}", programs().len());
}
