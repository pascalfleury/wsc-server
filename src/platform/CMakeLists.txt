# deadline_timer.h is owned here for the dependency check (D-32); link
# wsc_asio to use it.
add_library(wsc_platform
  deadline_timer.h foreground.cc foreground.h net_interfaces.cc net_interfaces.h
  paths.cc paths.h service.cc service.h)
if(WIN32)
  target_sources(wsc_platform PRIVATE service_windows.cc)
else()
  target_sources(wsc_platform PRIVATE service_posix.cc)
endif()
wsc_target_defaults(wsc_platform)
target_link_libraries(wsc_platform PUBLIC
  absl::function_ref absl::status absl::statusor
  PRIVATE wsc_asio absl::strings)

if(WIN32)
  target_link_libraries(wsc_platform PRIVATE advapi32 iphlpapi ws2_32)
endif()

wsc_add_test(net_interfaces_test wsc_platform)
wsc_add_test(paths_test wsc_platform)
wsc_add_test(service_test wsc_platform)
wsc_add_test(foreground_test wsc_platform absl::synchronization)
