# The web app that configures the server through the JSON API
# (docs/WEB_APP.org). Its files go into the program, so that there is nothing
# to install or to find at run time.
set(files
  files/app.mjs
  files/index.html
  files/server.mjs
  files/style.css)
list(TRANSFORM files PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/ OUTPUT_VARIABLE paths)
set(embedded ${CMAKE_CURRENT_BINARY_DIR}/web_app.cc)
add_custom_command(OUTPUT ${embedded}
  COMMAND ${CMAKE_COMMAND} -DOUT=${embedded} "-DFILES=${paths}"
    -P ${PROJECT_SOURCE_DIR}/cmake/EmbedWebFiles.cmake
  DEPENDS ${paths} ${PROJECT_SOURCE_DIR}/cmake/EmbedWebFiles.cmake
  VERBATIM)
set_source_files_properties(${embedded} PROPERTIES SKIP_LINTING ON)
add_library(wsc_web_app ${embedded} web_app.h)
wsc_target_defaults(wsc_web_app)
target_link_libraries(wsc_web_app PUBLIC wsc_api)

wsc_add_test(web_app_test wsc_web_app)

# The app's own code, where there is Node.js to run it.
find_program(WSC_NODE node)
if(WSC_NODE)
  add_test(NAME web_app_js_test
    COMMAND ${WSC_NODE} --test ${CMAKE_CURRENT_SOURCE_DIR}/server_test.mjs)
endif()
