#!/usr/bin/env bash
# Build the single OkHttp jar bundled with the runtime.
#
# Downloads the pinned Maven artifacts (honouring https_proxy/http_proxy),
# merges them into one jar and removes signature files so the merged jar loads
# on Android/ART. Cached under build/okhttp/.cache; rerun is offline-friendly.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${1:-$ROOT/build/okhttp/lib/jsruntime-okhttp.jar}"
CACHE="$ROOT/build/okhttp/.cache"
mkdir -p "$CACHE" "$(dirname "$OUT")"

VERSION="5.5.1"
OKIO_VERSION="3.18.1"
KOTLIN_VERSION="2.1.21"
ANNOTATIONS_VERSION="26.0.2"

declare -a ARTIFACTS=(
  "com/squareup/okhttp3/okhttp-jvm/$VERSION/okhttp-jvm-$VERSION.jar|okhttp-jvm-$VERSION.jar"
  "com/squareup/okio/okio-jvm/$OKIO_VERSION/okio-jvm-$OKIO_VERSION.jar|okio-jvm-$OKIO_VERSION.jar"
  "org/jetbrains/kotlin/kotlin-stdlib/$KOTLIN_VERSION/kotlin-stdlib-$KOTLIN_VERSION.jar|kotlin-stdlib-$KOTLIN_VERSION.jar"
  "org/jetbrains/annotations/$ANNOTATIONS_VERSION/annotations-$ANNOTATIONS_VERSION.jar|annotations-$ANNOTATIONS_VERSION.jar"
)

JARS=()
for entry in "${ARTIFACTS[@]}"; do
  path="${entry%%|*}"
  name="${entry##*|}"
  dest="$CACHE/$name"
  if [[ ! -s "$dest" ]]; then
    echo "Downloading $name"
    downloaded=""
    for base in \
      "https://repo1.maven.org/maven2" \
      "https://repo.maven.apache.org/maven2" \
      "https://maven-central.storage-download.googleapis.com/maven2"; do
      if curl -fsSL --retry 5 --retry-delay 5 --retry-all-errors \
          --connect-timeout 20 -o "$dest.tmp" "$base/$path"; then
        downloaded="yes"
        break
      fi
      echo "  mirror failed: $base" >&2
      sleep 2
    done
    if [[ -z "$downloaded" ]]; then
      echo "error: could not download $name from any Maven mirror" >&2
      exit 1
    fi
    mv "$dest.tmp" "$dest"
  fi
  JARS+=("$dest")
done

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
for jar in "${JARS[@]}"; do
  (cd "$work" && unzip -q -o "$jar")
done

# Signatures are invalid after merging; module descriptors confuse ART's
# class path scans for a plain jar.
find "$work" -name '*.SF' -delete
find "$work" -name '*.RSA' -delete
find "$work" -name '*.DSA' -delete
find "$work" -name 'module-info.class' -delete
rm -rf "$work/META-INF/versions"

mkdir -p "$work/META-INF"
cat > "$work/META-INF/MANIFEST.MF" <<'MANIFEST'
Manifest-Version: 1.0
Implementation-Title: JSRuntime bundled OkHttp
Implementation-Version: 5.5.1
MANIFEST

rm -f "$OUT"
if command -v jar >/dev/null 2>&1; then
  (cd "$work" && jar --create --file "$OUT" --no-compress . >/dev/null)
else
  (cd "$work" && zip -q -r -X "$OUT" .)
fi
echo "OkHttp jar: $OUT ($(du -h "$OUT" | cut -f1))"
