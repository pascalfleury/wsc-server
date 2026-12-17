# Not in vcpkg. ETC's own CMake files download CPM and EtcPal while
# configuring, and install no CMake package, so CMakeLists.txt here replaces
# them. It builds the message and UID code, and of EtcPal only the byte
# packing: nothing that depends on the platform.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO ETCLabs/RDM
    REF "v${VERSION}"
    SHA512 5a7d27bcf6c82aa6f8656d211e90530de37b36531664bbdf4116f19a7d5587806db862224dfbf1755acd132ec790f8ea42c25c883f7882c3cc706a1a776a2c19
    HEAD_REF main
)
vcpkg_from_github(
    OUT_SOURCE_PATH ETCPAL_PATH
    REPO ETCLabs/EtcPal
    REF v1.0.0.33
    SHA512 65a5695195e15bf04857b9ca57f23b3ab17db4caef85a84c8efe28e1f8de163fdc8b9825a62c727f067c6b342beefdd5699c54c687ffb8f8b275cf7f20a4e46b
    HEAD_REF main
)
file(COPY_FILE "${CURRENT_PORT_DIR}/CMakeLists.txt" "${SOURCE_PATH}/CMakeLists.txt")

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS "-DETCPAL_PATH=${ETCPAL_PATH}"
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
