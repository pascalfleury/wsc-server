# The other servers on the network, chosen by what they reach
# (docs/DECISIONS.org D-46).
find_package(httplib CONFIG REQUIRED)
add_library(wsc_peers peer_directory.cc peer_directory.h reach.cc reach.h)
wsc_target_defaults(wsc_peers)
target_compile_definitions(wsc_peers PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
target_link_libraries(wsc_peers PUBLIC wsc_asio wsc_codec wsc_common wsc_config
  wsc_discovery wsc_metrics wsc_output_dmx512 wsc_output_wsc wsc_outputs wsc_routing wsc_shaping wsc_usb_dmx_api wsc_value
  nlohmann_json::nlohmann_json absl::flat_hash_map absl::inlined_vector
  absl::statusor absl::synchronization absl::time
  PRIVATE wsc_platform httplib::httplib absl::algorithm_container
  absl::flat_hash_set absl::log absl::status absl::strings)

wsc_add_test(reach_test wsc_peers)
wsc_add_test(peer_directory_test wsc_peers httplib::httplib)
target_compile_definitions(peer_directory_test PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
