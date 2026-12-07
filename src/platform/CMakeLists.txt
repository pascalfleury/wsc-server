# Asio without exceptions; include it only through src/platform/asio.h.
add_library(wsc_asio INTERFACE)
target_link_libraries(wsc_asio INTERFACE asio::asio absl::any_invocable
  absl::log absl::time)
target_compile_definitions(wsc_asio INTERFACE
  ASIO_STANDALONE ASIO_NO_EXCEPTIONS ASIO_NO_TYPEID
  ASIO_DISABLE_STD_SOURCE_LOCATION ASIO_DISABLE_STD_EXPERIMENTAL_SOURCE_LOCATION)
if(WIN32)
  # Target Windows 10; Asio otherwise assumes Windows 7 and says so.
  target_compile_definitions(wsc_asio INTERFACE _WIN32_WINNT=0x0A00)
endif()

# asio.h and deadline_timer.h are owned here for the dependency check (D-32);
# link wsc_asio to use them.
add_library(wsc_platform
  asio.h deadline_timer.h foreground.cc foreground.h paths.cc paths.h)
wsc_target_defaults(wsc_platform)
target_link_libraries(wsc_platform PUBLIC
  absl::function_ref absl::status absl::statusor
  PRIVATE wsc_asio absl::strings)

wsc_add_test(paths_test wsc_platform)
wsc_add_test(foreground_test wsc_platform absl::synchronization)
