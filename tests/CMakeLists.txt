# Integration tests; unit tests sit next to the code.
wsc_add_test(golden_test wsc_codec)
target_compile_definitions(golden_test PRIVATE
  WSC_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden")

wsc_add_test(udp_sender_test wsc_outputs)
wsc_add_test(artnet_output_test wsc_output_artnet)
wsc_add_test(rdmnet_test wsc_output_rdm wsc_service wsc_rdmnet wsc_testing
  etc-rdm::rdmnet_broker)
wsc_add_test(rdm_output_test wsc_output_artnet wsc_output_rdm wsc_testing wsc_usb_dmx etc-rdm::rdm)
wsc_add_test(ws_server_test wsc_memory wsc_routing wsc_sessions wsc_testing
  LibDataChannel::LibDataChannel absl::strings absl::synchronization)
wsc_add_test(wsc_link_test wsc_memory wsc_output_wsc wsc_routing wsc_sessions
  wsc_testing LibDataChannel::LibDataChannel absl::strings absl::synchronization)
wsc_add_test(webrtc_test wsc_memory wsc_routing wsc_sessions wsc_testing
  LibDataChannel::LibDataChannel nlohmann_json::nlohmann_json absl::strings
  absl::synchronization)
target_compile_definitions(webrtc_test PRIVATE JSON_NOEXCEPTION)
find_package(httplib CONFIG REQUIRED)
wsc_add_test(osc_devices_test wsc_output_osc httplib::httplib absl::time)
target_compile_definitions(osc_devices_test PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
wsc_add_test(sacn_discovery_test wsc_output_sacn)
wsc_add_test(sacn_input_test wsc_translators wsc_output_sacn wsc_testing)
wsc_add_test(app_restart_test wsc_app wsc_asio wsc_codec_testing absl::cleanup
  LibDataChannel::LibDataChannel absl::strings absl::synchronization)

add_subdirectory(interop)
