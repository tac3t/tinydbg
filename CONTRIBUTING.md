# Contributing to tinydbg

tinydbg is a scriptable x86-64 Linux user-space debugger. The C++20 core
(`libtinydbg`) owns ptrace, registers, memory, maps, ELF symbols, and
disassembly. The Rust CLI (`tinydbg-cli`) is a client of the versioned C ABI.

Read [README.md](README.md), [docs/architecture.md](docs/architecture.md), and
[docs/abi.md](docs/abi.md) before changing code.

## Development environment

Linux x86-64 only. macOS/Windows hosts cannot build or run the core; use a
Linux VM/container. You do not need root.

```bash
sudo apt-get install -y build-essential cmake ninja-build pkg-config clang \
  libelf-dev libdw-dev libcapstone-dev
# Ubuntu 24.04's libcapstone-dev is 4.0.2; the code uses the stable
# Capstone API and also builds against 5.0.3.
cargo install just --version 1.59.0 --locked
```

Optional tooling: `bindgen-cli` 0.73.2 for regenerating bindings,
`clang-format`/`clang-tidy` for lint, `rustfmt`/`clippy` (normally installed
with Rust).

## Build and test

```bash
just core
just bindings && git diff --exit-code
just build
just test
just fmt --check
just lint
```

The equivalent raw commands are in [README.md](README.md). `just test` exports
`TINYDBG_CORE_DIR`, `TINYDBG_FIXTURES_DIR`, and `LD_LIBRARY_PATH`; if you run
`cargo test` by hand, set them yourself.

No test may require root. Attach tests that hit Yama print an explicit skip
reason; do not hide failures. Cleanup matters: no stopped, zombie, or orphaned
tracee after tests.

## What needs a test

- Every new ptrace stop reason or state transition: fixture + integration test.
- Every new ABI function/struct: header documentation, `docs/abi.md`, bindings,
  Rust wrapper, and tests.
- Every cleanup path: assert the target is gone/reaped (or detached) after
  normal exit, error, and SIGINT where applicable.
- Parser changes: malformed and randomized inputs must return errors, not
  panic/crash.
- CLI changes: batch tests with stable output and exit-code checks.

## ABI rules

- `core/include/tinydbg/tinydbg.h` is the source of truth.
- No C++ types or exceptions cross the boundary; every exported function
  catches at `abi.cpp`.
- Output structs carry `struct_size`; additive fields only unless the ABI
  version is bumped.
- Bindings are generated: run `just bindings`, never hand-edit
  `crates/tinydbg-cli/src/ffi/bindings.rs`.
- Keep the session single-threaded and preserve Rust `!Send`/`!Sync`.

## Code style

- C++20, Google-ish `.clang-format`, warnings are errors.
- Rust: `cargo fmt`, clippy with `-D warnings`, no `unsafe` outside
  `crates/tinydbg-cli/src/ffi.rs` (generated bindings included there).
- Escape any target-derived string before terminal output.
- Do not add telemetry, network calls, root requirements, Yama bypasses,
  stealth, injection, or offensive tooling.

## Commits and pull requests

Use Conventional Commits, for example:

```text
feat(core): add software breakpoint stepping
fix(tracer): detach on error without leaving a stopped tracee
feat(cli): add batch -ex command execution
docs(abi): document session thread affinity
```

In a pull request, state what changed, why, test evidence, cleanup behavior,
ABI impact (if any), and known limitations. Update `CHANGELOG.md` and the
relevant docs for user-visible or ABI changes.

## Security issues

Do not open a public issue for a suspected vulnerability. Follow
[SECURITY.md](SECURITY.md). Do not upload target memory, core dumps, or
proprietary binaries.
