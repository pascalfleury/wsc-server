# The public seam of USB DMX: hardware-neutral values and interfaces.
add_library(wsc_usb_dmx_api INTERFACE device_table.h dmx_ports.h usb_id.h)
target_link_libraries(wsc_usb_dmx_api INTERFACE absl::status absl::str_format)
