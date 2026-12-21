# Helpers that several engine and control packages share: the value errors of
# the cfg (D-35), JSON text, address patterns, hosts and IP addresses.
add_library(wsc_common address_pattern.cc address_pattern.h config_error.cc
  config_error.h host_port.cc host_port.h json_text.cc json_text.h)
wsc_target_defaults(wsc_common)
target_compile_definitions(wsc_common PUBLIC JSON_NOEXCEPTION)
target_link_libraries(wsc_common PUBLIC wsc_codec nlohmann_json::nlohmann_json
  absl::inlined_vector absl::status absl::statusor
  PRIVATE wsc_platform absl::algorithm_container absl::cord absl::strings)

wsc_add_test(address_pattern_test wsc_common)
wsc_add_test(config_error_test wsc_common)
wsc_add_test(host_port_test wsc_common)
wsc_add_test(json_text_test wsc_common)
