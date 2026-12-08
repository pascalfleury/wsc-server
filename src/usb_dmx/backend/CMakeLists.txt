# The OS backend of USB DMX (D-33): device discovery and serial ports. CMake
# adds only the current OS's directory, so no file needs an #ifdef. Only the
# composition roots link this target.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_library(wsc_usb_dmx_backend backend.h
    posix/fd_io.cc posix/fd_io.h
    linux/backend.cc
    linux/sysfs_scanner.cc linux/sysfs_scanner.h
    linux/termios2_serial_port.cc linux/termios2_serial_port.h)
  set(backend_tests linux/sysfs_scanner_test linux/termios2_serial_port_test)
  set(backend_test_libs util)  # openpty
elseif(APPLE)
  add_library(wsc_usb_dmx_backend backend.h
    posix/fd_io.cc posix/fd_io.h
    macos/backend.cc
    macos/iokit_scanner.cc macos/iokit_scanner.h
    macos/posix_serial_port.cc macos/posix_serial_port.h)
  target_link_libraries(wsc_usb_dmx_backend PRIVATE
    "-framework CoreFoundation" "-framework IOKit")
elseif(WIN32)
  add_library(wsc_usb_dmx_backend backend.h
    windows/backend.cc
    windows/setupapi_scanner.cc windows/setupapi_scanner.h
    windows/win32_serial_port.cc windows/win32_serial_port.h)
  target_link_libraries(wsc_usb_dmx_backend PRIVATE setupapi cfgmgr32
    advapi32 winmm)
  set(backend_tests windows/setupapi_scanner_test)
endif()
wsc_target_defaults(wsc_usb_dmx_backend)
target_link_libraries(wsc_usb_dmx_backend PUBLIC wsc_usb_dmx_hal
  PRIVATE absl::status absl::statusor absl::str_format absl::strings
  absl::time)

foreach(test ${backend_tests})
  get_filename_component(name ${test} NAME)
  add_executable(${name} ${test}.cc)
  wsc_target_defaults(${name})
  target_link_libraries(${name} PRIVATE wsc_usb_dmx_backend ${backend_test_libs}
    absl::strings absl::time GTest::gmock_main)
  gtest_discover_tests(${name})
endforeach()
