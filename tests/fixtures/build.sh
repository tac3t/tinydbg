#!/usr/bin/env bash
# Standalone fixture build.  CMake builds the same fixtures for CTest; this
# script is for manual CLI experiments and mirrors those flags.
set -euo pipefail

cd "$(dirname "$0")"
out="${1:-build}"
mkdir -p "$out"

cc="${CC:-cc}"
common=(-g -O0 -fno-omit-frame-pointer -fno-pie -no-pie -D_GNU_SOURCE
        -Wall -Wextra)

for name in hello breakpoint_target signal_target crash_target exec_target longrun_target; do
  "$cc" "${common[@]}" "${name}.c" -o "$out/${name}"
done

"$cc" -g -O0 -fno-omit-frame-pointer -fPIE -pie -D_GNU_SOURCE \
      -Wall -Wextra pie_target.c -o "$out/pie_target"
