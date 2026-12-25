cmake_minimum_required(VERSION 3.20)

option(OPEN_SYNC_BUILD_GUI "Build native GUI application" ON)
option(OPEN_SYNC_BUILD_TESTS "Build unit/integration tests" ON)
option(OPEN_SYNC_MACOS_UNIVERSAL "Build macOS Universal Binary (arm64 + x86_64)" OFF)

# macOS deployment target and architectures MUST be set before project() so CMake
# passes -mmacosx-version-min=11.0 to all compiler checks and build targets.
if(APPLE)
  if(OPEN_SYNC_MACOS_UNIVERSAL)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "" FORCE)
  else()
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
  endif()
endif()

project(open-synergy VERSION 0.0.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(APPLE)
  if(OPEN_SYNC_MACOS_UNIVERSAL)
    message(STATUS "macOS target: Universal (arm64 + x86_64), min OS ${CMAKE_OSX_DEPLOYMENT_TARGET}")
  else()
    message(STATUS "macOS target: ${CMAKE_SYSTEM_PROCESSOR}, min OS ${CMAKE_OSX_DEPLOYMENT_TARGET}")
  endif()
elseif(WIN32)
  if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(STATUS "Windows target: x86 (Windows 7 SP1 compatible)")
  else()
    message(STATUS "Windows target: x64 (Windows 10/11)")
  endif()
  add_compile_definitions(WINVER=0x0601 _WIN32_WINNT=0x0601 NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8)
  elseif(MINGW)
    add_compile_options(-static-libgcc -static-libstdc++ -finput-charset=UTF-8 -fexec-charset=UTF-8)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
      # Windows 7 x86 callbacks (WndProc/WinMain/COM/FLS) only guarantee 4-byte stack alignment;
      # realign stack on entry so GCC SSE/XMM codegen never faults with 0xC0000005.
      add_compile_options(-mstackrealign)
    endif()
    add_link_options(-static-libgcc -static-libstdc++ -static
      -Wl,--major-subsystem-version=6 -Wl,--minor-subsystem-version=1)
  endif()
else()
  message(STATUS "Linux/Unix target")
endif()

add_library(synergy_core STATIC
  src/core/Logger.cpp
  src/core/Layout.cpp
  src/core/Config.cpp
  src/core/Protocol.cpp
  src/core/KeyMap.cpp
  src/core/Crypto.cpp
  src/core/Net.cpp
  src/core/Discovery.cpp
  src/core/Engine.cpp
  src/core/EngineClipboard.cpp
  src/core/Clipboard.cpp
  src/core/NullPlatform.cpp
)
target_include_directories(synergy_core PUBLIC src/core src/platform src/app)
target_compile_options(synergy_core PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive->
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
)
if(WIN32)
  target_link_libraries(synergy_core PUBLIC ws2_32 iphlpapi advapi32 bcrypt)
elseif(APPLE)
  target_link_libraries(synergy_core PUBLIC "-framework SystemConfiguration" "-framework CoreFoundation")
endif()

# ---- Platform layer ----
if(APPLE)
  add_library(synergy_platform STATIC
    src/platform/macos/MacPlatform.mm
    src/platform/macos/MacKeyMap.mm
    src/platform/macos/MacClipboard.mm
  )
  target_link_libraries(synergy_platform PUBLIC synergy_core
    "-framework Cocoa" "-framework ApplicationServices" "-framework CoreGraphics" "-framework IOKit")
elseif(WIN32)
  add_library(synergy_platform STATIC
    src/platform/windows/WinPlatform.cpp
    src/platform/windows/WinKeyMap.cpp
    src/platform/windows/WinClipboard.cpp
    src/platform/windows/WinService.cpp
  )
  target_link_libraries(synergy_platform PUBLIC synergy_core user32 gdi32 shell32 ole32 advapi32 wtsapi32 userenv)
else()
  add_library(synergy_platform STATIC
    src/platform/linux/LinuxPlatform.cpp
    src/platform/linux/LinuxClipboard.cpp
  )
  target_link_libraries(synergy_platform PUBLIC synergy_core pthread)
  find_package(X11 QUIET)
  if(X11_FOUND AND X11_XTest_FOUND AND X11_Xrandr_FOUND AND X11_Xfixes_FOUND)
    message(STATUS "Linux X11 + XTest + XRandR + XFixes enabled")
    target_compile_definitions(synergy_platform PRIVATE OSYN_HAVE_X11=1)
    target_include_directories(synergy_platform PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(synergy_platform PUBLIC
      ${X11_LIBRARIES} ${X11_XTest_LIB} ${X11_Xrandr_LIB} ${X11_Xfixes_LIB})
  else()
    message(STATUS "Linux X11 dev libraries not found; building with Null fallback backend")
  endif()
endif()

# ---- Shared GUI model & i18n library ----
add_library(synergy_ui STATIC
  src/app/I18n.cpp
  src/app/GuiModel.cpp
)
target_link_libraries(synergy_ui PUBLIC synergy_core)
if(APPLE)
  target_link_libraries(synergy_ui PUBLIC "-framework CoreFoundation")
endif()

# ---- CLI executable ----
add_executable(open-synergy-cli src/app/cli_main.cpp)
target_link_libraries(open-synergy-cli PRIVATE synergy_core synergy_platform)

# ---- GUI executable ----
if(OPEN_SYNC_BUILD_GUI AND APPLE)
  set(MACOS_RESOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/assets/OpenSynergy.icns"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/assets/TrayIconTemplate.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/assets/TrayIconTemplate@2x.png"
  )
  set_source_files_properties(${MACOS_RESOURCES} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
  add_executable(OpenSynergy MACOSX_BUNDLE
    src/app/macos_gui.mm
    src/app/Info.plist
    ${MACOS_RESOURCES}
  )
  set_target_properties(OpenSynergy PROPERTIES
    BUNDLE_EXTENSION "app"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.open-synergy.app"
    MACOSX_BUNDLE_BUNDLE_NAME "OpenSynergy"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/app/Info.plist"
    OUTPUT_NAME "OpenSynergy")
  target_link_libraries(OpenSynergy PRIVATE synergy_core synergy_platform synergy_ui)
elseif(OPEN_SYNC_BUILD_GUI AND WIN32)
  add_executable(OpenSynergy WIN32
    src/app/windows_gui.cpp
    packaging/OpenSynergy.rc
  )
  set_target_properties(OpenSynergy PROPERTIES OUTPUT_NAME "OpenSynergy")
  if(MSVC)
    # OpenSynergy.rc embeds RT_MANIFEST (resource ID 1); disable MSVC linker auto-manifest to prevent CVT1100.
    target_link_options(OpenSynergy PRIVATE /MANIFEST:NO)
  endif()
  target_link_libraries(OpenSynergy PRIVATE synergy_core synergy_platform synergy_ui comctl32 gdi32 user32 shell32 comdlg32)
endif()

if(OPEN_SYNC_BUILD_TESTS)
  enable_testing()
  add_executable(synergy-tests tests/test_main.cpp)
  target_link_libraries(synergy-tests PRIVATE synergy_core synergy_platform synergy_ui)
  add_test(NAME synergy-tests COMMAND synergy-tests)
endif()

install(TARGETS open-synergy-cli RUNTIME DESTINATION bin)
