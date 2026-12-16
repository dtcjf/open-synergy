#!/bin/sh
# Build the macOS arm64 release bundle and zip it for distribution.
set -eu
cd "$(dirname "$0")/.."
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/synergy-tests
codesign --force --deep --sign - build/OpenSynergy.app
mkdir -p dist
rm -rf dist/OpenSynergy.app dist/OpenSynergy-macOS-arm64.zip
ditto build/OpenSynergy.app dist/OpenSynergy.app
ditto -c -k --keepParent build/OpenSynergy.app dist/OpenSynergy-macOS-arm64.zip
echo "Wrote dist/OpenSynergy-macOS-arm64.zip and dist/OpenSynergy.app"
echo "Note: bundle is ad-hoc signed. Enable OpenSynergy under System Settings > Privacy & Security > Accessibility (for both Server and Client)."
