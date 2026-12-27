# ==============================================================================
# @file Source/Programs/OnlineLoadBot/CMakeLists.txt
# @brief 온라인 부하 테스트 봇 — 키트 클라이언트 API 로 가짜 접속 수천 · 시나리오(JSON) · 지연 백분위 · 오류 · 알림 지표 (개발 도구, 배포물에 없다)
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) 기대는 키트 — 온라인 · 저장 키트(`Kits/Feature/Online` · `Kits/Feature/Storage`)의 Runtime · Server 모듈 전부(한 프로세스 서버 조립 `LoadBotLocalServer`). 하나라도 꺼져 있으면 짓지 않는다.
#    목록은 그 폴더의 매니페스트(`<모듈>.module.json`)에서 낸다 — 새 온라인 키트가 손 목록에서 빠져 그 단위 테스트가 어느 실행에도 등록되지 않는 일이 없다.
#    시나리오가 쓰지 않는 키트(관리)도 싣는다 — 봇이 온라인 키트 단위 테스트의 호스트다(`UnitTests.OnlineKits`). 싣기만 하고 켜는 것은 설정 파일의 `_mapKit` 이다.
#    Client 모듈(`Game_Client_*`)과 Editor 플러그인은 봇이 싣지 않는다.
# ------------------------------------------------------------------------------
# 폴더 와일드카드는 sw_glob_source_tree 가 받지 않아 두 키트 폴더 아래를 훑은 뒤 `<키트>/(Runtime|Server)/<모듈>.module.json` 깊이만 남긴다.
set(load_bot_kit_root "${CMAKE_SOURCE_DIR}/Source/Game/Framework/Kits/Feature")
sw_glob_source_tree(load_bot_manifest_list RECURSE "${load_bot_kit_root}/Online/*.module.json" "${load_bot_kit_root}/Storage/*.module.json")
sw_escape_regex(load_bot_kit_root_regex "${load_bot_kit_root}")
list(FILTER load_bot_manifest_list INCLUDE REGEX "^${load_bot_kit_root_regex}/(Online|Storage)/[^/]+/(Runtime|Server)/[^/]+\\.module\\.json$")
set(load_bot_kit)
foreach(manifest IN LISTS load_bot_manifest_list)
	get_filename_component(manifest_name "${manifest}" NAME)
	string(REGEX REPLACE "\\.module\\.json$" "" kit "${manifest_name}")
	list(APPEND load_bot_kit "${kit}")
endforeach()
# 목록 순서는 뜻이 없다 — 올리는 순서는 모듈 카탈로그가 매니페스트 의존으로 위상 정렬한다(`ModuleCatalog::addProgramModule`).
foreach(kit IN LISTS load_bot_kit)
	if(NOT TARGET ${kit})
		sw_log(Module STATUS "OnlineLoadBot: ${kit} is not built in this configuration - skipping the load bot.")
		return()
	endif()
endforeach()
# 키트의 개발 몫(개발 기능 DLL — 가짜 영수증 · 푸시 제공자 종류, 개발 티켓 키 · 가벼운 해시)은 배포 서버 오브젝트에 없다. 봇의 서버 조립(`LoadBot.online.json`)이 쓰므로 키트와 함께 싣는다.
# 목록은 매니페스트의 종류(DevFeature)와 대상(`_listTarget` 이 Server)에서 낸다 — 서버 개발 몫이 더해져도 손 목록에서 빠지지 않는다.
# 개발 기능 DLL 은 의존 키트를 링크하므로 키트 의존이 모두 위 봇 키트 목록 안인 것만 싣는다(밖의 키트를 끌고 오면 봇이 싣지 않은 키트가 올라온다).
get_property(load_bot_dev_feature_all GLOBAL PROPERTY SW_MODULE_ORDER_DevFeature)
set(load_bot_dev_feature)
foreach(dev_feature IN LISTS load_bot_dev_feature_all)
	get_property(dev_feature_target GLOBAL PROPERTY SW_MODULE_${dev_feature}_TARGETS)
	if(NOT dev_feature_target STREQUAL "Server")
		continue()
	endif()
	sw_get_module_dependencies_of_kind(${dev_feature} Kit list_dev_feature_kit)
	set(list_kit_outside "${list_dev_feature_kit}")
	if(list_kit_outside)
		list(REMOVE_ITEM list_kit_outside ${load_bot_kit})
	endif()
	if(NOT list_kit_outside)
		list(APPEND load_bot_dev_feature ${dev_feature})
	endif()
endforeach()
foreach(dev_feature IN LISTS load_bot_dev_feature)
	if(NOT TARGET ${dev_feature})
		sw_log(Module STATUS "OnlineLoadBot: ${dev_feature} is not built in this configuration - skipping the load bot.")
		return()
	endif()
endforeach()

# ------------------------------------------------------------------------------
# 2) 봇 모듈(`OnlineLoadBotCore` — 봇 · 시나리오 · 지표 · 실행기 · 서버 조립 · 진입점 `LoadBotModuleEntry.cpp`)과 그것을 올리는 실행 파일.
#    실행 파일(Windows 는 그 코드 이미지 `OnlineLoadBotMain`)은 Engine · GameHost · DevTools 만 링크한다. GameFramework · 키트 DLL 은 정적 초기화에서 이름 풀(`hashed_string`)을 써서 엔진 기동 뒤에만 올라올 수 있다 —
#    실행 파일이 직접 링크하면 main 전에 DLL 초기화가 실패한다(0xC0000142, 로그 없음, Windows 오류 대화상자로 CTest 가 시간 초과). App · Server 가 모듈을
#    기동 뒤에 올리는 것과 같은 길(`HostLaunch::loadModuleLibraries`)로, 실행 파일이 엔진의 `ModuleTypes` 단계에서 봇 모듈과 그 의존(`SW_LOADBOT_DEPENDENCIES`)을 올리고 진입점(`LoadBotModuleEntry.h`)을 부른다.
#    봇 모듈은 매니페스트가 없다(`ProgramModule` — 있으면 빌드 쪽 해석이 키트로 보고 App · Server 에 싣는다). App 이 올리는 동적 모듈 레지스트리에는 넣지 않고 산출물만 다른 모듈처럼 `Bin/Modules` 에 둔다(`findModuleLibraryPath`).
# ------------------------------------------------------------------------------
# `Test/Unit/Programs/OnlineLoadBot/` 은 봇 자체의 단위 테스트(보내기 방식 · 시나리오 읽기)다 — `UnitTests.OnlineKits` 가 이 폴더도 넘긴다(Test/Integration/CMakeLists.txt).
sw_glob_source_tree(load_bot_core_source "${CMAKE_CURRENT_SOURCE_DIR}/LoadBot*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/LoadBot*.h"
	"${SW_UNIT_TEST_ROOT}/Programs/OnlineLoadBot/*.cpp")
# SHARED(진입점 하나만 내보냄): MODULE 종류는 App 이 올리는 동적 모듈 레지스트리에 들어야 한다(`sw_require_dynamic_module_registry`) — 이 모듈은 봇 실행 파일만 올린다.
sw_add_bin_library(OnlineLoadBotCore SHARED ${load_bot_core_source}) # 서드파티 DLL 은 `Bin/ThirdParty` 로 모은다(applocal 이 `Bin/Modules` 에 두 번째 사본을 두지 않는다)
target_compile_definitions(OnlineLoadBotCore PRIVATE SW_TOOL_INTERNAL) # 전용 서버 자리의 도구라 엔진 서비스 표를 직접 찾는다(DevTools 와 같다)
target_link_libraries(OnlineLoadBotCore
	PRIVATE
		sw_public_source_includes # "Programs/OnlineLoadBot/..." 는 Source/ 기준 전체 경로다
		Engine
		GameFramework
		${load_bot_kit}
		sw_global_options
)
# 봇 실행 파일이 올리는 모듈이라 엔진 ABI 도장이 있어야 한다(모듈 로더가 올리기 전에 대조한다). sw_add_module_library 를 거치지 않아 여기서 붙인다.
sw_add_module_engine_abi_digest(OnlineLoadBotCore)
sw_set_target_identity(OnlineLoadBotCore LOG_TAG OnlineLoadBot)
sw_configure_dll_exports(OnlineLoadBotCore SHARED MODULE_SHARED)
sw_configure_pch(OnlineLoadBotCore "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
# 리플렉션 — 시나리오 단계의 동작별 칸 구조체(`LoadBotScenario.cpp`). HEADERS 를 비워 모듈 소스 전체를 훑는다(EngineDev · DevTools 와 같다).
sw_add_reflection_step(OnlineLoadBotCore
	GROUP Engine
	MODULE OnlineLoadBotCore
)
set_target_properties(OnlineLoadBotCore PROPERTIES FOLDER "Source/Programs")
sw_set_module_bin_output(OnlineLoadBotCore) # `Bin/Modules` — 매니페스트가 없는 프로그램 모듈. 이 줄이 이름을 `SW_PROGRAM_MODULE_NAMES` 에 올린다(ModuleOutputs.cmake)

# 봇 모듈의 의존. 올리는 순서는 매니페스트의 의존이 정한다.
set_property(GLOBAL PROPERTY SW_LOADBOT_KITS ${load_bot_kit}) # 온라인 키트 단위 테스트(`UnitTests.OnlineKits`, Test/Integration/CMakeLists.txt)가 테스트가 있는 이 키트들의 폴더를 넘긴다
set(load_bot_dependency_list GameFramework ${load_bot_kit} ${load_bot_dev_feature})
list(JOIN load_bot_dependency_list "\",\"" load_bot_dependency_text)

# Windows 는 실행 파일 OnlineLoadBot.exe(부트스트랩)와 코드 이미지 `Bin/Modules/OnlineLoadBotMain.dll`(load_bot_code)로 나뉜다(`sw_add_host_executable`).
sw_add_host_executable(OnlineLoadBot load_bot_code Main.cpp)
# GameHost · DevTools: 전용 서버(`ServerApp`)와 같은 부팅 열(`HostLaunch`)과 개발 계층(헤드리스 단위 테스트의 등록자)으로 엔진(DedicatedServer)을 세운다.
target_link_libraries(${load_bot_code} PRIVATE GameHost DevTools Engine sw_public_source_includes sw_global_options)
sw_set_target_identity(${load_bot_code} MODULE OnlineLoadBot)
target_compile_definitions(${load_bot_code} PRIVATE "SW_LOADBOT_DEPENDENCIES=\"${load_bot_dependency_text}\"")
add_dependencies(OnlineLoadBot OnlineLoadBotCore ${load_bot_dev_feature}) # 실행 파일을 지으면 올릴 모듈(과 그것이 링크하는 키트)과 개발 기능 DLL 도 선다
sw_configure_pch(${load_bot_code} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
set_target_properties(OnlineLoadBot ${load_bot_code} PROPERTIES FOLDER "Source/Programs")
