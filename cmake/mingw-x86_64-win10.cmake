# Cross-compile toolchain: Linux/macOS host -> Windows 10/11 x64 (x86_64).
# Usage: cmake -S . -B build-win-cross-x64 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-x86_64-win10.cmake -DCMAKE_BUILD_TYPE=Release
# Requires: g++-mingw-w64-x86-64 (Debian/Ubuntu) or mingw-w64 (Homebrew).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# Debian/Ubuntu ship two thread-model variants and the plain
# x86_64-w64-mingw32-g++ name may point to the *win32* model, which has no
# std::thread/std::mutex. Prefer the *-posix variants when present;
# Homebrew on macOS only ships the plain (posix-model) names.
find_program(_OSYNC_MINGW_CC NAMES x86_64-w64-mingw32-gcc-posix x86_64-w64-mingw32-gcc)
find_program(_OSYNC_MINGW_CXX NAMES x86_64-w64-mingw32-g++-posix x86_64-w64-mingw32-g++)
set(CMAKE_C_COMPILER "${_OSYNC_MINGW_CC}")
set(CMAKE_CXX_COMPILER "${_OSYNC_MINGW_CXX}")
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)

# Prefer the cross sysroot for libraries/headers (Debian/Ubuntu layout);
# harmless where it does not exist (e.g. Homebrew on macOS), since the
# compiler's own default search paths still apply.
list(APPEND CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
