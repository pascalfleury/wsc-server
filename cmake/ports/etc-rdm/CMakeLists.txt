cmake_minimum_required(VERSION 3.25)
project(etc-rdm LANGUAGES C)

add_library(rdm STATIC
  src/rdm/message.c
  src/rdm/uid.c
  ${ETCPAL_PATH}/src/etcpal/pack.c)
target_compile_features(rdm PRIVATE c_std_99)
target_include_directories(rdm
  PUBLIC $<INSTALL_INTERFACE:include>
  PRIVATE include ${ETCPAL_PATH}/include ${ETCPAL_PATH}/src)

install(TARGETS rdm EXPORT etc-rdm-config)
install(EXPORT etc-rdm-config NAMESPACE etc-rdm:: DESTINATION share/etc-rdm)
install(FILES include/rdm/defs.h include/rdm/message.h include/rdm/uid.h
  DESTINATION include/rdm)
install(FILES ${ETCPAL_PATH}/include/etcpal/error.h DESTINATION include/etcpal)
