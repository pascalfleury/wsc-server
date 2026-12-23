# Tests with real processes and fixed ports (E1.31, the JS gateway): one at a
# time.
find_package(Python3 REQUIRED COMPONENTS Interpreter)

function(wsc_add_interop_test name)
  add_test(NAME ${name} COMMAND Python3::Interpreter
    ${CMAKE_CURRENT_SOURCE_DIR}/${name}.py ${ARGN})
  set_tests_properties(${name} PROPERTIES
    RESOURCE_LOCK interop_ports TIMEOUT 300
    ENVIRONMENT PYTHONDONTWRITEBYTECODE=1)
endfunction()

wsc_add_interop_test(chain_test
  $<TARGET_FILE:wsc-server> $<TARGET_FILE:wsc-send>)

wsc_add_interop_test(load_test
  $<TARGET_FILE:wsc-server> $<TARGET_FILE:wsc-load>)
set_tests_properties(load_test PROPERTIES RUN_SERIAL TRUE)  # measures time

add_executable(js_gateway_test js_gateway_test.cc)
wsc_target_defaults(js_gateway_test)
target_link_libraries(js_gateway_test PRIVATE
  wsc_artnet wsc_asio wsc_codec_testing wsc_common LibDataChannel::LibDataChannel
  nlohmann_json::nlohmann_json absl::flags absl::flags_parse
  absl::flat_hash_map absl::strings absl::synchronization absl::time
  GTest::gmock)
target_compile_definitions(js_gateway_test PRIVATE JSON_NOEXCEPTION)

set(WSC_UPSTREAM_JS ${PROJECT_SOURCE_DIR}/build/upstream-js CACHE PATH
  "Upstream's JS client and gateway, from tests/interop/js/fetch_upstream.sh")
if(EXISTS ${WSC_UPSTREAM_JS}/node_modules/@asls/wsc-sdk)
  wsc_add_interop_test(js_interop_test
    $<TARGET_FILE:wsc-server> $<TARGET_FILE:js_gateway_test>
    ${WSC_UPSTREAM_JS})
else()
  message(STATUS "js_interop_test is off: no JS code in ${WSC_UPSTREAM_JS}")
endif()
