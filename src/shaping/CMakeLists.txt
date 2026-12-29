# Arbitration and rate shaping per output stream (docs/DATAPATH.org).
add_library(wsc_shaping
  command_queue.h param_streams.h policy.h range_locks.cc range_locks.h source_id.h stream_slot.h universe_buffer.cc
  universe_buffer.h universe_merge.cc universe_map.h universe_merge.h universe_stream.cc
  universe_stream.h universe_streams.h)
wsc_target_defaults(wsc_shaping)
target_link_libraries(wsc_shaping PUBLIC wsc_codec wsc_metrics wsc_value absl::btree absl::flat_hash_map absl::status absl::strings absl::synchronization absl::time)

wsc_add_test(universe_buffer_test wsc_shaping)
wsc_add_test(universe_merge_test wsc_shaping)
wsc_add_test(universe_stream_test wsc_shaping)
wsc_add_test(stream_slot_test wsc_shaping)
wsc_add_test(param_streams_test wsc_shaping)
wsc_add_test(command_queue_test wsc_shaping)
