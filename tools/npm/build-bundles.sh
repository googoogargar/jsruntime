#!/usr/bin/env bash
# Build the bundled npm dependencies (minimatch, acorn, @js-temporal/polyfill).
#
# Runs `npm install` for pinned versions and bundles each package into a single
# CommonJS file with esbuild. Outputs feed the runtime's builtin modules (for
# example node:temporal) and later module-system features (glob/ESM parsing).
#
# Network access is required on the first run; node_modules and the npm cache
# live under build/npm so CI can cache them.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${1:-$ROOT/build/npm/bundles}"
WORK="$ROOT/build/npm/work"
CACHE="$ROOT/build/npm/.npm-cache"

MINIMATCH_VERSION="11.0.12"
ACORN_VERSION="8.19.0"
ACORN_TYPESCRIPT_VERSION="1.4.13"
TEMPORAL_VERSION="0.5.1"
ESBUILD_VERSION="0.28.2"

mkdir -p "$OUT" "$WORK" "$CACHE"
export npm_config_cache="$CACHE"

if [[ ! -f "$WORK/package.json" ]]; then
  (cd "$WORK" && npm init -y >/dev/null)
fi

echo "Installing npm bundle dependencies"
npm install --prefix "$WORK" --no-audit --no-fund --save-exact \
  "minimatch@${MINIMATCH_VERSION}" \
  "acorn@${ACORN_VERSION}" \
  "acorn-typescript@${ACORN_TYPESCRIPT_VERSION}" \
  "@js-temporal/polyfill@${TEMPORAL_VERSION}" \
  "esbuild@${ESBUILD_VERSION}"

mkdir -p "$WORK/entries"
cat > "$WORK/entries/minimatch.js" <<'JS'
module.exports = require("minimatch");
JS
cat > "$WORK/entries/acorn.js" <<'JS'
module.exports = require("acorn");
JS
cat > "$WORK/entries/acorn_typescript.js" <<'JS'
const acorn = require("acorn");
const pluginModule = require("acorn-typescript");
const tsPlugin = pluginModule.default || pluginModule.tsPlugin || pluginModule;
module.exports = { acorn: acorn, tsPlugin: tsPlugin };
JS
cat > "$WORK/entries/temporal.js" <<'JS'
const { Temporal } = require("@js-temporal/polyfill");
module.exports = { Temporal };
JS

ESBUILD="$WORK/node_modules/.bin/esbuild"
for name in minimatch acorn acorn_typescript temporal; do
  echo "Bundling ${name}"
  "$ESBUILD" "$WORK/entries/${name}.js" \
    --bundle --platform=node --format=cjs --target=es2020 \
    --log-level=warning \
    --outfile="$OUT/${name}.js"
done

cat > "$OUT/manifest.json" <<JSON
{
  "minimatch": "${MINIMATCH_VERSION}",
  "acorn": "${ACORN_VERSION}",
  "acorn-typescript": "${ACORN_TYPESCRIPT_VERSION}",
  "@js-temporal/polyfill": "${TEMPORAL_VERSION}",
  "esbuild": "${ESBUILD_VERSION}",
  "bundles": ["minimatch.js", "acorn.js", "acorn_typescript.js", "temporal.js"]
}
JSON

for bundle in minimatch acorn acorn_typescript temporal; do
  test -s "$OUT/${bundle}.js" || { echo "error: empty ${bundle} bundle" >&2; exit 1; }
done
echo "npm bundles written to $OUT"
