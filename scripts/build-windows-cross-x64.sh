#!/usr/bin/env bash
# Cross-build OpenSynergy for Windows 10/11 x64 from Linux (GitHub Codespaces)
# or macOS, then package an NSIS installer + portable zip into dist/.
#
# Toolchain: MinGW-w64 x86_64 (NOT MSVC — Codespaces is Linux and cannot run
# Visual Studio; the native MSVC path remains scripts/build-windows.ps1).
# The Windows 7 SP1 x86 build remains scripts/build-windows-cross.sh.
# The PE is audited before packaging: machine must be x86_64, subsystem version
# must be 6.1, and no VCRUNTIME/MSVCP/libgcc/libstdc++/libwinpthread imports
# are allowed. UCRT (api-ms-win-crt-*) is allowed — Windows 10/11 ship it inbox.
#
# Env: VERSION (default 0.0.3), SKIP_PACKAGE=1 to skip NSIS/zip.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
VERSION="${VERSION:-0.0.3}"
BUILD_DIR="build-win-cross-x64"
DIST="dist"
JOBS="$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
STAGE=""

cleanup() {
  if [ -n "$STAGE" ] && [ -d "$STAGE" ]; then
    rm -rf "$STAGE"
  fi
}
trap cleanup EXIT

SUDO=""
if [ "$(id -u)" -ne 0 ] && command -v sudo >/dev/null 2>&1; then SUDO="sudo"; fi

ensure_tools() {
  local missing=()
  if ! command -v x86_64-w64-mingw32-g++-posix >/dev/null 2>&1 &&
     ! command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
    missing+=("g++-mingw-w64-x86-64-posix")
  fi
  command -v x86_64-w64-mingw32-objdump >/dev/null 2>&1 || missing+=("binutils-mingw-w64-x86-64")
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
        g++-mingw-w64-x86-64 g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64 nsis zip file cmake
    else
      echo "ERROR: missing tools (${missing[*]}) and no apt-get available." >&2
      echo "Debian/Ubuntu: sudo apt-get install -y g++-mingw-w64-x86-64 g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64 nsis zip cmake" >&2
      echo "macOS:         brew install mingw-w64 cmake nsis zip" >&2
      exit 1
    fi
  fi
  local cxx="x86_64-w64-mingw32-g++-posix"
  command -v "$cxx" >/dev/null 2>&1 || cxx="x86_64-w64-mingw32-g++"
  if ! "$cxx" -v 2>&1 | grep -qi 'Thread model: posix'; then
    echo "ERROR: $cxx does not use the POSIX thread model (required for std::thread / std::mutex)." >&2
    echo "Install g++-mingw-w64-x86-64-posix or switch alternatives to posix." >&2
    exit 1
  fi
}

audit_pe() {
  local exe="$1"
  echo "--- PE audit: $exe"
  file "$exe" || true
  local machine
  machine="$(x86_64-w64-mingw32-objdump -f "$exe" | grep -i 'file format' || true)"
  echo "$machine"
  case "$machine" in
    *pei-x86-64*|*x86-64*) ;;
    *) echo "ERROR: expected 64-bit x64 PE, got: $machine" >&2; exit 1 ;;
  esac
  local hdr
  hdr="$(x86_64-w64-mingw32-objdump -p "$exe")"
  echo "$hdr" | grep -E 'DLL Name' | sed 's/^/  imports: /' || true
  echo "$hdr" | grep -iE 'subsystem|MajorSubsystem|MinorSubsystem' | sed 's/^/  /' || true
  if echo "$hdr" | grep -iE 'DLL Name: (vcruntime|msvcp|libgcc|libstdc\+\+|libwinpthread)' >/dev/null; then
    echo "ERROR: PE imports a runtime not shipped with Windows (VCRUNTIME/MSVCP/libstdc++/libwinpthread)." >&2
    exit 1
  fi
  # Subsystem version fields are printed by objdump on PE targets; require exact 6.1 when present.
  if echo "$hdr" | grep -qi 'MajorSubsystemVersion'; then
    echo "$hdr" | grep -qiE 'MajorSubsystemVersion[[:space:]]+6([^0-9]|$)' || { echo "ERROR: MajorSubsystemVersion is not 6" >&2; exit 1; }
    echo "$hdr" | grep -qiE 'MinorSubsystemVersion[[:space:]]+1([^0-9]|$)' || { echo "ERROR: MinorSubsystemVersion is not 1" >&2; exit 1; }
  fi
}

ensure_tools

echo "=== Configure (MinGW-w64 x86_64 -> Windows 10/11 x64, Release)"
rm -rf "$BUILD_DIR"
cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw-x86_64-win10.cmake" \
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
SETUP="$DIST/OpenSynergy-$VERSION-win10-x64-setup.exe"
echo "=== NSIS installer -> $SETUP"
makensis -DX64 -DSRCDIR="$ROOT/$BUILD_DIR" -DOUTFILE="$ROOT/$SETUP" -DVERSION="$VERSION" packaging/OpenSynergy.nsi

PORTABLE="$DIST/OpenSynergy-$VERSION-win64-portable.zip"
echo "=== Portable zip -> $PORTABLE"
rm -f "$ROOT/$PORTABLE"
STAGE="$(mktemp -d)"
cp "$BUILD_DIR/OpenSynergy.exe" "$BUILD_DIR/open-synergy-cli.exe" "$STAGE/"
ZIP_FILES=(OpenSynergy.exe open-synergy-cli.exe)
if [ -f README.md ]; then
  cp README.md "$STAGE/OpenSynergy-README.txt"
  ZIP_FILES+=(OpenSynergy-README.txt)
fi
( cd "$STAGE" && zip -q -r "$ROOT/$PORTABLE" "${ZIP_FILES[@]}" )

echo "=== Checksums"
if command -v sha256sum >/dev/null 2>&1; then
  sha256sum "$SETUP" "$PORTABLE"
else
  shasum -a 256 "$SETUP" "$PORTABLE"
fi
ls -lh "$SETUP" "$PORTABLE"
echo "Done. NOTE: PE audit is not a runtime test — verify on a real Windows 10/11 x64 machine before release."
