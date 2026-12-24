#!/usr/bin/env bash
# Cross-build OpenSynergy for Windows 7 SP1 x86 from Linux (GitHub Codespaces)
# or macOS, then package an NSIS installer + portable zip into dist/.
#
# Toolchain: MinGW-w64 i686 (NOT MSVC — Codespaces is Linux and cannot run
# Visual Studio; the native MSVC path remains scripts/build-windows.ps1).
# The PE is audited before packaging: machine must be x86, subsystem version
# must be 6.1, and no api-ms-win-*/VCRUNTIME/MSVCP/libstdc++ imports are
# allowed (a clean Win7 SP1 has none of those; msvcrt.dll ships with Win7).
#
# Env: VERSION (default 0.0.2), SKIP_PACKAGE=1 to skip NSIS/zip.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
VERSION="${VERSION:-0.0.2}"
BUILD_DIR="build-win-cross"
DIST="dist"
JOBS="$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

SUDO=""
if [ "$(id -u)" -ne 0 ] && command -v sudo >/dev/null 2>&1; then SUDO="sudo"; fi

ensure_tools() {
  local missing=()
  command -v i686-w64-mingw32-g++ >/dev/null 2>&1 || missing+=("g++-mingw-w64-i686")
  command -v i686-w64-mingw32-objdump >/dev/null 2>&1 || missing+=("binutils-mingw-w64-i686")
  command -v cmake >/dev/null 2>&1 || missing+=("cmake")
  if [ "${SKIP_PACKAGE:-0}" != "1" ]; then
    command -v makensis >/dev/null 2>&1 || missing+=("nsis")
    command -v zip >/dev/null 2>&1 || missing+=("zip")
  fi
  if [ "${#missing[@]}" -gt 0 ]; then
    if command -v apt-get >/dev/null 2>&1; then
      echo "Installing missing tools: ${missing[*]}"
      $SUDO apt-get update
      $SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        g++-mingw-w64-i686 g++-mingw-w64-i686-posix binutils-mingw-w64-i686 nsis zip file cmake
    else
      echo "ERROR: missing tools (${missing[*]}) and no apt-get available." >&2
      echo "Debian/Ubuntu: sudo apt-get install -y g++-mingw-w64-i686 g++-mingw-w64-i686-posix binutils-mingw-w64-i686 nsis zip cmake" >&2
      echo "macOS:         brew install mingw-w64 cmake nsis zip" >&2
      exit 1
    fi
  fi
}

audit_pe() {
  local exe="$1"
  echo "--- PE audit: $exe"
  file "$exe" || true
  local machine
  machine="$(i686-w64-mingw32-objdump -f "$exe" | grep -i 'file format' || true)"
  echo "$machine"
  case "$machine" in
    *pei-i386*|*80386*|*i386*) ;;
    *) echo "ERROR: expected 32-bit i386 PE, got: $machine" >&2; exit 1 ;;
  esac
  local hdr
  hdr="$(i686-w64-mingw32-objdump -p "$exe")"
  echo "$hdr" | grep -E 'DLL Name' | sed 's/^/  imports: /' || true
  echo "$hdr" | grep -iE 'subsystem|MajorSubsystem|MinorSubsystem' | sed 's/^/  /' || true
  if echo "$hdr" | grep -iE 'DLL Name: (api-ms-win-crt|api-ms-win-core|vcruntime|msvcp|libgcc|libstdc\+\+|libwinpthread)' >/dev/null; then
    echo "ERROR: PE imports a runtime a clean Windows 7 SP1 does not have (api-ms-win-*/UCRT/VC++/libstdc++)." >&2
    exit 1
  fi
  # Subsystem version fields are printed by objdump on PE targets; require 6.1 when present.
  if echo "$hdr" | grep -qi 'MajorSubsystemVersion'; then
    echo "$hdr" | grep -qiE 'MajorSubsystemVersion[[:space:]]+6' || { echo "ERROR: MajorSubsystemVersion is not 6" >&2; exit 1; }
    echo "$hdr" | grep -qiE 'MinorSubsystemVersion[[:space:]]+1' || { echo "ERROR: MinorSubsystemVersion is not 1 (want Win7 = 6.1)" >&2; exit 1; }
  fi
}

ensure_tools

echo "=== Configure (MinGW-w64 i686 -> Windows 7 x86, Release)"
rm -rf "$BUILD_DIR"
cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw-i686-win7.cmake" \
  -DCMAKE_BUILD_TYPE=Release

echo "=== Build (-j$JOBS)"
cmake --build "$BUILD_DIR" -j "$JOBS"

for exe in "$BUILD_DIR/OpenSynergy.exe" "$BUILD_DIR/open-synergy-cli.exe" "$BUILD_DIR/synergy-tests.exe"; do
  [ -f "$exe" ] || { echo "ERROR: expected artifact missing: $exe" >&2; exit 1; }
done

audit_pe "$BUILD_DIR/OpenSynergy.exe"
audit_pe "$BUILD_DIR/open-synergy-cli.exe"

if [ "${SKIP_PACKAGE:-0}" = "1" ]; then
  echo "SKIP_PACKAGE=1 — skipping NSIS/zip packaging."
  exit 0
fi

mkdir -p "$DIST"
SETUP="$DIST/OpenSynergy-$VERSION-win7-x86-setup.exe"
echo "=== NSIS installer -> $SETUP"
makensis -DSRCDIR="$ROOT/$BUILD_DIR" -DOUTFILE="$ROOT/$SETUP" -DVERSION="$VERSION" packaging/OpenSynergy.nsi

PORTABLE="$DIST/OpenSynergy-$VERSION-win32-portable.zip"
echo "=== Portable zip -> $PORTABLE"
STAGE="$(mktemp -d)"
cp "$BUILD_DIR/OpenSynergy.exe" "$BUILD_DIR/open-synergy-cli.exe" "$STAGE/"
cp README.md "$STAGE/OpenSynergy-README.txt" 2>/dev/null || true
( cd "$STAGE" && zip -q -r "$ROOT/$PORTABLE" OpenSynergy.exe open-synergy-cli.exe OpenSynergy-README.txt )
rm -rf "$STAGE"

echo "=== Checksums"
if command -v sha256sum >/dev/null 2>&1; then
  sha256sum "$SETUP" "$PORTABLE"
else
  shasum -a 256 "$SETUP" "$PORTABLE"
fi
ls -lh "$SETUP" "$PORTABLE"
echo "Done. NOTE: PE audit is not a runtime test — verify on a real Windows 7 SP1 machine before release."
