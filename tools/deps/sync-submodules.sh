#!/usr/bin/env bash
# Add/refresh the third-party submodules under 3rdParty/ at their pinned
# releases. Safe to re-run; verifies every gitlink against the expected commit.
#
# Network access is required. If you need a proxy, export the standard
# https_proxy/http_proxy variables before running this script.
#
# Pins are documented in docs/dependencies.md; update both together.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

# name|url|kind|ref|expected-commit
PINS=(
  "quickjs|https://github.com/bellard/quickjs.git|commit|1febd3c32a91a246a452428b33020a4a5ebc2c21|1febd3c32a91a246a452428b33020a4a5ebc2c21"
  "sqlite|https://github.com/sqlite/sqlite.git|tag|version-3.55.0|65ceee7c97b1ec3db2c2e76a78f3c254abc1d473"
  "llhttp|https://github.com/nodejs/llhttp.git|tag|release/v9.5.0|ef74aca5c673d6f682214a63ec9f5d23aff977f4"
  "nghttp2|https://github.com/nghttp2/nghttp2.git|tag|v1.71.0|80dcb8140af050fac91a7e6af4fc6dd013404bd1"
  "ada|https://github.com/ada-url/ada.git|tag|v4.1.1|75f282df6bdc87dcb8c1e0b25065915cbe1b4a28"
  "wamr|https://github.com/bytecodealliance/wasm-micro-runtime.git|tag|WAMR-2.4.6|0fa421193212b3fb45c7f59ec53662cc2851fcc7"
  "zstd|https://github.com/facebook/zstd.git|tag|v1.6.0|916e8e70b33317d469a41ee837e47317807815c8"
  "brotli|https://github.com/google/brotli.git|tag|v1.2.1|db24a98aed38a16de78cc05ca15cdd8dc2a0d92d"
  "node-api-headers|https://github.com/nodejs/node-api-headers.git|tag|v1.9.0|8d0ef96a771d67f79b5436604d8c697ea70b618e"
)

fail() { echo "error: $*" >&2; exit 1; }

ensure_submodule() { # name url branch
  local name="$1" url="$2" branch="${3:-}"
  if [ -d "3rdParty/${name}/.git" ] || [ -f "3rdParty/${name}/.git" ]; then
    git submodule update --init --depth 1 -- "3rdParty/${name}" \
      || fail "could not update 3rdParty/${name}"
    return
  fi
  if [ -n "$branch" ]; then
    git submodule add --depth 1 -b "$branch" "$url" "3rdParty/${name}"
  else
    git submodule add --depth 1 "$url" "3rdParty/${name}"
  fi
}

for pin in "${PINS[@]}"; do
  IFS='|' read -r name url kind ref expected <<<"$pin"
  echo "==> ${name} (${kind} ${ref})"
  case "$kind" in
    tag)
      # llhttp's release line is tracked as a branch in .gitmodules.
      branch=""
      [ "$name" = "llhttp" ] && branch="release"
      ensure_submodule "$name" "$url" "$branch"
      git -C "3rdParty/${name}" fetch --depth 1 origin \
        "refs/tags/${ref}:refs/tags/${ref}" >/dev/null 2>&1 || true
      git -C "3rdParty/${name}" checkout -q "$ref"
      ;;
    commit)
      ensure_submodule "$name" "$url"
      git -C "3rdParty/${name}" checkout -q "$expected"
      ;;
    *) fail "unknown pin kind: $kind" ;;
  esac
  actual="$(git -C "3rdParty/${name}" rev-parse HEAD)"
  if [ "$actual" != "$expected" ]; then
    fail "${name}: expected ${expected}, got ${actual}"
  fi
done

echo
echo "Submodule pins:"
git submodule status
