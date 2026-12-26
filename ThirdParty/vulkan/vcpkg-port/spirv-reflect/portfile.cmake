# vcpkg 기준선의 spirv-reflect 포트(1.4.363.0)에서 판과 SHA512 만 바꿨다 — 검증 레이어(vulkan-validationlayers)가 끌어오므로 같은 폴더의 Vulkan SDK 포트와 판을 맞춘다.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO KhronosGroup/SPIRV-Reflect
    REF "vulkan-sdk-${VERSION}"
    SHA512 f1fc2fdd8ff1dcd39180ccd460339f55d4d57971635a242051e57f56a95403013333aa5decebafc6293ad85a06faf669b966792b040f888d32c4e75b710319f1
    HEAD_REF main
    PATCHES
        export-targets.patch
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DSPIRV_REFLECT_STATIC_LIB=ON
        -DSPIRV_REFLECT_EXAMPLES=OFF
        -DSPIRV_REFLECT_BUILD_TESTS=OFF
)

vcpkg_cmake_install()

vcpkg_cmake_config_fixup(PACKAGE_NAME unofficial-spirv-reflect)

vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/spirv-reflect/spirv_reflect.h" "./include/spirv/unified1/spirv.h" "spirv.h")
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/spirv_reflect.h" "./include/spirv/unified1/spirv.h" "spirv-reflect/spirv.h")

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/share")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")

vcpkg_copy_tools(TOOL_NAMES spirv-reflect-pp spirv-reflect AUTO_CLEAN)
