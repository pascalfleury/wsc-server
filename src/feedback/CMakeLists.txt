# The return path to the sessions (docs/DATAPATH.org, Feedback).
add_library(wsc_feedback feedback.h feedback_router.cc feedback_router.h
  feedback_session.h)
wsc_target_defaults(wsc_feedback)
target_link_libraries(wsc_feedback PUBLIC wsc_asio wsc_config wsc_metrics
  wsc_outputs wsc_platform wsc_session_api wsc_shaping absl::btree
  absl::status absl::time
  PRIVATE absl::strings)

wsc_add_test(feedback_router_test wsc_feedback wsc_testing)
