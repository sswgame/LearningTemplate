# ==============================================================================
# @file cmake/Modules/Build/ModuleTypes.cmake
# @brief 매니페스트 종류마다의 모듈 만들기(키트 · 게임 · 개발 기능 · 에디터 확장)와 종류 하나를 모두 짓는 루프(sw_add_modules_of_type)
# @note 모듈의 이름 · 종류 · 의존 · 폴더는 매니페스트(`<모듈>.module.json`)가 정본이다. 여기는 이름을 받아 그 값을 묻는다(`SW_MODULE_<이름>_*`).
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ------------------------------------------------------------------------------
# sw_add_modules_of_type — 매니페스트 종류 TYPE(함수 머리의 표)의 모듈을 매니페스트 의존 순서로(동점은 이름 순) 모두 만든다. 꺼진 것은 종류 함수가 까닭을 적고 건너뛴다.
#   의존 순서인 이유: 키트가 매니페스트의 키트 의존 타깃을 링크한다(그 타깃이 먼저 있어야 한다).
#   모듈 폴더에는 매니페스트와 소스만 둔다. 매니페스트로 말할 수 없는 설정(서드파티 `find_package` · 더 붙일 정의)이 있는 모듈만 폴더에 CMakeLists.txt 를 두고 거기서
#   종류 함수를 부른다. 언리얼 UBT 는 모듈마다 `*.Build.cs` 를 두지만 거기에는 모듈 고유 의존이 있고, 여기서는 그 의존이 매니페스트에 있다.
#   부르는 CMakeLists 는 그 모듈 폴더들의 위 폴더에 있어야 한다(`add_subdirectory` 의 이진 폴더가 상대 경로로 정해진다).
# ------------------------------------------------------------------------------
function(sw_add_modules_of_type TYPE)
	# 종류 → 만드는 함수. 줄 하나가 종류 하나다 — 이 함수가 받는 종류는 이 표가 전부다.
	set(function_of_Kit sw_add_game_framework_kit)
	set(function_of_DevFeature sw_add_dev_feature)
	set(function_of_EditorExtension sw_add_editor_extension_internal)
	if(NOT DEFINED function_of_${TYPE})
		sw_log(Build FATAL_ERROR "sw_add_modules_of_type: 모르는 종류 '${TYPE}' — 이 함수의 표(function_of_<종류>)에 있는 종류를 준다")
	endif()
	get_property(list_module GLOBAL PROPERTY SW_MODULE_ORDER_${TYPE})
	foreach(module_name IN LISTS list_module)
		get_property(module_dir GLOBAL PROPERTY SW_MODULE_${module_name}_DIR)
		if(EXISTS "${module_dir}/CMakeLists.txt")
			add_subdirectory("${module_dir}")
		else()
			cmake_language(CALL ${function_of_${TYPE}} ${module_name})
		endif()
	endforeach()
endfunction()

# GameFramework 장르 키트 하나 — 모듈 폴더의 소스 전부. 리플렉션 헤더는 폴더를 재귀로 훑는다(키트 루트의 *.h 만 모으면 하위 폴더의 REFLECT() 가 조용히 빠진다).
function(sw_add_game_framework_kit KIT_NAME)
	# 꺼진 키트(프로젝트가 껐거나 이 플랫폼 · 구성에 없는 것)는 짓지 않는다 — 매니페스트(`<키트>.module.json`)가 정한다.
	sw_skip_inactive_module(${KIT_NAME} skip)
	if(skip)
		return()
	endif()
	get_property(module_dir GLOBAL PROPERTY SW_MODULE_${KIT_NAME}_DIR)
	sw_glob_source_tree(list_kit_source RECURSE "${module_dir}/*.cpp" "${module_dir}/*.c" "${module_dir}/*.h" "${module_dir}/*.hpp")
	sw_get_module_folder_regex(kit_directory_regex "${module_dir}") # 짝 `Test/Unit/` 의 하위 모듈 테스트도 함께 뺀다
	# 키트의 에디터 확장은 키트 폴더의 `Editor/` 에 있는 별도 모듈이다(Game_EditorPlugin_<이름>) — 키트 DLL(배포본 포함)에 섞지 않는다. 게임의 Editor/ 도 같다.
	# 키트 폴더 아래의 `Editor/` 만 본다 — 앵커 없는 `/Editor/` 는 저장소를 담은 상위 폴더 이름(`D:/Editor/…`)에도 맞아 소스를 모두 뺀다.
	list(FILTER list_kit_source EXCLUDE REGEX "${kit_directory_regex}/(.*/)?Editor/")
	# 장르 키트의 클라이언트 · 서버 몫은 키트 폴더 안 `Client/` · `Server/` 의 따로 짓는 모듈(Game_Client_<X> · Game_Server_<X>)이다 — 공유 키트 DLL 에 섞지 않는다
	# (섞으면 전용 서버 구성이 `Client/` 소스를 짓게 되어 `sw_require_built_sources` 가 멈춘다). 이 키트 폴더 바로 아래만 본다 — `…/Chat/Client/` 처럼
	# 그 폴더 자체가 모듈인 키트의 소스는 빼지 않는다.
	list(FILTER list_kit_source EXCLUDE REGEX "${kit_directory_regex}/(Client|Server)/") # 더 깊은 `Client/` · `Server/` 는 sw_add_module_library 가 대상 종류로 거른다
	# 키트는 개발 헤더 · DevTools 를 보지 않는다 — 키트의 개발 몫은 키트에 의존하는 개발 기능 DLL(`sw_add_dev_feature`, `Source/Dev/Features/<키트>/`)이다.
	sw_add_module_library(${KIT_NAME}
		DEV_TYPE SHARED
		EXPORTS GAME
		LOG_TAG "${KIT_NAME}"
		FOLDER "Source/Game/Framework/Kits"
		SOURCES ${list_kit_source}
		LINK_PUBLIC GameFramework Engine sw_public_source_includes
		REFLECTION_EXCLUDE "${kit_directory_regex}/(.*/)?Editor/|${kit_directory_regex}/(Client|Server)/"   # 리플렉션 자동 훑기도 하위 모듈 폴더를 넘지 않는다
	)
	# 매니페스트의 키트 의존(`_listDependency` 가운데 Kit)을 PUBLIC 으로 링크한다 — 서버 · 클라이언트 키트(Game_Server_<X> · Game_Client_<X>)가 같은 기능의
	# 런타임 키트(Game_<X>)와 Game_Server_OnlineCore 를 쓰는 자리. CMake 에 다시 적지 않는다(매니페스트가 원본, 에디터 확장 · 게임 모듈과 같은 방식).
	# 일반 import 다 — 모듈 호스트가 런타임 키트의 섀도 복사본에 세대 이름을 주고 이 키트 복사본의 import 이름을 그 이름으로 바꾼다
	# (`ModuleShadowCopy::writeShadowCopy`). 키트를 의존 순서로 만들므로(`sw_add_modules_of_type`) 의존 키트 타깃이 먼저 서 있다.
	sw_get_module_dependencies_of_type(${KIT_NAME} Kit list_kit_dependency)
	foreach(kit_dependency IN LISTS list_kit_dependency)
		if(NOT TARGET ${kit_dependency})
			get_property(dependency_reason GLOBAL PROPERTY SW_MODULE_${kit_dependency}_REASON)
			sw_log(Build FATAL_ERROR "sw_add_game_framework_kit(${KIT_NAME}): manifest dependency '${kit_dependency}' has no target (${dependency_reason})")
		endif()
		target_link_libraries(${KIT_NAME} PUBLIC ${kit_dependency})
	endforeach()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_game_module — 게임 팩 모듈 하나. 게임 폴더의 CMakeLists 한 줄(`sw_add_game_module(SWGame)`), 인자는 모듈 이름(엔진과의 계약 `SWGame`)이다.
#
# 타깃은 `SWGame_<게임>` 이고 산출물 · 매니페스트 · ABI 다이제스트는 모듈 이름 그대로(`SWGame`)다 — 핫 리로드 · 모듈 호스트는 모듈 이름으로 찾는다.
# 게임은 `SW_GAME_NAME`(Hub) 하나다. 동적 모듈 레지스트리에 들어가고(App 이 먼저 짓고 Shipping 이 정적으로 링크한다) `Bin/Modules/SWGame` 이다.
#   타깃 이름은 전역 속성 `SW_ACTIVE_GAME_TARGET` 에 둔다 — 링크 · 테스트 의존은 이 속성으로 묻는다(이름을 적지 않는다).
# 링크하는 키트는 게임의 해석된 의존 가운데 Kit 인 것이다(CMake 에 다시 적지 않는다). 키트 공유 모듈은 게임 매니페스트에 적지 않아도 의존이다(`module_manifest.add_game_kit_dependencies`).
# ------------------------------------------------------------------------------
function(sw_add_game_module MODULE_NAME)
	get_property(module_dir GLOBAL PROPERTY SW_MODULE_${MODULE_NAME}_DIR)
	get_filename_component(game_name "${module_dir}" NAME)
	set(target_name "${MODULE_NAME}_${game_name}")
	if(NOT game_name STREQUAL SW_GAME_NAME)
		sw_log(Build FATAL_ERROR "Games: Source/Game/Samples/${game_name} is not the game ${SW_GAME_NAME} - the only game is ${SW_GAME_NAME} (cmake/Modules/Config/GenerateConfigConstants.cmake)")
	endif()
	sw_get_module_dependencies_of_type(${MODULE_NAME} Kit list_kit)

	sw_glob_source_tree(list_game_source RECURSE "${module_dir}/*.cpp" "${module_dir}/*.c" "${module_dir}/*.h" "${module_dir}/*.hpp")
	# 게임의 에디터 확장(Editor/)은 따로 짓는 모듈이다(SWGameEditor). 게임 폴더 아래에 묶는다(키트와 같은 까닭).
	sw_get_module_folder_regex(game_directory_regex "${module_dir}")
	list(FILTER list_game_source EXCLUDE REGEX "${game_directory_regex}/(.*/)?Editor/")
	# 게임의 클라이언트 전용 소스(Client/ — 그리는 벤치 · UI 시연)는 전용 서버가, 서버 전용 소스(Server/)는 클라이언트 구성이 짓지 않는다(sw_add_module_library 가 구성의 표로 거른다).
	sw_add_module_library(${target_name}
		DEV_TYPE MODULE
		EXPORTS MODULE
		LOG_TAG "Game"
		FOLDER "Source/Game/Samples"
		SOURCES ${list_game_source}
		LINK_PRIVATE Engine GameFramework ${list_kit}
		REFLECTION_EXCLUDE "${game_directory_regex}/(.*/)?Editor/"
		MODULE_NAME ${MODULE_NAME}
		CONTENT_OWNER "game:${game_name}"
	)
	sw_link_dev_library(${target_name} DevTools)

	set_property(GLOBAL PROPERTY SW_ACTIVE_GAME_TARGET ${target_name})
endfunction()

# ------------------------------------------------------------------------------
# sw_add_dev_feature — 개발 기능 DLL 하나(`Source/Dev/Features/<이름>/` · GameFramework 의 개발 몫 `Source/Dev/Game/`, 매니페스트 종류 DevFeature).
#   DevTools(감시 값 · 개발 명령 · HUD 절 등록부 — 헤더는 `Interface/` 폴더만 본다)와 매니페스트 의존 가운데 키트 · GameFramework 를 링크한다(목록은 매니페스트가 원본, 에디터 확장과 같다).
#   키트의 개발 몫(감시 값 · 개발 명령)을 키트 DLL 밖에 두어 개발 구성의 키트 DLL 이 배포본과 같은 소스로 지어지고, 개발 몫만 따로 핫 리로드한다.
#   언리얼은 같은 자리를 런타임 모듈 안 `WITH_GAMEPLAY_DEBUGGER` 로 두지만, 여기는 모듈 단위 리로드가 있어 DLL 로 가른다.
#   바로 아래 `Client/` · `Server/` 에 매니페스트가 있으면 대상이 다른 개발 기능 DLL(`DevFeature_Client_<이름>`, 키트의 Game_Client_<X> 짝)이라 뺀다. 없으면 이 DLL 의 클라이언트 · 서버 몫이고
#   sw_add_module_library 가 구성의 표로 거른다(GameFrameworkDev 의 `Client/`).
#   LINK_PRIVATE · DEFINITIONS 는 그 기능만 더 쓰는 것(서드파티 · SW_TOOL_INTERNAL)이다.
#   그 둘이 없는 기능은 명령줄 정의가 같아 PCH 하나(`sw_dev_feature_pch`)를 나눠 쓴다. 있는 기능은 자기 PCH 를 굽는다.
# ------------------------------------------------------------------------------
function(sw_add_dev_feature DEV_FEATURE_NAME)
	cmake_parse_arguments(ARG "" "" "LINK_PRIVATE;DEFINITIONS" ${ARGN})
	sw_skip_inactive_module(${DEV_FEATURE_NAME} skip)
	if(skip)
		return()
	endif()
	get_property(module_dir GLOBAL PROPERTY SW_MODULE_${DEV_FEATURE_NAME}_DIR)
	sw_glob_source_tree(list_dev_feature_source RECURSE "${module_dir}/*.cpp" "${module_dir}/*.h")
	sw_get_module_folder_regex(dev_feature_directory_regex "${module_dir}") # 짝 `Test/Unit/` 의 하위 모듈 테스트도 함께 뺀다
	set(child_module_regex "")
	get_property(list_module_name GLOBAL PROPERTY SW_MODULE_NAMES)
	foreach(other_module IN LISTS list_module_name)
		get_property(other_module_dir GLOBAL PROPERTY SW_MODULE_${other_module}_DIR)
		foreach(target_folder Client Server)
			if(other_module_dir STREQUAL "${module_dir}/${target_folder}")
				list(APPEND child_module_regex "${dev_feature_directory_regex}/${target_folder}/")
			endif()
		endforeach()
	endforeach()
	list(JOIN child_module_regex "|" child_module_regex)
	if(child_module_regex)
		list(FILTER list_dev_feature_source EXCLUDE REGEX "${child_module_regex}")
	endif()
	set(list_dev_feature_cpp ${list_dev_feature_source})
	list(FILTER list_dev_feature_cpp INCLUDE REGEX "\\.cpp$")
	if(NOT list_dev_feature_cpp)
		# 등록할 것이 없는 개발 기능 DLL 은 빈 DLL 을 짓고 올린다 — 마지막 소스를 옮기면 폴더 · 매니페스트도 지운다
		sw_log(Build FATAL_ERROR "sw_add_dev_feature(${DEV_FEATURE_NAME}): ${module_dir} 에 .cpp 가 없다 — 빈 개발 기능 폴더와 매니페스트를 지운다")
	endif()
	sw_get_module_dependencies_of_type(${DEV_FEATURE_NAME} "Kit;GameFramework" list_linked_module)
	set(list_pch_option "")
	if(NOT ARG_DEFINITIONS AND NOT ARG_LINK_PRIVATE)
		set(list_pch_option PCH_OWNER sw_dev_feature_pch PCH_LINK DevTools Engine GameFramework)
	endif()
	sw_add_module_library(${DEV_FEATURE_NAME}
		DEV_TYPE MODULE
		EXPORTS MODULE # 내보내는 형식이 없다 — 정적 등록(`DevFeatureEntry` · `SW_DEV_COMMAND` · 감시 값)만 한다
		LOG_TAG "DevFeature"
		FOLDER "Source/Dev/Features"
		SOURCES ${list_dev_feature_source}
		LINK_PRIVATE DevTools Engine ${list_linked_module} ${ARG_LINK_PRIVATE}
		DEFINITIONS ${ARG_DEFINITIONS}
		REFLECTION_EXCLUDE "${child_module_regex}"
		${list_pch_option}
	)
endfunction()

# ------------------------------------------------------------------------------
# 에디터 확장 모듈(Game_EditorPlugin_<이름> · SWGameEditor) — Dev 전용 SHARED. EditorModule 을 링크하고(언리얼 <X>Editor 모듈이 UnrealEd 를 링크하는 것과 같다),
# 매니페스트의 의존 가운데 키트 · GameFramework 를 링크한다(목록을 CMake 에 다시 적지 않는다 — 매니페스트가 원본). ImGui 결속 소스를 만들어 넣는다
# (손으로 빠뜨릴 수 없게 — `cmake/Templates/EditorExtensionUIBinder.cpp.in`). 다시 로드되는 DLL(EditorModule · 키트)도 일반 import 다(모듈 호스트가 이름을 바꾼다).
#
#   `Model` 밖 .cpp 는 모두 MVVM 패널 View 다. 따로 부분(`<TARGET>PanelView`)으로 짓는다. 빠질 폴더 · 파일은 `EditorLayers.toml [extensionViewExempt]` 에 적는다
#   (손 목록이면 새 패널 파일이 목록에 오르기 전까지 View 로 세지 않는다).
#   `Model` 폴더 파일은 손으로 적지 않고 폴더로 골라 부분(`<TARGET>Model`)으로 짓는다(imgui 를 링크하지 않는다).
#   View · Model 의 include 경계(ImGui 포함)는 린트 `layers` 가 본다.
#   PCH 는 모든 확장의 모듈 · Model 이 하나(`sw_editor_extension_pch`), View 가 정의를 더한 하나(`sw_editor_view_pch`)를 나눠 쓴다.
# ------------------------------------------------------------------------------
function(sw_add_editor_extension_internal EXTENSION_NAME)
	get_property(module_dir GLOBAL PROPERTY SW_MODULE_${EXTENSION_NAME}_DIR)
	sw_glob_source_tree(list_extension_source RECURSE "${module_dir}/*.cpp" "${module_dir}/*.h")
	if(SW_STATIC_MODULES) # 에디터가 없는 구성(배포 · 웹 · Android 개발)
		sw_declare_excluded_sources(${list_extension_source})
		return()
	endif()
	sw_skip_inactive_module(${EXTENSION_NAME} skip)
	if(skip)
		return()
	endif()

	# View = `Model` 밖 .cpp 에서 테스트(SW_TEST_SOURCE_REGEX)와 빠짐 표의 이 모듈 줄을 뺀 것. 파일을 하나도 빼지 않은 줄은 낡은 줄이다.
	get_property(list_view_exempt GLOBAL PROPERTY SW_EDITOR_EXTENSION_VIEW_EXEMPT_PATHS)
	file(RELATIVE_PATH extension_relative "${CMAKE_SOURCE_DIR}/Source" "${module_dir}")
	set(list_panel_view_source "${list_extension_source}")
	list(FILTER list_panel_view_source INCLUDE REGEX "\\.cpp$")
	list(FILTER list_panel_view_source EXCLUDE REGEX "${SW_TEST_SOURCE_REGEX}")
	sw_escape_regex(source_root_regex "${SW_SOURCE_TREE_ROOT}")
	list(FILTER list_panel_view_source EXCLUDE REGEX "^${source_root_regex}/(.*/)?Model/")
	sw_remove_paths_under(list_panel_view_source list_view_exempt_used "${SW_SOURCE_TREE_ROOT}" "${list_view_exempt}" ${list_panel_view_source})
	foreach(view_exempt IN LISTS list_view_exempt)
		string(FIND "${view_exempt}/" "${extension_relative}/" own_position)
		if(own_position EQUAL 0 AND NOT view_exempt IN_LIST list_view_exempt_used)
			sw_log(Build FATAL_ERROR "sw_add_editor_extension_internal(${EXTENSION_NAME}): EditorLayers.toml [extensionViewExempt] '${view_exempt}' exempts no view .cpp (Model folder only, headers only, or empty) - remove the row")
		endif()
	endforeach()

	set(SW_EDITOR_EXTENSION_NAME ${EXTENSION_NAME})
	set(binder_source "${CMAKE_CURRENT_BINARY_DIR}/${EXTENSION_NAME}UIBinder.cpp")
	configure_file("${CMAKE_SOURCE_DIR}/cmake/Templates/EditorExtensionUIBinder.cpp.in" "${binder_source}" @ONLY)

	sw_get_module_dependencies_of_type(${EXTENSION_NAME} "Kit;GameFramework" list_linked_module)

	if(list_panel_view_source)
		list(REMOVE_ITEM list_extension_source ${list_panel_view_source}) # View 는 따로 부분이 짓는다(아래)
	endif()
	# `Model` 폴더 파일(Model · ViewModel)은 ImGui 를 막는 부분이 짓는다(아래).
	set(list_model_source "")
	foreach(source IN LISTS list_extension_source)
		file(RELATIVE_PATH source_relative "${module_dir}" "${source}")
		if(source_relative MATCHES "(^|/)Model/")
			list(APPEND list_model_source "${source}")
		endif()
	endforeach()
	if(list_model_source)
		list(REMOVE_ITEM list_extension_source ${list_model_source})
	endif()
	set(list_editor_link EditorModule Engine DevTools)
	set(list_editor_ui_link imgui implot imgui_nodeeditor)
	sw_add_module_library(${EXTENSION_NAME}
		DEV_TYPE SHARED
		EXPORTS MODULE_SHARED
		LOG_TAG "${EXTENSION_NAME}"
		FOLDER "Source/EditorExtensions"
		SOURCES ${list_extension_source} "${binder_source}"
		LINK_PRIVATE ${list_editor_link} ${list_linked_module} ${list_editor_ui_link}
		PCH_OWNER sw_editor_extension_pch
		PCH_LINK ${list_editor_link} GameFramework ${list_editor_ui_link}
	)
	if(list_panel_view_source)
		sw_add_module_part(${EXTENSION_NAME}PanelView
			OWNER ${EXTENSION_NAME}
			SOURCES ${list_panel_view_source}
			LINK ${list_editor_link} ${list_linked_module} ${list_editor_ui_link}
			DEFINITIONS ${SW_EDITOR_VIEW_DEFINITIONS}
			PCH_OWNER sw_editor_view_pch
		)
	endif()
	if(list_model_source)
		# 에디터 Model 과 같이 imgui 를 링크하지 않는다. ImGui 헤더에 닿는 것은 린트 `layers` 가 막는다(입력 금지 헤더는 그래서 필요 없다).
		sw_add_module_part(${EXTENSION_NAME}Model
			OWNER ${EXTENSION_NAME}
			SOURCES ${list_model_source}
			LINK ${list_editor_link} ${list_linked_module}
		)
	endif()
	add_dependencies(EditorAll ${EXTENSION_NAME})
endfunction()
