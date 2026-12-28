# DNS-SD announcement and browsing through the OS's service (D-10): dns_sd.h
# on Linux (Avahi's compatibility library) and macOS, windns.h on Windows.
add_library(wsc_discovery mdns_announcer.cc mdns_announcer.h mdns_browser.cc
  mdns_browser.h)
if(WIN32)
  target_sources(wsc_discovery PRIVATE mdns_announcer_windows.cc
    mdns_browser_windows.cc windows_names.cc windows_names.h)
  target_link_libraries(wsc_discovery PRIVATE dnsapi)
else()
  target_sources(wsc_discovery PRIVATE dns_sd_operation.cc
    dns_sd_operation.h mdns_announcer_dns_sd.cc mdns_browser_dns_sd.cc)
  # macOS has dns_sd.h in the SDK and the functions in libSystem.
  find_path(WSC_DNS_SD_INCLUDE dns_sd.h PATH_SUFFIXES avahi-compat-libdns_sd
    REQUIRED)
  target_include_directories(wsc_discovery SYSTEM PUBLIC ${WSC_DNS_SD_INCLUDE})
  if(NOT APPLE)
    find_library(WSC_DNS_SD_LIBRARY dns_sd REQUIRED)
    find_library(WSC_AVAHI_COMMON_LIBRARY avahi-common REQUIRED)
    target_link_libraries(wsc_discovery PUBLIC ${WSC_DNS_SD_LIBRARY}
      ${WSC_AVAHI_COMMON_LIBRARY})
  endif()
endif()
wsc_target_defaults(wsc_discovery)
target_link_libraries(wsc_discovery PUBLIC wsc_asio wsc_value absl::any_invocable
  absl::btree absl::status absl::statusor
  PRIVATE wsc_platform wsc_utf8 absl::algorithm_container absl::log absl::strings
  absl::synchronization absl::time)

wsc_add_test(mdns_announcer_test wsc_discovery absl::synchronization)
wsc_add_test(mdns_browser_test wsc_discovery wsc_testing absl::synchronization absl::time)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  wsc_add_test(avahi_memory_test wsc_discovery)
endif()
