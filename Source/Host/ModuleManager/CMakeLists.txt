# ==============================================================================
# @file Source/Host/ModuleManager/CMakeLists.txt
# @brief App · Server 가 같이 쓰는 모듈 관리(ModuleManager) 라이브러리 — 게임 호스트 루프, 모듈 적재 창구, 호스트 부팅 열(Host/)
# ==============================================================================

# ------------------------------------------------------------------------------
# ModuleManager — 게임 호스트 루프(GameHostLoop) · 정적 적재기 · HostLaunch. 아래 층이 보는 창구(`IGameModuleLoader` · `IHostDevLayer` · `IHostModule` 등)는 Engine
# (`Engine/Base/Module` · `Engine/Module`)에 있다. 플레이어 실행 파일(App)과 전용 서버(Server)가 같이 링크한다. include 경로는 `Host/ModuleManager/...` 다.
#
# 개발 구성은 공유 라이브러리다. 핫 리로드 · 호스트 개발 계층(DevTools.dll 의 `Dev/Tools/ModuleReload` · `Dev/Tools/Host`)은 Engine 의 창구를 구현할 뿐 이 라이브러리를
# 링크하지 않는다(`DynamicGameModuleLoader` · `EditorHostModule`). 부팅 열이 `IHostDevLayer` 로 받아 루프에 끼운다(언리얼 Core 의 ModuleManager 와 Developer 모듈 HotReload 자리).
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

sw_add_bin_library(ModuleManager ${module_manager_lib_type} ${MODULE_HOST_SOURCES})
sw_set_module_bin_output(ModuleManager ModuleManager) # `Bin/Modules`(ModuleOutputs.cmake)
sw_apply_target_layer_guard(ModuleManager modulemanager)
set_target_properties(ModuleManager PROPERTIES FOLDER "Source/Host/ModuleManager")
target_link_libraries(ModuleManager
	PUBLIC
		Engine
	PRIVATE
		sw_global_options
)
sw_set_target_identity(ModuleManager LOG_TAG Engine)
target_compile_definitions(ModuleManager PRIVATE SW_APP_INTERNAL)
sw_configure_dll_exports(ModuleManager ${module_manager_lib_type} MODULEMANAGER)
sw_configure_pch(ModuleManager "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
