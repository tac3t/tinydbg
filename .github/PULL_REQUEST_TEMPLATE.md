## What changed

<!-- One or two paragraphs. -->

## Why

<!-- The problem, milestone, or issue. -->

## Test evidence

<!-- Commands run and results. CTest, cargo test, fmt, clippy, bindings diff. -->
<!-- If a test was not run (for example ptrace unavailable), say why. -->

## Cleanup behavior

<!-- What happens to spawned/attached tracees on normal exit, error, SIGINT? -->
<!-- Mention new cleanup assertions. -->

## ABI impact

<!-- None, additive, or breaking (with version/soname/migration note). -->
<!-- Header/bindings/docs updated? -->

## Known limitations

<!-- Anything intentionally deferred; link the milestone. -->

## Checklist

- [ ] I read the relevant docs and kept the change within milestone scope.
- [ ] Tests added/updated, including cleanup tests where applicable.
- [ ] `just fmt --check`, `just lint`, `just test` pass (or explain why not).
- [ ] Bindings regenerated with `just bindings` if the header changed.
- [ ] Docs/CHANGELOG updated for user-visible or ABI changes.
- [ ] No new unsafe outside `crates/tinydbg-cli/src/ffi.rs`.
- [ ] No root requirement, telemetry, network calls, or target-data uploads.
