# ==============================================================================
# @file cmake/Modules/Build/ModuleLibrary.cmake
# @brief 모듈 라이브러리 뼈대 — 엔진 모듈 하나(sw_add_module_library) · 엔진 계열 공유 라이브러리(sw_add_engine_library) · 모듈의 부분(sw_add_module_part · 층 부분) · 출력 폴더
# @note 종류마다 다른 것(키트 · 게임 · 개발 기능 · 에디터 확장)은 ModuleTypes.cmake, RHI 백엔드 모듈은 RHIBackends.cmake 다.
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# MVVM 패널 View 부분(에디터 모듈 · 에디터 확장)의 정의. View 에서는 명령 등록 줄(`SW_EDITOR_COMMAND` · `SW_DEV_COMMAND`)을 짓지 못하고
# 화면 도구 등록 줄(`SW_EDITOR_VISUALIZER_TOOL`)은 View 에서만 짓는다.
set(SW_EDITOR_VIEW_DEFINITIONS SW_EDITOR_PANEL_VIEW=1 SW_DEV_COMMAND_REGISTRATION=0)

# 모듈 타깃의 런타임 출력 폴더는 `sw_get_module_output_dir`(ModuleOutputs.cmake)가 매니페스트 종류로 정한다. SHARED/MODULE 은 플랫폼에 따라
# LIBRARY 출력(Lib/)으로 갈 수 있어 둘 다 정한다. `$<0:>` 는 OutputLayout 과 같다.
# vcpkg 의 applocal 이 `Bin/Modules` 의 이미지 옆에 서드파티 DLL 을 복사하지 않게 하고, 같은 일을 이미지마다 스테이지 폴더에서 해 `Bin/ThirdParty` 로 옮긴다
# (`DeployModuleRuntimeDLLs.cmake`). 서드파티 DLL 은 `Bin/ThirdParty` 에 한 벌이다 — 부트스트랩 · 로더가 그 폴더를 사용자 폴더로 등록하고
# (`AddDllDirectory`) 이미지를 `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | DEFAULT_DIRS` 로 올린다. vcpkg 의 `add_library` 래퍼는 타깃을 만드는 순간
# `VCPKG_APPLOCAL_DEPS` 를 읽으므로 타깃을 만드는 쪽(`sw_add_bin_library`)이 그 순간만 끈다.
# 스크립트는 옮길 것이 없는 이미지(서드파티 DLL 을 import 하지 않는 키트 · 개발 기능 대부분, import 하는 DLL 이 이미 `Bin/ThirdParty` 에 있는 이미지)에서
# vcpkg 를 띄우지 않고 끝난다(`sw_check_image_imports_copied`).
function(sw_deploy_module_runtime_dlls_internal TARGET_NAME)
	if(NOT WIN32 OR NOT DEFINED Z_VCPKG_EXECUTABLE OR NOT DEFINED VCPKG_INSTALLED_DIR)
		return()
	endif()
	add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
		COMMAND "${CMAKE_COMMAND}"
			"-DMODULE_FILE=$<TARGET_FILE:${TARGET_NAME}>"
			"-DSTAGE_DIR=${SW_INTERMEDIATE_DIR}/ModuleRuntimeStage/${TARGET_NAME}"
			"-DBIN_DIR=${CMAKE_BINARY_DIR}/Bin/${SW_THIRD_PARTY_FOLDER_NAME}"
			"-DVCPKG_EXECUTABLE=${Z_VCPKG_EXECUTABLE}"
			"-DINSTALLED_BIN_DIR=${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}$<$<CONFIG:Debug>:/debug>/bin"
			-P "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/DeployModuleRuntimeDLLs.cmake"
		VERBATIM
	)
endfunction()

# TARGET_NAME 의 산출물을 `Bin/Modules/<성격>` 에 둔다. 모듈 이름이 타깃 이름과 다르면(게임 `SWGame_<게임>` → `SWGame`) 둘째 인자로 준다.
function(sw_set_module_bin_output TARGET_NAME)
	set(module_name ${TARGET_NAME})
	if(ARGC GREATER 1)
		set(module_name ${ARGV1})
	endif()
	sw_get_module_group(${module_name} group)
	sw_get_module_output_dir(${module_name} output_dir)
	set_target_properties(${TARGET_NAME} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${output_dir}$<0:>"
		LIBRARY_OUTPUT_DIRECTORY "${output_dir}$<0:>"
		ARCHIVE_OUTPUT_DIRECTORY "${SW_LINK_LIBRARY_DIR}/${group}$<0:>"
	)
	# 링크 PDB 도 같은 이름의 하위 폴더다(OutputLayout.cmake). 구성별 변수가 구성별 속성을 채우므로 그 속성까지 덮는다.
	if(CMAKE_PDB_OUTPUT_DIRECTORY)
		foreach(config_suffix "" _DEBUG _RELEASE)
			set_target_properties(${TARGET_NAME} PROPERTIES PDB_OUTPUT_DIRECTORY${config_suffix} "${CMAKE_PDB_OUTPUT_DIRECTORY}/${group}$<0:>")
		endforeach()
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_bin_library — 이 트리의 라이브러리 하나를 만든다(`add_library` 를 직접 부르지 않는 자리: 모듈 팩토리 · Engine 계열 · 프로그램 모듈 · 호스트 코드 이미지).
#   STATIC 이 아니면 vcpkg applocal 을 그 순간만 끄고 서드파티 DLL 을 `Bin/ThirdParty` 로 모은다(`sw_deploy_module_runtime_dlls_internal`). ASan 구성처럼 applocal 이
#   처음부터 꺼진 구성은 서드파티 DLL 을 구성 때 복사하므로 모으지 않는다(Sanitizer.cmake).
#   출력 폴더는 부르는 쪽이 정한다(`sw_set_module_bin_output` — 모듈 이름이 타깃 이름과 다를 수 있다).
# ------------------------------------------------------------------------------
function(sw_add_bin_library TARGET_NAME LIB_TYPE)
	set(stage_runtime_dlls OFF)
	if(VCPKG_APPLOCAL_DEPS AND NOT LIB_TYPE STREQUAL "STATIC")
		set(VCPKG_APPLOCAL_DEPS OFF)
		set(stage_runtime_dlls ON)
	endif()
	add_library(${TARGET_NAME} ${LIB_TYPE} ${ARGN})
	if(stage_runtime_dlls)
		sw_deploy_module_runtime_dlls_internal(${TARGET_NAME})
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_engine_library — 매니페스트가 없는 엔진 계열 라이브러리 하나(Engine · DevTools · GameHost). 이름은 이 선언 줄에서 `SW_ENGINE_LIBRARY_NAMES` 로 읽힌다(ModuleOutputs.cmake) — 글자로 적는다.
#   동적 모듈 구성은 SHARED(정적 등록 · 상태가 이미지 하나에 한 벌), 정적 모듈 구성(SW_STATIC_MODULES)은 STATIC 이다.
#   유니티 묶음 · 리플렉션은 소스가 다 붙은 뒤 부르는 쪽이 건다(`sw_set_unity_build` · `sw_add_reflection_step`).
#
#   EXPORTS     ENGINE | DEV_TOOLS | GAMEHOST   내보내기 매크로(`sw_configure_dll_exports`)
#   FOLDER      IDE 폴더
#   LOG_TAG     로그 태그(기본 타깃 이름)
#   SOURCES · LINK_PUBLIC · LINK_PRIVATE · DEFINITIONS   LINK_PRIVATE 끝에 sw_global_options 가 붙고 DEFINITIONS 는 PRIVATE 다
# ------------------------------------------------------------------------------
function(sw_add_engine_library TARGET_NAME)
	cmake_parse_arguments(ARG "" "EXPORTS;FOLDER;LOG_TAG" "SOURCES;LINK_PUBLIC;LINK_PRIVATE;DEFINITIONS" ${ARGN})
	if(SW_STATIC_MODULES)
		set(lib_type STATIC)
	else()
		set(lib_type SHARED)
	endif()
	sw_add_bin_library(${TARGET_NAME} ${lib_type} ${ARG_SOURCES})
	sw_keep_import_library_if_unchanged(${TARGET_NAME})
	sw_set_module_bin_output(${TARGET_NAME})
	set_target_properties(${TARGET_NAME} PROPERTIES FOLDER "${ARG_FOLDER}")
	target_link_libraries(${TARGET_NAME} PUBLIC ${ARG_LINK_PUBLIC} PRIVATE ${ARG_LINK_PRIVATE} sw_global_options)
	sw_set_target_identity(${TARGET_NAME} LOG_TAG "${ARG_LOG_TAG}")
	target_compile_definitions(${TARGET_NAME} PRIVATE ${ARG_DEFINITIONS})
	sw_configure_dll_exports(${TARGET_NAME} ${lib_type} ${ARG_EXPORTS})
	sw_configure_pch(${TARGET_NAME} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
endfunction()

# 키트 라이브러리의 컴파일 설정. 키트는 명령줄 정의가 서로 같아야 PCH 하나(`sw_kit_pch`)를 나눠 쓴다 — 타깃 고유 정의는 강제 포함 헤더로 준다.
# 자동 정의 `<타깃>_EXPORTS` 는 아무도 쓰지 않아 끈다.
function(sw_configure_kit_module_compile_internal TARGET_NAME LIB_TYPE LOG_TAG MODULE_NAME DEFINITIONS)
	set_target_properties(${TARGET_NAME} PROPERTIES DEFINE_SYMBOL "")
	if(DEFINITIONS)
		target_compile_definitions(${TARGET_NAME} PRIVATE ${DEFINITIONS})
	endif()
	set(list_target_defs_option LOG_TAG "${LOG_TAG}" AUTO_REGISTER_MODULE "${MODULE_NAME}")
	# 키트 매크로는 모든 키트 TU · 링크한 쪽이 명령줄에서 같은 값(가져오기, 정적 구성은 기본값)으로 받는다. 키트 PCH 하나를 나눠 쓰려면 명령줄 정의가 같아야 한다.
	sw_get_dll_api_macros(list_kit_macro KIT)
	if(LIB_TYPE STREQUAL "SHARED")
		# 키트 TU 의 `SW_GAME_API` 는 가져오기다. 내보내기면 include 한 Base 선언까지 dllexport 로 풀린다.
		# 자기 몫만 강제 포함 헤더가 내보내기로 덮고, 그 몫은 매니페스트 `_listTarget` 이 정한다(언리얼 `<MODULE>_API` 가 `.Build.cs` 선언에서 나오는 것과 같은 자리).
		# Server 뿐이면 `SW_KIT_SERVER_API`, Client 뿐이면 `SW_KIT_CLIENT_API`, 그 밖(런타임 키트)은 `SW_KIT_API` 다. 서버 · 클라이언트 키트가 include 한
		# 런타임 키트 헤더(`SW_KIT_API`)는 dllimport 로 남아 런타임 키트 클래스를 다시 내보내지 않는다.
		# 다른 서버 키트가 링크하는 `Game_Server_OnlineCore` 는 자기 매크로(`SW_ONLINE_CORE_SERVER_API`)다. `SW_KIT_SERVER_API` 를 같이 쓰면 그것을 include 한
		# 서버 키트 TU 에서 OnlineCore 클래스가 dllexport 로 풀린다(같은 까닭).
		# 같은 장르의 키트가 include 하는 장르 바탕 키트(`Game_<장르>Base`)도 같은 까닭으로 `SW_KIT_BASE_*` 다. 키트는 제 장르 바탕 하나만 의존하므로 바탕마다 나누지 않는다.
		get_property(list_module_target GLOBAL PROPERTY SW_MODULE_${MODULE_NAME}_TARGETS)
		if(MODULE_NAME STREQUAL "Game_Server_OnlineCore")
			list(APPEND list_target_defs_option EXPORT_API SW_ONLINE_CORE_SERVER_API)
		elseif(MODULE_NAME MATCHES "^Game_Client_[A-Za-z0-9]+Base$")
			list(APPEND list_target_defs_option EXPORT_API SW_KIT_BASE_CLIENT_API SW_KIT_BASE_CLIENT_API_EXTERN_TEMPLATE)
		elseif(MODULE_NAME MATCHES "^Game_[A-Za-z0-9]+Base$")
			list(APPEND list_target_defs_option EXPORT_API SW_KIT_BASE_API SW_KIT_BASE_API_EXTERN_TEMPLATE)
		elseif(list_module_target STREQUAL "Server")
			list(APPEND list_target_defs_option EXPORT_API SW_KIT_SERVER_API SW_KIT_SERVER_API_EXTERN_TEMPLATE)
		elseif(list_module_target STREQUAL "Client")
			list(APPEND list_target_defs_option EXPORT_API SW_KIT_CLIENT_API)
		else()
			list(APPEND list_target_defs_option EXPORT_API SW_KIT_API SW_KIT_API_EXTERN_TEMPLATE)
		endif()
		sw_get_dll_api_definitions(list_kit_definition IMPORT ${list_kit_macro})
	else()
		sw_get_dll_api_definitions(list_kit_definition DEFAULT ${list_kit_macro})
	endif()
	target_compile_definitions(${TARGET_NAME} PUBLIC ${list_kit_definition})
	sw_set_target_defs_header(${TARGET_NAME} ${list_target_defs_option})
	sw_add_shared_pch_owner(sw_kit_pch "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h"
		LINK GameFramework Engine sw_public_source_includes sw_global_options DEFINITIONS ${list_kit_definition})
endfunction()

# 개발 기능 · 에디터 확장의 컴파일 설정. 키트처럼 타깃 고유 값(로그 태그 · 등록 이름)은 강제 포함 헤더로 주고 명령줄 정의를 같게 해 PCH 하나(OWNER_NAME)를 나눠 쓴다.
# 키트 매크로는 키트에 의존하는 타깃만 링크로 받으므로 모든 타깃과 소유자에 같이 준다(키트 헤더만 읽는다). 소유자는 LIST_PCH_LINK 의 정의 · include 자리 · 옵션을 받는다.
function(sw_configure_loaded_module_compile_internal TARGET_NAME LIB_TYPE EXPORTS LOG_TAG MODULE_NAME OWNER_NAME LIST_PCH_LINK)
	set_target_properties(${TARGET_NAME} PROPERTIES DEFINE_SYMBOL "") # 자동 정의 `<타깃>_EXPORTS` 는 타깃마다 다르고 아무도 쓰지 않는다
	set(kit_macro_mode IMPORT)
	set(list_entry_marker SW_MODULE_EXPORTS) # 타깃은 `sw_configure_dll_exports` 가 받는다. 소유자에도 같이 있어야 명령줄 정의가 같다
	if(LIB_TYPE STREQUAL "STATIC")
		set(kit_macro_mode DEFAULT)
		set(list_entry_marker "")
	endif()
	sw_get_dll_api_macros(list_kit_macro KIT)
	sw_get_dll_api_definitions(list_kit_definition ${kit_macro_mode} ${list_kit_macro})
	target_compile_definitions(${TARGET_NAME} PRIVATE ${list_kit_definition})
	sw_configure_dll_exports(${TARGET_NAME} ${LIB_TYPE} ${EXPORTS})
	sw_set_target_defs_header(${TARGET_NAME} LOG_TAG "${LOG_TAG}" AUTO_REGISTER_MODULE "${MODULE_NAME}")
	sw_add_shared_pch_owner(${OWNER_NAME} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h"
		LINK ${LIST_PCH_LINK} sw_global_options DEFINITIONS ${list_kit_definition} ${list_entry_marker})
endfunction()

# 모듈의 PCH 소유자 BASE_NAME 에 부분만의 정의(ARGN)를 더한 소유자 OWNER_NAME. 링크 · 정의는 BASE_NAME 의 값을 읽어 두 곳에 적지 않는다.
function(sw_add_variant_pch_owner_internal OWNER_NAME BASE_NAME)
	get_target_property(list_base_link ${BASE_NAME} LINK_LIBRARIES)
	get_target_property(list_base_definition ${BASE_NAME} COMPILE_DEFINITIONS)
	sw_add_shared_pch_owner(${OWNER_NAME} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h"
		LINK ${list_base_link} DEFINITIONS ${list_base_definition} ${ARGN})
endfunction()

# ------------------------------------------------------------------------------
# sw_add_module_library — 엔진 모듈 라이브러리 하나(RHI 백엔드 · 키트 · 게임 · GameFramework · 에디터)
#
# 모듈마다 다른 것만 받고 나머지는 여기서 정한다(언리얼 ModuleRules 의 기본값 자리). 꺼진 모듈 건너뛰기(`sw_skip_inactive_module`)는
# 부르는 쪽이 먼저 한다 — 함수는 부른 쪽을 return 시킬 수 없다.
# 종류(rhi | kit | game | gameframework | editor | editorextension)는 인자로 받지 않고 매니페스트 `_type` 를 소문자로 읽는다 — 같은 사실을 호출과
# 매니페스트 두 곳에 적으면 어긋나도 아무도 모른다(언리얼 `.uplugin` 의 모듈 `Type` 이 한 곳인 것과 같다).
#
#   DEV_TYPE    SHARED | MODULE                              동적 모듈 구성의 라이브러리 종류. 정적 모듈 구성(SW_STATIC_MODULES — 배포 · 웹 · Android 개발)은 늘 STATIC 이다
#   EXPORTS     GAME | MODULE | MODULE_SHARED | EDITOR   내보내기 매크로(`sw_configure_dll_exports`)
#   LOG_TAG     로그 태그(SW_LOG_TAG)
#   FOLDER      IDE 폴더
#   SOURCES     소스
#   LINK_PUBLIC · LINK_PRIVATE   링크(PRIVATE 끝에 sw_global_options 가 붙는다)
#   DEFINITIONS 더 붙일 PRIVATE 정의
#   REFLECTION_HEADERS  리플렉션 입력 헤더. 비우면 폴더를 재귀로 훑는다(`sw_add_reflection_step` 자동 훑기)
#   REFLECTION_EXCLUDE  자동 훑기에서 뺄 경로 정규식(하위 폴더의 다른 모듈 — 키트 · 게임의 `Editor/`, 모듈 폴더에 묶은 절대 경로 꼴)
#   NO_REFLECTION       리플렉션 단계를 두지 않는다(RHI 백엔드)
#   NO_REGISTRY         동적 모듈 레지스트리에 넣지 않는다 — App 이 `Bin/Modules` 에서 올리지 않는 게임 팩(`sw_add_game_module`, 활성 게임이 아닌 것)
#   MODULE_NAME         매니페스트 · 산출물 · ABI 다이제스트 · 리플렉션 타입의 모듈 이름(기본 타깃 이름) — 게임은 타깃 `SWGame_<게임>`, 모듈 `SWGame` 이다
#   CONTENT_OWNER       콘텐츠 모듈 검사에서 이 모듈 타입의 주인(기본 MODULE_NAME) — 게임은 이름이 모두 SWGame 이라 `game:<폴더>` 로 가른다
#   PCH_OWNER · PCH_LINK  나눠 쓰는 PCH 소유자 이름과 그 소유자가 링크할 공통 라이브러리(개발 기능 · 에디터 확장). 명령줄 정의가 소유자와 같은 타깃에만 준다.
#                       키트 · 게임의 소유자는 여기서 정한다. 리플렉션 파서도 같은 소유자의 PCH 를 읽는다(게임 제외).
# ------------------------------------------------------------------------------
function(sw_add_module_library TARGET_NAME)
	cmake_parse_arguments(ARG "NO_REFLECTION;NO_REGISTRY" "DEV_TYPE;EXPORTS;LOG_TAG;FOLDER;REFLECTION_EXCLUDE;MODULE_NAME;CONTENT_OWNER;PCH_OWNER"
		"SOURCES;LINK_PUBLIC;LINK_PRIVATE;DEFINITIONS;REFLECTION_HEADERS;PCH_LINK" ${ARGN})

	if(NOT ARG_DEV_TYPE MATCHES "^(SHARED|MODULE)$")
		sw_log(Build FATAL_ERROR "sw_add_module_library(${TARGET_NAME}): DEV_TYPE 는 SHARED | MODULE 이다 (받은 값: ${ARG_DEV_TYPE})")
	endif()
	if(SW_STATIC_MODULES)
		set(lib_type STATIC)
	else()
		set(lib_type ${ARG_DEV_TYPE})
	endif()
	if(NOT ARG_MODULE_NAME)
		set(ARG_MODULE_NAME ${TARGET_NAME})
	endif()
	get_property(manifest_type GLOBAL PROPERTY SW_MODULE_${ARG_MODULE_NAME}_TYPE)
	if(NOT manifest_type)
		sw_log(Build FATAL_ERROR "sw_add_module_library(${TARGET_NAME}): module '${ARG_MODULE_NAME}' has no manifest type - add ${ARG_MODULE_NAME}.module.json with \"_type\"")
	endif()
	string(TOLOWER "${manifest_type}" ARG_TYPE)
	if(NOT ARG_CONTENT_OWNER)
		set(ARG_CONTENT_OWNER ${ARG_MODULE_NAME})
	endif()
	# 게임 팩끼리 PCH 하나(`sw_game_pch`)를 나눠 쓴다 — 명령줄 정의가 같아야 하므로 Dev · clang-cl · PCH 켬일 때만(키트의 `sw_kit_pch` 와 같은 장치).
	set(share_game_pch OFF)
	if(ARG_TYPE STREQUAL "game" AND SW_ENABLE_PCH AND MSVC AND NOT lib_type STREQUAL "STATIC")
		set(share_game_pch ON)
	endif()

	# 이 구성이 짓지 않는 소스(배포의 개발 전용, 반대쪽 대상 전용, 다른 플랫폼 폴더)는 모든 모듈이 구성의 표로 거른다(GameFramework · 키트 · 게임 · 에디터 확장 · RHI).
	sw_filter_configuration_sources(ARG_SOURCES)
	sw_add_bin_library(${TARGET_NAME} ${lib_type} ${ARG_SOURCES}) # 서드파티 DLL 은 `Bin/ThirdParty` 로 모은다
	sw_keep_import_library_if_unchanged(${TARGET_NAME})
	get_property(module_dir GLOBAL PROPERTY SW_MODULE_${ARG_MODULE_NAME}_DIR)
	set_target_properties(${TARGET_NAME} PROPERTIES FOLDER "${ARG_FOLDER}" SW_MODULE_FOLDER "${module_dir}") # 타깃의 SOURCE_DIR 은 모듈 폴더가 아니라 종류 루프를 도는 CMakeLists 의 폴더다
	if(NOT ARG_MODULE_NAME STREQUAL TARGET_NAME)
		set_target_properties(${TARGET_NAME} PROPERTIES OUTPUT_NAME "${ARG_MODULE_NAME}")
	endif()
	if(ARG_TYPE MATCHES "^(gameframework|kit|game)$")
		sw_enable_undefined_template_error(${TARGET_NAME}) # 부분(GameFramework 층)보다 먼저 — 부분이 옵션을 복사한다
	endif()
	if(ARG_LINK_PUBLIC)
		target_link_libraries(${TARGET_NAME} PUBLIC ${ARG_LINK_PUBLIC})
	endif()
	target_link_libraries(${TARGET_NAME} PRIVATE ${ARG_LINK_PRIVATE} sw_global_options)
	set(list_identity_definition "SW_LOG_TAG=\"${ARG_LOG_TAG}\"" "SW_GAME_AUTO_REGISTER_MODULE=\"${ARG_MODULE_NAME}\"")
	set(pch_owner "") # 비면 이 타깃이 자기 PCH 를 굽는다
	if(ARG_TYPE STREQUAL "kit")
		sw_configure_kit_module_compile_internal(${TARGET_NAME} ${lib_type} "${ARG_LOG_TAG}" ${ARG_MODULE_NAME} "${ARG_DEFINITIONS}")
		set(pch_owner sw_kit_pch)
	elseif(share_game_pch)
		set(pch_owner sw_game_pch)
		# 자동 정의 `<타깃>_EXPORTS`(`SWGame_<게임>_EXPORTS`)는 게임마다 달라 PCH 를 나눌 수 없고 아무도 쓰지 않는다.
		set_target_properties(${TARGET_NAME} PROPERTIES DEFINE_SYMBOL "")
		# 키트를 링크하는 게임 모듈은 키트 타깃의 PUBLIC 키트 매크로(가져오기)를 물려받는다. 게임 PCH 와 게임 TU 의 명령줄 정의가 같아야
		# 하므로 모든 게임이 이 정의를 직접 가지고 PCH 소유자도 같게 가진다(키트가 없는 게임에도 해롭지 않다. 키트 헤더만 읽는다).
		# 게임 모듈 이름은 모두 SWGame 이라 등록자 이름(`SW_GAME_AUTO_REGISTER_MODULE`)도 PCH 소유자와 같다.
		sw_get_dll_api_macros(list_kit_macro KIT)
		sw_get_dll_api_definitions(list_kit_import_definition IMPORT ${list_kit_macro})
		target_compile_definitions(${TARGET_NAME} PRIVATE ${list_identity_definition} ${list_kit_import_definition} ${ARG_DEFINITIONS})
		sw_configure_dll_exports(${TARGET_NAME} ${lib_type} ${ARG_EXPORTS})
		sw_add_shared_pch_owner(sw_game_pch "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h"
			LINK Engine GameFramework sw_global_options
			DEFINITIONS ${list_identity_definition} SW_MODULE_EXPORTS ${list_kit_import_definition} ${ARG_DEFINITIONS})
		# 게임은 DevTools 를 링크해 INTERFACE 정의 `SW_DEV_TOOLS_API` 를 받는다. 소유자에 빠지면 clang 이 PCH 정의가 다르다고 경고한다(키트 PCH 는 받지 않는다).
		sw_link_dev_library(sw_game_pch DevTools)
	elseif(ARG_PCH_OWNER)
		sw_configure_loaded_module_compile_internal(${TARGET_NAME} ${lib_type} ${ARG_EXPORTS} "${ARG_LOG_TAG}" ${ARG_MODULE_NAME} ${ARG_PCH_OWNER} "${ARG_PCH_LINK}")
		set(pch_owner ${ARG_PCH_OWNER})
	else()
		target_compile_definitions(${TARGET_NAME} PRIVATE ${list_identity_definition} ${ARG_DEFINITIONS})
		sw_configure_pch(${TARGET_NAME} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
		sw_configure_dll_exports(${TARGET_NAME} ${lib_type} ${ARG_EXPORTS})
	endif()

	sw_set_module_bin_output(${TARGET_NAME} ${ARG_MODULE_NAME}) # STATIC 은 `Lib/<성격>` 만 해당한다

	if(NOT ARG_NO_REGISTRY)
		sw_register_dynamic_module(${TARGET_NAME} MODULE_NAME ${ARG_MODULE_NAME})
	endif()

	sw_set_unity_build(${TARGET_NAME})

	if(ARG_NO_REFLECTION)
		# 리플렉션 단계가 없는 타깃의 소스에 REFLECT · ENUM 이 있으면 `.gen.inl` 을 찾지 못해 빌드 중간에야 진다. 구성에서 멈춘다.
		sw_get_reflection_input_regex(reflection_input_regex)
		set(list_reflection_candidate ${ARG_SOURCES})
		list(FILTER list_reflection_candidate INCLUDE REGEX "${reflection_input_regex}")
		sw_filter_files_with_line(list_reflected_source REFLECTION_MACRO_LINE_PATTERN ${list_reflection_candidate})
		if(list_reflected_source)
			sw_log(Build FATAL_ERROR "sw_add_module_library(${TARGET_NAME}): NO_REFLECTION 타깃의 소스에 리플렉션 매크로가 있다 — NO_REFLECTION 을 빼거나 매크로를 옮긴다: ${list_reflected_source}")
		endif()
	else()
		# 게임 모듈의 타입은 다른 모듈이 링크하지 않는다. 타입을 내보내는 매크로도 없다(`GameModuleExports.h` 는 C-ABI 진입점만 만든다).
		set(list_reflection_option "")
		if(ARG_TYPE STREQUAL "game")
			set(list_reflection_option MODULE_LOCAL)
		elseif(pch_owner)
			set(list_reflection_option PCH_OWNER ${pch_owner})
		endif()
		sw_add_reflection_step(${TARGET_NAME} ${list_reflection_option}
			TYPE ${ARG_TYPE}
			MODULE ${ARG_MODULE_NAME}
			CONTENT_OWNER ${ARG_CONTENT_OWNER}
			SOURCE_DIR "${module_dir}"
			HEADERS ${ARG_REFLECTION_HEADERS}
			EXCLUDE_REGEX "${ARG_REFLECTION_EXCLUDE}"
		)
	endif()

	if(pch_owner)
		sw_use_shared_pch(${TARGET_NAME} ${pch_owner})
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_module_part: 모듈 하나의 소스 일부를 의존을 좁힌 OBJECT 라이브러리로 짓고, 오브젝트를 그 모듈 라이브러리 안에 그대로 넣는다.
#
# 모듈이 링크하는 라이브러리(에디터의 imgui 계열) 가운데 이 부분이 몰라야 하는 것을 컴파일로 막는다. 부분은 `LINK` 의 include · 정의만 보므로
# 그 헤더를 include 하면 "file not found" 로 멈춘다. 정적 라이브러리 · 별도 DLL 이 아닌 까닭: 확장 모듈이 따로 링크하면 정적 상태가
# 두 벌이 되고 export 가 빠질 수 있다(언리얼이 모듈을 쪼개지 않고 Private 폴더 의존만 가르는 것과 같은 자리).
# 정의 · 컴파일 옵션 · 자기 include 자리(내보내기 매크로 · 로그 태그 · 리플렉션 산출물 · FlagOps 강제 포함)는 모듈 타깃에서 그대로 받아
# 같은 값을 두 곳에 적지 않는다. 받는 때는 이 디렉터리의 CMakeLists 가 끝날 때다(`cmake_language(DEFER)` — sw_copy_owner_compile_settings) —
# 그래서 모듈에 설정을 더하는 줄이 부분을 만든 줄보다 뒤에 있어도 부분에 간다.
#
#   OWNER       모듈 타깃(sw_add_module_library 로 만든 것)
#   SOURCES     부분의 소스(모듈 SOURCES 에서는 부르는 쪽이 뺀다)
#   LINK        부분이 쓰는 라이브러리(모듈의 LINK_PRIVATE 보다 좁게)
#   LINK_OWNER  모듈의 링크 목록을 그대로 받는다(층 부분 — 좁힐 것이 없을 때). 다른 부분은 빼고 받는다. 정의 · 옵션 · 링크가 주인과 같으므로
#               PCH 도 하나를 나눠 쓴다(`<OWNER>PartPch` — Engine 층 12 개가 각자 굽던 1.4 GB 를 하나로, 언리얼 UBT SharedPCH 자리). 주인의 PCH 를
#               바로 쓰지 않는 까닭: REUSE_FROM 은 그 타깃에 빌드 의존을 거는데 주인은 부분을 링크해 순환이 된다. 층 가드 include 자리는 PCH 뒤 TU 에만
#               걸리지만 PCH 내용(pch.h)은 가장 낮은 층 부분에서도 지어지던 것이라 위 층 헤더를 끌어오지 않는다.
#   DEFINITIONS 부분만의 정의(에디터 MVVM View 의 `SW_EDITOR_VIEW_DEFINITIONS`).
#   PCH_OWNER   모듈이 PCH 를 나눠 쓰면(`sw_use_shared_pch`) 부분도 그 소유자를 쓴다. DEFINITIONS 가 있는 부분은 PCH 와 명령줄 정의가 달라
#               clang-cl 이 경고하므로(-Wclang-cl-pch), 정의를 더한 소유자의 이름을 준다.
# ------------------------------------------------------------------------------
function(sw_add_module_part PART_NAME)
	cmake_parse_arguments(ARG "LINK_OWNER" "OWNER;PCH_OWNER" "SOURCES;LINK;DEFINITIONS" ${ARGN})
	if(NOT TARGET ${ARG_OWNER})
		sw_log(Build FATAL_ERROR "sw_add_module_part(${PART_NAME}): OWNER '${ARG_OWNER}' is not a target")
	endif()
	if(NOT ARG_SOURCES)
		sw_log(Build FATAL_ERROR "sw_add_module_part(${PART_NAME}): SOURCES is empty")
	endif()
	set(copy_link OFF)
	if(ARG_LINK_OWNER)
		set(copy_link ON)
	endif()
	sw_add_part_library_internal(${PART_NAME} ${ARG_OWNER} ${copy_link} ${ARG_SOURCES})
	target_link_libraries(${PART_NAME} PRIVATE ${ARG_LINK} sw_global_options)
	target_compile_definitions(${PART_NAME} PRIVATE ${ARG_DEFINITIONS})
	get_target_property(module_pch_owner ${ARG_OWNER} SW_SHARED_PCH_OWNER)
	if(module_pch_owner)
		set(part_pch_owner ${module_pch_owner})
		if(ARG_DEFINITIONS)
			if(NOT ARG_PCH_OWNER)
				sw_log(Build FATAL_ERROR "sw_add_module_part(${PART_NAME}): OWNER '${ARG_OWNER}' shares ${module_pch_owner} - a part with DEFINITIONS needs PCH_OWNER <name>")
			endif()
			set(part_pch_owner ${ARG_PCH_OWNER})
			sw_add_variant_pch_owner_internal(${part_pch_owner} ${module_pch_owner} ${ARG_DEFINITIONS})
		endif()
		sw_use_shared_pch(${PART_NAME} ${part_pch_owner})
	elseif(ARG_LINK_OWNER AND SW_ENABLE_PCH)
		set(part_pch_owner ${ARG_OWNER}PartPch)
		if(NOT TARGET ${part_pch_owner})
			set(part_pch_source "${SW_GENERATED_DIR}/sw/pch/${part_pch_owner}.cpp")
			file(GENERATE OUTPUT "${part_pch_source}" CONTENT "// ${part_pch_owner}: PCH shared by the parts of ${ARG_OWNER} (no code)\n")
			sw_add_part_library_internal(${part_pch_owner} ${ARG_OWNER} ON "${part_pch_source}")
			set_target_properties(${part_pch_owner} PROPERTIES EXCLUDE_FROM_ALL ON)
			target_link_libraries(${part_pch_owner} PRIVATE sw_global_options)
			sw_configure_pch(${part_pch_owner} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
		endif()
		target_precompile_headers(${PART_NAME} REUSE_FROM ${part_pch_owner})
	else()
		sw_configure_pch(${PART_NAME} "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h")
	endif()
	sw_set_unity_build(${PART_NAME})
	# OBJECT 라이브러리를 직접 링크하면 오브젝트가 모듈 라이브러리에 들어간다(CMake 3.12+). 확장 모듈은 모듈의 export 로 그대로 쓴다.
	target_link_libraries(${ARG_OWNER} PRIVATE ${PART_NAME})
endfunction()

# 모듈 OWNER 의 이미지에 드는 OBJECT 라이브러리(부분 · 부분들의 PCH 소유자) 하나 — 폴더 · PIC · 주인 표시와, 디렉터리 끝에 주인의 설정을 받는 예약(DEFER)까지 건다.
function(sw_add_part_library_internal TARGET_NAME OWNER COPY_LINK)
	add_library(${TARGET_NAME} OBJECT ${ARGN})
	get_target_property(owner_folder ${OWNER} FOLDER)
	sw_get_module_position_independent(object_pic)
	set_target_properties(${TARGET_NAME} PROPERTIES FOLDER "${owner_folder}" POSITION_INDEPENDENT_CODE ${object_pic} SW_MODULE_PART_OWNER ${OWNER})
	# DEFER 의 인자는 실행할 때 풀리므로 지금 값을 글로 박아 넘긴다.
	cmake_language(EVAL CODE "cmake_language(DEFER CALL sw_copy_owner_compile_settings [[${TARGET_NAME}]] [[${OWNER}]] ${COPY_LINK})")
	if(TARGET ${OWNER}_ReflectionGen)
		add_dependencies(${TARGET_NAME} ${OWNER}_ReflectionGen)
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_copy_owner_compile_settings — 모듈(OWNER)의 정의 · 컴파일 옵션 · include 자리와 손으로 더한 빌드 의존을 TARGET_NAME 에 더한다.
#   부분(sw_add_module_part)과 Engine 의 Jolt 오브젝트가 디렉터리 끝에(DEFER) 부른다 — 모듈 설정이 다 붙은 뒤다.
#   생성식(`$<TARGET_PROPERTY:…>`)으로 받으면 모듈이 링크한 라이브러리의 사용 요구까지 따라와(imgui include 자리) 경계가 사라진다 — 모듈 자신의 값만 읽는다.
#   COPY_LINK 가 켜져 있으면 링크 목록도 받는다(다른 부분은 뺀다 — 부분끼리 서로 링크하지 않는다).
#   모듈의 공유 PCH 옵션(`SW_SHARED_PCH_OPTIONS`)은 받지 않는다 — 부분은 제 소유자를 이미 걸었다(`sw_add_module_part`).
# ------------------------------------------------------------------------------
function(sw_copy_owner_compile_settings TARGET_NAME OWNER COPY_LINK)
	set(list_property COMPILE_DEFINITIONS COMPILE_OPTIONS INCLUDE_DIRECTORIES)
	get_target_property(list_owner_pch_option ${OWNER} SW_SHARED_PCH_OPTIONS)
	foreach(property IN LISTS list_property)
		get_target_property(list_owner_value ${OWNER} ${property})
		if(list_owner_value AND list_owner_pch_option AND property STREQUAL "COMPILE_OPTIONS")
			list(REMOVE_ITEM list_owner_value ${list_owner_pch_option})
		endif()
		if(list_owner_value)
			set_property(TARGET ${TARGET_NAME} APPEND PROPERTY ${property} ${list_owner_value})
		endif()
	endforeach()
	if(COPY_LINK)
		get_target_property(list_owner_link ${OWNER} LINK_LIBRARIES)
		set(list_link "")
		foreach(library IN LISTS list_owner_link)
			if(TARGET ${library})
				get_target_property(library_owner ${library} SW_MODULE_PART_OWNER)
				if(library_owner)
					continue()
				endif()
			endif()
			list(APPEND list_link "${library}")
		endforeach()
		if(list_link)
			set_property(TARGET ${TARGET_NAME} APPEND PROPERTY LINK_LIBRARIES ${list_link})
		endif()
	endif()
	# 모듈이 기다리는 코드젠을 같이 기다린다 — 자기 자신(Engine 이 Jolt 오브젝트를 기다린다)은 뺀다.
	get_target_property(list_owner_dependency ${OWNER} MANUALLY_ADDED_DEPENDENCIES)
	if(list_owner_dependency)
		list(REMOVE_ITEM list_owner_dependency ${TARGET_NAME})
	endif()
	if(list_owner_dependency)
		add_dependencies(${TARGET_NAME} ${list_owner_dependency})
	endif()
endfunction()

# ------------------------------------------------------------------------------
# 층 부분 — 층 표(`Config/Build/Layers/<모듈>Layers.toml`)가 있는 모듈(Engine · GameFramework)은 층마다 OBJECT 부분 `<모듈>Layer<N>` 하나를 짓는다.
#   configure 생성기가 표와 소스 폴더로 `<모듈>Layers.cmake`(`SW_<모듈>_LAYER_LIST` · `SW_<모듈>_LAYER_<N>_SOURCES`)를 쓴다. 층 방향(아래 층은 위 층 헤더를
#   include 하지 않는다)과 표의 `[folderGuard]` 는 린트 `layers` 가 본다.
# ------------------------------------------------------------------------------
# 목록 변수 LIST_VAR(이 구성이 짓는 모듈 소스 전부)에서 층의 .cpp 를 빼고, 층마다 남은 소스를 적어 둔다(아래 sw_add_layer_parts 가 짓는다).
function(sw_split_layer_sources MODULE_NAME LIST_VAR)
	include("${SW_CONFIG_TABLE_DIR}/${MODULE_NAME}Layers.cmake")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/Config/Build/Layers/${MODULE_NAME}Layers.toml")
	string(TOUPPER "${MODULE_NAME}" module_key)
	set(list_remaining ${${LIST_VAR}})
	set(list_built_layer "")
	foreach(layer IN LISTS SW_${module_key}_LAYER_LIST)
		# 생성 목록은 모든 구성의 파일이다 — 이 구성이 짓는 것(LIST_VAR)만 남긴다.
		set(list_layer_source ${SW_${module_key}_LAYER_${layer}_SOURCES})
		set(list_layer_excluded ${list_layer_source})
		list(REMOVE_ITEM list_layer_excluded ${${LIST_VAR}} "")
		list(REMOVE_ITEM list_layer_source ${list_layer_excluded} "")
		if(list_layer_source) # 이 구성이 짓지 않는 층(전용 서버의 렌더러)은 부분을 만들지 않는다
			list(REMOVE_ITEM list_remaining ${list_layer_source})
			list(APPEND list_built_layer ${layer})
			set_property(GLOBAL PROPERTY SW_${module_key}_BUILT_LAYER_${layer}_SOURCES ${list_layer_source})
		endif()
	endforeach()
	set_property(GLOBAL PROPERTY SW_${module_key}_BUILT_LAYERS ${list_built_layer})
	set(${LIST_VAR} "${list_remaining}" PARENT_SCOPE)
endfunction()

# 모듈 타깃 MODULE_NAME 의 층 부분을 모두 짓는다. 정의 · 옵션 · include · 링크 목록과 빌드 의존은 그 CMakeLists 가 끝날 때 주인에게서 받는다(`LINK_OWNER`, DEFER).
function(sw_add_layer_parts MODULE_NAME)
	string(TOUPPER "${MODULE_NAME}" module_key)
	get_property(list_layer GLOBAL PROPERTY SW_${module_key}_BUILT_LAYERS)
	foreach(layer IN LISTS list_layer)
		get_property(list_layer_source GLOBAL PROPERTY SW_${module_key}_BUILT_LAYER_${layer}_SOURCES)
		sw_add_module_part(${MODULE_NAME}Layer${layer}
			OWNER ${MODULE_NAME}
			SOURCES ${list_layer_source}
			LINK_OWNER
		)
	endforeach()
endfunction()

# sw_link_dev_library — 게임 모듈 TARGET_NAME(과 그 공유 PCH 소유자)이 개발 구성에서 DEV_TARGET(DevTools)을 링크한다.
#   그 헤더는 `Dev/` · 테스트 소스만 본다(TargetLayers `[devAllow]`). 핫 리로드하는 개발 기능 DLL(GameFrameworkDev · `DevFeature_*`)은 링크하지 않는다 — 링크하면 그 리로드가 게임까지 내린다.
#   배포 구성은 그 타깃도 `Dev/` 도 짓지 않으므로 링크할 것이 없다. PCH 를 끈 구성에는 PCH 소유자가 없다.
function(sw_link_dev_library TARGET_NAME DEV_TARGET)
	if(TARGET ${DEV_TARGET} AND TARGET ${TARGET_NAME})
		target_link_libraries(${TARGET_NAME} PRIVATE ${DEV_TARGET})
	endif()
endfunction()
