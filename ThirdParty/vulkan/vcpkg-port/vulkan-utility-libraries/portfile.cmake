# 내장 포트와 다른 점: 모든 triplet 에서 정적이다. 검증 레이어(Bin/ThirdParty)가 이 라이브러리를 품어 DLL 하나로 선다. DLL 로 갈라지면 레이어 옆에 함께 두지 않은 실행에서
# 로더가 레이어를 열지 못한다(VK_ERROR_LAYER_NOT_PRESENT). 레이어만 new · delete 를 mimalloc 으로 바꾸므로 DLL 경계로 힙이 갈리지도 않는다.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO KhronosGroup/Vulkan-Utility-Libraries
    REF "vulkan-sdk-${VERSION}"
    SHA512 d8e00593b909f5fd619dff946565f74093720fb59e2c47de3c0a3ffeba5dec1fcdec560d6e16dddaa0ce6063ea5ca48d20fb0c2af98c1043efb31af3c6d619b5
    HEAD_REF main
)

vcpkg_cmake_configure(
  SOURCE_PATH "${SOURCE_PATH}"
  OPTIONS
    -DBUILD_TESTS:BOOL=OFF
)
vcpkg_cmake_install()

vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/VulkanUtilityLibraries PACKAGE_NAME VulkanUtilityLibraries)
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/share/VulkanUtilityLibraries/VulkanUtilityLibrariesConfig.cmake"
    [[${PACKAGE_PREFIX_DIR}/lib/cmake/VulkanUtilityLibraries/VulkanUtilityLibraries-targets.cmake]]
    [[${CMAKE_CURRENT_LIST_DIR}/VulkanUtilityLibraries-targets.cmake]]
)

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.md" "${SOURCE_PATH}/LICENSES/Apache-2.0.txt")

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
