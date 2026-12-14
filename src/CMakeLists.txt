add_subdirectory(api)
add_subdirectory(artnet)
add_subdirectory(config)
add_subdirectory(core)
add_subdirectory(discovery)
add_subdirectory(e131)
add_subdirectory(translators)
add_subdirectory(memory)
add_subdirectory(metrics)
add_subdirectory(outputs)
add_subdirectory(platform)
add_subdirectory(routing)
add_subdirectory(shaping)
add_subdirectory(usb_dmx)

add_executable(wsc-server main.cc)
wsc_target_defaults(wsc-server)
target_link_libraries(wsc-server PRIVATE
  wsc_app wsc_config wsc_platform wsc_usb_dmx wsc_version
  absl::flags absl::flags_config absl::flags_parse absl::flags_reflection
  absl::flags_usage
  absl::log absl::log_globals absl::log_initialize absl::status
  absl::statusor absl::strings)
