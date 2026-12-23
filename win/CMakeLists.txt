cmake_minimum_required(VERSION 3.20)

# The version lives in exactly one place: ../VERSION. Everything below derives
# from it - the target name, the resource block, the title bar and the update
# check - so they cannot disagree.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" _raw_version)
string(STRIP "${_raw_version}" FINNPHONE_VERSION)
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)" _m "${FINNPHONE_VERSION}")
set(VER_MAJOR "${CMAKE_MATCH_1}")
set(VER_MINOR "${CMAKE_MATCH_2}")

project(finnPhone VERSION ${FINNPHONE_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

configure_file(src/version.h.in "${CMAKE_BINARY_DIR}/generated/version_generated.h" @ONLY)
configure_file(src/version_rc.h.in "${CMAKE_BINARY_DIR}/generated/version_rc.h" @ONLY)

add_executable(finnPhone WIN32
  src/app.rc
  src/main.cpp
  src/common.cpp
  src/settings.cpp
  src/net.cpp
  src/surface.cpp
  src/decoder.cpp
  src/file_transfer.cpp
  src/servers.cpp
  src/adb.cpp
  src/proxy.cpp
  src/stream_server.cpp
  src/update_check.cpp
  src/selftest.cpp
  src/idle_screen.cpp
  src/gpu.cpp
)

target_include_directories(finnPhone PRIVATE
  src
  "${CMAKE_BINARY_DIR}/generated"
)

target_compile_definitions(finnPhone PRIVATE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _WIN32_WINNT=0x0A00
)

target_link_libraries(finnPhone PRIVATE
  ws2_32
  bcrypt
  ole32
  shell32
  shlwapi
  windowscodecs
  comctl32
  iphlpapi
  winhttp
  d3d11
  dxgi
  d3d10
  mfplat
  mfuuid
  mf
)

set_target_properties(finnPhone PROPERTIES
  OUTPUT_NAME "finnPhone_v${FINNPHONE_VERSION}"
)

# One file that runs, on any machine: no libstdc++-6.dll or libgcc next to it.
if(MINGW)
  target_link_options(finnPhone PRIVATE -static -static-libgcc -static-libstdc++
                      -municode -mwindows)
endif()

# One build per version, all of them in ../build so the release step never has
# to guess where the file went.
foreach(_cfg "" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)
  set_target_properties(finnPhone PROPERTIES
    "RUNTIME_OUTPUT_DIRECTORY${_cfg}" "${CMAKE_CURRENT_SOURCE_DIR}/../build")
endforeach()
