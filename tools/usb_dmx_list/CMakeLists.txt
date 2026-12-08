# usb_dmx_list: prints the USB DMX device table (docs/USB_DMX.org).
add_executable(usb_dmx_list main.cc)
wsc_target_defaults(usb_dmx_list)
target_link_libraries(usb_dmx_list PRIVATE
  wsc_usb_dmx wsc_usb_dmx_backend
  absl::flags absl::flags_parse absl::flags_usage absl::log_initialize
  absl::status absl::statusor absl::strings)
