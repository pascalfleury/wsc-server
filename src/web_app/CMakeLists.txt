# The web app that configures the server through the JSON API
# (docs/WEB_APP.org), as files inside the program: there is nothing to install
# or to find at run time. The app is a project of its own, flutter/, and this
# build only takes the folder that flutter/build_web.sh fills.
set(WSC_WEB_APP_DIR ${PROJECT_SOURCE_DIR}/build/web_app CACHE PATH
  "The folder with the built web app; without it the server has none")
file(GLOB_RECURSE files CONFIGURE_DEPENDS ${WSC_WEB_APP_DIR}/*)
if(NOT files)
  message(STATUS "No web app in ${WSC_WEB_APP_DIR}: run flutter/build_web.sh")
endif()
set(embedded ${CMAKE_CURRENT_BINARY_DIR}/web_app.cc)
add_custom_command(OUTPUT ${embedded}
  COMMAND ${CMAKE_COMMAND} -DOUT=${embedded} -DDIR=${WSC_WEB_APP_DIR}
    -P ${PROJECT_SOURCE_DIR}/cmake/EmbedWebFiles.cmake
  DEPENDS ${files} ${PROJECT_SOURCE_DIR}/cmake/EmbedWebFiles.cmake
  VERBATIM)
set_source_files_properties(${embedded} PROPERTIES SKIP_LINTING ON)
add_library(wsc_web_app ${embedded} web_app.h)
wsc_target_defaults(wsc_web_app)
target_link_libraries(wsc_web_app PUBLIC wsc_api)

wsc_add_test(web_app_test wsc_web_app)
