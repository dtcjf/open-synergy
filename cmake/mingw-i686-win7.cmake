# Cross-compile toolchain: Linux/macOS host -> Windows 7 SP1 x86 (i686).
# Usage: cmake -S . -B build-win-cross -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686-win7.cmake -DCMAKE_BUILD_TYPE=Release
# Requires: g++-mingw-w64-i686 (Debian/Ubuntu) or mingw-w64 (Homebrew).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)

# Debian/Ubuntu ship two thread-model variants and default the plain
# i686-w64-mingw32-g++ name to the *win32* model, which has no
# std::thread/std::mutex. Prefer the *-posix variants when present;
# Homebrew on macOS only ships the plain (posix-model) names.
find_program(_OSYNC_MINGW_CC NAMES i686-w64-mingw32-gcc-posix i686-w64-mingw32-gcc)
find_program(_OSYNC_MINGW_CXX NAMES i686-w64-mingw32-g++-posix i686-w64-mingw32-g++)
set(CMAKE_C_COMPILER "${_OSYNC_MINGW_CC}")
set(CMAKE_CXX_COMPILER "${_OSYNC_MINGW_CXX}")
set(CMAKE_RC_COMPILER i686-w64-mingw32-windres)

# Prefer the cross sysroot for libraries/headers (Debian/Ubuntu layout);
# harmless where it does not exist (e.g. Homebrew on macOS), since the
# compiler's own default search paths still apply.
list(APPEND CMAKE_FIND_ROOT_PATH /usr/i686-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
