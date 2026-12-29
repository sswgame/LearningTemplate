# ==============================================================================
# @file Source/Host/Server/CMakeLists.txt
# @brief 전용 서버 실행 파일(Server) — 창 · GPU 없이 게임 모듈을 고정 틱으로 돌린다. Game · Server 타깃에서 짓는다(Client 타깃은 짓지 않는다).
# ==============================================================================

sw_glob_source_tree(list_server_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")

if(SW_TARGET_TYPE STREQUAL "Client")
	sw_declare_excluded_sources(${list_server_source})
	return()
endif()

# 개발 전용(`Dev/`)은 배포가, 플랫폼 폴더(`Windows/` 의 서비스 호스트)는 다른 플랫폼이 짓지 않는다(다른 타깃과 같은 구성의 표).
# 서버 개발 조종(`Engine/Base/Module/IServerDebugControl` —구현은 DevTools 의 `Host/`)과 개발 계층은 `ServerApp` 이 `build::kShipping` 이 아닐 때만 만든다.
sw_filter_configuration_sources(list_server_source)

# Windows 개발은 실행 파일 Server.exe(부트스트랩)와 코드 이미지 `Bin/Modules/ServerMain.dll`(server_code)로 나뉜다. Windows 배포와 다른 플랫폼은 server_code 가 Server 자신이다(`sw_add_host_executable`).
sw_add_host_executable(Server server_code ${list_server_source})
set_target_properties(Server ${server_code} PROPERTIES FOLDER "Source/Host/Server")

target_link_libraries(${server_code}
	PRIVATE
		GameHost
		Engine
		sw_global_options
)
# 개발 도구(셰이더 · 설정 리로드) — 호스트 범위의 `DevToolsHostSubsystem` 가 엔진 확장점에 붙는다. 배포 호스트는 링크하지 않는다.
if(NOT SW_SHIPPING_BUILD)
	target_link_libraries(${server_code} PRIVATE DevTools)
endif()
sw_set_target_identity(${server_code} MODULE Server)
target_compile_definitions(${server_code} PRIVATE SW_APP_INTERNAL)
sw_configure_pch(${server_code} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
# 리플렉션 — 서버만 쓰는 형식(`ServiceManagerChannel`). Windows 개발의 코드 타깃은 공유 라이브러리라 실행 파일 타깃처럼 형식이 이미지를 넘지 않는다고 알린다.
sw_add_reflection_step(${server_code}
	MODULE Server
	MODULE_LOCAL
)

# Windows 서비스 제어(SCM)는 advapi32. 실행 파일(부트스트랩)은 콘솔 서브시스템이어야 콘솔 제어 처리기 · 표준 입력이 있다(WIN32 를 붙이지 않는다).
if(WIN32)
	target_link_libraries(${server_code} PRIVATE advapi32.lib)
endif()

# Tracy 클라이언트(개발 빌드 · Windows). `TracyProfilerBackend` 가 `-gv_tracy` 를 켤 때 전체 경로로 올리므로 그전에는 올라오지 않는다. 실행 파일 폴더 아래 `ThirdParty/` 에 둔다.
sw_copy_tracy_runtime(Server)
sw_apply_runtime_copies(Server)
