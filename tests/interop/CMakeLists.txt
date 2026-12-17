# Tests with real processes and a fixed port (E1.31): one at a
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
