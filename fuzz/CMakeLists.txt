# libFuzzer targets (Clang only), e.g.
#   build/<preset>/fuzz/decode_fuzzer <corpus> tests/golden
# Each one also runs as a test that replays its seeds once (-runs=0): keep the
# input of every crash fixed in its seed folder.

function(wsc_add_fuzzer name seeds)
  add_executable(${name} ${name}.cc)
  wsc_target_defaults(${name})
  target_compile_options(${name} PRIVATE -fsanitize=fuzzer)
  target_link_options(${name} PRIVATE -fsanitize=fuzzer)
  target_link_libraries(${name} PRIVATE ${ARGN})
  add_test(NAME ${name}_seeds COMMAND ${name} -runs=0 ${seeds})
endfunction()

wsc_add_fuzzer(decode_fuzzer ${PROJECT_SOURCE_DIR}/tests/golden wsc_codec)
wsc_add_fuzzer(e131_decode_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/e131_seeds
  wsc_e131)
wsc_add_fuzzer(enttec_pro_reader_fuzzer
  ${CMAKE_CURRENT_SOURCE_DIR}/enttec_pro_seeds wsc_usb_dmx_codec)
wsc_add_fuzzer(artnet_decode_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/artnet_seeds
  wsc_artnet)
wsc_add_fuzzer(config_api_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/config_api_seeds
  wsc_app wsc_config)
wsc_add_fuzzer(session_fuzzer ${PROJECT_SOURCE_DIR}/tests/golden
  wsc_sessions wsc_server_testing)
wsc_add_fuzzer(signalling_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/signalling_seeds
  wsc_sessions)
wsc_add_fuzzer(osc_decode_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/osc_seeds wsc_osc)
wsc_add_fuzzer(osc_query_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/osc_query_seeds
  wsc_output_osc)
wsc_add_fuzzer(midi_decode_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/midi_seeds
  wsc_midi)
wsc_add_fuzzer(rdm_decode_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/rdm_seeds wsc_rdm)
wsc_add_fuzzer(rdmnet_message_fuzzer ${CMAKE_CURRENT_SOURCE_DIR}/rdmnet_seeds
  etc-rdm::rdmnet_internal)
