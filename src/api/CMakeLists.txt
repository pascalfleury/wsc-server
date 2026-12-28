# The JSON API over HTTP (docs/CONFIG.org).
find_package(httplib CONFIG REQUIRED)

# The translations of the schemas' texts, put into the program.
file(GLOB texts CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/texts/*.json)
set(embedded_texts ${CMAKE_CURRENT_BINARY_DIR}/texts.cc)
add_custom_command(OUTPUT ${embedded_texts}
  COMMAND ${CMAKE_COMMAND} -DOUT=${embedded_texts}
    -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/texts
    -P ${PROJECT_SOURCE_DIR}/cmake/EmbedTexts.cmake
  DEPENDS ${texts} ${PROJECT_SOURCE_DIR}/cmake/EmbedTexts.cmake
  VERBATIM)
set_source_files_properties(${embedded_texts} PROPERTIES SKIP_LINTING ON)

add_library(wsc_api api_server.cc api_server.h schema_texts.cc schema_texts.h
  ${embedded_texts} web_file.h)
wsc_target_defaults(wsc_api)
target_compile_definitions(wsc_api PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
target_link_libraries(wsc_api PUBLIC wsc_config absl::statusor
  PRIVATE wsc_platform httplib::httplib absl::log absl::status absl::strings
  absl::synchronization absl::time)

wsc_add_test(api_server_test wsc_api wsc_asio wsc_config httplib::httplib)
wsc_add_test(schema_texts_test wsc_api)
target_compile_definitions(api_server_test PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
