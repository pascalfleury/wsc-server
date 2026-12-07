# libFuzzer targets (Clang only). Run: build/<preset>/fuzz/decode_fuzzer tests/golden
# and build/<preset>/fuzz/e131_decode_fuzzer <corpus> fuzz/e131_seeds
add_executable(decode_fuzzer decode_fuzzer.cc)
wsc_target_defaults(decode_fuzzer)
target_compile_options(decode_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_options(decode_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_libraries(decode_fuzzer PRIVATE wsc_codec)

add_executable(e131_decode_fuzzer e131_decode_fuzzer.cc)
wsc_target_defaults(e131_decode_fuzzer)
target_compile_options(e131_decode_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_options(e131_decode_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_libraries(e131_decode_fuzzer PRIVATE wsc_e131)
