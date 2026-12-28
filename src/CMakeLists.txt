add_subdirectory(api)
add_subdirectory(app)
add_subdirectory(artnet)
add_subdirectory(common)
add_subdirectory(config)
add_subdirectory(core)
add_subdirectory(discovery)
add_subdirectory(e131)
add_subdirectory(feedback)
add_subdirectory(translators)
add_subdirectory(memory)
add_subdirectory(metrics)
add_subdirectory(midi)
add_subdirectory(midi_ports)
add_subdirectory(osc)
add_subdirectory(peers)
add_subdirectory(outputs)
add_subdirectory(platform)
add_subdirectory(rdm)
add_subdirectory(rdmnet)
add_subdirectory(service)
add_subdirectory(routing)
add_subdirectory(shaping)
add_subdirectory(usb_dmx)
add_subdirectory(web_app)

add_executable(wsc-server main.cc)
if(WIN32 AND WSC_ICON_DIR)
  # The executable's icon in Explorer and the service list.
  cmake_path(SET icon NORMALIZE "${WSC_ICON_DIR}/wsc-server.ico")
  file(CONFIGURE OUTPUT wsc-server.rc CONTENT "1 ICON \"${icon}\"\n")
  target_sources(wsc-server PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/wsc-server.rc)
endif()
wsc_target_defaults(wsc-server)
target_link_libraries(wsc-server PRIVATE
  wsc_app wsc_config wsc_platform wsc_service wsc_usb_dmx wsc_version
  wsc_web_app
  absl::flags absl::flags_config absl::flags_parse absl::flags_reflection
  absl::flags_usage
  absl::log absl::log_globals absl::log_initialize absl::status
  absl::statusor absl::strings)
