# ==============================================================================
# @file Source/Dev/Tools/CMakeLists.txt
# @brief 개발 도구 공유 라이브러리(DevTools.dll) — 배포 게임이 쓰지 않는 개발 기능(리로드 · OS 파일 감시 · 콘솔 · HUD · 회선 흉내 · 쿠킹 · 자동화 · 데이터 검증)을 엔진 밖에 둔다.
# ==============================================================================

# ------------------------------------------------------------------------------
# DevTools — 엔진 확장점(기동 확장 델리게이트 · 프레임 훅 `EngineFrameListener`)에 붙는다(`DevToolsHostSubsystem`). 엔진은 이 단위를 모른다.
# Engine 창구(`IWaterSurfacePreview` · `IObjectValidator` 같은 `StaticAutoRegister` 등록 틀 · `DevCallTable`)의 개발 구현과 개발 명령 · 감시 값 · 시나리오 단계의 등록부도 여기 있다.
# 링크하는 쪽: 개발 App · Server(호스트 개발 계층 `createDevToolsModule` · 서버 개발 조종), EditorModule(설정 · 에셋 감시), 에디터 확장, GameFrameworkDev, 개발 기능 DLL, 게임 모듈(`sw_link_dev_library` — 그 `Dev/` · 테스트 소스만 헤더를 본다).
# GameFrameworkDev · 개발 기능 DLL · 게임 `Dev/` 가 include 하는 헤더는 기능 폴더의 `Interface/` 에 둔다. 나머지 헤더는 도구 내부라 린트 `layers` 가 막는다(TargetLayers `[allow]` · `[devAllow]`).
# 다시 로드하지 않는 이미지다 — 등록부 · 모듈 리로드 · 파일 감시를 들고 있어, 리로드하는 모듈(개발 기능 DLL · 키트 · 게임)이 내려가도 남아야 한다.
# 모듈 핫 리로드(`Module/HotReload/` — ModuleHotReloadManager · 핫 리로드 컨트롤러)와 호스트 개발 계층(`Host/`)은 Engine 의 모듈 창구를 구현하고 GameHost 를 링크하지 않는다.
# 동적 구성의 적재기(`Module/HotReload/DynamicGameModuleLoader`)는 `IGameModuleLoader` 를, 에디터 호스트 모듈(`Host/Client/EditorHostModule`)은 `IHostModule` 을 구현하고
# 루프는 `IHostLoop` 로만 본다. 부팅 열(`HostLaunch`)이 `IDevToolsModule` 로 받아 `GameHostLoop` 에 끼운다(언리얼 HotReload 가 Core `FModuleManager` 위의 Developer 모듈인 자리).
# 동적 모듈 라이브러리 올리기(`Module/ModuleLibrary`) · 매니페스트 읽기(`Module/ModuleCatalogLoader`)도 개발 구성만 쓰므로 여기 둔다.
# 배포 구성은 타깃을 세우지 않는다(GameFrameworkDev 와 같다). `Source/Dev/` 전체가 개발 폴더라 배포에서 소스가 하나도 남지 않는다.
# 공유 라이브러리다 — 여러 이미지(App · EditorModule · GameFramework)가 링크하므로 정적이면 정적 등록이 이미지마다 돈다(언리얼 Developer 모듈도 DLL).
# include 경로는 `Dev/Tools/...` 다.
# ------------------------------------------------------------------------------
sw_glob_source_tree(list_dev_tools_source RECURSE "*.cpp" "*.h")
if(SW_SHIPPING_BUILD)
	sw_declare_excluded_sources(${list_dev_tools_source})
	return()
endif()
# 구성의 표(`sw_filter_configuration_sources`)가 거른다. 플랫폼 폴더는 OS 파일 감시기(`FileWatch/Windows` · `FileWatch/LinuxKernel` — 리눅스 · Android inotify · `FileWatch/Web`)다.
# 클라이언트 전용 부분(Client/ — 셰이더 라이브 리로드 · 디버그 HUD · 콘솔 오버레이, `IDevToolsClientSubsystem`)은 전용 서버가, 서버 전용 부분(Server/)은 클라이언트 구성이 짓지 않는다.
# 자동화 시나리오 실행기(`Client/Automation` — 언리얼 Automation 컨트롤러 · Gauntlet 이 Developer 모듈인 자리)도 여기다. 창 · RHI · 렌더러 사진을 모는 클라이언트 구동기라 서버는 짓지 않고,
# 엔진 창구 `IAutomationRuntime` 에 모듈 서브시스템으로 스스로 선다(`SW_MODULE_SUBSYSTEM` — 호스트 라이브러리 등록이 "Engine" 이름으로 걷는다).
# 설정 리로드 · 콘솔의 입력 · 시작 명령은 서버에도 선다. 테스트 · 플랫폼 · 클라이언트/서버 몫은 표가 뺀다.
sw_filter_configuration_sources(list_dev_tools_source)

# 정적 모듈 구성(웹 · Android 개발 — `SW_STATIC_MODULES`)은 정적 라이브러리로 한 실행 파일에 들고, 핫 리로드(`Module/HotReload/` — 모듈 DLL 을 갈아 끼운다)와
# 에디터 호스트 모듈(`Host/Client/` — 에디터 모듈은 DLL 뿐이다)을 짓지 않는다. 그 창구(`IDevToolsModule` 의 리로드 함수 · `createEditorHostModule`)는 그 구성에서
# 리로드가 없다고 답하고 `-EnableEditor` 를 이유와 함께 거절한다(`Host/DevToolsModule.cpp`). 자동화 실행기 · 콘솔 · 설정 리로드는 남는다.
if(SW_STATIC_MODULES)
	sw_remove_excluded_sources(list_dev_tools_source "/${SW_SOURCE_OR_UNIT_TEST_REGEX}/Dev/Tools/Module/HotReload/" "/${SW_SOURCE_OR_UNIT_TEST_REGEX}/Dev/Tools/Host/Client/")
endif()

sw_add_engine_library(DevTools
	EXPORTS DEV_TOOLS
	FOLDER "Source/Dev/Tools"
	SOURCES ${list_dev_tools_source}
	LINK_PUBLIC Engine
	LINK_PRIVATE renderdoc # RenderDoc in-app API 헤더 하나(`RenderDoc/RenderDocCapture.cpp`)
	DEFINITIONS SW_TOOL_INTERNAL # 호스트 쪽 도구라 엔진 서비스 표를 직접 찾는다
)
set_target_properties(DevTools PROPERTIES EXCLUDE_FROM_ALL ON)
# 자식 프로세스 덤프(`Automation/Runner/AutomationPerBackend.cpp` 의 MiniDumpWriteDump)
if(WIN32)
	target_link_libraries(DevTools PRIVATE dbghelp.lib)
endif()
target_include_directories(DevTools PRIVATE "${SW_GENERATED_DIR}/engineabi") # 카탈로그 키 표(아래) — 리플렉션 단계도 이 경로로 읽는다
sw_set_unity_build(DevTools)

# Tracy — 엔진 프로파일러의 외부 출력(`Profiling/Tracy/TracyProfilerBackend`, 엔진은 `IProfilerBackend` 만 안다). 헤더는 Profiling/Tracy 에서만 include 한다.
# 클라이언트는 프로세스에 하나 — DevTools 만 링크하고, 엔진 · RHI 백엔드 · 모듈은 엔진 인터페이스만 본다. GPU 구간은 엔진이 이미 모으는 타임스탬프를 넘긴다.
# 임포트 타깃의 정의(TRACY_ENABLE · TRACY_IMPORTS …) · include 경로는 Tracy 구현 소스에만 붙인다(엔진의 Jolt 와 같은 방식). 배포 호스트는 DevTools 를 짓지 않는다.
# Windows 는 링크하지 않는다 — `-gv_tracy` 로 켤 때 TracyClient.dll 을 올려 C API 함수 표를 채운다(`TracyProfilerBackend::loadClient`). 리눅스는 링크한다.
if(SW_ENABLE_TRACY AND NOT SW_STATIC_MODULES AND TARGET Tracy::TracyClient)
	if(SW_PLATFORM_NAME STREQUAL "Windows")
		# 링크하지 않는다(위 — `-gv_tracy` 때 `Bin/ThirdParty` 에서 올린다).
	elseif(SW_PLATFORM_NAME STREQUAL "Linux")
		target_link_libraries(DevTools PRIVATE $<LINK_ONLY:tracy>)
	else()
		sw_log(Module FATAL_ERROR "DevTools: Tracy link mode for platform '${SW_PLATFORM_NAME}' is not decided - name it here (SW_ENABLE_TRACY=OFF meanwhile)")
	endif()
	target_compile_definitions(DevTools PRIVATE SW_PROFILER_TRACY)
	sw_glob_source_tree(tracy_backend_sources "${CMAKE_CURRENT_SOURCE_DIR}/Profiling/Tracy/*.cpp")
	# include 경로는 시스템 경로로 준다 — Tracy C API 의 `___tracy_*` 이름이 -Wreserved-identifier 경고를 낸다.
	get_target_property(tracy_include_dir Tracy::TracyClient INTERFACE_INCLUDE_DIRECTORIES)
	if(MSVC)
		set(tracy_include_option "/external:I${tracy_include_dir}")
	else()
		set(tracy_include_option "-isystem${tracy_include_dir}")
	endif()
	sw_set_separate_source_properties(DevTools SOURCES ${tracy_backend_sources} PROPERTIES
		COMPILE_DEFINITIONS "$<TARGET_PROPERTY:Tracy::TracyClient,INTERFACE_COMPILE_DEFINITIONS>"
		COMPILE_OPTIONS "${tracy_include_option}"
		SKIP_PRECOMPILE_HEADERS ON
	)

	sw_log(Module STATUS "DevTools: Tracy profiler client enabled (loaded on demand on Windows)")
endif()

# ------------------------------------------------------------------------------
# 리플렉션 — 머티리얼 그래프 에셋 형식(`Material/` — 컴파일러가 Engine `Graphics/Material/Dev` 에서 옮겨 왔다)이 DevTools 의 첫 REFLECT 타입이다.
# HEADERS 를 비워 DevTools 전체에서 REFLECT · ENUM 헤더를 훑는다. 손으로 적은 목록은 새 반사 형식을 빠뜨려 링크에서야 드러났다.
# 주인(CONTENT_OWNER)을 비워 호스트 소유로 둔다. 개발 호스트가 늘 DevTools 를 링크한다.
# 셰이더 쿠커(`ShaderBatchCooker`)는 쿠킹 전에 `MaterialGraphCooker::refreshAll` 을 직접 부른다(같은 DevTools).
# ------------------------------------------------------------------------------
# 배포 구성은 DevTools 를 짓지 않고 `Test/` 도 include 경로에 없다. 반사 단계만 서면 ContentModuleCheck(ALL)가 끌어와 테스트 틀 헤더를 찾다 진다.
if(NOT SW_SHIPPING_BUILD)
	sw_add_reflection_step(DevTools
		MODULE DevTools
	)

	# 카탈로그 키 표(`DataCatalogKeyTable::makeBuilt`)의 생성 단계는 상속 규칙 표와 소스 목록을 함께 쓰므로 Source/Engine/CMakeLists.txt 가 만든다. 파서도 .cpp 를 읽으므로 헤더가 먼저 있어야 한다.
	set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Cook/DataCatalogKeyTable.cpp" PROPERTIES OBJECT_DEPENDS "${SW_GENERATED_DIR}/engineabi/CatalogKeyTable.gen.h")
	add_dependencies(DevTools SwCatalogKeyTable)
	add_dependencies(DevTools_ReflectionGen SwCatalogKeyTable)
endif()
