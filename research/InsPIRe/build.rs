fn main() {
    println!("cargo:rerun-if-changed=src/matmul.cpp");
    // ARM64 support: select arch-appropriate march flag
    let target_arch = std::env::var("CARGO_CFG_TARGET_ARCH").unwrap_or_default();
    let mut build = cc::Build::new();
    build
        .cpp(true)
        .file("src/matmul.cpp")
        .flag("-O3")
        .flag("-std=c++11");
    if target_arch == "x86_64" {
        build.flag("-march=native");
    } else if target_arch == "aarch64" {
        build.flag("-march=armv8-a+crypto");
    }
    build.compile("matmul");
}
