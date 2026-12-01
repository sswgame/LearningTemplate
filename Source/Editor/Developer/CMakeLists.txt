# ==============================================================================
# @file Source/Editor/Developer/CMakeLists.txt
# @brief 에디터 개발 전용 모듈(EditorDev) — 언리얼 Developer 모듈 자리
# ==============================================================================

# ------------------------------------------------------------------------------
# 에디터 자체 테스트 · 시나리오 단계 · Test Runner 창과 패널 감시 값을 정적 등록한다(에디터 공개 API 만 본다). 의존은 EditorDev → EditorModule 한 방향이고,
# EditorModule 은 이 폴더를 include 하지 못한다(TargetLayers `editor`). 에디터 층 표 밖이라 층 · MVVM View 가드를 받지 않는다.
# 종류가 EditorExtension 이라 에디터를 세울 때(`EditorGameModuleManager::registerEditorModule`)와 `--test-editor` 헤드리스 세션이 확장과 함께 올린다.
# 배포에서 빠지는 것은 매니페스트다(`_listConfiguration: ["Dev"]` — `sw_skip_inactive_module` 이 짓지 않는다). 정적 모듈 구성은 Source/Editor 가 통째로 뺀다.
# ------------------------------------------------------------------------------
sw_skip_inactive_module(EditorDev skip_editor_dev)
if(skip_editor_dev)
	return()
endif()

sw_glob_source_tree(list_editor_dev_source RECURSE "*.cpp" "*.h")
# ImGui 는 정적 라이브러리라 DLL 마다 사본이다 — 확장 모듈과 같은 결속기가 에디터의 컨텍스트를 이 이미지에 건다.
set(SW_EDITOR_EXTENSION_NAME EditorDev)
set(binder_source "${CMAKE_CURRENT_BINARY_DIR}/EditorDevUIBinder.cpp")
configure_file("${CMAKE_SOURCE_DIR}/cmake/Templates/EditorExtensionUIBinder.cpp.in" "${binder_source}" @ONLY)

sw_add_module_library(EditorDev
	DEV_TYPE SHARED
	EXPORTS MODULE_SHARED # 내보내는 형식이 없다 — 정적 등록만 한다
	LOG_TAG "Editor"      # 자체 테스트 · 감시 값 로그가 에디터 모듈에 있을 때와 같은 태그로 남는다
	FOLDER "Source/Editor"
	SOURCES ${list_editor_dev_source} "${binder_source}"
	LINK_PRIVATE EditorModule Engine DevTools ModuleAPI imgui implot
)
sw_apply_editor_input_guard(EditorDev)
set_target_properties(EditorDev PROPERTIES INTERPROCEDURAL_OPTIMIZATION FALSE) # 에디터와 같다(링크 시간)
add_dependencies(EditorAll EditorDev)
