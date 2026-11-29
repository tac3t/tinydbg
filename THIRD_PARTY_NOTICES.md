# Third-party notices

tinydbg project code is licensed under MIT OR Apache-2.0. Third-party
components retain their own licenses.

## Vendored

### doctest

- Location: `core/third_party/doctest/doctest.h`
- Version: 2.4.11
- License: MIT
- License text: `core/third_party/doctest/LICENSE.txt`
- Upstream: https://github.com/doctest/doctest

## Linked system libraries (not vendored)

### elfutils (libelf, and libdw in v0.2+)

- Version: 0.192 or newer
- License: libelf/libdw are distributed under the GNU Lesser General Public
  License v3 or later; the elfutils project as a whole also carries GPLv3+
  components. See the upstream `COPYING`, `COPYING-GPLV2`, and
  `COPYING-LGPLV3` files installed or shipped with elfutils.
- Upstream: https://sourceware.org/elfutils/
- tinydbg links these libraries dynamically and does not vendor or modify
  their source.

### Capstone

- Version: 4.0.2+ or 5.x (CI uses the distro 4.0.2 package; development
  also builds against 5.0.3)
- License: BSD-3-Clause (Capstone also includes LLVM-derived portions under
  the LLVM license; see the upstream `LICENSE.TXT` and `LICENSE_LLVM.TXT`)
- Upstream: https://www.capstone-engine.org/

## Rust dependencies

Rust crates are specified in `Cargo.toml`/`Cargo.lock` and downloaded from
crates.io at build time. Their license metadata is checked by `cargo deny`
in CI. Common licenses among the direct and transitive dependencies are MIT,
Apache-2.0, BSD-3-Clause, ISC, Unicode-3.0/Unicode-DFS-2016, Zlib, and
Unlicense. No third-party Rust source is vendored into this repository.

Direct dependencies: `clap`, `rustyline`, `thiserror` (runtime);
`assert_cmd`, `predicates`, `tempfile` (tests only). Build tooling
(`bindgen-cli`, `just`, `clang-format`, `clang-tidy`) is not part of the
produced binaries except where distro packaging chooses to use it.

## License texts shipped with the project

- `LICENSE-MIT`
- `LICENSE-APACHE`
- `core/third_party/doctest/LICENSE.txt`
