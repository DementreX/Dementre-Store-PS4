#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

ROOT="$PWD"
BASE="$ROOT/build-orbis-probe/package"
APP="$BASE/app"
OUTPUT="$BASE/output"
PKGTOOL="$HOME/.local/bin/ps4-pkgtool"

test -x "$PKGTOOL"
test -s "$BASE/extracted/Project.gp4"
test -s "$ROOT/build-orbis-probe/store/eboot.bin"

mkdir -p "$APP" "$OUTPUT"

cp -a "$BASE/extracted/." "$APP/"
cp "$ROOT/build-orbis-probe/store/eboot.bin" "$APP/eboot.bin"

mkdir -p "$APP/ssl"

cp /etc/ssl/certs/ca-certificates.crt \
"$APP/ssl/cacert.pem"

cd "$APP"

echo "=== Building PS4 PKG ==="

"$PKGTOOL" pkg_build Project.gp4 "$OUTPUT"

echo "=== Package files ==="

find "$OUTPUT" -maxdepth 1 -name '*.pkg' -type f

echo "=== Package validation ==="

for pkg in "$OUTPUT"/*.pkg; do
    test -s "$pkg"
    "$PKGTOOL" pkg_validate "$pkg"
    sha256sum "$pkg"
done

echo "=== Build completed ==="
