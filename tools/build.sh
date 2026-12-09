#!/usr/bin/env bash
# Build JSRuntime.
#
#   tools/build.sh host                 # Linux host build (default) + tests
#   tools/build.sh host-debug           # Debug build
#   tools/build.sh host-asan            # ASan/UBSan build
#   tools/build.sh host-tools           # qjsc only (used by cross builds)
#   tools/build.sh android [abi]        # Android cross build (default arm64-v8a)
#
# Products are written to build/<component>[_abi]/{bin,include,lib}; see
# docs/build.md.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

target="${1:-host}"
shift || true

case "$target" in
  host|host-debug|host-asan|host-tools) preset="$target" ;;
  android)
    abi="${1:-arm64-v8a}"
    case "$abi" in
      arm64-v8a) preset="android-arm64" ;;
      armeabi-v7a|armv7) preset="android-armv7" ;;
      x86_64) preset="android-x86_64" ;;
      *) echo "unsupported ABI: $abi" >&2; exit 2 ;;
    esac
    ;;
  *)
    echo "unknown build target: $target (host|host-debug|host-asan|host-tools|android)" >&2
    exit 2
    ;;
esac

if [[ "$preset" == android-* ]]; then
  ndk_root="${ANDROID_NDK_ROOT:-${ANDROID_NDK_HOME:-}}"
  if [[ -z "$ndk_root" && -n "${ANDROID_SDK_ROOT:-}" && -d "$ANDROID_SDK_ROOT/ndk" ]]; then
    ndk_root="$(ls -d "$ANDROID_SDK_ROOT"/ndk/*/ | sort -V | tail -1)"
  fi
  if [[ -z "$ndk_root" ]]; then
    echo "ANDROID_NDK_ROOT is not set and no NDK was found under ANDROID_SDK_ROOT" >&2
    exit 2
  fi
  export ANDROID_NDK_ROOT="${ndk_root%/}"
  echo "Using NDK: $ANDROID_NDK_ROOT"
  qjsc="$ROOT/build/quickjs/bin/qjsc"
  if [[ ! -x "$qjsc" ]]; then
    echo "Building host tools (qjsc) first..."
    cmake --preset host-tools >/dev/null
    cmake --build --preset host-tools
  fi
  cmake --preset "$preset" \
    -DANDROID_NDK_ROOT="$ANDROID_NDK_ROOT" \
    -DQJSC_EXECUTABLE="${QJSC_EXECUTABLE:-$qjsc}"
else
  cmake --preset "$preset"
fi

cmake --build --preset "$preset"
echo "Build finished: $preset"
