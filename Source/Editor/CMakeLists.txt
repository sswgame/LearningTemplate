# ==============================================================================
# @file Source/Editor/CMakeLists.txt
# @brief 인게임 에디터 모듈 (개발 빌드 MODULE DLL)
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) EditorModule: Dev 용 SHARED 이고, imgui 계열만 직접 링크한다(모듈 라이브러리 기본값은 sw_add_module_library)
#    SHARED 인 까닭: 확장 모듈(GF_EditorPlugin_* · SWGameEditor)이 링크해 레지스트리 · 위젯 · 선택 · Undo 를 쓴다(언리얼 UnrealEd 와 같다).
#    핫 리로드는 키트와 같은 경로(섀도 복사 + 지연 로드 결속)다.
#    유니티 빌드: TU 내부 도우미는 모두 익명 네임스페이스의 *Internal 구조체로 묶여 있다
# ------------------------------------------------------------------------------
sw_glob_source_tree(list_editor_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
set(list_editor_all_source ${list_editor_source})

# 에디터 폴더는 층이고 아래 층은 위 층의 헤더를 include 하지 못한다. 층 표는 `Config/Rules/Layers/EditorLayers.toml` 이고
# configure 가 `EditorLayers.cmake` 로 옮긴다(`Scripts/generate/editor_layer_guards.py` — 표와 폴더가 어긋나면 거기서 멈춘다).
# 2) 가 층마다 부분(OBJECT 라이브러리)을 짓고, 부분마다 자기 층보다 위 층의 모든 헤더 자리에 `#error` 가드를 먼저 놓는다.
# EditorModule 자신은 `Source/Editor` 바로 아래 파일(셸 · 모든 매니저를 만드는 조립 파일)만 가진다.
include("${CMAKE_BINARY_DIR}/generated/sw/config/EditorLayers.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/Config/Rules/Layers/EditorLayers.toml")

# ImGui 를 모르는 층(모델: 에셋 · 커맨드 · 설정 · 로컬라이즈 · 버전 관리 · 에디터 작업 · 작업 공간)과, 뷰 층(Panels · Viewport)의 `Model` 폴더(`Panels/<패널>/Model` · `Viewport/Model`)는
# imgui 링크가 없는 부분(`*Model`)이 짓는다. 뷰 층 파일이 ImGui 를 쓰지 않게 되면 `Model` 폴더로 옮긴다(`git mv` + include 경로).
set(list_editor_model_layer Common/Asset Common/Commands Common/Config Common/Localization Common/Job Common/SourceControl Common/Workspace)

# EditorUITest(ImGui 컨텍스트만 있으면 도는 테스트)가 EditorModule 대신 직접 컴파일하는 에디터 파일. 이 파일들의 주인이 목록을 선언하고 테스트는 속성만 읽는다(`SW_EDITOR_UI_TEST_SOURCES`).
# 폴더(Common/Backend/Platform)는 폴더째 모아 새 플랫폼 백엔드가 저절로 따라오고(못 지으면 링크 오류로 드러난다), 폴더로 가를 수 없는 최상위 두 파일만 이름을 적는다 -
# 같은 폴더의 EditorUICaptureSubsystem · DrawSnapshotHandoff 는 엔진 밖 의존을 끌어 EditorUITest 가 받을 수 없고, 이 둘을 가르는 선언이 달리 없다. 이 둘이 이 목록의 유일한 손 입력이며,
# 없어지면 구성이 멈춘다. `Render/` 는 RHI 디바이스가 필요해 뺀다.
sw_glob_source_tree(list_editor_ui_test_source "${CMAKE_CURRENT_SOURCE_DIR}/Common/Backend/Platform/*.cpp")
list(APPEND list_editor_ui_test_source
	"${CMAKE_CURRENT_SOURCE_DIR}/Common/Backend/ScopedImGuiOSInputFilter.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Common/Backend/ImGuiKeyForward.cpp")
foreach(source IN LISTS list_editor_ui_test_source)
	if(NOT source IN_LIST list_editor_all_source)
		message(FATAL_ERROR "[EditorUITest] ${source} is not an Editor source (SW_EDITOR_UI_TEST_SOURCES in Source/Editor/CMakeLists.txt)")
	endif()
endforeach()
set_property(GLOBAL PROPERTY SW_EDITOR_UI_TEST_SOURCES "${list_editor_ui_test_source}")

# 층 하나의 소스(`<OUT>Source`)와 헤더(`<OUT>Header`, Source/Editor 기준 상대 경로). `Common` 은 바로 아래 파일만, `<root>` 는 Source/Editor 바로 아래 파일만.
function(sw_glob_editor_layer LAYER OUT)
	if(LAYER STREQUAL "<root>")
		set(layer_prefix "")
		set(glob_mode "")
	elseif(LAYER STREQUAL "Common")
		set(layer_prefix "Common/")
		set(glob_mode "")
	else()
		set(layer_prefix "${LAYER}/")
		set(glob_mode RECURSE)
	endif()
	sw_glob_source_tree(layer_source ${glob_mode} "${layer_prefix}*.cpp" "${layer_prefix}*.c" "${layer_prefix}*.h" "${layer_prefix}*.hpp")
	sw_glob_source_tree(layer_header ${glob_mode} RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${layer_prefix}*.h" "${layer_prefix}*.hpp" "${layer_prefix}*.inl")
	set(${OUT}Source ${layer_source} PARENT_SCOPE)
	set(${OUT}Header ${layer_header} PARENT_SCOPE)
endfunction()

set(list_editor_root_source "")
set(list_editor_part_source "")
set(list_editor_view_model_regex "")   # 뷰 층 안 `Model` 폴더의 절대 경로 정규식(코어 리플렉션 입력 · EditorModule 훑기 제외에 같이 쓴다)
set(editor_mvvm_view_count 0)       # MVVM View(뷰 층의 Model 밖 파일에서 `[panelViewExempt]` 를 뺀 것) 수. 아래 2-2) 의 층별 부분이 MVVM 가드와 함께 짓는다
set(list_editor_view_exempt_used "") # 파일 하나라도 뺀 빠짐 줄. 남은 줄은 낡은 줄로 멈춘다
foreach(layer_number IN LISTS SW_EDITOR_LAYER_LIST)
	set(editor_part_model_source_${layer_number} "")
	set(editor_part_view_source_${layer_number} "")
	set(editor_part_mvvm_view_source_${layer_number} "")
	foreach(layer IN LISTS SW_EDITOR_LAYER_${layer_number}_FOLDERS)
		string(MAKE_C_IDENTIFIER "${layer}" layer_key)
		sw_glob_editor_layer("${layer}" editor_layer_${layer_key})
		if(layer STREQUAL "<root>")
			list(APPEND list_editor_root_source ${editor_layer_${layer_key}Source})
		elseif(layer IN_LIST list_editor_model_layer)
			list(APPEND editor_part_model_source_${layer_number} ${editor_layer_${layer_key}Source})
		else()
			# 뷰 층 안의 `Model` 폴더(`Panels/<패널>/Model` · `Viewport/Model`)는 ImGui 를 모르는 헤드리스 파일이라 같은 층의 모델 부분이 짓는다.
			set(layer_model_source ${editor_layer_${layer_key}Source})
			set(layer_view_source ${editor_layer_${layer_key}Source})
			set(layer_model_regex "/Source/Editor/${layer}/([^/]+/)*Model/")
			if(NOT layer STREQUAL "Common")   # Common 은 바로 아래 파일만 가져(하위 폴더는 list_editor_model_layer 가 코어로 담는다) 여기 Model 폴더가 없다
				list(APPEND list_editor_view_model_regex "${layer_model_regex}")
			endif()
			list(FILTER layer_model_source INCLUDE REGEX "${layer_model_regex}")
			list(FILTER layer_view_source EXCLUDE REGEX "${layer_model_regex}")
			list(APPEND editor_part_model_source_${layer_number} ${layer_model_source})
			# `Model` 밖 파일은 모두 MVVM View 부분이 짓는다(2-2). 같은 층 가드와 모델 · 씬 헤더 가드를 함께 받는다. 빠짐 표(`[panelViewExempt]`)의 층 · 경로만 `EditorLayer<N>View` 로 간다.
			foreach(view_source IN LISTS layer_view_source)
				file(RELATIVE_PATH view_relative "${CMAKE_CURRENT_SOURCE_DIR}" "${view_source}")
				set(is_mvvm_view TRUE)
				if(layer IN_LIST SW_EDITOR_MVVM_VIEW_EXEMPT_LAYERS)
					set(is_mvvm_view FALSE)
					list(APPEND list_editor_view_exempt_used "${layer}")
				else()
					foreach(view_path IN LISTS SW_EDITOR_MVVM_VIEW_EXEMPT_PATHS)
						string(FIND "${view_relative}/" "${view_path}/" view_position)
						if(view_position EQUAL 0)
							set(is_mvvm_view FALSE)
							list(APPEND list_editor_view_exempt_used "${view_path}")
							break()
						endif()
					endforeach()
				endif()
				if(is_mvvm_view)
					list(APPEND editor_part_mvvm_view_source_${layer_number} "${view_source}")
					math(EXPR editor_mvvm_view_count "${editor_mvvm_view_count} + 1")
				else()
					list(APPEND editor_part_view_source_${layer_number} "${view_source}")
				endif()
			endforeach()
		endif()
	endforeach()
	list(APPEND list_editor_part_source ${editor_part_model_source_${layer_number}} ${editor_part_view_source_${layer_number}} ${editor_part_mvvm_view_source_${layer_number}})
endforeach()
if(editor_mvvm_view_count EQUAL 0)
	message(FATAL_ERROR "[Editor] no MVVM view sources (every view layer file is in EditorLayers.toml [panelViewExempt])")
endif()
# 어느 View 파일에도 닿지 않은 빠짐 줄(모델 층 · Model 폴더만 남은 경로)은 낡은 줄이다.
foreach(view_exempt IN LISTS SW_EDITOR_MVVM_VIEW_EXEMPT_LAYERS SW_EDITOR_MVVM_VIEW_EXEMPT_PATHS)
	if(NOT view_exempt IN_LIST list_editor_view_exempt_used)
		message(FATAL_ERROR "[Editor] EditorLayers.toml [panelViewExempt] '${view_exempt}' exempts no view file (model layer, Model folder only, or empty) - remove the row")
	endif()
endforeach()
set(list_editor_unassigned_source ${list_editor_source})
list(REMOVE_ITEM list_editor_unassigned_source ${list_editor_root_source} ${list_editor_part_source})
if(list_editor_unassigned_source)
	message(FATAL_ERROR "Editor sources outside every layer in EditorLayers.toml: ${list_editor_unassigned_source}")
endif()
set(list_editor_source ${list_editor_root_source})


# ------------------------------------------------------------------------------
# 2) 층마다 부분(`EditorLayer<N>Model` · `EditorLayer<N>View`): 오브젝트는 EditorModule DLL 안에 그대로 들어간다(`sw_add_module_part`).
#    a) 위 층 헤더 가드: 부분 N 은 층이 N 보다 큰 층의 헤더마다 같은 경로의 `#error` 파일을 자기 include 자리 맨 앞에 둔다. `Editor/Panels/X.h` 를
#       include 하면 진짜 헤더 대신 가드를 찾아 멈춘다(헤더를 거쳐 닿는 전이 include 도 같다). 가드 폴더는 `<빌드>/generated/sw/EditorLayerGuards/layer<N>`.
#       표의 `[prelude]` 헤더(위 층을 include 하지 않는 잎)는 어느 층에서나 쓰므로 가드를 놓지 않는다.
#    b) ImGui 를 모르는 `*Model`: vcpkg 는 모든 패키지 헤더를 한 include 자리에 두므로(DirectXTex · meshoptimizer 를 링크하면 imgui.h 도 보인다)
#       include 자리만으로는 막지 못한다. 그래서 ImGui 가 사용자 설정을 읽는 자리(`IMGUI_USER_CONFIG`, imgui.h 첫머리)에 #error 헤더를 준다.
#       imgui.h 를 거치는 헤더(implot · ImGuizmo · 노드 편집기 · 백엔드 포함)를 include 하면 컴파일이 멈춘다.
# ------------------------------------------------------------------------------

# `LAYER` 부분에 놓을 가드를 만든다(내용이 같으면 쓰지 않아 다시 짓지 않는다). 사라진 헤더의 가드는 지운다.
function(sw_add_editor_layer_guards PART LAYER)
	set(guard_root "${CMAKE_BINARY_DIR}/generated/sw/EditorLayerGuards/layer${LAYER}")
	set(list_new_guard "")
	foreach(upper_layer IN LISTS SW_EDITOR_LAYER_LIST)
		if(NOT upper_layer GREATER LAYER)
			continue()
		endif()
		foreach(layer IN LISTS SW_EDITOR_LAYER_${upper_layer}_FOLDERS)
			string(MAKE_C_IDENTIFIER "${layer}" layer_key)
			foreach(header IN LISTS editor_layer_${layer_key}Header)
				if("Editor/${header}" IN_LIST SW_EDITOR_PRELUDE_HEADERS)
					continue()
				endif()
				sw_write_layer_guard(list_new_guard "${guard_root}/Editor/${header}" "#error \"Editor folder '${layer}' (layer ${upper_layer}) cannot be included from layer ${LAYER} code. A lower layer must not see an upper layer: move what you need down, or invert the dependency.\"\n")
			endforeach()
		endforeach()
	endforeach()
	sw_apply_layer_guards(${PART} "${guard_root}" ${list_new_guard})
endfunction()

# ------------------------------------------------------------------------------
# 1-1) EditorCore: ImGui 를 모르는 층(`list_editor_model_layer`)의 오브젝트 — 모델 층이 ImGui 를 include 하면 컴파일이 멈춘다(위 `#error` 가드). 소비자는 EditorModule 이다.
#      소스 목록은 위 층 표 한 곳(`editor_part_model_source_<N>`)에서 나오고, 테스트는 손으로 나열하지 않는다(폴더에 파일을 더하면 둘 다 받는다).
#      - 층마다 부분(`EditorLayer<N>Model`)을 따로 짓는다 — 층 N 부분은 N 보다 위 층 헤더 자리에 `#error` 가드가 놓여 층 방향을 컴파일이 지킨다.
#      - 리플렉션(`EditorCoreReflect`)은 `list_editor_model_layer` 폴더와 뷰 층 `Model` 폴더의 REFLECT · ENUM 헤더 전부(위 `list_editor_reflect_core` - 입력을 폴더 정규식으로 못 정해 같은 조건으로 구성 때 모은다)의 `.gen.cpp` 를 한 번만 짓는다. 소비자는 이 헤더를 자기 리플렉션 입력에 넣지 않는다. EditorModule 은 이 폴더들을 자기 리플렉션 입력에서
#        뺀다(같은 `StaticType()` 이 두 곳에 정의되지 않게). FlagOps 우산과 gen 폴더는 `sw_link_editor_core` 가 소비자에게 같은 값으로 준다.
#      - 오브젝트는 EditorModule(Dev 의 SHARED) 이미지에 들어간다(`SW_EDITOR_EXPORTS` 로 지어 내보낸다). 에디터 쪽 단위 테스트(`Tests/`)는
#        `App --test-editor`(ctest `UnitTests.Editor`)가 창 · GPU 없이 돌린다. 배포 · 전용 서버에는 에디터가 없어 만들지 않는다.
# ------------------------------------------------------------------------------
set(editor_model_imgui_block "${CMAKE_BINARY_DIR}/generated/sw/EditorModelForbidsImGui.h")
file(GENERATE OUTPUT "${editor_model_imgui_block}" CONTENT
	"// EditorModel: generated - the editor model layer (Source/Editor/CMakeLists.txt list_editor_model_layer) must not include ImGui\n#error \"EditorModel (ImGui-free editor layer) includes an ImGui header. Move the ImGui code to a view file outside list_editor_model_layer.\"\n")
# 확장 모듈의 `Model` 폴더 부분(`sw_add_editor_extension` → `<확장>Model`)도 같은 헤더로 ImGui 를 막는다.
set_property(GLOBAL PROPERTY SW_EDITOR_MODEL_IMGUI_BLOCK "${editor_model_imgui_block}")

# EditorCore 에 속한 폴더의 정규식(후보 헤더의 절대 경로에 맞춘다). `list_editor_model_layer` 의 폴더만 만든다(층 표의 나머지는 코어 밖이다).
set(list_editor_core_regex "")
foreach(layer IN LISTS list_editor_model_layer)
	list(APPEND list_editor_core_regex "/Source/Editor/${layer}/")
endforeach()
list(JOIN list_editor_core_regex "|" editor_core_regex)
list(JOIN list_editor_view_model_regex "|" editor_view_model_regex)
# 코어 리플렉션이 받는 폴더 = 코어 폴더 + 뷰 층 `Model` 폴더. EditorModule 은 이 둘을 자기 훑기에서 뺀다.
set(editor_core_reflect_regex "${editor_core_regex}|${editor_view_model_regex}")

# REFLECT · ENUM 이 든 헤더 · .cpp(`sw_add_reflection_step` 의 자동 훑기와 같은 조건)를 모은다. 코어 리플렉션은 폴더 정규식 하나로 "코어 폴더 + 뷰 층 Model 폴더" 를 훑을 수 없어(CMake 정규식에 부정 전방탐색이 없다)
# 여기서 같은 조건으로 입력 목록을 만들어 명시한다 — 새 REFLECT 헤더는 구성 때 저절로 들어온다.
set(list_editor_reflect_core "")
set(list_editor_reflect_module "")
foreach(header IN LISTS list_editor_all_source)
	sw_is_reflection_input(reflected "${header}")
	if(NOT reflected)
		continue()
	endif()
	if(header MATCHES "${editor_core_reflect_regex}")
		list(APPEND list_editor_reflect_core "${header}")
	else()
		list(APPEND list_editor_reflect_module "${header}")
	endif()
endforeach()

# 코어(EditorCoreReflect)와 EditorModule 의 gen 이름 중복은 `sw_add_reflection_step` 의 전역 stem 레지스트리가 구성에서 막는다(cmake/Modules/Build/ReflectionCodeGen.cmake).

# 코어 부분 하나가 받는 공통 설정. EditorModule 과 같은 정의 · 로그 태그 · 유니티 묶음을 받아 DLL 에 들어가도 달라지지 않는다.
function(sw_configure_editor_core_target TARGET_NAME)
	target_compile_definitions(${TARGET_NAME} PRIVATE "SW_LOG_TAG=\"Editor\"" "SW_REGISTRAR_MODULE=\"${SW_TARGET_EDITOR_MODULE}\"" SW_MODULE_EXPORTS SW_EDITOR_EXPORTS)
	target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/Source")
	sw_apply_target_layer_guard(${TARGET_NAME} editor)
	target_link_libraries(${TARGET_NAME} PRIVATE Engine DevTools ModuleAPI Microsoft::DirectXTex astcenc etcpak cgltf meshoptimizer stb sw_global_options)
	set_target_properties(${TARGET_NAME} PROPERTIES
		FOLDER "Source/Editor"
		EXCLUDE_FROM_ALL ON
		POSITION_INDEPENDENT_CODE ON
		INTERPROCEDURAL_OPTIMIZATION FALSE)
	sw_configure_pch(${TARGET_NAME} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
	sw_set_unity_build(${TARGET_NAME})
endfunction()

# 코어 리플렉션이 만든 FlagOps 우산(`/FI`)과 gen 폴더를 TARGET_NAME 에 준다. PUBLIC 이면 TARGET_NAME 을 링크하는 쪽도 받는다.
function(sw_inherit_editor_core_reflection TARGET_NAME VISIBILITY)
	if(NOT TARGET EditorCoreReflect)
		return()
	endif()
	foreach(property COMPILE_OPTIONS INCLUDE_DIRECTORIES)
		get_target_property(list_value EditorCoreReflect INTERFACE_${property})
		if(list_value)
			set_property(TARGET ${TARGET_NAME} APPEND PROPERTY ${property} ${list_value})
			if(VISIBILITY STREQUAL "PUBLIC")
				set_property(TARGET ${TARGET_NAME} APPEND PROPERTY INTERFACE_${property} ${list_value})
			endif()
		endif()
	endforeach()
	add_dependencies(${TARGET_NAME} EditorCoreReflect_ReflectionGen)
endfunction()

# 소비자(EditorModule)가 코어를 받는다: 오브젝트를 링크하고, 리플렉션이 만든 FlagOps 우산(`/FI`)과 gen 폴더를 같은 값으로 준다.
# VISIBILITY 가 PUBLIC 이면 그 소비자를 링크하는 확장 모듈도 우산을 받는다(EditorModule 의 옛 리플렉션이 하던 일).
function(sw_link_editor_core TARGET_NAME VISIBILITY)
	get_property(list_core GLOBAL PROPERTY SW_EDITOR_CORE_TARGETS)
	if(NOT list_core)
		message(FATAL_ERROR "sw_link_editor_core(${TARGET_NAME}): EditorCore 가 만들어지지 않았다 (Source/Editor/CMakeLists.txt 가 먼저 구성돼야 한다)")
	endif()
	target_link_libraries(${TARGET_NAME} PRIVATE ${list_core})
	sw_inherit_editor_core_reflection(${TARGET_NAME} ${VISIBILITY})
endfunction()

# Model · ViewModel 이 View 를 모르게 한다(`EditorLayers.toml [modelViewExempt]`): 빠진 층 말고 모든 층에서 `Model` 폴더 밖 헤더마다 `#error` 가드를 두고 모든 `EditorLayer<N>Model` 부분이 받는다.
# 같은 층 패널 헤더는 층 가드에 걸리지 않아 따로 막는다. 전이 include 도 멈춘다. 확장 모듈의 Model 부분도 받는다(아래 전역 속성).
set(editor_model_view_guard_root "${CMAKE_BINARY_DIR}/generated/sw/EditorModelViewGuards")
set(list_model_view_guard "")
foreach(layer IN LISTS SW_EDITOR_MODEL_VIEW_GUARD_LAYERS)
	string(MAKE_C_IDENTIFIER "${layer}" layer_key)
	foreach(header IN LISTS editor_layer_${layer_key}Header)
		if(header MATCHES "(^|/)Model/" OR "Editor/${header}" IN_LIST SW_EDITOR_MODEL_VIEW_ALLOWED_HEADERS)
			continue()
		endif()
		sw_write_layer_guard(list_model_view_guard "${editor_model_view_guard_root}/Editor/${header}" "#error \"Editor model/view model (a Model folder file) cannot include the view header 'Editor/${header}' (Config/Rules/Layers/EditorLayers.toml [modelViewExempt] · [modelViewAllowed]). Queue a request the view applies, or move the shared value into a Model folder.\"\n")
	endforeach()
endforeach()
# 확장 모듈의 `Model` 폴더 부분(`sw_add_editor_extension` → `<확장>Model`)이 같은 가드 자리를 받고, 자기 모듈의 View 헤더 가드도 같은 자리에 쓴다(허용 표는 전역 속성으로 넘긴다).
set_property(GLOBAL PROPERTY SW_EDITOR_MODEL_VIEW_GUARD_ROOT "${editor_model_view_guard_root}")
set_property(GLOBAL PROPERTY SW_EDITOR_MODEL_VIEW_ALLOWED_HEADERS "${SW_EDITOR_MODEL_VIEW_ALLOWED_HEADERS}")

if(NOT SW_TARGET_TYPE STREQUAL "Server" AND NOT SW_STATIC_MODULES)
	set(list_editor_core_target "")

	# 리플렉션: 코어 헤더의 `.gen.cpp`. 입력은 폴더를 훑어 정한다(새 REFLECT 헤더를 손 목록에 빠뜨리는 일이 없다).
	if(NOT list_editor_reflect_core)
		# HEADERS 가 비면 sw_add_reflection_step 이 조용히 Source/Editor 전체를 훑는다 - 코어가 EditorModule 과 같은 타입을 두 번 정의하게 되므로 여기서 멈춘다.
		message(FATAL_ERROR "[Reflection] EditorCoreReflect: no REFLECT header found in the EditorCore folders (empty HEADERS would make sw_add_reflection_step scan every editor header)")
	endif()
	add_library(EditorCoreReflect OBJECT)
	sw_configure_editor_core_target(EditorCoreReflect)
	# 코어 오브젝트는 EditorModule 안에 들어간다(`sw_link_editor_core`) — 타입도 그 모듈로 오르고 내린다.
	sw_add_reflection_step(EditorCoreReflect
		MODULE ${SW_TARGET_EDITOR_MODULE}
		CONTENT_OWNER ${SW_TARGET_EDITOR_MODULE}
		HEADERS ${list_editor_reflect_core}
	)
	list(APPEND list_editor_core_target EditorCoreReflect)

	foreach(layer_number IN LISTS SW_EDITOR_LAYER_LIST)
		if(NOT editor_part_model_source_${layer_number})
			continue()
		endif()
		set(part EditorLayer${layer_number}Model)
		add_library(${part} OBJECT ${editor_part_model_source_${layer_number}})
		sw_configure_editor_core_target(${part})
		# 모델은 imgui 링크가 없다. vcpkg 는 모든 헤더를 한 include 자리에 두므로, ImGui 가 사용자 설정을 읽는 자리에 #error 를 건다.
		target_compile_definitions(${part} PRIVATE "IMGUI_USER_CONFIG=\"${editor_model_imgui_block}\"")
		sw_add_editor_layer_guards(${part} ${layer_number})
		sw_apply_layer_guards(${part} "${editor_model_view_guard_root}" ${list_model_view_guard})
		sw_inherit_editor_core_reflection(${part} PRIVATE)
		list(APPEND list_editor_core_target ${part})
	endforeach()
	set_property(GLOBAL PROPERTY SW_EDITOR_CORE_TARGETS "${list_editor_core_target}")
	# 모델 임포트의 메시 쪼개기(결정성 표시)는 표 `Config/Build/DeterministicSources.json` 이 정하고 그 파일을 짓는 부분에 걸린다.
endif()

# 정적 모듈 구성(배포 · 웹 · Android 개발)은 에디터(코어 포함)를 짓지 않는다 — 에디터는 동적으로 올리는 모듈이다. 소스 검사 게이트가 알도록 적는다(`sw_declare_excluded_sources`).
if(SW_STATIC_MODULES)
	sw_declare_excluded_sources(${list_editor_all_source})
	return()
endif()

# 배포본이 아니어도 프로젝트가 에디터 모듈을 끌 수 있다(매니페스트 `EditorModule.module.json`).
sw_skip_inactive_module(EditorModule skip_editor)
if(skip_editor)
	return()
endif()

# 뷰 코드가 링크하는 것(EditorModule 과 뷰 부분이 같은 목록을 쓴다).
set(list_editor_view_link Engine DevTools ModuleAPI imgui imgui_nodeeditor imguizmo implot Microsoft::DirectXTex astcenc etcpak cgltf meshoptimizer stb sw_graphics_libs)

sw_add_module_library(EditorModule
	KIND editor
	DEV_TYPE SHARED
	EXPORTS EDITOR
	LOG_TAG "Editor"
	FOLDER "Source/Editor"
	SOURCES ${list_editor_source}
	LINK_PRIVATE ${list_editor_view_link}
	# REFLECTION_HEADERS 를 주지 않는다 — 리플렉션 입력은 폴더를 훑어 REFLECT · ENUM 매크로가 있는 헤더로 정한다(손 목록에 빠뜨리면 StaticType 링크 오류).
	# 코어 폴더의 헤더는 뺀다 — 그쪽은 EditorCoreReflect 가 한 번만 짓는다(두 곳에 있으면 StaticType 이 중복 정의된다).
	REFLECTION_EXCLUDE "${editor_core_reflect_regex}"
)

# EditorCore 의 오브젝트와 FlagOps 우산을 받는다. View 부분은 이 파일이 끝날 때 이 타깃의 컴파일 옵션을 받는다(sw_add_module_part — DEFER).
sw_link_editor_core(EditorModule PUBLIC)

set(list_editor_part "")
foreach(layer_number IN LISTS SW_EDITOR_LAYER_LIST)
	if(editor_part_view_source_${layer_number})
		sw_add_module_part(EditorLayer${layer_number}View
			OWNER EditorModule
			SOURCES ${editor_part_view_source_${layer_number}}
			LINK ${list_editor_view_link}
		)
		sw_add_editor_layer_guards(EditorLayer${layer_number}View ${layer_number})
		if(TARGET EditorCoreReflect)
			add_dependencies(EditorLayer${layer_number}View EditorCoreReflect_ReflectionGen)
		endif()
		list(APPEND list_editor_part EditorLayer${layer_number}View)
	endif()
endforeach()

# ------------------------------------------------------------------------------
# 2-2) MVVM View 의 경계(`docs/agents/EditorUI.md` 'MVVM' 절): View(뷰 층의 `Model` 폴더 밖, 빠짐 표 `[panelViewExempt]` 제외)는 모델 · 씬 헤더를 include 하지 못한다.
#      표 `EditorLayers.toml` 의 `[panelViewGuard]`(Source 기준 정규식)에 맞는 헤더마다 `#error` 가드를 놓는다 — 값 · 창구 헤더(`[panelViewAllowed]`)만 뺀다.
#      층 가드와 같은 장치라 헤더를 거친 전이 include 도 멈춘다. View 는 층마다 부분(`EditorLayer<N>MVVMView`)이고 그 층 가드도 받는다(아직 옮기지 않은 같은 층 파일은 `EditorLayer<N>View`).
#      확장 모듈의 View 는 `sw_add_editor_extension( … PANEL_VIEW_SOURCES … )` 가 같은 가드 자리(전역 속성 SW_EDITOR_PANEL_VIEW_GUARD_ROOT)를 받는다.
#      언리얼 Slate 는 위젯이 모델을 바로 보지만, 유니티 UI Toolkit 바인딩처럼 View 는 ViewModel 값만 본다 — 목록 린트 대신 형식으로 막는다.
# ------------------------------------------------------------------------------
set(editor_panel_view_guard_root "${CMAKE_BINARY_DIR}/generated/sw/EditorPanelViewGuards")
set(list_panel_view_guard_glob "")
foreach(pattern IN LISTS SW_EDITOR_PANEL_VIEW_GUARD_REGEX SW_EDITOR_PANEL_VIEW_DEFAULT_GUARD_REGEX)
	if(NOT pattern MATCHES "^\\^([A-Za-z0-9_]+)/")
		message(FATAL_ERROR "[Editor] [panelViewGuard] pattern '${pattern}' must start with ^<top folder under Source>/")
	endif()
	list(APPEND list_panel_view_guard_glob "${CMAKE_SOURCE_DIR}/Source/${CMAKE_MATCH_1}/*.h" "${CMAKE_SOURCE_DIR}/Source/${CMAKE_MATCH_1}/*.hpp" "${CMAKE_SOURCE_DIR}/Source/${CMAKE_MATCH_1}/*.inl")
endforeach()
list(REMOVE_DUPLICATES list_panel_view_guard_glob)
sw_glob_source_tree(list_panel_view_guard_candidate RECURSE RELATIVE "${CMAKE_SOURCE_DIR}/Source" ${list_panel_view_guard_glob})
set(list_panel_view_guard "")
foreach(header IN LISTS list_panel_view_guard_candidate)
	if(header IN_LIST SW_EDITOR_PANEL_VIEW_ALLOWED_HEADERS)
		continue()
	endif()
	set(panel_view_guarded FALSE)
	foreach(pattern IN LISTS SW_EDITOR_PANEL_VIEW_GUARD_REGEX)
		if(header MATCHES "${pattern}")
			set(panel_view_guarded TRUE)
			break()
		endif()
	endforeach()
	# 기본 금지 폴더(허용 목록 방식) — 허용 폴더 접두(`[panelViewAllowedFolders]`)에 들지 않으면 막는다. 강한 금지(`patterns`)가 앞선다.
	if(NOT panel_view_guarded)
		foreach(pattern IN LISTS SW_EDITOR_PANEL_VIEW_DEFAULT_GUARD_REGEX)
			if(header MATCHES "${pattern}")
				set(panel_view_guarded TRUE)
				foreach(folder IN LISTS SW_EDITOR_PANEL_VIEW_ALLOWED_FOLDERS)
					string(FIND "${header}" "${folder}" folder_position)
					if(folder_position EQUAL 0)
						set(panel_view_guarded FALSE)
						break()
					endif()
				endforeach()
				break()
			endif()
		endforeach()
	endif()
	if(panel_view_guarded)
		sw_write_layer_guard(list_panel_view_guard "${editor_panel_view_guard_root}/${header}" "#error \"Editor panel view (MVVM View) cannot include the model/scene header '${header}' (Config/Rules/Layers/EditorLayers.toml [panelViewGuard] patterns · defaultGuard). Gather the value into the ViewState in the ViewModel, and call ViewModel commands to change things.\"
")
	endif()
endforeach()
foreach(layer_number IN LISTS SW_EDITOR_LAYER_LIST)
	if(NOT editor_part_mvvm_view_source_${layer_number})
		continue()
	endif()
	sw_add_module_part(EditorLayer${layer_number}MVVMView
		OWNER EditorModule
		SOURCES ${editor_part_mvvm_view_source_${layer_number}}
		LINK ${list_editor_view_link}
	)
	sw_add_editor_layer_guards(EditorLayer${layer_number}MVVMView ${layer_number})
	sw_apply_layer_guards(EditorLayer${layer_number}MVVMView "${editor_panel_view_guard_root}" ${list_panel_view_guard})
	# 화면 도구 등록 줄(`SW_EDITOR_VISUALIZER_TOOL`)은 이 표시가 있는 번역 단위에서만 컴파일된다 — 도구를 등록한 파일은 View 목록에 들어야 짓는다.
	target_compile_definitions(EditorLayer${layer_number}MVVMView PRIVATE SW_EDITOR_PANEL_VIEW=1 SW_DEV_COMMAND_REGISTRATION=0) # 명령 등록 줄(`SW_EDITOR_COMMAND` · `SW_DEV_COMMAND`)도 View 에서 짓지 못한다
	if(TARGET EditorCoreReflect)
		add_dependencies(EditorLayer${layer_number}MVVMView EditorCoreReflect_ReflectionGen)
	endif()
	list(APPEND list_editor_part EditorLayer${layer_number}MVVMView)
endforeach()
set_property(GLOBAL PROPERTY SW_EDITOR_PANEL_VIEW_GUARD_ROOT "${editor_panel_view_guard_root}")

# ------------------------------------------------------------------------------
# 2-1) 에디터 코드의 ImGui 입력 함수 금지(`docs/agents/EditorUI.md` 입력 절 — 형식이 먼저, 린트는 형식이 못 막는 `ImGuiIO` 필드 읽기만)
#      모든 뷰 부분(EditorLayer<N>View)과 루트(EditorModule), 에디터 확장 모듈(`sw_add_editor_extension`)이 imgui.h 끝(사용자 헤더 자리)에
#      `Common/Input/EditorImGuiInputGuard.h` 를 붙이고 사용 중단 경고를 오류로 올린다(`sw_apply_editor_input_guard`). 모델 부분은 ImGui 를 아예 include 하지 못한다.
#      받지 않는 곳은 어댑터 두 파일(SW_EDITOR_INPUT_ADAPTER=1)과 노드 캔버스 입구(SW_EDITOR_NODE_GRAPH_ADAPTER=1)뿐이고, 그 표시는 CMake 소스 속성만 준다.
# ------------------------------------------------------------------------------
foreach(layer_number IN LISTS SW_EDITOR_LAYER_LIST)
	foreach(view_part IN ITEMS EditorLayer${layer_number}View EditorLayer${layer_number}MVVMView)
		if(TARGET ${view_part})
			sw_apply_editor_input_guard(${view_part})
		endif()
	endforeach()
endforeach()
sw_apply_editor_input_guard(EditorModule)

# 에디터는 LTO 를 받지 않는다(링크 시간 — Tools/ 와 같은 이유).
set_target_properties(EditorModule ${list_editor_part} PROPERTIES INTERPROCEDURAL_OPTIMIZATION FALSE)   # EditorCore 부분은 만들 때 이미 껐다

# 확장 모듈은 에디터 헤더(Source/ 기준 경로)를 쓴다. ImGui 링크는 확장이 스스로 한다 — vcpkg imgui 는 정적이라 DLL 마다 사본이고 결속기가 컨텍스트를 맞춘다.
target_include_directories(EditorModule INTERFACE "${CMAKE_SOURCE_DIR}/Source")

# 에디터 빌드 단추(Build > Compile Editor)가 짓는 묶음 — EditorModule + 모든 확장 모듈(sw_add_editor_extension 이 의존을 더한다).
add_custom_target(EditorAll DEPENDS EditorModule)
set_target_properties(EditorAll PROPERTIES FOLDER "Source/Editor")
