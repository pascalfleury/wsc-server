# The hardware abstraction layer: interfaces only, no OS types (D-33).
add_library(wsc_usb_dmx_hal INTERFACE
  device_scanner.h serial_port.h usb_device_info.h)
target_link_libraries(wsc_usb_dmx_hal INTERFACE
  wsc_usb_dmx_api absl::status absl::statusor absl::time)
