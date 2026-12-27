# ==============================================================================
# @file CMakeLists.txt
# @brief SW Engine 최상위 루트 빌드 스크립트
# @note cmake/ 의 파일마다 역할은 그 파일 머리말에 있다. 읽는 순서는 아래 include 순서다.
# ==============================================================================

cmake_minimum_required(VERSION 3.24)

include("${CMAKE_CURRENT_LIST_DIR}/cmake/Modules/Config/Log.cmake")
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
# 이 변수는 CMake 3.31 부터 있다(하한은 3.24) — 옛 Windows CMake 에서 비면 vcpkg · 호스트 도구의 경로가 `.exe` 없이 어긋난다.
if(CMAKE_HOST_WIN32 AND NOT DEFINED CMAKE_HOST_EXECUTABLE_SUFFIX)
	set(CMAKE_HOST_EXECUTABLE_SUFFIX ".exe")
endif()
# 빌드 폴더의 배치를 먼저 정하고 옛 배치의 산출물을 지운다 — 아래 어느 파일도 쓰기 전이어야 한다(Windows 에서 `intermediate` 는 새 폴더와 같은 자리다).
include(cmake/Modules/Config/BuildFolders.cmake)
sw_remove_retired_build_entries("${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}")

# ------------------------------------------------------------------------------
# 1) project() 이전 — 옵션·상수·개발환경·vcpkg 연동
# (Ninja 링크 잡풀은 BuildOptions.cmake 5)에서 컴파일 풀과 함께 설정)
# ------------------------------------------------------------------------------
include(cmake/Modules/Config/BuildOptions.cmake)
include(cmake/Modules/Config/GenerateConfigConstants.cmake)
include(cmake/Modules/Environment/DetectToolchain.cmake)
# vcpkg 매니페스트 게이트 — 실제 툴체인은 그 안에서 CMAKE_TOOLCHAIN_FILE 로 확정한다(project() 전이어야 한다).
include(cmake/Toolchain/Vcpkg/Vcpkg.cmake)

project(
	${SW_WORKSPACE_NAME}
	VERSION ${SW_PROJECT_VERSION}
	LANGUAGES C CXX
)

# ------------------------------------------------------------------------------
# 2) project() 직후 — Windows 빌드 도구 사후 바인딩, vcpkg 스탬프
# ------------------------------------------------------------------------------
include(cmake/Modules/Environment/ToolchainBinaries.cmake)
include(cmake/Modules/Environment/WindowsToolPaths.cmake)
sw_bind_clang_cl_windows_tools()
sw_bind_pinned_archiver()
sw_write_vcpkg_manifest_stamp()

# ------------------------------------------------------------------------------
# 3) 컴파일 플래그 · 모듈 빌드 규칙 · 런타임 DLL 복사 · 리플렉션 코드젠 · 에셋/도구 타겟
# ------------------------------------------------------------------------------
# `cmake/Modules/Build` 는 하위 폴더 없이 평평하다(docs/agents/FolderLayout.md 3 절) — 하는 일의 묶음은 아래 include 차례가 보여 준다.
# 먼저 도는 것: include 되는 순간 값 · 타깃을 정하므로 차례가 의존이다(OutputLayout 이 출력 경로와 sw_global_options 를 정한다).
include(cmake/Modules/Build/NinjaBuildLogs.cmake) # 구성 끝의 ninja 재압축보다 앞 — 지다 만 것을 먼저 끝낸다
include(cmake/Modules/Config/DerivedOptions.cmake) # 대상 OS 에서 유도하는 옵션 — 아래 모든 파일이 푼 값을 본다
include(cmake/Modules/Build/SourceTree.cmake) # `Source/` 를 한 번 훑은 목록 — 소스 목록은 모두 여기서 거른다(Web.cmake 가 먼저 쓴다)
include(cmake/Toolchain/LoadCompileFlags.cmake)
include(cmake/Modules/Build/ContentLayout.cmake) # 콘텐츠 배치 표 — OutputLayout(설치) · 시나리오 등록이 쓴다
include(cmake/Modules/Build/OutputLayout.cmake)
include(cmake/Modules/Build/Lto.cmake) # 배포 LTO — 전역 IPO 변수라 타깃을 만들기 전이어야 한다
include(cmake/Modules/Build/ExcludedSources.cmake) # 이 구성이 짓지 않는 소스의 표
# 아래는 함수만 정의한다. 타깃 하나의 규칙(내보내기 매크로 · PCH · 실행 파일 · 배포 링크 검사)
include(cmake/Modules/Build/TargetCompileRules.cmake)
include(cmake/Modules/Build/ExecutableTargets.cmake)
include(cmake/Modules/Build/ShippingLinkCheck.cmake)
# 모듈(매니페스트 조회 · 등록 · 라이브러리 뼈대 · 종류마다 만들기 · RHI 백엔드)
include(cmake/Modules/Build/ModuleManifest.cmake)
include(cmake/Modules/Build/ModuleRegistry.cmake)
include(cmake/Modules/Build/EngineABIDigest.cmake)
include(cmake/Modules/Build/ModuleLibrary.cmake)
include(cmake/Modules/Build/ModuleKinds.cmake)
include(cmake/Modules/Build/RHIBackends.cmake)
# 리플렉션 코드젠
include(cmake/Modules/Build/ReflectionCodeGen.cmake)
# 서드파티 붙이기 · 실행 파일 옆 런타임 파일
include(cmake/Modules/Build/ThirdPartyLibs.cmake)
include(cmake/Modules/Build/RuntimeDependencies.cmake)
include(cmake/Modules/Build/ClangdDatabase.cmake) # 편집기(clangd)의 컴파일 DB

# 모든 엔진 타겟이 공유하는 include 루트 (Source/, Intermediate/Generated/)
add_library(sw_third_party_includes INTERFACE)
add_library(sw_public_source_includes INTERFACE)
target_include_directories(sw_public_source_includes INTERFACE
	"${CMAKE_CURRENT_SOURCE_DIR}/Source"
	"${SW_GENERATED_DIR}"
)
# 테스트 틀 헤더는 `Test/` 기준 경로(`Framework/TestRunner.h`)로 쓴다. 배포 구성은 이 뿌리를 include 경로에도 두지 않는다.
if(NOT SW_SHIPPING_BUILD)
	target_include_directories(sw_public_source_includes INTERFACE "${SW_TEST_ROOT}")
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty")
	add_subdirectory(ThirdParty)
endif()

# 교차 빌드는 호스트 빌드의 도구(ReflectionParser · 쿠킹하는 App)를, 배포 빌드는 호스트 개발 빌드의 쿠커를 쓴다 — 쿠킹 타깃(CookTargets)이 호스트 폴더(SW_HOST_BUILD_DIR)를 읽기 전에 정한다.
# 예전에는 이 줄이 아래(Source/Core 뒤)에 있어 첫 구성에서 CookAssets 가 빈 경로(`cmake --build ""`)로 섰다 — 캐시가 생긴 두 번째 구성부터만 맞았다.
if(CMAKE_CROSSCOMPILING OR SW_SHIPPING_BUILD)
	include(cmake/Modules/Build/HostTools.cmake)
endif()
include(cmake/Modules/Build/CookTargets.cmake)

# ------------------------------------------------------------------------------
# 4) 서브디렉터리 빌드 및 의존성 구성
# ------------------------------------------------------------------------------
# 모듈 해석(켜진 모듈 · 적재 순서 — GenerateConfigConstants.cmake 가 project() 앞에 받았다)대로 `Bin` 의 낡은 산출물(꺼진 모듈 · 옛 배치)을 지운다.
# 정적 구성도 지운다 — 배포 구성의 `Bin` 최상위에도 옛 배치의 서드파티 DLL 이 남아 `Bin/ThirdParty` 보다 먼저 찾힌다(응용 프로그램 폴더가 사용자 폴더보다 앞).
get_property(list_active_module GLOBAL PROPERTY SW_MODULE_LOAD_ORDER)
sw_remove_stale_binary_outputs("${list_active_module}")
unset(list_active_module)

# 순서: Core → ReflectionParser(Core 를 링크한다) → Foundation → Engine(파서가 있어야 리플렉션 단계가 선다) → Dev → Editor → ModuleManager → App · Server → Game(Framework · Samples · 에디터 확장).
add_subdirectory(Source/Core)
if(NOT CMAKE_CROSSCOMPILING)
	add_subdirectory(Source/Programs/ReflectionParser) # 교차 빌드는 위에서 호스트 빌드의 파서를 가져왔다(HostTools.cmake)
endif()
add_subdirectory(Source/Foundation) # Engine.dll 에 드는 OBJECT 묶음(파서는 링크하지 않는다)
add_subdirectory(Source/Engine)
add_subdirectory(Source/Dev) # 개발 전용 모듈(EngineDev · DevTools · GameFrameworkDev). 키트 · 게임 모듈이 EngineDev 를 링크하므로 Game 보다 앞이다
add_subdirectory(Source/Editor)
add_subdirectory(Source/Host/ModuleManager)
add_subdirectory(Source/Host/App)
add_subdirectory(Source/Host/Server)

add_subdirectory(Source/Game)

# 온라인 부하 테스트 봇 — 개발 도구. 클라이언트 · 서버 키트가 함께 있는 개발 구성(Game 타깃)에서만 짓는다(배포물 · Client · Server 타깃에 없다).
if(NOT SW_SHIPPING_BUILD AND SW_TARGET_TYPE STREQUAL "Game")
	add_subdirectory(Source/Programs/OnlineLoadBot)
endif()

# CTest 항목(Test/Integration/ — 단위 테스트 실행 · 시나리오 체인 · 넷 · 퍼즈 · 팩 · 셰이더 · 도구). 배포 구성은 짓지 않는다. 시나리오(Content/<도메인>/dev/automation/)는 App 이 돌린다.
if(NOT SW_SHIPPING_BUILD)
	enable_testing()
	add_subdirectory(Test/Integration)
endif()

# 여기까지 오면 동적 모듈이 전부 만들어졌다 — 레지스트리에 빠진 것이 없는지 먼저 확인한다.
# (빠지면 App 이 그 DLL 보다 먼저 빌드될 수 있고, 증상은 "가끔 실패" 로만 나타난다.)
sw_require_dynamic_module_registry()
# 동적 모듈을 모두 링크한 뒤에만 다시 쓰는 스탬프 — 바깥 빌드의 핫 리로드 신호(`ModuleHotReloadManager`).
sw_add_module_build_stamp()
# 리플렉션 단계가 모두 선 뒤 — 콘텐츠가 쓰는 타입의 모듈을 그 도메인이 가지는지 빌드 단계로 본다(대상마다 파서가 쓴 타입 목록을 읽는다).
sw_add_content_module_check()
sw_add_asset_reference_field_list()

# App · Server 타겟의 RHI 플러그인, 게임 모듈(SWGame), 에셋 쿠킹 빌드 순서 및 링크 의존성 자동 구성(없는 타깃은 건너뛴다)
sw_configure_app_dependencies(App)
sw_configure_app_dependencies(Server)

# 모든 타깃을 훑어 이 구성이 짓지 않을 소스(플랫폼 폴더 · 개발 전용 · 반대쪽 대상 전용 · 위 목록)를 든 타깃이 있으면 구성을 세운다.
sw_require_built_sources()
# 배포 구성이면 실행 파일의 링크 폐쇄에 Dev · Editor 종류 타깃(DevFolders.json)이 있는지 본다 — 있으면 구성을 세운다.
sw_require_shipping_link_closure()

# 모든 타깃이 선 뒤 — `Source/` 아래 폴더를 include 경로로 준 타깃이 있으면 구성을 세운다(접두 없는 include 가 린트 `layers` 의 경계를 비껴가는 길).
sw_require_source_include_roots()

# 뿌리(`Source/` · 개발 구성의 `Test/` · 시나리오 폴더) 아래를 sw_glob_source_tree 밖에서 빌드마다 훑는 글롭이 있으면 빌드가 멈춘다(생성된 VerifyGlobs.cmake 를 본다).
sw_add_configure_glob_check()

# 편집기(clangd)의 컴파일 DB 를 이 구성과 맞춘다 — 전체 빌드에서만 돈다.
sw_add_clangd_database()
