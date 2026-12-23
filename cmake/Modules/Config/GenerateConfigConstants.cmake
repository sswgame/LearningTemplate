# ==============================================================================
# @file cmake/Modules/Config/GenerateConfigConstants.cmake
# @brief configure 생성 파일 — 생성기 넷을 한 프로세스로 돌리고(ConfigVars · CookContract · ShippingHostDefaults),
#        상수를 CMake 변수로 읽고, 게임 프리셋 경로를 정하고, ConfigConstants.h 를 만든다. 최상위 CMakeLists 가 project() 전에 한 번 include 한다.
# ==============================================================================
# 상수만 필요하면 이 파일이 아니라 `LoadConfigConstants.cmake` 를 include 한다(그 파일 머리말 참고).
# C++ 헤더는 `<빌드>/generated/sw/config/`, CMake 표와 입력 목록은 `<빌드>/intermediate/config/` 에 있다. C++ 쪽 이름은 그 폴더 기준 include(`sw/config/CookContract.gen.h` …)라 CMake 변수로 들지 않는다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

# ------------------------------------------------------------------------------
# 1) configure 생성기 넷을 한 프로세스로 — 생성기마다 파이썬을 띄우면 configure 의 3 할 가까이가 파이썬 시작 · import 였다.
#    규칙 · 출력은 각 생성기 한 자리(run_generators.py 는 차례로 부를 뿐). ToolchainVars 는 Environment 뒤라 DetectToolchain 이 따로 부른다.
#    - CookContract.*     : Config/Engine/CookContract.json(RHI 백엔드 · 쿡 접미사) → C++ X-macro 와 CMake(RHI 백엔드의 빌드 칸 — RHIBackends.cmake 가 읽는다).
#    - ProcessExitCodes.* : Config/Engine/ProcessExitCodes.json(프로세스 종료 코드) → C++ 열거형 ProcessExitCode 와 CMake SW_EXIT_CODE_<이름>(CTest 건너뜀 코드).
#    - ShippingHostDefaults.h : 엔진 설정 + 게임 프리셋 → Shipping/Dev 폴백 호스트 기본값(프리셋이 없으면 건너뛴다 — 아래 3) 이 멈춘다).
#    팩 레이아웃은 생성하지 않는다 — 원본은 손으로 쓴 C++ 헤더(Source/Engine/Data/Content/Pack/PackHeader.h)다(StructureSimplification PK1).
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../Environment/PythonScript.cmake")
sw_run_scripts_command(run-generators
	ARGS "${CMAKE_BINARY_DIR}/generated/sw/config" "${CMAKE_BINARY_DIR}/intermediate/config"
	REQUIRED
)
set(SW_CONFIGURE_FILES_GENERATED ON)
# 생성기가 읽은 파일(생성기 .py · 층 표 · 매니페스트 · 프리셋)을 생성기 스스로 적는다 — 손 목록은 생성기 코드와 새 입력을 빠뜨렸다.
# 목록이 없으면 생성기가 끝까지 돌지 않은 것이다 — 폴백 없이 멈춘다.
set(generator_deps "${CMAKE_BINARY_DIR}/intermediate/config/RunGenerators.deps")
if(NOT EXISTS "${generator_deps}")
	sw_log(Config FATAL_ERROR "RunGenerators: ${generator_deps} is missing - run-generators must write its input list")
endif()
file(STRINGS "${generator_deps}" list_configure_input)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list_configure_input})

# ------------------------------------------------------------------------------
# 2) project_constants.py 의 상수를 CMake 변수로(SW_DIR_* · SW_FILE_* …) · 쿠킹 표의 CMake 쪽
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/LoadConfigConstants.cmake")
include("${CMAKE_BINARY_DIR}/intermediate/config/CookContract.cmake")
include("${CMAKE_BINARY_DIR}/intermediate/config/ProcessExitCodes.cmake")
include("${CMAKE_BINARY_DIR}/intermediate/config/SourceLineMatches.cmake") # sw_file_has_line 이 보는 표
include("${CMAKE_BINARY_DIR}/intermediate/config/SourceTreeIndex.cmake")   # sw_glob_source_tree 의 폴더 색인

# ------------------------------------------------------------------------------
# 3) 게임(`SW_GAME_NAME`, project_constants.py 의 GAME_NAME)의 프리셋(Config/Game/<게임>.json, 팩 루트)과 전용 서버 운영 설정(Config/Server/<게임>.json, ServerConfig)
#    서버 설정은 굽지 않고 Server 가 디스크에서 읽으며, 서버가 없는 게임은 파일이 없어도 된다.
#    게임은 Hub 하나다. 새 기능은 Hub 의 장소 · 미니게임으로 더하고 시나리오로 본다(docs/agents/Gameplay.md "게임 기능 · 미니게임").
#    다른 게임 폴더 · 게임 프리셋은 폴백 없이 구성을 세운다(언리얼 .uproject 하나에 게임 모드 · 맵을 더하는 자리). 게임을 고르는 캐시 옵션은 없다.
# ------------------------------------------------------------------------------
file(GLOB list_game_folder RELATIVE "${CMAKE_SOURCE_DIR}/Source/Game/Samples" "${CMAKE_SOURCE_DIR}/Source/Game/Samples/*")
foreach(game_folder IN LISTS list_game_folder)
	if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/Source/Game/Samples/${game_folder}" AND NOT game_folder STREQUAL SW_GAME_NAME)
		sw_log(Config FATAL_ERROR "Games: Source/Game/Samples/${game_folder} is a second game - the only game is ${SW_GAME_NAME}; add it as a Hub place or minigame (Source/Game/Samples/${SW_GAME_NAME}/<Name>, its content under Content/game/<format>/<name>/)")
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
# 게임 이름은 정적 모듈 구성(Shipping · 웹 · Android 개발 — 게임 하나를 링크한다)만 굽는다. 동적 Dev 는 모듈 표의 `game` 줄을 읽어(`GameSelection`)
# ConfigConstants.h 가 활성 게임과 무관하다.
if(SW_STATIC_MODULES)
	set(SW_SHIPPING_GAME_NAME "${SW_GAME_NAME}")
else()
	set(SW_SHIPPING_GAME_NAME "")
endif()

# 입력이 바뀌면 configure 를 다시 돌려 생성 파일을 새로 만든다 — 프리셋 · 엔진 설정이 빠지면 Shipping 이 옛 값을 굽는다.
# 플랫폼 덮어쓰기(Config/Platform/<플랫폼>/EngineConfig.json)는 폴더를 지켜본다 — 새 플랫폼 파일이 생겨도 다시 굽는다.
file(GLOB SW_PLATFORM_CONFIG_OVERRIDES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/${SW_DIR_RUNTIME_PLATFORM_CONFIG}/*/*.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	${SW_PLATFORM_CONFIG_OVERRIDES}
	"${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_GAME_CONFIG}"
	"${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_ENGINE_CONFIG}"
	"${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_RENDER_QUALITY}"
	"${CMAKE_SOURCE_DIR}/Config/Engine/CookContract.json"
	"${CMAKE_SOURCE_DIR}/Config/Engine/ProcessExitCodes.json"
)

# ------------------------------------------------------------------------------
# 4) ConfigConstants.h — 위 변수로 C++ 경로 · 키 상수를 만든다(경로 조립은 템플릿 ConfigConstants.h.in 이 한다)
# ------------------------------------------------------------------------------
configure_file(
	"${CMAKE_CURRENT_LIST_DIR}/../../Templates/ConfigConstants.h.in"
	"${CMAKE_BINARY_DIR}/generated/sw/config/ConfigConstants.h"
)
