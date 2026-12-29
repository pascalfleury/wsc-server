cmake_minimum_required(VERSION 3.25)
# WSC_* metadata, generated from assets/metadata.json.
include(cmake/Metadata.cmake)
project(wsc_server VERSION 0.4.10
  DESCRIPTION "${WSC_SUMMARY}" HOMEPAGE_URL "${WSC_HOMEPAGE}" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(WSC_SANITIZE "" CACHE STRING "Sanitizers for project targets, e.g. address,undefined")
option(WSC_COVERAGE "Clang source-based coverage on project targets" OFF)
option(WSC_CLANG_TIDY "Run clang-tidy on project targets while building" OFF)
option(WSC_FUZZ "Build the libFuzzer targets in fuzz/ (Clang only)" OFF)

include(cmake/ProjectOptions.cmake)

# Faster local builds when the tools are installed; builds without them are
# unchanged. Paths relative to the source tree, so worktrees share the cache.
find_program(WSC_CCACHE ccache)
if(WSC_CCACHE AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
  set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env
    CCACHE_BASEDIR=${CMAKE_SOURCE_DIR} CCACHE_NOHASHDIR=1 ${WSC_CCACHE})
endif()
find_program(WSC_MOLD mold)
if(WSC_MOLD AND NOT DEFINED CMAKE_LINKER_TYPE
   AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(CMAKE_LINKER_TYPE MOLD)
endif()

find_package(absl CONFIG REQUIRED)
find_package(asio CONFIG REQUIRED)
find_package(cppitertools CONFIG REQUIRED)
find_package(etc-rdm CONFIG REQUIRED)
find_package(GTest CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(LibDataChannel CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

enable_testing()
include(GoogleTest)

add_subdirectory(testing)
add_subdirectory(libwsc)
add_subdirectory(libwsc_server)
add_subdirectory(src)
add_subdirectory(tests)
add_subdirectory(tools/usb_dmx_list)
add_subdirectory(tools/wsc_send)
add_subdirectory(tools/wsc_load)
if(WSC_FUZZ)
  add_subdirectory(fuzz)
endif()

include(cmake/Packaging.cmake)
