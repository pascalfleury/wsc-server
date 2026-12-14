# What a package installs, and the CPack settings for the package formats
# (D-41): deb and rpm on Linux, .pkg (productbuild) on macOS, MSI (WiX 4) on
# Windows. The metadata comes from cmake/Metadata.cmake (assets/). Build the
# packages with scripts/build.sh; they land in build/packages/.
include(GNUInstallDirs)

install(TARGETS wsc-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Relative: under /usr in the packages (/usr/lib/udev/rules.d).
  install(FILES packaging/udev/60-wsc-server-usb-dmx.rules
    DESTINATION lib/udev/rules.d)
endif()

set(CPACK_PACKAGE_NAME ${WSC_NAME})
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY ${WSC_SUMMARY})
set(CPACK_PACKAGE_DESCRIPTION ${WSC_DESCRIPTION})
set(CPACK_PACKAGE_HOMEPAGE_URL ${WSC_HOMEPAGE})
set(CPACK_PACKAGE_VENDOR ${WSC_AUTHOR})
set(CPACK_PACKAGE_INSTALL_DIRECTORY ${WSC_DISPLAY_NAME})
set(CPACK_PACKAGE_DIRECTORY ${PROJECT_SOURCE_DIR}/build/packages)
if(WSC_AUTHOR AND WSC_EMAIL)
  set(CPACK_PACKAGE_CONTACT "${WSC_AUTHOR} <${WSC_EMAIL}>")
else()
  # A deb needs a Maintainer: fill author and email in assets/metadata.json.
  set(CPACK_PACKAGE_CONTACT "${WSC_NAME} maintainers")
endif()
set(CPACK_STRIP_FILES ON)

# deb and rpm install under /usr, with dependencies found from the binary.
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION net)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS avahi-daemon)
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_GROUP "Applications/Networking")
if(WSC_LICENSE)
  set(CPACK_RPM_PACKAGE_LICENSE ${WSC_LICENSE})
endif()
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION /usr/lib/udev
  /usr/lib/udev/rules.d)

if(APPLE)
  set(CPACK_PACKAGING_INSTALL_PREFIX /usr/local)
  if(WSC_APP_ID)
    set(CPACK_PRODUCTBUILD_IDENTIFIER ${WSC_APP_ID})
  endif()
endif()

set(CPACK_WIX_VERSION 4)
set(CPACK_WIX_UPGRADE_GUID ${WSC_MSI_UPGRADE_CODE})

# The icon scaled by scripts/update_assets.sh: in Add/Remove Programs, and as
# the macOS installer's background. Linux: a service has no desktop entry.
if(WSC_ICON_DIR)
  set(CPACK_WIX_PRODUCT_ICON ${WSC_ICON_DIR}/wsc-server.ico)
  set(CPACK_PRODUCTBUILD_RESOURCES_DIR ${WSC_ICON_DIR})
  set(CPACK_PRODUCTBUILD_BACKGROUND wsc-server-256.png)
  set(CPACK_PRODUCTBUILD_BACKGROUND_ALIGNMENT bottomleft)
  set(CPACK_PRODUCTBUILD_BACKGROUND_SCALING none)
endif()

include(CPack)
