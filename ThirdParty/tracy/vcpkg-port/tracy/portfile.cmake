# ==============================================================================
# @file ThirdParty/tracy/vcpkg-port/tracy/portfile.cmake
# @brief vcpkg 내장 tracy 포트에서 클라이언트 라이브러리만 남기고 상류 0.15.1 을 짓는다. 내장 포트와 다른 것은 아래다.
#        1) `TRACY_NO_BROADCAST=ON` — 클라이언트 라이브러리의 컴파일 정의라 쓰는 쪽에서 줄 수 없다.
#        2) C++17 로 짓는다(트리플릿의 clang-cl 기본은 C++14).
#        3) 도구 기능(cli-tools · gui-tools)과 그 전용 패치를 두지 않는다 — 뷰어는 Tracy 릴리스에서 받는다(EditorTracyLauncher).
#        vcpkg 내장 포트가 0.15.1 이상이 되고 1) 을 옵션으로 내주면 이 오버레이를 지운다.
# ==============================================================================

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO wolfpld/tracy
    REF "v${VERSION}"
    SHA512 ec1991aa6689219e10f6390dddd648f62fcd5b55a28ee398fa0723af2af1169a01fd71fcd2e34f9d74e073c0b7cccc932509ac801062a10e287d0a248f7d71fd
    HEAD_REF master
    PATCHES
        fix-debug-install-dirs.patch # vcpkg splits debug/release prefixes; upstream nests non-Release output in a $<CONFIG> subdir (microsoft/vcpkg#52343)
        build-tools.patch
)

vcpkg_check_features(OUT_FEATURE_OPTIONS FEATURE_OPTIONS
    FEATURES
        on-demand TRACY_ON_DEMAND
        fibers	  TRACY_FIBERS
        verbose   TRACY_VERBOSE
    INVERTED_FEATURES
        crash-handler TRACY_NO_CRASH_HANDLER
)

vcpkg_cmake_configure(
    SOURCE_PATH ${SOURCE_PATH}
    OPTIONS
        -DTRACY_ENABLE=ON # upstream default changed to OFF in 0.14.0
        -DLEGACY=ON
        -DCMAKE_FIND_PACKAGE_TARGETS_GLOBAL=ON
        -DCMAKE_DISABLE_FIND_PACKAGE_Git=ON # embeds a git hash in the binaries; see build-tools.patch
        -DCMAKE_CXX_STANDARD=17
        -DCMAKE_CXX_STANDARD_REQUIRED=ON
        -DTRACY_NO_BROADCAST=ON # UDP 탐색 소켓(0.0.0.0)이 Windows 방화벽 허용 창을 띄운다. 뷰어는 주소를 직접 넣어 연결한다.
        ${FEATURE_OPTIONS}
    MAYBE_UNUSED_VARIABLES
        LEGACY
        CMAKE_DISABLE_FIND_PACKAGE_Git
)
vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_cmake_config_fixup(PACKAGE_NAME Tracy CONFIG_PATH "lib/cmake/Tracy")

set(extra_copyright
    "${SOURCE_PATH}/public/client/tracy_concurrentqueue.h"
    "${SOURCE_PATH}/public/client/tracy_SPSCQueue.h"
    "${SOURCE_PATH}/public/common/tracy_lz4.hpp"
)
if(NOT VCPKG_TARGET_IS_WINDOWS)
    list(APPEND extra_copyright "${SOURCE_PATH}/public/libbacktrace/LICENSE")
endif()
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE" ${extra_copyright})
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
