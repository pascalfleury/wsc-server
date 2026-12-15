# wsc_third_party_licenses(<output file>): writes the licenses of the
# libraries built into the server, from what vcpkg installed, so a new
# dependency is included without a change here. Libraries with the same
# license text share one entry. The versions and URLs say where to get the
# source, which the MPL-2.0 asks for.
function(wsc_third_party_licenses output)
  set(share ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share)
  file(GLOB ports RELATIVE ${share} ${share}/*/vcpkg.spdx.json)
  list(SORT ports)
  set(texts "")
  foreach(port IN LISTS ports)
    get_filename_component(port ${port} DIRECTORY)
    file(READ ${share}/${port}/vcpkg.spdx.json spdx)
    string(JSON homepage ERROR_VARIABLE no_homepage
      GET "${spdx}" packages 0 homepage)
    # Not in the server: vcpkg's build helpers (no homepage) and the tests'
    # library.
    if(no_homepage OR port MATCHES "^(gtest|boost-cmake)$")
      continue()
    endif()
    if(NOT EXISTS ${share}/${port}/copyright)
      message(FATAL_ERROR "${port}: vcpkg installed no license text")
    endif()
    string(JSON version GET "${spdx}" packages 0 versionInfo)
    string(REGEX REPLACE "#.*" "" version "${version}")  # vcpkg's revision
    string(JSON license GET "${spdx}" packages 0 licenseConcluded)
    file(READ ${share}/${port}/copyright text)
    string(SHA256 id "${text}")
    list(APPEND texts ${id})
    set(text_${id} "${text}")
    string(APPEND names_${id} "${port} ${version} (${license}), ${homepage}\n")
  endforeach()
  if(NOT texts)
    message(FATAL_ERROR "no third-party licenses in ${share}")
  endif()
  list(REMOVE_DUPLICATES texts)

  string(REPEAT "=" 78 rule)
  set(out "WSC Server includes the libraries below, each under its own license.\n")
  foreach(id IN LISTS texts)
    string(APPEND out "\n${rule}\n${names_${id}}${rule}\n\n${text_${id}}\n")
  endforeach()
  file(CONFIGURE OUTPUT ${output} CONTENT "@out@" @ONLY)
endfunction()
