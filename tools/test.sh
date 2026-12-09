#!/usr/bin/env bash
# Run the native test suite (host builds).
#
#   tools/test.sh            # uses the "host" preset
#   tools/test.sh host-asan  # sanitizer run
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

preset="${1:-host}"
cmake --preset "$preset" >/dev/null
cmake --build --preset "$preset"
ctest --preset "$preset" --output-on-failure
