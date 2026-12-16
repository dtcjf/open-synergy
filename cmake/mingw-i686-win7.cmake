# Cross-compile toolchain: Linux/macOS host -> Windows 7 SP1 x86 (i686).
# Usage: cmake -S . -B build-win-cross -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686-win7.cmake -DCMAKE_BUILD_TYPE=Release
# Requires: g++-mingw-w64-i686 (Debian/Ubuntu) or mingw-w64 (Homebrew).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)

set(CMAKE_C_COMPILER i686-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER i686-w64-mingw32-g++)
set(CMAKE_RC_COMPILER i686-w64-mingw32-windres)

# Prefer the cross sysroot for libraries/headers (Debian/Ubuntu layout);
# harmless where it does not exist (e.g. Homebrew on macOS), since the
# compiler's own default search paths still apply.
list(APPEND CMAKE_FIND_ROOT_PATH /usr/i686-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
