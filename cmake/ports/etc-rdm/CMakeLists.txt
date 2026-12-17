cmake_minimum_required(VERSION 3.25)
project(etc-rdm LANGUAGES C CXX)

if(WIN32)
  set(os windows)
elseif(APPLE)
  set(os macos)
else()
  set(os linux)
endif()
find_package(Threads REQUIRED)

if(FUZZ_COVERAGE)
  # Coverage feedback for our fuzzer (libFuzzer, Clang only).
  add_compile_options(-fsanitize=fuzzer-no-link)
endif()

# EtcPal: what ETC's libraries need of the platform.
file(GLOB etcpal_sources CONFIGURE_DEPENDS
  ${ETCPAL_PATH}/src/etcpal/*.c ${ETCPAL_PATH}/src/etcpal/thirdparty/*.c
  ${ETCPAL_PATH}/src/os/${os}/etcpal/*.c)
if(os STREQUAL "linux")
  # It would need libuuid, only to make new IDs.
  list(FILTER etcpal_sources EXCLUDE REGEX "/os_uuid\\.c$")
  list(APPEND etcpal_sources no_uuid.c)
endif()
add_library(etcpal STATIC ${etcpal_sources})
target_include_directories(etcpal
  PUBLIC $<INSTALL_INTERFACE:include>
         $<BUILD_INTERFACE:${ETCPAL_PATH}/include>
         $<BUILD_INTERFACE:${ETCPAL_PATH}/include/os/${os}>
  PRIVATE ${ETCPAL_PATH}/src)
target_link_libraries(etcpal PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(etcpal PUBLIC iphlpapi rpcrt4 winmm ws2_32)
endif()

add_library(rdm STATIC
  src/rdm/controller.c src/rdm/message.c src/rdm/responder.c src/rdm/uid.c)
target_include_directories(rdm PUBLIC
  $<INSTALL_INTERFACE:include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_include_directories(rdm PRIVATE src)
target_link_libraries(rdm PUBLIC etcpal)

file(GLOB rdmnet_sources CONFIGURE_DEPENDS
  ${RDMNET_PATH}/src/rdmnet/*.c ${RDMNET_PATH}/src/rdmnet/core/*.c
  ${RDMNET_PATH}/src/rdmnet/disc/*.c)
add_library(rdmnet STATIC ${rdmnet_sources} no_discovery/no_discovery.c)
target_include_directories(rdmnet
  PUBLIC $<BUILD_INTERFACE:${RDMNET_PATH}/include>
  PRIVATE ${RDMNET_PATH}/src no_discovery)
target_link_libraries(rdmnet PUBLIC rdm)

# A Broker, for tests.
file(GLOB broker_sources CONFIGURE_DEPENDS
  ${RDMNET_PATH}/src/rdmnet/broker/*.cpp
  ${RDMNET_PATH}/src/rdmnet/broker/${os}/*.cpp)
add_library(rdmnet_broker STATIC ${broker_sources})
target_include_directories(rdmnet_broker
  PRIVATE ${RDMNET_PATH}/src ${RDMNET_PATH}/src/rdmnet/broker no_discovery)
target_link_libraries(rdmnet_broker PUBLIC rdmnet)

set_target_properties(etcpal rdm rdmnet rdmnet_broker PROPERTIES
  C_STANDARD 99 CXX_STANDARD 17)

# The internal headers of RDMnet, for our fuzzer.
add_library(rdmnet_internal INTERFACE)
target_include_directories(rdmnet_internal INTERFACE
  $<INSTALL_INTERFACE:include/etc-rdm-internal>)
target_link_libraries(rdmnet_internal INTERFACE rdmnet)
install(DIRECTORY ${RDMNET_PATH}/src/rdmnet no_discovery/
  DESTINATION include/etc-rdm-internal FILES_MATCHING PATTERN "*.h"
  PATTERN "broker" EXCLUDE PATTERN "avahi" EXCLUDE PATTERN "bonjour" EXCLUDE
  PATTERN "lightweight" EXCLUDE)

install(TARGETS etcpal rdm rdmnet rdmnet_broker rdmnet_internal EXPORT etc-rdm-targets)
install(EXPORT etc-rdm-targets NAMESPACE etc-rdm:: DESTINATION share/etc-rdm)
install(FILES etc-rdm-config.cmake DESTINATION share/etc-rdm)
install(DIRECTORY include/rdm ${RDMNET_PATH}/include/rdmnet
  ${ETCPAL_PATH}/include/etcpal ${ETCPAL_PATH}/include/os/${os}/etcpal
  DESTINATION include FILES_MATCHING PATTERN "*.h")
