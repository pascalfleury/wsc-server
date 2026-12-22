# The server's counters (docs/CONFIG.org, "Metrics").
add_library(wsc_metrics metrics.cc metrics.h)
wsc_target_defaults(wsc_metrics)
target_link_libraries(wsc_metrics PUBLIC wsc_value absl::synchronization)

wsc_add_test(metrics_test wsc_metrics)
