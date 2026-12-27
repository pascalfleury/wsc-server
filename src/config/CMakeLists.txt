# The cfg tree: layers, validation, persistence (docs/CONFIG.org).
add_library(wsc_config
  config_store.cc config_store.h json_pointer.cc json_pointer.h live_tree.cc
  live_tree.h merge_patch.cc merge_patch.h param.h schema_check.cc schema_check.h)
wsc_target_defaults(wsc_config)
target_link_libraries(wsc_config PUBLIC wsc_common wsc_value
  nlohmann_json::nlohmann_json absl::status absl::statusor
  absl::synchronization
  PRIVATE wsc_core absl::algorithm_container absl::cord absl::log
  absl::random_random absl::strings)

wsc_add_test(config_store_test wsc_config)
wsc_add_test(json_pointer_test wsc_config)
wsc_add_test(live_tree_test wsc_config)
wsc_add_test(merge_patch_test wsc_config)
wsc_add_test(schema_check_test wsc_config)
