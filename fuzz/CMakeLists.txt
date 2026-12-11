# libFuzzer targets (Clang only). Run: build/<preset>/fuzz/decode_fuzzer tests/golden
# and build/<preset>/fuzz/e131_decode_fuzzer <corpus> fuzz/e131_seeds
# and build/<preset>/fuzz/enttec_pro_reader_fuzzer <corpus> fuzz/enttec_pro_seeds
# and build/<preset>/fuzz/artnet_decode_fuzzer <corpus> fuzz/artnet_seeds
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

add_executable(enttec_pro_reader_fuzzer enttec_pro_reader_fuzzer.cc)
wsc_target_defaults(enttec_pro_reader_fuzzer)
target_compile_options(enttec_pro_reader_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_options(enttec_pro_reader_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_libraries(enttec_pro_reader_fuzzer PRIVATE wsc_usb_dmx_codec)

add_executable(artnet_decode_fuzzer artnet_decode_fuzzer.cc)
wsc_target_defaults(artnet_decode_fuzzer)
target_compile_options(artnet_decode_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_options(artnet_decode_fuzzer PRIVATE -fsanitize=fuzzer)
target_link_libraries(artnet_decode_fuzzer PRIVATE wsc_artnet)
