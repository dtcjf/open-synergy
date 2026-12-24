#!/bin/sh
# Build the macOS release bundle (arm64 by default, or Universal with UNIVERSAL=1) and zip it.
set -eu
cd "$(dirname "$0")/.."
VERSION="${VERSION:-0.0.2}"
UNIV_FLAG="OFF"
ARCH_TAG="arm64"
if [ "${UNIVERSAL:-0}" = "1" ]; then
  UNIV_FLAG="ON"
  ARCH_TAG="universal"
fi
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOPEN_SYNC_MACOS_UNIVERSAL="$UNIV_FLAG"
cmake --build build -j
./build/synergy-tests
codesign --force --deep --sign - build/OpenSynergy.app
mkdir -p dist
OUTZIP="dist/OpenSynergy-${VERSION}-macOS-${ARCH_TAG}.zip"
rm -rf dist/OpenSynergy.app "$OUTZIP"
ditto build/OpenSynergy.app dist/OpenSynergy.app
ditto -c -k --keepParent build/OpenSynergy.app "$OUTZIP"
shasum -a 256 "$OUTZIP"
echo "Wrote $OUTZIP and dist/OpenSynergy.app"
