# deadline_timer.h is owned here for the dependency check (D-32); link
# wsc_asio to use it.
add_library(wsc_platform
  call_or_stop.h deadline_timer.h fine_timers.cc fine_timers.h ip_address.cc ip_address.h
  listen_socket.cc listen_socket.h net_interfaces.cc net_interfaces.h paths.cc
  paths.h)
wsc_target_defaults(wsc_platform)
target_link_libraries(wsc_platform PUBLIC
  absl::function_ref absl::status absl::statusor
  PRIVATE wsc_asio absl::strings)

if(WIN32)
  target_link_libraries(wsc_platform PRIVATE advapi32 iphlpapi winmm ws2_32)
endif()

wsc_add_test(ip_address_test wsc_platform)
wsc_add_test(net_interfaces_test wsc_platform)
wsc_add_test(paths_test wsc_platform)
