set shell := ["bash", "-euo", "pipefail", "-c"]

root := justfile_directory()
build_dir := root / "build"
install_dir := build_dir / "install"
bindgen_version := "0.73.2"

export TINYDBG_CORE_DIR := install_dir
export TINYDBG_FIXTURES_DIR := build_dir / "fixtures"
export PKG_CONFIG_PATH := install_dir / "lib" / "pkgconfig"
export LD_LIBRARY_PATH := install_dir / "lib"

default: build

# Configure, build, test-build, and install the C++ core into build/install.
core:
    cmake -S {{root}} -B {{build_dir}} -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_INSTALL_PREFIX={{install_dir}} \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
      -DBUILD_TESTING=ON
    cmake --build {{build_dir}}
    cmake --install {{build_dir}}

# Regenerate the checked-in Rust bindings from the C header.
bindings:
    @command -v bindgen >/dev/null || { \
      echo "bindgen-cli is required: cargo install bindgen-cli --version {{bindgen_version}} --locked"; \
      exit 1; \
    }
    bindgen core/include/tinydbg/tinydbg.h \
      --allowlist-item 'tdbg_.*|TDBG_.*' \
      --rust-target 1.85 \
      --no-prepend-enum-name \
      --formatter prettyplease \
      --output crates/tinydbg-cli/src/ffi/bindings.rs

# Build the core and the Rust CLI.
build: core
    cargo build -p tinydbg-cli

# C++ tests + Rust unit/integration/cleanup tests.
test: core
    ctest --test-dir {{build_dir}} --output-on-failure
    cargo test -p tinydbg-cli

# C++ tests under ASan/UBSan (opt-in; slower).
test-sanitize:
    cmake -S {{root}} -B {{build_dir}}-sanitize -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_INSTALL_PREFIX={{build_dir}}-sanitize/install \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
      -DTINYDBG_ENABLE_SANITIZERS=ON \
      -DBUILD_TESTING=ON
    cmake --build {{build_dir}}-sanitize
    ctest --test-dir {{build_dir}}-sanitize --output-on-failure

# Format (or with --check, verify formatting) C++ and Rust.
fmt flag="":
    #!/usr/bin/env bash
    set -euo pipefail
    files=$(find core/src core/include core/tests \( -name '*.cpp' -o -name '*.h' \))
    if [[ "{{flag}}" == "--check" ]]; then
      clang-format --dry-run --Werror $files
      cargo fmt --all -- --check
    else
      clang-format -i $files
      cargo fmt --all
    fi

# clang-tidy + clippy.  Compiler warnings are errors in the build itself.
lint: core
    clang-tidy -p {{build_dir}} $(find core/src core/tests -name '*.cpp')
    cargo clippy --workspace --all-targets -- -D warnings

# Remove build outputs.
clean:
    rm -rf {{build_dir}} {{build_dir}}-sanitize
    cargo clean
