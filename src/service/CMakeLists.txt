# Running the server in the foreground or as an OS service (docs/PLATFORM.org).
add_library(wsc_service foreground.cc foreground.h log_file.cc log_file.h
  service.h)
if(WIN32)
  target_sources(wsc_service PRIVATE service_windows.cc)
  target_link_libraries(wsc_service PRIVATE advapi32)
else()
  target_sources(wsc_service PRIVATE service_posix.cc)
endif()
wsc_target_defaults(wsc_service)
target_link_libraries(wsc_service PUBLIC
  absl::function_ref absl::log_entry absl::log_sink absl::status absl::statusor
  absl::synchronization
  PRIVATE wsc_asio wsc_platform absl::log absl::log_sink_registry
  absl::strings)

wsc_add_test(foreground_test wsc_service absl::synchronization)
wsc_add_test(log_file_test wsc_service absl::log)
