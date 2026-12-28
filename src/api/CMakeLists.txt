# The JSON API over HTTP (docs/CONFIG.org).
find_package(httplib CONFIG REQUIRED)

add_library(wsc_api api_server.cc api_server.h web_file.h)
wsc_target_defaults(wsc_api)
target_compile_definitions(wsc_api PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
target_link_libraries(wsc_api PUBLIC wsc_config absl::statusor
  PRIVATE wsc_platform httplib::httplib absl::log absl::status absl::strings
  absl::synchronization absl::time)

wsc_add_test(api_server_test wsc_api wsc_asio wsc_config httplib::httplib)
target_compile_definitions(api_server_test PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
