# Not in vcpkg. ETC's own CMake files download CPM and each other while
# configuring, and install no CMake package, so CMakeLists.txt here replaces
# them. It builds their libraries RDM and RDMnet, and EtcPal, which both use,
# with two of EtcPal's and RDMnet's source files replaced by ours (no_uuid.c,
# no_discovery/): these would need more system libraries for what the server
# does not use.
#
# The patch makes RDMnet safe against lengths that lie, which come from the
# network; fuzz/rdmnet_message_fuzzer.cc found them.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO ETCLabs/RDM
    REF "v${VERSION}"
    SHA512 5678696b5385dd24563bce8d21286ff76fcad9fa41c5c9756ab62b106498efc6ef0da9f5b05399ced8e1eb5aeb65aab9cf497363adcce6d621585c9752223244
    HEAD_REF main
)
vcpkg_from_github(
    OUT_SOURCE_PATH ETCPAL_PATH
    REPO ETCLabs/EtcPal
    REF v1.0.0.33
    SHA512 65a5695195e15bf04857b9ca57f23b3ab17db4caef85a84c8efe28e1f8de163fdc8b9825a62c727f067c6b342beefdd5699c54c687ffb8f8b275cf7f20a4e46b
    HEAD_REF main
)
vcpkg_from_github(
    OUT_SOURCE_PATH RDMNET_PATH
    REPO ETCLabs/RDMnet
    REF v1.0.0.11
    SHA512 d1a35b0b01c60715f246b2fa69a3e17cba22734f3e728ebd307110ea8bd07335e6403d64da9105b9b9f3e45f87aad3a53a3d08560a8920140154d2f7cb0f55c5
    HEAD_REF main
    PATCHES rdmnet-untrusted-messages.patch
)
file(COPY "${CURRENT_PORT_DIR}/CMakeLists.txt"
    "${CURRENT_PORT_DIR}/etc-rdm-config.cmake"
    "${CURRENT_PORT_DIR}/no_uuid.c"
    "${CURRENT_PORT_DIR}/no_discovery"
    DESTINATION "${SOURCE_PATH}")

set(coverage OFF)
if(TARGET_TRIPLET MATCHES "-asan$")
    set(coverage ON)
endif()
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        "-DETCPAL_PATH=${ETCPAL_PATH}"
        "-DRDMNET_PATH=${RDMNET_PATH}"
        "-DFUZZ_COVERAGE=${coverage}"
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

vcpkg_install_copyright(FILE_LIST
    "${SOURCE_PATH}/LICENSE"
    "${ETCPAL_PATH}/ThirdPartySoftware.txt"
)
