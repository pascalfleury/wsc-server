# Arbitration and rate shaping per output stream (docs/DATAPATH.org).
add_library(wsc_shaping
  event_queue.h param_streams.h policy.h source_id.h stream_slot.h universe_buffer.cc
  universe_buffer.h universe_merge.cc universe_merge.h universe_stream.cc
  universe_stream.h)
wsc_target_defaults(wsc_shaping)
target_link_libraries(wsc_shaping PUBLIC wsc_codec wsc_metrics absl::btree absl::flat_hash_map absl::status absl::time
  PRIVATE absl::strings)

wsc_add_test(universe_buffer_test wsc_shaping)
wsc_add_test(universe_merge_test wsc_shaping)
wsc_add_test(universe_stream_test wsc_shaping)
wsc_add_test(stream_slot_test wsc_shaping)
wsc_add_test(event_queue_test wsc_shaping)
