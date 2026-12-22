# What a package installs, and the CPack settings for the package formats
# (D-41): deb and rpm on Linux, .pkg (productbuild) on macOS, MSI (WiX 4) on
# Windows. The metadata comes from cmake/Metadata.cmake (assets/). Build the
# packages with scripts/build.sh; they land in build/packages/.
include(GNUInstallDirs)

# Each package installs the server as a service but leaves it off: the user
# starts it (PLATFORM.org "Service"). The service definitions and install
# scripts are in packaging/.
set(pkg ${PROJECT_SOURCE_DIR}/packaging)
include(cmake/ThirdPartyLicenses.cmake)
wsc_third_party_licenses(${PROJECT_BINARY_DIR}/THIRD_PARTY_LICENSES)
set(licenses LICENSE packaging/copyright
  ${PROJECT_BINARY_DIR}/THIRD_PARTY_LICENSES)
if(APPLE)
  # Prefix /: the plist goes to /Library/LaunchDaemons. Two components, each
  # a choice in the installer: the server, and "Start at boot", unchecked.
  # The installer runs them in name order: server, then startup.
  set(CPACK_PACKAGING_INSTALL_PREFIX /)
  install(TARGETS wsc-server RUNTIME DESTINATION usr/local/bin
    COMPONENT server)
  install(FILES packaging/macos/org.dramacontrol.wsc-server.plist
    DESTINATION Library/LaunchDaemons COMPONENT server)
  install(FILES ${licenses}
    DESTINATION usr/local/share/doc/wsc-server COMPONENT server)
  # startup has no files, but its package needs a root directory.
  install(CODE "file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/Library/LaunchDaemons\")"
    COMPONENT startup)
  set(CPACK_PREFLIGHT_SERVER_SCRIPT ${pkg}/macos/preinstall)
  set(CPACK_POSTFLIGHT_SERVER_SCRIPT ${pkg}/macos/postinstall)
  set(CPACK_POSTFLIGHT_STARTUP_SCRIPT ${pkg}/macos/startup-postinstall)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # deb and rpm install under /usr.
  set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
  install(TARGETS wsc-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES packaging/linux/wsc-server.service
    DESTINATION lib/systemd/system)
  install(FILES packaging/linux/sysusers.conf
    DESTINATION lib/sysusers.d RENAME wsc-server.conf)
  install(FILES packaging/udev/60-wsc-server-usb-dmx.rules
    DESTINATION lib/udev/rules.d)
  install(FILES ${licenses}
    DESTINATION share/doc/wsc-server)
else()
  install(TARGETS wsc-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${licenses} DESTINATION .)
  # The service, its state folder, and the dialog with the "Start the
  # server" checkbox.
  set(CPACK_WIX_PATCH_FILE ${pkg}/windows/service.xml)
  set(CPACK_WIX_EXTRA_SOURCES ${pkg}/windows/ui.wxs ${pkg}/windows/state.wxs)
  set(CPACK_WIX_UI_REF WscServerUI)
  # For util:ServiceConfig in service.xml.
  set(CPACK_WIX_EXTENSIONS WixToolset.Util.wixext)
  set(CPACK_WIX_CUSTOM_XMLNS util=http://wixtoolset.org/schemas/v4/wxs/util)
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
# The MSI's and the .pkg's license page; WiX takes only .txt and .rtf.
configure_file(LICENSE ${PROJECT_BINARY_DIR}/LICENSE.txt COPYONLY)
set(CPACK_RESOURCE_FILE_LICENSE ${PROJECT_BINARY_DIR}/LICENSE.txt)

# deb and rpm: dependencies found from the binary; one set of install
# scripts for both.
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION net)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
# libasound: loaded when the server starts, so not found from the binary.
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS
  "avahi-daemon, libasound2t64 | libasound2")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA ${pkg}/linux/postinst
  ${pkg}/linux/prerm ${pkg}/linux/postrm)
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_GROUP "Applications/Networking")
set(CPACK_RPM_PACKAGE_REQUIRES "libasound.so.2()(64bit)")
if(WSC_LICENSE)
  set(CPACK_RPM_PACKAGE_LICENSE ${WSC_LICENSE})
endif()
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION /usr/lib/udev
  /usr/lib/udev/rules.d /usr/lib/systemd /usr/lib/systemd/system
  /usr/lib/sysusers.d)
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE ${pkg}/linux/postinst)
set(CPACK_RPM_PRE_UNINSTALL_SCRIPT_FILE ${pkg}/linux/prerm)
set(CPACK_RPM_POST_UNINSTALL_SCRIPT_FILE ${pkg}/linux/postrm)

if(APPLE)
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

if(APPLE)
  cpack_add_component(server DISPLAY_NAME "WSC Server" REQUIRED
    DESCRIPTION "The server and its LaunchDaemon, installed but off.")
  cpack_add_component(startup DISPLAY_NAME "Start at boot" DISABLED
    DESCRIPTION "Starts the server now and whenever the Mac starts.")
endif()
