#!/bin/sh
# Build the macOS arm64 release bundle and zip it for distribution.
set -eu
cd "$(dirname "$0")/.."
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
mkdir -p dist
ditto -c -k --keepParent build/OpenSynergy.app dist/OpenSynergy-macOS-arm64.zip
echo "Wrote dist/OpenSynergy-macOS-arm64.zip"
echo "Note: bundle is unsigned. Users enable it under System Settings > Privacy & Security > Accessibility."
