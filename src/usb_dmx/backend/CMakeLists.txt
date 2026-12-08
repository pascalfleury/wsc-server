# The OS backend of USB DMX (D-33): device discovery and serial ports. CMake
# adds only the current OS's directory, so no file needs an #ifdef. Only the
# composition roots link this target.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  return()  # the macOS and Windows backends follow
endif()
add_library(wsc_usb_dmx_backend backend.h
  posix/fd_io.cc posix/fd_io.h
  linux/backend.cc
  linux/sysfs_scanner.cc linux/sysfs_scanner.h
  linux/termios2_serial_port.cc linux/termios2_serial_port.h)
wsc_target_defaults(wsc_usb_dmx_backend)
target_link_libraries(wsc_usb_dmx_backend PUBLIC wsc_usb_dmx_hal
  PRIVATE absl::status absl::statusor absl::strings absl::time)

foreach(test linux/sysfs_scanner_test linux/termios2_serial_port_test)
  get_filename_component(name ${test} NAME)
  add_executable(${name} ${test}.cc)
  wsc_target_defaults(${name})
  target_link_libraries(${name} PRIVATE wsc_usb_dmx_backend util
    absl::strings absl::time GTest::gmock_main)
  gtest_discover_tests(${name})
endforeach()
