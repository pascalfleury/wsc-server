# Build settings shared by all project targets (docs/CODING.org).

if(MSVC)
  # CMake's defaults enable exceptions and RTTI; we set both per target.
  string(REGEX REPLACE "/EH[a-z]+|/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

# Older libc++ (Apple) ships <stop_token> / std::jthread as experimental.
include(CheckCXXSourceCompiles)
check_cxx_source_compiles(
  "#include <stop_token>
   int main() { std::stop_source s; return s.stop_requested() ? 1 : 0; }"
  WSC_HAS_STOP_TOKEN)
if(NOT WSC_HAS_STOP_TOKEN)
  add_compile_options(-fexperimental-library)
  add_link_options(-fexperimental-library)
endif()

# Applies language, warning and instrumentation settings to a project target.
# With EXCEPTIONS, for a library that needs them (D-43), they stay on.
function(wsc_target_defaults target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "EXCEPTIONS" "" "")
  target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR})
  if(MSVC)
    # C4702 fires inside Abseil's containers at code generation, past
    # /external; C4189 fires on the COUNTER of Abseil's LOG_EVERY_N macros.
    # GCC and Clang still flag our unused variables. /utf-8: sources and
    # string literals are UTF-8, as with GCC and Clang (not code page 1252).
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /GR-
      /utf-8 /wd4702 /wd4189 $<IF:$<BOOL:${arg_EXCEPTIONS}>,/EHsc,/EHs-c->)
    target_compile_definitions(${target} PRIVATE
      $<$<NOT:$<BOOL:${arg_EXCEPTIONS}>>:_HAS_EXCEPTIONS=0> NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Werror -fno-rtti
      $<$<NOT:$<BOOL:${arg_EXCEPTIONS}>>:-fno-exceptions>)
    # Conversions that may lose data, which MSVC's /W4 flags too.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      target_compile_options(${target} PRIVATE
        -Wshorten-64-to-32 -Wimplicit-int-conversion
        -Wimplicit-int-float-conversion -Wfloat-conversion)
    endif()
    # Optimized GCC flags Abseil's InlinedVector as uninitialized when it is
    # moved (it copies its unused inline buffer on purpose), e.g. in
    # TransportDescriptor. GCC debug builds and all Clang builds (the
    # sanitizer and coverage jobs) keep both checks.
    target_compile_options(${target} PRIVATE
      $<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-Wno-uninitialized -Wno-maybe-uninitialized>)
  endif()
  if(WSC_SANITIZE)
    target_compile_options(${target} PRIVATE
      -fsanitize=${WSC_SANITIZE} -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=${WSC_SANITIZE})
  endif()
  if(WSC_FUZZ)
    # Coverage feedback for libFuzzer from the libraries a fuzzer calls, not
    # only from the fuzzer's own file.
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer-no-link)
  endif()
  if(WSC_COVERAGE)
    target_compile_options(${target} PRIVATE
      -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(${target} PRIVATE -fprofile-instr-generate)
  endif()
  if(WSC_CLANG_TIDY)
    set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY "clang-tidy")
  endif()
endfunction()

# wsc_add_test(<name> <libraries...>): builds <name>.cc as a GoogleTest binary.
function(wsc_add_test name)
  add_executable(${name} ${name}.cc)
  wsc_target_defaults(${name})
  target_link_libraries(${name} PRIVATE ${ARGN} GTest::gmock_main)
  gtest_discover_tests(${name})
endfunction()
