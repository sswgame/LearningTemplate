# ==============================================================================
# @file ThirdParty/joltphysics/vcpkg-port/joltphysics/portfile.cmake
# @brief vcpkg 내장 joltphysics 포트(5.7.0)와 같고, `CROSS_PLATFORM_DETERMINISTIC=ON` · 웹의 `USE_WASM_SIMD=ON` 과 아래 패치만 다르다.
#        no-step-up-on-characters.patch 는 `CharacterVirtual` 의 턱 오르기가 다른 캐릭터를 턱으로 보지 않게 한다(언리얼 캡슐의 `CanCharacterStepUpOn = No`).
#        캡슐 옆구리 접촉은 늘 가파른 면이라 무리에서는 막힌 캐릭터마다 오르기 쓸기를 헛돌았다. 벽 · 계단이 함께 막으면 그쪽은 그대로 오른다.
#        내장 포트는 끄고 짓는다 — 그러면 Jolt 가 /fp:fast 로 지어져 Debug · Release 가 다른 시뮬레이션을 낸다(천 쇼케이스의 깃발이 구성마다 달랐다).
#        켜면 /fp:precise 에 FMA 를 쓰지 않아 구성 · 컴파일러가 달라도 같은 결과다(Jolt 문서의 결정적 시뮬레이션 · 락스텝 설정 — 넷 상태 해시도 이것에 기댄다).
#        트리플릿의 포트별 옵션(VCPKG_CMAKE_CONFIGURE_OPTIONS)으로도 되지만 트리플릿이 바뀌면 모든 포트를 다시 짓는다 — 그래서 오버레이로 둔다.
#        업스트림 포트가 옵션을 기능으로 내주거나 vcpkg 를 올릴 때 이 오버레이를 다시 본다.
# ==============================================================================
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO jrouwe/JoltPhysics
    REF "v${VERSION}"
    SHA512 bacc3bba8b91f63c5e18c2fb1eb9e56b3d301214cf465c30ceca8995aeb016a24e8fcfc9d3f52f6458e03727707b14438b40127acb348b22b3ebd780623ec5f2
    HEAD_REF master
    PATCHES
        no-step-up-on-characters.patch
)

string(COMPARE EQUAL "${VCPKG_CRT_LINKAGE}" "static" USE_STATIC_CRT)

vcpkg_check_features(OUT_FEATURE_OPTIONS FEATURE_OPTIONS
    FEATURES
        debugrenderer       DEBUG_RENDERER_IN_DEBUG_AND_RELEASE
        profiler            PROFILER_IN_DEBUG_AND_RELEASE
        rtti                CPP_RTTI_ENABLED
)

# 웹: 트리플렛의 -msimd128 만으로는 Jolt 가 SSE 갈래를 고르고도 그 내장 함수가 없어 컴파일되지 않는다. 이 옵션이 -msse4.2(Emscripten 이 WASM SIMD 로 옮긴다)를 Jolt 와 쓰는 쪽에 PUBLIC 으로 싣는다
# (Jolt.cmake, https://emscripten.org/docs/porting/simd.html).
set(WEB_OPTIONS "")
if(VCPKG_TARGET_IS_EMSCRIPTEN)
    set(WEB_OPTIONS -DUSE_WASM_SIMD=ON)
endif()

vcpkg_cmake_get_vars(cmake_vars_file)
include("${cmake_vars_file}")

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}/Build"
    OPTIONS
        -DTARGET_UNIT_TESTS=OFF
        -DTARGET_HELLO_WORLD=OFF
        -DTARGET_PERFORMANCE_TEST=OFF
        -DTARGET_SAMPLES=OFF
        -DTARGET_VIEWER=OFF
        -DCROSS_PLATFORM_DETERMINISTIC=ON
        -DINTERPROCEDURAL_OPTIMIZATION=OFF
        -DUSE_STATIC_MSVC_RUNTIME_LIBRARY=${USE_STATIC_CRT}
        -DENABLE_ALL_WARNINGS=OFF
        -DOVERRIDE_CXX_FLAGS=OFF
        -DJPH_USE_DX12=OFF
        -DJPH_USE_VK=OFF
        -DJPH_USE_MTL=OFF
        -DJPH_USE_CPU_COMPUTE=ON
        -DENABLE_OBJECT_STREAM=ON
        -DFLOATING_POINT_EXCEPTIONS_ENABLED=ON
        ${FEATURE_OPTIONS}
        ${WEB_OPTIONS}
    OPTIONS_RELEASE
        -DGENERATE_DEBUG_SYMBOLS=OFF
)

vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_fixup_pkgconfig()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
vcpkg_cmake_config_fixup(PACKAGE_NAME Jolt CONFIG_PATH "lib/cmake/Jolt")

set(direct_definitions JPH_USE_CPU_COMPUTE JPH_OBJECT_STREAM)
if(VCPKG_LIBRARY_LINKAGE STREQUAL "dynamic")
    list(APPEND direct_definitions JPH_SHARED_LIBRARY)
endif()
# Match the library compiler check in https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Jolt.cmake#L848-L851
if(VCPKG_DETECTED_CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    list(APPEND direct_definitions JPH_FLOATING_POINT_EXCEPTIONS_ENABLED)
endif()
if("debugrenderer" IN_LIST FEATURES)
    list(APPEND direct_definitions JPH_DEBUG_RENDERER)
endif()
if("profiler" IN_LIST FEATURES)
    list(APPEND direct_definitions JPH_PROFILE_ENABLED)
endif()

set(core_preamble "#pragma once\n")
foreach(definition IN LISTS direct_definitions)
    string(APPEND core_preamble "\n#ifndef ${definition}\n#define ${definition}\n#endif")
endforeach()
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/Jolt/Core/Core.h" "#pragma once" "${core_preamble}")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
