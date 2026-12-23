# ==============================================================================
# @file cmake/Toolchain/LoadCompileFlags.cmake
# @brief Compiler/Platform/Architecture/BuildType/CppStandard/Instrumentation/UnityBuild INTERFACE 모듈 (명시적 순서)
# @note cmake/Toolchain/Vcpkg 는 루트 CMakeLists.txt 의 vcpkg 게이트가 include 한다
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/Log.cmake")

# ------------------------------------------------------------------------------
# 1) 플래그 모듈 순서 — 아키텍처 → 플랫폼 → 컴파일러 → BuildType → C++ 표준 → 계측(새니타이저 · 퍼징) → 유니티 빌드
# 해당하지 않는 모듈은 즉시 return
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/Architecture/DetectArchitecture.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Architecture/ARM64.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Architecture/X64.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Architecture/WASM32.cmake")

# 플랫폼은 Windows · Linux · Android · Web 넷이다(Android · Web 은 앞문만 있고 백엔드는 아직 없다). macOS 는 지원하지 않는다 — 플랫폼 매크로(SW_PLATFORM_*)를 정할 모듈이 없으므로 여기서 멈춘다.
if(APPLE)
	sw_log(Toolchain FATAL_ERROR "Platform: macOS is not a supported platform. The engine targets Windows, Linux, Android and Web.")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/Platform/Linux.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Platform/Windows.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Platform/Android.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Platform/Web.cmake")

# 컴파일러는 Clang 하나다(Windows 는 clang-cl, 그 밖은 clang — DetectToolchain.cmake 가 고른다). cl · GCC 플래그 모듈은 없으니 다른 컴파일러면 여기서 멈춘다.
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	sw_log(Toolchain FATAL_ERROR "Compiler: '${CMAKE_CXX_COMPILER_ID}' is not supported — the engine builds with Clang only (clang-cl on Windows)")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/Compiler/Clang.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/BuildType/Debug.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/BuildType/Release.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/CppStandard.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Instrumentation/Sanitizer.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Instrumentation/Fuzzing.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Build/UnityBuild.cmake")

unset(modules_root)
