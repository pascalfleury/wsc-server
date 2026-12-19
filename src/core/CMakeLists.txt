# Low-level value types and services with no I/O module dependencies.
add_library(wsc_core
  atomic_file.cc atomic_file.h identity.cc identity.h uuid.cc uuid.h)
wsc_target_defaults(wsc_core)
target_link_libraries(wsc_core PUBLIC
  absl::random_bit_gen_ref absl::random_random absl::status absl::statusor
  absl::strings absl::time
  PRIVATE absl::algorithm_container absl::check cppitertools::cppitertools
  OpenSSL::Crypto)

# The version, regenerated at each build so that it names the commit.
add_custom_target(wsc_version_source
  BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/version.cc
  COMMAND ${CMAKE_COMMAND} -DVERSION=${PROJECT_VERSION}
    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
    -DOUT=${CMAKE_CURRENT_BINARY_DIR}/version.cc
    -P ${PROJECT_SOURCE_DIR}/cmake/WriteVersion.cmake
  VERBATIM)
add_library(wsc_version ${CMAKE_CURRENT_BINARY_DIR}/version.cc version.h)
wsc_target_defaults(wsc_version)
add_dependencies(wsc_version wsc_version_source)

wsc_add_test(atomic_file_test wsc_core)
wsc_add_test(uuid_test wsc_core)
wsc_add_test(identity_test wsc_core)
