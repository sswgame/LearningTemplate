# ==============================================================================
# @file Source/Programs/OnlineLoadBot/CMakeLists.txt
# @brief 온라인 부하 테스트 봇 — 키트 클라이언트 API 로 가짜 접속 수천 · 시나리오(JSON) · 지연 백분위 · 오류 · 알림 지표 (개발 도구, 배포물에 없다)
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) 기대는 키트 — 온라인 클라이언트 키트 모두와 같은 기능의 서버 키트(한 프로세스 서버 조립 `LoadBotLocalServer`). 하나라도 꺼져 있으면 짓지 않는다.
# ------------------------------------------------------------------------------
set(load_bot_kit
	# 서버 키트의 공통 기반(서버 전용 코어) — 모듈을 이 순서로 올리므로 서버 키트보다 앞이다
	Game_Server_OnlineCore
	Game_Account Game_Server_Account
	Game_Chat Game_Server_Chat
	Game_Leaderboard Game_Server_Leaderboard
	Game_LiveOps Game_Server_LiveOps
	Game_Matchmaking Game_Server_Matchmaking
	Game_ServerDirectory Game_Server_ServerDirectory
	Game_Social Game_Server_Social
	# 원장 경로 키트(경제 · 우편 · 거래 — 봇 시나리오의 구매 · 영수증 · 우편 · 거래)와 시나리오가 쓰지 않는 키트(관리)도 싣는다 — 봇이 온라인 키트 단위 테스트의 호스트다
	# (`UnitTests.OnlineKits`). 싣기만 하고 켜는 것은 설정 파일의 `_mapKit` 이다.
	Game_Economy Game_Server_Economy
	Game_Mailbox Game_Server_Mailbox
	Game_Trade Game_Server_Trade
	Game_Admin Game_Server_Admin
	# 저장 드라이버 — 설정이 `postgres` · `sqlite` · `resp` 를 고르는 길과 그 테스트. 예전에는 봇도 게임도 싣지 않아 이 두 키트의 테스트가 어느 실행에도 등록되지 않았다.
	Game_SQLStore Game_Server_SQLStore
	Game_Server_CacheStore
)
foreach(kit IN LISTS load_bot_kit)
	if(NOT TARGET ${kit})
		message(STATUS "[OnlineLoadBot] ${kit} is not built in this configuration - skipping the load bot.")
		return()
	endif()
endforeach()

# ------------------------------------------------------------------------------
# 2) 봇 모듈(`OnlineLoadBotCore` — 봇 · 시나리오 · 지표 · 실행기 · 서버 조립 · 진입점 `LoadBotModuleEntry.cpp`)과 그것을 올리는 실행 파일.
#    실행 파일은 Engine · ModuleManager · DevTools 만 링크한다. GameFramework · 키트 DLL 은 정적 초기화에서 이름 풀(`hashed_string`)을 써서 엔진 기동 뒤에만 올라올 수 있다 —
#    실행 파일이 직접 링크하면 main 전에 DLL 초기화가 실패한다(0xC0000142, 로그 없음, Windows 오류 대화상자로 CTest 가 시간 초과). App · Server 가 모듈을
#    기동 뒤에 올리는 것과 같은 길(`HostLaunch::loadModuleLibraries`)로, 실행 파일이 엔진의 `ModuleTypes` 단계에서 봇 모듈과 그 의존(`SW_LOADBOT_DEPENDENCIES`)을 올리고 진입점(`LoadBotModuleEntry.h`)을 부른다.
#    봇 모듈은 매니페스트가 없다(`ProgramModule` — 있으면 빌드 쪽 해석이 키트로 보고 App · Server 에 싣는다). App 이 올리는 동적 모듈 레지스트리(`Bin/Modules`)에 넣지 않고 `Bin` 에 둔다(`findModuleLibraryPath` 가 Modules → Bin 으로 찾는다).
# ------------------------------------------------------------------------------
# `Test/Unit/Programs/OnlineLoadBot/` 은 봇 자체의 단위 테스트(보내기 방식 · 시나리오 읽기)다 — `UnitTests.OnlineKits` 가 이 폴더도 넘긴다(Test/Integration/CMakeLists.txt).
sw_glob_source_tree(load_bot_core_source "${CMAKE_CURRENT_SOURCE_DIR}/LoadBot*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/LoadBot*.h"
	"${SW_UNIT_TEST_ROOT}/Programs/OnlineLoadBot/*.cpp")
# SHARED(진입점 하나만 내보냄): MODULE 종류는 App 이 올리는 동적 모듈 레지스트리에 들어야 한다(`sw_require_dynamic_module_registry`) — 이 모듈은 봇 실행 파일만 올린다.
add_library(OnlineLoadBotCore SHARED ${load_bot_core_source})
target_link_libraries(OnlineLoadBotCore
	PRIVATE
		sw_public_source_includes # "Programs/OnlineLoadBot/..." 는 Source/ 기준 전체 경로다
		Engine
		EngineDev # 부하 선언을 시나리오 형식(`Dev/Engine/Automation/AutomationScenario.h`)으로 읽는다
		GameFramework
		${load_bot_kit}
		sw_global_options
)
# 봇 실행 파일이 올리는 모듈이라 엔진 ABI 도장이 있어야 한다(모듈 로더가 올리기 전에 대조한다). sw_add_module 을 거치지 않아 여기서 붙인다.
sw_add_module_engine_abi_digest(OnlineLoadBotCore)
target_compile_definitions(OnlineLoadBotCore PRIVATE "SW_LOG_TAG=\"OnlineLoadBot\"" "SW_REGISTRAR_MODULE=\"OnlineLoadBotCore\"")
sw_configure_dll_exports(OnlineLoadBotCore SHARED MODULE_SHARED)
sw_configure_pch(OnlineLoadBotCore "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
# 리플렉션 — 시나리오 단계의 동작별 칸 구조체(`LoadBotScenario.cpp`). HEADERS 를 비워 모듈 소스 전체를 훑는다(EngineDev · DevTools 와 같다).
sw_add_reflection_step(OnlineLoadBotCore
	MODULE OnlineLoadBotCore
)
set_target_properties(OnlineLoadBotCore PROPERTIES
	FOLDER "Source/Programs"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin$<0:>"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin$<0:>"
)

# 봇 모듈의 의존. 올리는 순서는 매니페스트의 의존이 정한다.
set_property(GLOBAL PROPERTY SW_LOADBOT_KITS ${load_bot_kit}) # 온라인 키트 단위 테스트(`UnitTests.OnlineKits`, Test/Integration/CMakeLists.txt)가 테스트가 있는 이 키트들의 폴더를 넘긴다
set(load_bot_dependency_list GameFramework ${load_bot_kit})
list(JOIN load_bot_dependency_list "\",\"" load_bot_dependency_text)

sw_add_executable(OnlineLoadBot Main.cpp)
# ModuleManager · DevTools: 전용 서버(`ServerApp`)와 같은 부팅 열(`HostLaunch`)과 개발 계층(헤드리스 단위 테스트의 등록자)으로 엔진(DedicatedServer)을 세운다.
target_link_libraries(OnlineLoadBot PRIVATE ModuleManager DevTools Engine sw_public_source_includes sw_global_options)
target_compile_definitions(OnlineLoadBot PRIVATE "SW_LOG_TAG=\"OnlineLoadBot\"" "SW_REGISTRAR_MODULE=\"OnlineLoadBot\"" "SW_LOADBOT_DEPENDENCIES=\"${load_bot_dependency_text}\"")
add_dependencies(OnlineLoadBot OnlineLoadBotCore) # 실행 파일을 지으면 올릴 모듈(과 그것이 링크하는 키트)도 선다
sw_configure_pch(OnlineLoadBot "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
set_target_properties(OnlineLoadBot PROPERTIES FOLDER "Source/Programs")
