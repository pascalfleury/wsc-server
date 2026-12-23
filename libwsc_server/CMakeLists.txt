# WSC server library: sessions and their transports on top of the codec
# (docs/CODEC.org, Sessions). Depends on libwsc, Abseil, Asio and
# libdatachannel, nothing else in this repository.

# Asio without exceptions; include it only through libwsc_server/asio.h.
add_library(wsc_asio INTERFACE asio.h)
target_link_libraries(wsc_asio INTERFACE asio::asio absl::any_invocable
  absl::log absl::time)
target_compile_definitions(wsc_asio INTERFACE
  ASIO_STANDALONE ASIO_NO_EXCEPTIONS ASIO_NO_TYPEID
  ASIO_DISABLE_STD_SOURCE_LOCATION ASIO_DISABLE_STD_EXPERIMENTAL_SOURCE_LOCATION)
if(WIN32)
  # Target Windows 10; Asio otherwise assumes Windows 7 and says so.
  target_compile_definitions(wsc_asio INTERFACE _WIN32_WINNT=0x0A00)
endif()

# Values that may change while the server runs.
add_library(wsc_value INTERFACE value.h)

add_library(wsc_utf8 INTERFACE utf8.h)

# The hooks between the sessions and the application (docs/CODEC.org,
# Sessions): no I/O, so the policy modules may implement them.
add_library(wsc_session_api INTERFACE clock.h frame.h packet_handler.h)
target_link_libraries(wsc_session_api INTERFACE wsc_codec
  absl::any_invocable absl::status absl::statusor absl::time)

# WSC sessions and their transports (docs/CODEC.org, Sessions).
add_library(wsc_sessions
  rtc_transports.cc rtc_transports.h session.cc session.h session_host.cc
  session_host.h signalling.cc signalling.h ws_client.cc ws_client.h
  ws_server.cc ws_server.h)
wsc_target_defaults(wsc_sessions)
target_compile_definitions(wsc_sessions PRIVATE JSON_NOEXCEPTION)
target_link_libraries(wsc_sessions PUBLIC
  wsc_asio wsc_codec wsc_session_api wsc_value absl::flat_hash_map
  absl::status absl::statusor absl::synchronization absl::time
  LibDataChannel::LibDataChannel
  PRIVATE wsc_utf8 nlohmann_json::nlohmann_json absl::algorithm_container absl::base
  absl::flat_hash_set absl::log
  absl::no_destructor absl::strings)

# Fakes for tests of the library and of the handlers built on it.
add_library(wsc_server_testing INTERFACE
  testing/fake_clock.h testing/fake_packet_handler.h testing/fake_reply_sink.h
  testing/heap_frame_source.h)
target_link_libraries(wsc_server_testing INTERFACE wsc_codec_testing
  wsc_session_api absl::statusor absl::time GTest::gtest)

wsc_add_test(clock_test wsc_session_api)
wsc_add_test(session_test wsc_sessions wsc_server_testing)
wsc_add_test(session_host_test wsc_sessions wsc_server_testing)
wsc_add_test(signalling_test wsc_sessions nlohmann_json::nlohmann_json)
target_compile_definitions(signalling_test PRIVATE JSON_NOEXCEPTION)

add_executable(fake_clock_test testing/fake_clock_test.cc)
wsc_target_defaults(fake_clock_test)
target_link_libraries(fake_clock_test PRIVATE wsc_server_testing
  GTest::gmock_main)
gtest_discover_tests(fake_clock_test)
