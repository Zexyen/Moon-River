// `mrbuild textures` converts with the runtime's own decoder and BC7 encoder, so the pack holds the blocks the game would make.
fn main() {
    println!("cargo:rerun-if-changed=../../runtime/tex_decode.c");
    println!("cargo:rerun-if-changed=../../runtime/tex_decode.h");
    println!("cargo:rerun-if-changed=src/tex_shim.c");
    cc::Build::new().file("../../runtime/tex_decode.c").file("src/tex_shim.c").include("../../runtime").opt_level(3).warnings(false).compile("texdec");
}
