#!/bin/sh
# Build the macOS release bundle (native host arch by default, or Universal with UNIVERSAL=1) and zip it.
set -eu
cd "$(dirname "$0")/.."
VERSION="${VERSION:-0.0.6}"
UNIV_FLAG="OFF"
ARCH_TAG="$(uname -m)"
if [ "${UNIVERSAL:-0}" = "1" ]; then
  UNIV_FLAG="ON"
  ARCH_TAG="universal"
fi
BUILD_DIR="build-macos-${ARCH_TAG}"
cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DOPEN_SYNC_MACOS_UNIVERSAL="$UNIV_FLAG"
cmake --build "$BUILD_DIR" -j
./"$BUILD_DIR"/synergy-tests
codesign --force --deep --sign - "$BUILD_DIR/OpenSynergy.app"
mkdir -p dist
OUTZIP="dist/OpenSynergy-${VERSION}-macOS-${ARCH_TAG}.zip"
rm -rf dist/OpenSynergy.app "$OUTZIP"
ditto "$BUILD_DIR/OpenSynergy.app" dist/OpenSynergy.app
ditto -c -k --keepParent "$BUILD_DIR/OpenSynergy.app" "$OUTZIP"
shasum -a 256 "$OUTZIP"
echo "Wrote $OUTZIP and dist/OpenSynergy.app"
