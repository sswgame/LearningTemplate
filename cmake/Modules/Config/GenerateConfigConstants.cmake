# ==============================================================================
# @file cmake/Modules/Config/GenerateConfigConstants.cmake
# @brief configure 가 파이썬에게 시키는 일 전부 — 도구 경로(setup) · 생성기(ConfigVars · CookContract · ShippingHostDefaults …) · 모듈 해석을 한 프로세스로 돌리고,
#        상수를 CMake 변수로 읽고, 게임 프리셋 경로를 정하고, ConfigConstants.h 를 만든다. 최상위 CMakeLists 가 project() 전에 한 번 include 한다.
# ==============================================================================
# 상수만 필요하면 이 파일이 아니라 `LoadConfigConstants.cmake` 를 include 한다(그 파일 머리말 참고).
# C++ 헤더는 `<빌드>/Intermediate/Generated/sw/config/`, CMake 표와 입력 목록은 `<빌드>/Intermediate/Config/` 에 있다. C++ 쪽 이름은 그 폴더 기준 include(`sw/config/CookContract.gen.h` …)라 CMake 변수로 들지 않는다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/BuildFolders.cmake")

# ------------------------------------------------------------------------------
# 1) 파이썬은 구성마다 한 번 뜬다 — 명령마다 띄우면 시작 · import 만 0.1 초씩 들고, 생성기마다 띄우던 때는 configure 의 3 할 가까이가 그것이었다.
#    run-generators 가 같은 프로세스에서 차례로 돈다(Scripts/generators/run_generators.py). 규칙 · 출력은 각 단계 한 자리다.
#    - setup              : 도구 경로를 찾아 build/Environment/ToolchainConfig.json 과 ToolchainVars.cmake 를 쓴다(DetectToolchain.cmake 가 읽는다).
#    - CookContract.*     : Config/Build/CookContract.json(RHI 백엔드 · 쿡 접미사) → C++ X-macro 와 CMake(RHI 백엔드의 빌드 칸 — RHIBackends.cmake 가 읽는다). 빌드 타깃 열거형은 BuildTarget.gen.h 다.
#    - ProcessExitCodes.* : Config/Build/ProcessExitCodes.json(프로세스 종료 코드) → C++ 열거형 ProcessExitCode 와 CMake SW_EXIT_CODE_<이름>(CTest 건너뜀 코드).
#    - ShippingHostDefaults.h : 엔진 설정 + 게임 프리셋 → Shipping/Dev 폴백 호스트 기본값(프리셋이 없으면 건너뛴다 — 아래 3) 이 멈춘다).
#    - <구조체>.gen.h     : 입력 맵(Content 의 *.input.xml)의 액션 · 레이어 이름 → C++ 상수(UIActionName · CommonInputActions …, 에디터 코드 액션 목록). 이름의 원본은 맵 파일이다.
#    - resolve-modules    : 모듈 매니페스트를 이 구성(BuildOptions.cmake 2-2 의 플랫폼 · 구성 · 빌드 타깃)으로 해석해 ModuleResolution.cmake 와 모듈 표 헤더를 쓴다.
#    팩 레이아웃은 생성하지 않는다 — 원본은 손으로 쓴 C++ 헤더(Source/Engine/Data/Content/Pack/PackHeader.h)다.
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../Environment/PythonScript.cmake")

# setup 이 읽는 부트스트랩 허락(옵션 → 환경 변수).
if(SW_VCPKG_AUTO_BOOTSTRAP)
	set(ENV{SW_VCPKG_AUTO_BOOTSTRAP} "1")
endif()
if(SW_LLVM_AUTO_BOOTSTRAP)
	set(ENV{SW_LLVM_AUTO_BOOTSTRAP} "1")
endif()

set(list_module_argument --platform ${SW_PLATFORM_NAME} --configuration ${SW_CONFIGURATION_NAME} --target-type ${SW_TARGET_TYPE})
# 정적 모듈 구성(배포 · 웹 · Android 개발)은 RHI 백엔드 하나를 Engine 에 링크하고 그 백엔드만 켠다. 캐시 값(auto 나 쿠킹 표 이름)을 그대로 넘기고 해석이 푼다.
if(SW_STATIC_MODULES)
	set(static_rhi_backend "$CACHE{SW_SHIPPING_RHI_BACKEND}")
	if(static_rhi_backend STREQUAL "")
		set(static_rhi_backend "auto")
	endif()
	list(APPEND list_module_argument --static-rhi-backend ${static_rhi_backend})
	unset(static_rhi_backend)
endif()
# 활성 게임이 쓰지 않는 키트는 짓지 않는다. 모듈 표에도 두지 않으므로 런타임은 그 키트를 모른다.
if(NOT SW_BUILD_UNUSED_KITS)
	list(APPEND list_module_argument --prune-unused-kits)
endif()
sw_run_scripts_command(run-generators
	ARGS "${SW_GENERATED_DIR}/sw/config" "${SW_CONFIG_TABLE_DIR}" --resolve-modules ${list_module_argument}
)
unset(list_module_argument)
set(SW_CONFIGURE_FILES_GENERATED ON)
# 생성기가 읽은 파일(생성기 .py · 층 표 · 매니페스트 · 프리셋)을 생성기 스스로 적는다 — 손 목록은 생성기 코드와 새 입력을 빠뜨렸다.
# 목록이 없으면 생성기가 끝까지 돌지 않은 것이다 — 폴백 없이 멈춘다.
set(generator_deps "${SW_CONFIG_TABLE_DIR}/RunGenerators.deps")
if(NOT EXISTS "${generator_deps}")
	sw_log(Config FATAL_ERROR "RunGenerators: ${generator_deps} is missing - run-generators must write its input list")
endif()
file(STRINGS "${generator_deps}" list_configure_input)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list_configure_input})
# 모듈 해석이 읽은 파일(매니페스트 · 해석 코드)도 같다.
file(STRINGS "${SW_CONFIG_TABLE_DIR}/ModuleResolution.deps" list_configure_input)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list_configure_input})

# ------------------------------------------------------------------------------
# 2) project_constants.py 의 상수를 CMake 변수로(SW_DIR_* · SW_FILE_* …) · 쿠킹 표의 CMake 쪽 · 모듈 해석 결과
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/LoadConfigConstants.cmake")
include("${SW_CONFIG_TABLE_DIR}/CookContract.cmake")
include("${SW_CONFIG_TABLE_DIR}/ProcessExitCodes.cmake")
include("${SW_CONFIG_TABLE_DIR}/SourceLineMatches.cmake") # sw_filter_files_with_line 이 보는 표
include("${SW_CONFIG_TABLE_DIR}/SourceTreeIndex.cmake")   # sw_glob_source_tree 의 폴더 색인
# 전역 속성 `SW_MODULE_NAMES`, `SW_MODULE_<이름>_ACTIVE`(ON/OFF) · `_REASON` · `_TYPE` · `_DIR` · `_TARGETS` · `_DEPENDENCIES`, `SW_MODULE_LOAD_ORDER`, `SW_MODULE_ORDER_<종류>` 와
# 푼 `SW_SHIPPING_RHI_BACKEND`(정적 모듈 구성이 링크할 백엔드 — 동적 구성은 빈 글). 조회 함수는 cmake/Modules/Build/ModuleManifest.cmake 다.
# 파일 범위에서 include 한다 — 함수 안이면 `SW_SHIPPING_RHI_BACKEND` 가 그 함수에만 생긴다.
include("${SW_CONFIG_TABLE_DIR}/ModuleResolution.cmake")
get_property(list_module_name GLOBAL PROPERTY SW_MODULE_NAMES)
get_property(list_active_module GLOBAL PROPERTY SW_MODULE_LOAD_ORDER)
list(LENGTH list_module_name manifest_count)
list(LENGTH list_active_module active_count)
sw_log(Config STATUS "Modules: ${active_count} of ${manifest_count} modules active (${SW_PLATFORM_NAME} ${SW_CONFIGURATION_NAME} ${SW_TARGET_TYPE})")
unset(list_module_name)
unset(list_active_module)

# ------------------------------------------------------------------------------
# 3) 게임(`SW_GAME_NAME`, project_constants.py 의 GAME_NAME)의 프리셋(Config/Game/<게임>.json, 팩 루트)과 전용 서버 운영 설정(Config/Server/<게임>.json, ServerConfig)
#    서버 설정은 굽지 않고 Server 가 디스크에서 읽으며, 서버가 없는 게임은 파일이 없어도 된다.
#    게임은 Hub 하나다. 새 기능은 Hub 의 장소 · 미니게임으로 더하고 시나리오로 본다(docs/agents/Gameplay.md "게임 기능 · 미니게임").
#    다른 게임 폴더 · 게임 프리셋은 폴백 없이 구성을 세운다(언리얼 .uproject 하나에 게임 모드 · 맵을 더하는 자리). 게임을 고르는 캐시 옵션은 없다.
# ------------------------------------------------------------------------------
file(GLOB list_game_folder RELATIVE "${CMAKE_SOURCE_DIR}/Source/Game/Samples" "${CMAKE_SOURCE_DIR}/Source/Game/Samples/*")
foreach(game_folder IN LISTS list_game_folder)
	if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/Source/Game/Samples/${game_folder}" AND NOT game_folder STREQUAL SW_GAME_NAME)
		sw_log(Config FATAL_ERROR "Games: Source/Game/Samples/${game_folder} is a second game - the only game is ${SW_GAME_NAME}; add it as a Hub place or minigame (Source/Game/Samples/${SW_GAME_NAME}/<Name>, its content under Content/game/hub/resource/<format>/<name>/)")
	endif()
endforeach()
file(GLOB list_game_preset RELATIVE "${CMAKE_SOURCE_DIR}/${SW_DIR_RUNTIME_GAME_PRESET}" "${CMAKE_SOURCE_DIR}/${SW_DIR_RUNTIME_GAME_PRESET}/*.json")
foreach(game_preset IN LISTS list_game_preset)
	if(NOT game_preset STREQUAL "${SW_GAME_NAME}.json")
		sw_log(Config FATAL_ERROR "Games: ${SW_DIR_RUNTIME_GAME_PRESET}/${game_preset} is a second game preset - the only game is ${SW_GAME_NAME}; move its values into ${SW_DIR_RUNTIME_GAME_PRESET}/${SW_GAME_NAME}.json or the minigame's rules")
	endif()
endforeach()
set(SW_FILE_RUNTIME_GAME_CONFIG "${SW_DIR_RUNTIME_GAME_PRESET}/${SW_GAME_NAME}.json")
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_GAME_CONFIG}")
	sw_log(Config FATAL_ERROR
		"SW_GAME_NAME='${SW_GAME_NAME}' has no game preset ${SW_FILE_RUNTIME_GAME_CONFIG}\n"
		"  Add it next to the other presets in ${SW_DIR_RUNTIME_GAME_PRESET}/ (_packRoot)")
endif()
# 입력이 바뀌면 configure 를 다시 돌려 생성 파일을 새로 만든다 — 프리셋 · 엔진 설정이 빠지면 Shipping 이 옛 값을 굽는다.
# 플랫폼 덮어쓰기(Config/Platform/<플랫폼>/EngineConfig.json)는 폴더를 지켜본다 — 새 플랫폼 파일이 생겨도 다시 굽는다.
file(GLOB SW_PLATFORM_CONFIG_OVERRIDES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/${SW_DIR_RUNTIME_PLATFORM_CONFIG}/*/*.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	${SW_PLATFORM_CONFIG_OVERRIDES}
	"${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_GAME_CONFIG}"
	"${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_ENGINE_CONFIG}"
	"${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_RENDER_QUALITY}"
	"${CMAKE_SOURCE_DIR}/Config/Build/CookContract.json"
	"${CMAKE_SOURCE_DIR}/Config/Build/ProcessExitCodes.json"
	"${CMAKE_SOURCE_DIR}/Config/Environment/SearchPaths.defaults.json"
)

# setup 이 RenderDoc 을 받는 자리를 런타임(`RenderDocCapture`)도 본다. 원본은 setup 이 읽는 표 하나다.
file(READ "${CMAKE_SOURCE_DIR}/Config/Environment/SearchPaths.defaults.json" search_paths_json)
string(JSON SW_DIR_TOOLS_RENDERDOC GET "${search_paths_json}" renderdoc_tools_subdir)
unset(search_paths_json)

# ------------------------------------------------------------------------------
# 4) ConfigConstants.h — 위 변수로 C++ 경로 · 키 상수를 만든다(경로 조립은 템플릿 ConfigConstants.h.in 이 한다)
# ------------------------------------------------------------------------------
configure_file(
	"${CMAKE_CURRENT_LIST_DIR}/../../Templates/ConfigConstants.h.in"
	"${SW_GENERATED_DIR}/sw/config/ConfigConstants.h"
)
