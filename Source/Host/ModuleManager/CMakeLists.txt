# ==============================================================================
# @file Source/Host/ModuleManager/CMakeLists.txt
# @brief App · Server 가 같이 쓰는 모듈 관리(ModuleManager) 라이브러리 — 게임 호스트 루프, 모듈 적재 창구, 호스트 부팅 열(Host/)
# ==============================================================================

# ------------------------------------------------------------------------------
# ModuleManager — 게임 호스트 루프(GameHostLoop)와 그 적재 창구(IGameModuleLoader · 정적 적재기) · HostLaunch. 호스트 모듈 창구는 Engine(`Engine/Module/IHostModule.h`).
# 플레이어 실행 파일(App)과 전용 서버(Server)가 같이 링크한다. include 경로는 `Host/ModuleManager/...` 다.
#
# 개발 구성은 공유 라이브러리다 — 핫 리로드 · 호스트 개발 계층(DevTools.dll 의 `Dev/Tools/ModuleReload` · `Dev/Tools/Host`)이 이 라이브러리 위에 서서
# 창구(`IHostDevLayer` · `IServerDebugControl` · `IGameModuleLoader` · `IHostModule`)를 구현한다(`DynamicGameModuleLoader` · `EditorHostModule`). 정적이면 호스트와 DevTools 가 한 벌씩 들어 정적 등록 · 상태가 둘이 된다
# (언리얼 Core 의 ModuleManager 가 DLL 이고 Developer 모듈 HotReload 가 그 위에 서는 자리). 의존은 DevTools → ModuleManager 한 방향이다(TargetLayers).
# 배포는 정적이다 — 모듈이 정적 링크라 갈아 끼울 것이 없고 DevTools 도 짓지 않는다. 개발 전용 폴더(`Dev/`)는 없다(테스트는 `Test/Unit/Host/ModuleManager` 라 배포가 훑지 않는다).
# ------------------------------------------------------------------------------
sw_glob_source_tree(MODULE_HOST_SOURCES RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
sw_filter_configuration_sources(MODULE_HOST_SOURCES)
# 정적 모듈 구성(배포 · 웹 · Android 개발)은 정적이다 — 호스트와 DevTools 가 한 실행 파일이라 등록 · 상태가 한 벌이다.
if(SW_STATIC_MODULES)
	set(module_manager_lib_type STATIC)
else()
	set(module_manager_lib_type SHARED)
endif()

add_library(ModuleManager ${module_manager_lib_type} ${MODULE_HOST_SOURCES})
sw_apply_target_layer_guard(ModuleManager modulemanager)
set_target_properties(ModuleManager PROPERTIES FOLDER "Source/Host/ModuleManager")
target_link_libraries(ModuleManager
	PUBLIC
		Engine
		ModuleAPI
	PRIVATE
		sw_global_options
)
target_compile_definitions(ModuleManager PRIVATE "SW_LOG_TAG=\"Engine\"" "SW_REGISTRAR_MODULE=\"ModuleManager\"" SW_APP_INTERNAL)
sw_configure_dll_exports(ModuleManager ${module_manager_lib_type} MODULEMANAGER)
sw_configure_pch(ModuleManager "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
