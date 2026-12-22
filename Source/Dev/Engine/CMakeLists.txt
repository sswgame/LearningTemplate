# ==============================================================================
# @file Source/Dev/Engine/CMakeLists.txt
# @brief Engine 개발 전용 공유 라이브러리(EngineDev) — 언리얼 Developer 모듈 자리
# ==============================================================================

# ------------------------------------------------------------------------------
# Engine 창구(`IWaterSurfacePreview` 같은 `StaticRegistrar` 등록 틀)의 개발 구현과 쿠킹 변환 표 · 개발 전송처럼 Engine 공개 API 만 보는 개발 코드를 든다.
# Engine 안 `Dev/` 폴더(DevFolders.json 의 이름 예외)로 같은 DLL 에 짓던 것을 모듈 하나로 뗐다. 의존은 EngineDev → Engine 한 방향이고 Engine 은 이 폴더를 include 하지 못한다(TargetLayers `engine`).
# 링크하는 쪽: DevTools(PUBLIC — 개발 호스트 App · Server · 에디터가 함께 받는다), GameFrameworkDev(쿠킹 변환 등록), 개발 기능 DLL(키트의 개발 몫), 게임 모듈(`sw_link_engine_dev` — 그 `Dev/` · 테스트 소스만 헤더를 본다).
# DevTools 와 같은 틀이다 — 동적 구성은 공유 라이브러리(정적 등록이 이미지 하나에서 한 번), 정적 모듈 구성(웹 · Android 개발)은 정적 라이브러리를 통째 링크한다
# (`sw_configure_app_dependencies`). 배포 구성은 짓지 않는다.
# ------------------------------------------------------------------------------
sw_glob_source_tree(list_engine_dev_source RECURSE "*.cpp" "*.h")
if(SW_SHIPPING_BUILD)
	sw_declare_excluded_sources(${list_engine_dev_source})
	return()
endif()
sw_filter_configuration_sources(list_engine_dev_source)

if(SW_STATIC_MODULES)
	set(engine_dev_lib_type STATIC)
else()
	set(engine_dev_lib_type SHARED)
endif()

sw_add_bin_library(EngineDev ${engine_dev_lib_type} ${list_engine_dev_source})
sw_set_module_bin_output(EngineDev EngineDev) # `Bin/Modules`(ModuleOutputs.cmake)
sw_apply_target_layer_guard(EngineDev enginedev)
set_target_properties(EngineDev PROPERTIES FOLDER "Source/Dev/Engine")
target_link_libraries(EngineDev
	PUBLIC
		Engine
	PRIVATE
		sw_global_options
)
sw_set_target_identity(EngineDev)
target_compile_definitions(EngineDev PRIVATE SW_TOOL_INTERNAL) # Engine 안에서 짓던 코드라 엔진 서비스 표를 직접 찾는다(DevTools 와 같다)
sw_configure_dll_exports(EngineDev ${engine_dev_lib_type} DEV_ENGINE)
sw_configure_pch(EngineDev "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
sw_keep_import_library_if_unchanged(EngineDev)
sw_set_unity_build(EngineDev)

# 리플렉션 — 자동화 실행기 단계 인자(`Automation/AutomationRunnerParams.h`)와 결과 열거(`Automation/AutomationResult.h`). HEADERS 를 비워 폴더 전체를 훑는다(DevTools 와 같다).
sw_add_reflection_step(EngineDev
	GROUP Engine
	MODULE EngineDev
)
