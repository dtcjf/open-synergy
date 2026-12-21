cmake_minimum_required(VERSION 3.20)
project(open-synergy VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(APPLE)
  # Apple Silicon native; deployment target macOS 11 (first Apple Silicon release)
  set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "" FORCE)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "" FORCE)
elseif(WIN32)
  # Windows targets share the same sources and Win7-era API surface:
  #   - x86 (Win32): Windows 7 SP1. Build with Visual Studio 2019 (v142) (VS2022
  #     dropped Win7 targets) or cross-build from Linux/macOS with MinGW-w64
  #     i686 (cmake/mingw-i686-win7.cmake, scripts/build-windows-cross.sh):
  #     subsystem version 6.1, static libgcc/libstdc++, CRT stays the system
  #     msvcrt.dll that ships with Windows 7.
  #   - x64 (x86_64): Windows 10/11. Cross-build with MinGW-w64 x86_64
  #     (cmake/mingw-x86_64-win10.cmake, scripts/build-windows-cross-x64.sh) or
  #     MSVC x64. UCRT (inbox on Win10/11) is fine here.
  # _WIN32_WINNT=0x0601 only gates newer APIs at compile time; Windows 10/11
  # accept subsystem 6.1, so the same definitions run on both targets.
  if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(STATUS "Windows target: x86 (Windows 7 SP1 compatible)")
  else()
    message(STATUS "Windows target: x64 (Windows 10/11)")
  endif()
  add_compile_definitions(WINVER=0x0601 _WIN32_WINNT=0x0601 NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    # Static CRT so a clean Win7 machine needs no VC++ redistributable
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8)
  elseif(MINGW)
    add_compile_options(-static-libgcc -static-libstdc++ -finput-charset=UTF-8 -fexec-charset=UTF-8)
    # Full -static also static-links libwinpthread (std::thread); plain
    # -static-libstdc++ alone still imports libwinpthread-1.dll, which a
    # clean Win7 does not have. CRT stays system msvcrt.dll (Win7 built-in)
    # with the Debian/Ubuntu msvcrt-default toolchain — NOT UCRT, whose
    # api-ms-win-crt-* DLLs are absent on clean Win7 SP1 (scripts audit this).
    add_link_options(-static-libgcc -static-libstdc++ -static
      -Wl,--major-subsystem-version=6 -Wl,--minor-subsystem-version=1)
  endif()
endif()

option(OPEN_SYNC_BUILD_GUI "Build native GUI application" ON)
option(OPEN_SYNC_BUILD_TESTS "Build unit/integration tests" ON)

add_library(synergy_core STATIC
  src/core/Logger.cpp
  src/core/Layout.cpp
  src/core/Config.cpp
  src/core/Protocol.cpp
  src/core/KeyMap.cpp
  src/core/Net.cpp
  src/core/Engine.cpp
  src/core/EngineClipboard.cpp
  src/core/Clipboard.cpp
  src/core/NullPlatform.cpp
)
target_include_directories(synergy_core PUBLIC src/core src/platform)
target_compile_options(synergy_core PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive->
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
)
if(WIN32)
  target_link_libraries(synergy_core PUBLIC ws2_32)
endif()

# ---- Platform layer ----
if(APPLE)
  add_library(synergy_platform STATIC
    src/platform/macos/MacPlatform.mm
    src/platform/macos/MacKeyMap.mm
    src/platform/macos/MacClipboard.mm
  )
  target_link_libraries(synergy_platform PUBLIC synergy_core
    "-framework Cocoa" "-framework ApplicationServices" "-framework CoreGraphics")
elseif(WIN32)
  add_library(synergy_platform STATIC
    src/platform/windows/WinPlatform.cpp
    src/platform/windows/WinKeyMap.cpp
    src/platform/windows/WinClipboard.cpp
    src/platform/windows/WinService.cpp
  )
  target_link_libraries(synergy_platform PUBLIC synergy_core user32 gdi32 shell32 ole32 advapi32)
else()
  message(FATAL_ERROR "Only macOS (Apple Silicon) and Windows (x86/x64) are supported targets")
endif()

# ---- CLI executable (headless; primary path for scripting/tests) ----
add_executable(open-synergy-cli src/app/cli_main.cpp)
target_link_libraries(open-synergy-cli PRIVATE synergy_core synergy_platform)

# ---- GUI executable ----
if(OPEN_SYNC_BUILD_GUI AND APPLE)
  add_executable(OpenSynergy MACOSX_BUNDLE
    src/app/macos_gui.mm
    src/app/Info.plist
  )
  set_target_properties(OpenSynergy PROPERTIES
    BUNDLE_EXTENSION "app"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.open-synergy.app"
    MACOSX_BUNDLE_BUNDLE_NAME "OpenSynergy"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/app/Info.plist"
    OUTPUT_NAME "OpenSynergy")
  target_link_libraries(OpenSynergy PRIVATE synergy_core synergy_platform)
elseif(OPEN_SYNC_BUILD_GUI AND WIN32)
  add_executable(OpenSynergy WIN32 src/app/windows_gui.cpp)
  set_target_properties(OpenSynergy PROPERTIES OUTPUT_NAME "OpenSynergy")
  target_link_libraries(OpenSynergy PRIVATE synergy_core synergy_platform comctl32 gdi32 user32)
endif()

if(OPEN_SYNC_BUILD_TESTS)
  enable_testing()
  add_executable(synergy-tests tests/test_main.cpp)
  target_link_libraries(synergy-tests PRIVATE synergy_core synergy_platform)
  add_test(NAME synergy-tests COMMAND synergy-tests)
endif()

install(TARGETS open-synergy-cli RUNTIME DESTINATION bin)
