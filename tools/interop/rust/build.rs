//! Links Bothy's Codec2 700C memo codec (src/audio/Codec2Voice.cpp + upstream Codec2, LGPL-2.1) and the synthetic
//! speech generator (tests/audio/speech_signal.c) into the interop harness, so the AUD rows use the same C ABI the
//! firmware links. The static libraries are built by tools/interop/run.sh with tests/audio's CMake project (the single
//! source list in src/audio/codec2.cmake) into tools/interop/work/audio-build, or wherever BOTHY_AUDIO_LIB_DIR points.
use std::path::PathBuf;

fn main() {
    let dir = match std::env::var("BOTHY_AUDIO_LIB_DIR") {
        Ok(d) => PathBuf::from(d),
        Err(_) => PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../work/audio-build"),
    };
    println!("cargo:rerun-if-env-changed=BOTHY_AUDIO_LIB_DIR");
    for lib in ["bothy_codec2_plain", "bothy_speech_signal"] {
        let path = dir.join(format!("lib{lib}.a"));
        if !path.exists() {
            panic!("{} missing: build it with tools/interop/run.sh (cmake -S tests/audio)", path.display());
        }
        println!("cargo:rerun-if-changed={}", path.display());
        println!("cargo:rustc-link-lib=static={lib}");
    }
    println!("cargo:rustc-link-search=native={}", dir.display());
    // Codec2Voice.cpp is C++ (std::atomic, thread_local); upstream Codec2 needs libm.
    println!("cargo:rustc-link-lib=dylib=stdc++");
    println!("cargo:rustc-link-lib=dylib=m");
}
