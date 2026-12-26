# 내장 포트와 다른 점: 상류 1.4.370 이고, 미리 컴파일한 헤더를 끈다. clang-cl 23 은 PCH 안에서 본 예외 형식의 복사 생성자를 잃어 std::promise 가 만든 future_error 를
# 비트로 복사한다. 큐 스레드(vvl::Queue::Retire)가 promise 를 놓을 때 같은 글을 두 번 놓아 힙이 깨진다(0xC0000374).
set(VCPKG_LIBRARY_LINKAGE dynamic)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO KhronosGroup/Vulkan-ValidationLayers
    REF "vulkan-sdk-${VERSION}"
    SHA512 7dfecb7e92794e47472f908ea661fa931f7dbb8874f65c5a1b20b7da84925cc8207df1521d0d8b88821b646e0db826fba313880296b00b4f6ade0fb708ab7726
    HEAD_REF main
    PATCHES
        disable_vendored_phmap.diff
        disable-ltcg-on-x86.patch
)

file(REMOVE_RECURSE "${SOURCE_PATH}/layers/external/parallel_hashmap") # ensure that we use vcpkg's parallel-hashmap instead of upstream's vendored copy

vcpkg_find_acquire_program(PYTHON3)
get_filename_component(PYTHON3_DIR "${PYTHON3}" DIRECTORY)
vcpkg_add_to_path("${PYTHON3_DIR}")

vcpkg_cmake_configure(
  SOURCE_PATH "${SOURCE_PATH}"
  OPTIONS
    -DBUILD_TESTS:BOOL=OFF
    -DUPDATE_DEPS:BOOL=OFF
    -DCMAKE_DISABLE_PRECOMPILE_HEADERS:BOOL=ON
)
vcpkg_cmake_install()

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.txt")

set(VCPKG_POLICY_DLLS_WITHOUT_LIBS enabled)
set(VCPKG_POLICY_EMPTY_INCLUDE_FOLDER enabled)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/share")

set(layer_path "<vcpkg_installed>/bin")
if(NOT VCPKG_TARGET_IS_WINDOWS)
 set(layer_path "<vcpkg_installed>/share/vulkan/explicit_layer.d")
endif()
configure_file("${CMAKE_CURRENT_LIST_DIR}/usage" "${CURRENT_PACKAGES_DIR}/share/${PORT}/usage" @ONLY)
