# USB DMX interfaces (docs/USB_DMX.org). One target per directory (D-33):
# api/ and hal/ are interfaces, backend/ is the only OS code, and the logic
# here never links the backend.
add_subdirectory(api)
add_subdirectory(backend)
add_subdirectory(codec)
add_subdirectory(hal)

add_library(wsc_usb_dmx
  catalog.cc catalog.h device_key.cc device_key.h device_monitor.cc
  device_monitor.h port_driver.cc port_driver.h probe.cc probe.h scan_diff.cc
  scan_diff.h usb_dmx_config.cc usb_dmx_config.h usb_dmx_service.cc usb_dmx_service.h
  usb_ids.h widget.cc widget.h widget_rdm.cc widget_rdm.h)
wsc_target_defaults(wsc_usb_dmx)
target_link_libraries(wsc_usb_dmx PUBLIC
  wsc_usb_dmx_api wsc_usb_dmx_codec wsc_usb_dmx_hal wsc_asio wsc_rdm absl::any_invocable absl::flat_hash_map absl::status
  absl::statusor absl::synchronization absl::time
  PRIVATE absl::log absl::strings)

wsc_add_test(catalog_test wsc_usb_dmx)
wsc_add_test(device_key_test wsc_usb_dmx)
wsc_add_test(device_monitor_test wsc_usb_dmx)
wsc_add_test(port_driver_test wsc_usb_dmx wsc_testing)
wsc_add_test(probe_test wsc_usb_dmx wsc_testing)
wsc_add_test(scan_diff_test wsc_usb_dmx)
wsc_add_test(usb_dmx_config_test wsc_usb_dmx)
wsc_add_test(usb_dmx_service_test wsc_usb_dmx wsc_testing etc-rdm::rdm)
wsc_add_test(widget_rdm_test wsc_usb_dmx wsc_testing etc-rdm::rdm)
wsc_add_test(widget_test wsc_usb_dmx)
