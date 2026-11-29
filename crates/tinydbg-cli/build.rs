// Locates the already-built libtinydbg and emits link flags.  This script
// deliberately contains no C++ build logic and performs no network access.
//
// Resolution order:
//   1. TINYDBG_CORE_DIR: a prefix containing lib/libtinydbg.so (or a directory
//      containing libtinydbg.so directly).
//   2. pkg-config: `pkg-config --libs tinydbg` from tinydbg.pc.
// If neither works, fail with instructions to run `just core`.

use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn fail(message: &str) -> ! {
    panic!(
        "\n\nlibtinydbg was not found: {message}\n\
         Build and install the Linux core first:\n\
         \n    just core\n\
         \n\
         or point TINYDBG_CORE_DIR at the install prefix (the directory \
         containing lib/libtinydbg.so) and rebuild.\n"
    );
}

fn find_library_dir(prefix: &Path) -> Option<PathBuf> {
    let candidates = [
        prefix.to_path_buf(),
        prefix.join("lib"),
        prefix.join("lib64"),
        prefix.join("lib/x86_64-linux-gnu"),
    ];
    candidates
        .into_iter()
        .find(|candidate| candidate.join("libtinydbg.so").exists())
}

fn emit_rpath(lib_dir: &Path) {
    let arg = format!("-Wl,-rpath,{}", lib_dir.display());
    println!("cargo:rustc-link-arg-bins={arg}");
    println!("cargo:rustc-link-arg-tests={arg}");
}

fn main() {
    println!("cargo:rerun-if-env-changed=TINYDBG_CORE_DIR");
    println!("cargo:rerun-if-env-changed=PKG_CONFIG_PATH");
    println!("cargo:rerun-if-changed=build.rs");

    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    if target_os != "linux" {
        panic!(
            "tinydbg-cli supports Linux only in v0.x (target os: {target_os}). \
             Use a Linux VM/container. The C++ core cannot be built on this host."
        );
    }

    if let Some(core_dir) = env::var_os("TINYDBG_CORE_DIR") {
        let prefix = PathBuf::from(core_dir);
        let lib_dir = find_library_dir(&prefix).unwrap_or_else(|| {
            fail(&format!(
                "TINYDBG_CORE_DIR={} does not contain libtinydbg.so (looked in \
                 the directory, lib/, lib64/, and lib/x86_64-linux-gnu/)",
                prefix.display()
            ))
        });
        println!("cargo:rustc-link-search=native={}", lib_dir.display());
        println!("cargo:rustc-link-lib=dylib=tinydbg");
        emit_rpath(&lib_dir);
        return;
    }

    let pkg_config = env::var("PKG_CONFIG").unwrap_or_else(|_| "pkg-config".to_owned());
    let probe = Command::new(&pkg_config)
        .args(["--exists", "tinydbg"])
        .status();
    let available = matches!(probe, Ok(status) if status.success());
    if !available {
        fail("TINYDBG_CORE_DIR is unset and pkg-config cannot find tinydbg.pc");
    }

    let search_output = Command::new(&pkg_config)
        .args(["--libs-only-L", "tinydbg"])
        .output()
        .unwrap_or_else(|error| fail(&format!("failed to run pkg-config: {error}")));
    let libs_output = Command::new(&pkg_config)
        .args(["--libs-only-l", "tinydbg"])
        .output()
        .unwrap_or_else(|error| fail(&format!("failed to run pkg-config: {error}")));
    if !search_output.status.success() || !libs_output.status.success() {
        fail("pkg-config failed while querying tinydbg.pc");
    }

    let search_text = String::from_utf8_lossy(&search_output.stdout);
    for token in search_text.split_whitespace() {
        if let Some(path) = token.strip_prefix("-L") {
            println!("cargo:rustc-link-search=native={path}");
        }
    }
    let libs_text = String::from_utf8_lossy(&libs_output.stdout);
    for token in libs_text.split_whitespace() {
        if let Some(name) = token.strip_prefix("-l") {
            println!("cargo:rustc-link-lib=dylib={name}");
        }
    }
}
