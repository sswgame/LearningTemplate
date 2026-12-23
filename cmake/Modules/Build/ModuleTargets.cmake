# ==============================================================================
# @file cmake/Modules/Build/ModuleTargets.cmake
# @brief 모듈 라이브러리 팩토리 — sw_add_module_library(기본값 한 자리)와 그것을 부르는 RHI 백엔드 · 키트 · 게임 모듈, 모듈 출력 폴더 · 서드파티 DLL 모으기
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 모듈 타깃의 런타임 출력 폴더는 `sw_get_module_output_dir`(ModuleOutputs.cmake)가 매니페스트 종류로 정한다. SHARED/MODULE 은 플랫폼에 따라
# LIBRARY 출력(Lib/)으로 갈 수 있어 둘 다 정한다. `$<0:>` 는 OutputLayout 과 같다.
# vcpkg 의 applocal 이 `Bin/Modules` 의 이미지 옆에 서드파티 DLL 을 복사하지 않게 하고, 같은 일을 이미지마다 스테이지 폴더에서 해 `Bin/ThirdParty` 로 옮긴다
# (`DeployModuleRuntimeDLLs.cmake`). 서드파티 DLL 은 `Bin/ThirdParty` 에 한 벌이다 — 부트스트랩 · 로더가 그 폴더를 사용자 폴더로 등록하고
# (`AddDllDirectory`) 이미지를 `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | DEFAULT_DIRS` 로 올린다. vcpkg 의 `add_library` 래퍼는 타깃을 만드는 순간
# `VCPKG_APPLOCAL_DEPS` 를 읽으므로 타깃을 만드는 쪽(`sw_add_bin_library`)이 그 순간만 끈다.
function(sw_deploy_module_runtime_dlls_internal TARGET_NAME)
	if(NOT WIN32 OR NOT DEFINED Z_VCPKG_EXECUTABLE OR NOT DEFINED VCPKG_INSTALLED_DIR)
		return()
	endif()
	add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
		COMMAND "${CMAKE_COMMAND}"
			"-DMODULE_FILE=$<TARGET_FILE:${TARGET_NAME}>"
			"-DSTAGE_DIR=${CMAKE_BINARY_DIR}/ModuleRuntimeStage/${TARGET_NAME}"
			"-DBIN_DIR=${CMAKE_BINARY_DIR}/Bin/${SW_THIRD_PARTY_FOLDER_NAME}"
			"-DVCPKG_EXECUTABLE=${Z_VCPKG_EXECUTABLE}"
			"-DINSTALLED_BIN_DIR=${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}$<$<CONFIG:Debug>:/debug>/bin"
			-P "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/DeployModuleRuntimeDLLs.cmake"
		VERBATIM
	)
endfunction()

function(sw_set_module_bin_output TARGET_NAME MODULE_NAME)
	sw_get_module_group(${MODULE_NAME} group)
	sw_get_module_output_dir(${MODULE_NAME} output_dir)
	set_target_properties(${TARGET_NAME} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${output_dir}$<0:>"
		LIBRARY_OUTPUT_DIRECTORY "${output_dir}$<0:>"
		ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Lib/${group}$<0:>"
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

# 키트 라이브러리의 컴파일 설정. 키트는 명령줄 정의가 서로 같아야 PCH 하나(`sw_kit_pch`)를 나눠 쓴다 — 타깃 고유 정의는 강제 포함 헤더로 준다.
# 자동 정의 `<타깃>_EXPORTS` 는 아무도 쓰지 않아 끈다.
function(sw_configure_kit_module_compile_internal TARGET_NAME LIB_TYPE LOG_TAG MODULE_NAME DEFINITIONS)
	set_target_properties(${TARGET_NAME} PROPERTIES DEFINE_SYMBOL "")
	if(DEFINITIONS)
		target_compile_definitions(${TARGET_NAME} PRIVATE ${DEFINITIONS})
	endif()
	set(list_target_defs_option LOG_TAG "${LOG_TAG}" REGISTRAR_MODULE "${MODULE_NAME}")
	# 키트 매크로 넷은 모든 키트 TU · 링크한 쪽이 명령줄에서 같은 값(가져오기, 정적 구성은 기본값)으로 받는다. 키트 PCH 하나를 나눠 쓰려면 명령줄 정의가 같아야 한다.
	sw_get_dll_api_macros(list_kit_macro KIT)
	if(LIB_TYPE STREQUAL "SHARED")
		# 키트 TU 의 `SW_GAME_API` 는 가져오기다. 내보내기면 include 한 Base 선언까지 dllexport 로 풀린다(C-3).
		# 자기 몫만 강제 포함 헤더가 내보내기로 덮고, 그 몫은 매니페스트 `_listTarget` 이 정한다(언리얼 `<MODULE>_API` 가 `.Build.cs` 선언에서 나오는 것과 같은 자리).
		# Server 뿐이면 `SW_KIT_SERVER_API`, Client 뿐이면 `SW_KIT_CLIENT_API`, 그 밖(런타임 키트)은 `SW_KIT_API` 다. 서버 · 클라이언트 키트가 include 한
		# 런타임 키트 헤더(`SW_KIT_API`)는 dllimport 로 남아 런타임 키트 클래스를 다시 내보내지 않는다.
		# 다른 서버 키트가 링크하는 `Game_Server_OnlineCore` 는 자기 매크로(`SW_ONLINE_CORE_SERVER_API`)다. `SW_KIT_SERVER_API` 를 같이 쓰면 그것을 include 한
		# 서버 키트 TU 에서 OnlineCore 클래스가 dllexport 로 풀린다(같은 C-3).
		get_property(list_module_target GLOBAL PROPERTY SW_MODULE_${MODULE_NAME}_TARGETS)
		if(MODULE_NAME STREQUAL "Game_Server_OnlineCore")
			list(APPEND list_target_defs_option EXPORT_API SW_ONLINE_CORE_SERVER_API)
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

# ------------------------------------------------------------------------------
# sw_add_module_library — 엔진 모듈 라이브러리 하나(RHI 백엔드 · 키트 · 게임 · GameFramework · 에디터)
#
# 모듈마다 다른 것만 받고 나머지는 여기서 정한다(언리얼 ModuleRules 의 기본값 자리). 꺼진 모듈 건너뛰기(`sw_skip_inactive_module`)는
# 부르는 쪽이 먼저 한다 — 함수는 부른 쪽을 return 시킬 수 없다.
# 종류(rhi | kit | game | gameframework | editor | editorextension)는 인자로 받지 않고 매니페스트 `_kind` 를 소문자로 읽는다 — 같은 사실을 호출과
# 매니페스트 두 곳에 적으면 어긋나도 아무도 모른다(언리얼 `.uplugin` 의 모듈 `Type` 이 한 곳인 것과 같다).
#
#   DEV_TYPE    SHARED | MODULE                              동적 모듈 구성의 라이브러리 종류. 정적 모듈 구성(SW_STATIC_MODULES — 배포 · 웹 · Android 개발)은 늘 STATIC 이다
#   EXPORTS     GAME | MODULE | MODULE_SHARED | EDITOR | DEV_GAME   내보내기 매크로(`sw_configure_dll_exports`)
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
# ------------------------------------------------------------------------------
function(sw_add_module_library TARGET_NAME)
	cmake_parse_arguments(ARG "NO_REFLECTION;NO_REGISTRY" "DEV_TYPE;EXPORTS;LOG_TAG;FOLDER;REFLECTION_EXCLUDE;MODULE_NAME;CONTENT_OWNER"
		"SOURCES;LINK_PUBLIC;LINK_PRIVATE;DEFINITIONS;REFLECTION_HEADERS" ${ARGN})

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
	get_property(manifest_kind GLOBAL PROPERTY SW_MODULE_${ARG_MODULE_NAME}_KIND)
	if(NOT manifest_kind)
		sw_log(Build FATAL_ERROR "sw_add_module_library(${TARGET_NAME}): module '${ARG_MODULE_NAME}' has no manifest kind - add ${ARG_MODULE_NAME}.module.json with \"_kind\"")
	endif()
	string(TOLOWER "${manifest_kind}" ARG_KIND)
	if(NOT ARG_CONTENT_OWNER)
		set(ARG_CONTENT_OWNER ${ARG_MODULE_NAME})
	endif()
	# 게임 팩끼리 PCH 하나(`sw_game_pch`)를 나눠 쓴다 — 명령줄 정의가 같아야 하므로 Dev · clang-cl · PCH 켬일 때만(키트의 `sw_kit_pch` 와 같은 장치).
	set(share_game_pch OFF)
	if(ARG_KIND STREQUAL "game" AND SW_ENABLE_PCH AND MSVC AND NOT lib_type STREQUAL "STATIC")
		set(share_game_pch ON)
	endif()

	# 이 구성이 짓지 않는 소스(배포의 개발 전용, 반대쪽 대상 전용, 다른 플랫폼 폴더)는 모든 모듈이 구성의 표로 거른다(GameFramework · 키트 · 게임 · 에디터 확장 · RHI).
	sw_filter_configuration_sources(ARG_SOURCES)
	sw_add_bin_library(${TARGET_NAME} ${lib_type} ${ARG_SOURCES}) # 서드파티 DLL 은 `Bin/ThirdParty` 로 모은다
	sw_keep_import_library_if_unchanged(${TARGET_NAME})
	set_target_properties(${TARGET_NAME} PROPERTIES FOLDER "${ARG_FOLDER}")
	if(NOT ARG_MODULE_NAME STREQUAL TARGET_NAME)
		set_target_properties(${TARGET_NAME} PROPERTIES OUTPUT_NAME "${ARG_MODULE_NAME}")
	endif()
	if(ARG_KIND MATCHES "^(gameframework|kit|game)$")
		sw_enable_undefined_template_error(${TARGET_NAME}) # 부분(GameFramework 층)보다 먼저 — 부분이 옵션을 복사한다
	endif()
	if(ARG_LINK_PUBLIC)
		target_link_libraries(${TARGET_NAME} PUBLIC ${ARG_LINK_PUBLIC})
	endif()
	target_link_libraries(${TARGET_NAME} PRIVATE ${ARG_LINK_PRIVATE} sw_global_options)
	set(list_identity_definition "SW_LOG_TAG=\"${ARG_LOG_TAG}\"" "SW_REGISTRAR_MODULE=\"${ARG_MODULE_NAME}\"")
	if(ARG_KIND STREQUAL "kit")
		sw_configure_kit_module_compile_internal(${TARGET_NAME} ${lib_type} "${ARG_LOG_TAG}" ${ARG_MODULE_NAME} "${ARG_DEFINITIONS}")
	elseif(share_game_pch)
		# 자동 정의 `<타깃>_EXPORTS`(`SWGame_<게임>_EXPORTS`)는 게임마다 달라 PCH 를 나눌 수 없고 아무도 쓰지 않는다.
		set_target_properties(${TARGET_NAME} PROPERTIES DEFINE_SYMBOL "")
		# 키트를 링크하는 게임 모듈은 키트 타깃의 PUBLIC 키트 매크로(가져오기)를 물려받는다. 게임 PCH 와 게임 TU 의 명령줄 정의가 같아야
		# 하므로 모든 게임이 이 정의를 직접 가지고 PCH 소유자도 같게 가진다(키트가 없는 게임에도 해롭지 않다. 키트 헤더만 읽는다).
		# 게임 모듈 이름은 모두 SWGame 이라 등록자 이름(`SW_REGISTRAR_MODULE`)도 PCH 소유자와 같다.
		sw_get_dll_api_macros(list_kit_macro KIT)
		sw_get_dll_api_definitions(list_kit_import_definition IMPORT ${list_kit_macro})
		target_compile_definitions(${TARGET_NAME} PRIVATE ${list_identity_definition} ${list_kit_import_definition} ${ARG_DEFINITIONS})
		sw_configure_dll_exports(${TARGET_NAME} ${lib_type} ${ARG_EXPORTS})
		sw_add_shared_pch_owner(sw_game_pch "${CMAKE_SOURCE_DIR}/Source/Engine/pch.h"
			LINK Engine GameFramework sw_global_options
			DEFINITIONS ${list_identity_definition} SW_MODULE_EXPORTS ${list_kit_import_definition} ${ARG_DEFINITIONS})
		# 게임은 EngineDev 를 링크해 INTERFACE 정의 `SW_DEV_ENGINE_API` 를 받는다. 소유자에 빠지면 clang 이 PCH 정의가 다르다고 경고한다(키트 PCH 는 받지 않는다).
		sw_link_engine_dev_internal(sw_game_pch)
		sw_link_game_framework_dev_internal(sw_game_pch)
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
		foreach(candidate_path IN LISTS list_reflection_candidate)
			sw_has_reflection_macro(b_has_macro "${candidate_path}")
			if(b_has_macro)
				sw_log(Build FATAL_ERROR "sw_add_module_library(${TARGET_NAME}): NO_REFLECTION 타깃의 소스에 리플렉션 매크로가 있다 — NO_REFLECTION 을 빼거나 매크로를 옮긴다: ${candidate_path}")
			endif()
		endforeach()
	else()
		# 게임 모듈의 타입은 다른 모듈이 링크하지 않는다. 타입을 내보내는 매크로도 없다(`GameModuleExports.h` 는 C-ABI 진입점만 만든다).
		set(list_reflection_option "")
		set(reflection_group Engine) # gameframework · editor · devfeature
		if(ARG_KIND STREQUAL "game")
			set(list_reflection_option MODULE_LOCAL)
			set(reflection_group Game)
		elseif(ARG_KIND STREQUAL "kit")
			set(reflection_group Kits)
		elseif(ARG_KIND STREQUAL "editorextension")
			set(reflection_group EditorPlugin)
		endif()
		sw_add_reflection_step(${TARGET_NAME} ${list_reflection_option}
			GROUP ${reflection_group}
			MODULE ${ARG_MODULE_NAME}
			CONTENT_OWNER ${ARG_CONTENT_OWNER}
			HEADERS ${ARG_REFLECTION_HEADERS}
			EXCLUDE_REGEX "${ARG_REFLECTION_EXCLUDE}"
		)
	endif()

	if(ARG_KIND STREQUAL "kit")
		sw_use_shared_pch(${TARGET_NAME} sw_kit_pch)   # 소스(리플렉션 산출물 포함)가 다 붙은 뒤
	elseif(share_game_pch)
		sw_use_shared_pch(${TARGET_NAME} sw_game_pch)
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
# 그래서 모듈에 설정을 더하는 줄이 부분을 만든 줄보다 뒤에 있어도 부분에 간다(예전에는 "모든 설정 뒤에 부분" 이라는 순서 규칙이었다).
#
#   OWNER       모듈 타깃(sw_add_module_library 로 만든 것)
#   SOURCES     부분의 소스(모듈 SOURCES 에서는 부르는 쪽이 뺀다)
#   LINK        부분이 쓰는 라이브러리(모듈의 LINK_PRIVATE 보다 좁게)
#   LINK_OWNER  모듈의 링크 목록을 그대로 받는다(층 부분 — 좁힐 것이 없을 때). 다른 부분은 빼고 받는다. 정의 · 옵션 · 링크가 주인과 같으므로
#               PCH 도 하나를 나눠 쓴다(`<OWNER>PartPch` — Engine 층 12 개가 각자 굽던 1.4 GB 를 하나로, 언리얼 UBT SharedPCH 자리). 주인의 PCH 를
#               바로 쓰지 않는 까닭: REUSE_FROM 은 그 타깃에 빌드 의존을 거는데 주인은 부분을 링크해 순환이 된다. 층 가드 include 자리는 PCH 뒤 TU 에만
#               걸리지만 PCH 내용(pch.h)은 가장 낮은 층 부분에서도 지어지던 것이라 위 층 헤더를 끌어오지 않는다.
#               부분만의 정의를 더하는 부분(에디터 MVVM View 의 SW_EDITOR_PANEL_VIEW)은 clang 이 PCH 를 거부하므로 쓰지 않는다.
# ------------------------------------------------------------------------------
function(sw_add_module_part PART_NAME)
	cmake_parse_arguments(ARG "LINK_OWNER" "OWNER" "SOURCES;LINK" ${ARGN})
	if(NOT TARGET ${ARG_OWNER})
		sw_log(Build FATAL_ERROR "sw_add_module_part(${PART_NAME}): OWNER '${ARG_OWNER}' is not a target")
	endif()
	if(NOT ARG_SOURCES)
		sw_log(Build FATAL_ERROR "sw_add_module_part(${PART_NAME}): SOURCES is empty")
	endif()
	add_library(${PART_NAME} OBJECT ${ARG_SOURCES})
	get_target_property(owner_folder ${ARG_OWNER} FOLDER)
	# 부분의 오브젝트는 모듈 라이브러리에 들어가므로 이미지와 같은 코드 모델로 짓는다. CMake 는 SHARED · MODULE 자신에게만 PIC 를 붙이고
	# 거기 넣는 OBJECT 라이브러리에는 붙이지 않는다 — 빠지면 ELF 링크가 `R_X86_64_PC32 ... recompile with -fPIC` 로 멈춘다(COFF 인 Windows 는 무관).
	get_target_property(owner_type ${ARG_OWNER} TYPE)
	# 플랫폼이 전체를 PIC 로 짓게 했으면(Android — 앱이 공유 라이브러리) 정적 모듈의 부분도 따른다.
	if(owner_type MATCHES "^(SHARED|MODULE)_LIBRARY$" OR CMAKE_POSITION_INDEPENDENT_CODE)
		set(part_pic ON)
	else()
		set(part_pic OFF)
	endif()
	set_target_properties(${PART_NAME} PROPERTIES FOLDER "${owner_folder}" POSITION_INDEPENDENT_CODE ${part_pic} SW_MODULE_PART_OWNER ${ARG_OWNER})
	target_link_libraries(${PART_NAME} PRIVATE ${ARG_LINK} sw_global_options)
	set(copy_link OFF)
	if(ARG_LINK_OWNER)
		set(copy_link ON)
	endif()
	# DEFER 의 인자는 실행할 때 풀리므로 지금 값을 글로 박아 넘긴다.
	cmake_language(EVAL CODE "cmake_language(DEFER CALL sw_copy_owner_compile_settings [[${PART_NAME}]] [[${ARG_OWNER}]] ${copy_link})")
	if(TARGET ${ARG_OWNER}_ReflectionGen)
		add_dependencies(${PART_NAME} ${ARG_OWNER}_ReflectionGen)
	endif()
	if(ARG_LINK_OWNER AND SW_ENABLE_PCH)
		set(part_pch_owner ${ARG_OWNER}PartPch)
		if(NOT TARGET ${part_pch_owner})
			set(part_pch_source "${CMAKE_BINARY_DIR}/generated/sw/pch/${part_pch_owner}.cpp")
			file(GENERATE OUTPUT "${part_pch_source}" CONTENT "// ${part_pch_owner}: PCH shared by the parts of ${ARG_OWNER} (no code)\n")
			add_library(${part_pch_owner} OBJECT "${part_pch_source}")
			set_target_properties(${part_pch_owner} PROPERTIES FOLDER "${owner_folder}" EXCLUDE_FROM_ALL ON POSITION_INDEPENDENT_CODE ${part_pic} SW_MODULE_PART_OWNER ${ARG_OWNER})
			target_link_libraries(${part_pch_owner} PRIVATE sw_global_options)
			cmake_language(EVAL CODE "cmake_language(DEFER CALL sw_copy_owner_compile_settings [[${part_pch_owner}]] [[${ARG_OWNER}]] ON)")
			if(TARGET ${ARG_OWNER}_ReflectionGen)
				add_dependencies(${part_pch_owner} ${ARG_OWNER}_ReflectionGen)
			endif()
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

# ------------------------------------------------------------------------------
# sw_copy_owner_compile_settings — 모듈(OWNER)의 정의 · 컴파일 옵션 · include 자리와 손으로 더한 빌드 의존을 TARGET_NAME 에 더한다.
#   부분(sw_add_module_part)과 Engine 의 Jolt 오브젝트가 디렉터리 끝에(DEFER) 부른다 — 모듈 설정이 다 붙은 뒤다.
#   생성식(`$<TARGET_PROPERTY:…>`)으로 받으면 모듈이 링크한 라이브러리의 사용 요구까지 따라와(imgui include 자리) 경계가 사라진다 — 모듈 자신의 값만 읽는다.
#   COPY_LINK 가 켜져 있으면 링크 목록도 받는다(다른 부분은 뺀다 — 부분끼리 서로 링크하지 않는다).
# ------------------------------------------------------------------------------
function(sw_copy_owner_compile_settings TARGET_NAME OWNER COPY_LINK)
	set(list_property COMPILE_DEFINITIONS COMPILE_OPTIONS INCLUDE_DIRECTORIES)
	foreach(property IN LISTS list_property)
		get_target_property(list_owner_value ${OWNER} ${property})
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

# RHI 그래픽스 백엔드 MODULE — 표(CookContract.json rhi_backends)의 이름 하나를 받는다. Dev 만 짓는다(배포는 Source/Engine/CMakeLists.txt 가
# 백엔드 하나를 Engine 에 넣는다).
function(sw_add_rhi_backend_module BACKEND_NAME)
	set(module_name ${SW_RHI_BACKEND_${BACKEND_NAME}_MODULE})
	sw_get_rhi_backend_sources(${BACKEND_NAME} list_device_source)
	sw_skip_inactive_module(${module_name} skip)
	if(skip)
		# 장치 소스는 모듈 폴더 밖(Graphics/RHI/<폴더>)에 있다 — 그것도 이 구성이 짓지 않는다.
		sw_declare_excluded_sources(${list_device_source})
		return()
	endif()
	sw_add_module_library(${module_name}
		DEV_TYPE MODULE
		EXPORTS MODULE
		LOG_TAG "RHI"
		FOLDER "Source/Engine/Rendering/Graphics/RHI"
		SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/ModuleEntry.cpp" ${list_device_source}
		LINK_PRIVATE Engine ${SW_RHI_BACKEND_${BACKEND_NAME}_GRAPHICS_LIBS} sw_third_party_includes
		DEFINITIONS SW_ENGINE_INTERNAL
		NO_REFLECTION
	)
endfunction()

# sw_link_engine_dev_internal — 게임 모듈 TARGET_NAME(과 그 공유 PCH 소유자)이 개발 구성에서 EngineDev 를 링크한다. 그 헤더는 `Dev/` · 테스트 소스만 본다(TargetLayers `[devAllow]`).
#   배포 구성은 EngineDev 를 짓지 않고(타깃이 없다) `Dev/` 도 짓지 않으므로 링크할 것이 없다.
function(sw_link_engine_dev_internal TARGET_NAME)
	if(TARGET EngineDev AND TARGET ${TARGET_NAME})
		target_link_libraries(${TARGET_NAME} PRIVATE EngineDev)
	endif()
endfunction()

# sw_link_game_framework_dev_internal — 게임 모듈 TARGET_NAME(과 그 공유 PCH 소유자)이 개발 구성에서 GameFrameworkDev 를 링크한다. 그 헤더는 `Dev/` · 테스트 소스만 본다(TargetLayers `[devAllow]`).
#   게임의 한 프로세스 재생 본보기(`NetSimGame`)가 쓰는 하니스가 거기 있다. 배포 구성은 GameFrameworkDev 를 짓지 않고(타깃이 없다) `Dev/` 도 짓지 않는다.
function(sw_link_game_framework_dev_internal TARGET_NAME)
	if(TARGET GameFrameworkDev AND TARGET ${TARGET_NAME})
		target_link_libraries(${TARGET_NAME} PRIVATE GameFrameworkDev)
	endif()
endfunction()

# GameFramework 장르 키트 — 폴더의 소스 전부. 리플렉션 헤더는 폴더를 재귀로 훑는다(키트 루트의 *.h 만 모으면 하위 폴더의 REFLECT() 가 조용히 빠진다).
function(sw_add_game_framework_kit)
	sw_get_module_name_of_folder(kit_name)
	# 꺼진 키트(프로젝트가 껐거나 이 플랫폼 · 구성에 없는 것)는 짓지 않는다 — 매니페스트(`<키트>.module.json`)가 정한다.
	sw_skip_inactive_module(${kit_name} skip)
	if(skip)
		return()
	endif()
	sw_glob_source_tree(list_kit_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
	sw_get_module_folder_regex(kit_directory_regex "${CMAKE_CURRENT_SOURCE_DIR}") # 짝 `Test/Unit/` 의 하위 모듈 테스트도 함께 뺀다
	# 키트의 에디터 확장은 Plugin/Editor/<이름>/ 의 별도 모듈이다(Game_EditorPlugin_<이름>) — 키트 DLL(배포본 포함)에 섞지 않는다. 게임의 Editor/ 도 같다.
	# 키트 폴더 아래의 `Editor/` 만 본다 — 앵커 없는 `/Editor/` 는 저장소를 담은 상위 폴더 이름(`D:/Editor/…`)에도 맞아 소스를 모두 뺀다.
	list(FILTER list_kit_source EXCLUDE REGEX "${kit_directory_regex}/(.*/)?Editor/")
	# 장르 키트의 클라이언트 · 서버 몫은 키트 폴더 안 `Client/` · `Server/` 의 따로 짓는 모듈(Game_Client_<X> · Game_Server_<X>)이다 — 공유 키트 DLL 에 섞지 않는다
	# (섞으면 전용 서버 구성이 `Client/` 소스를 짓게 되어 `sw_require_built_sources` 가 멈춘다). 이 키트 폴더 바로 아래만 본다 — `…/Chat/Client/` 처럼
	# 그 폴더 자체가 모듈인 키트의 소스는 빼지 않는다.
	list(FILTER list_kit_source EXCLUDE REGEX "${kit_directory_regex}/(Client|Server)/") # 더 깊은 `Client/` · `Server/` 는 sw_add_module_library 가 대상 종류로 거른다
	# 키트는 개발 헤더 · EngineDev 를 보지 않는다 — 키트의 개발 몫은 키트에 의존하는 개발 기능 DLL(`sw_add_dev_feature`, `Source/Dev/Features/<키트>/`)이다.
	sw_add_module_library(${kit_name}
		DEV_TYPE SHARED
		EXPORTS GAME
		LOG_TAG "${kit_name}"
		FOLDER "Source/Game/Framework/Kits"
		SOURCES ${list_kit_source}
		LINK_PUBLIC GameFramework Engine sw_public_source_includes
		REFLECTION_EXCLUDE "${kit_directory_regex}/(.*/)?Editor/|${kit_directory_regex}/(Client|Server)/"   # 리플렉션 자동 훑기도 하위 모듈 폴더를 넘지 않는다
	)
	# 매니페스트의 키트 의존(`_listDependency` 가운데 Kit)을 PUBLIC 으로 링크한다 — 서버 · 클라이언트 키트(Game_Server_<X> · Game_Client_<X>)가 같은 기능의
	# 런타임 키트(Game_<X>)와 Game_Server_OnlineCore 를 쓰는 자리. CMake 에 다시 적지 않는다(매니페스트가 원본, 에디터 확장 · 게임 모듈과 같은 방식).
	# 일반 import 다 — 모듈 호스트가 런타임 키트의 섀도 복사본에 세대 이름을 주고 이 키트 복사본의 import 이름을 그 이름으로 바꾼다
	# (`ModuleShadowCopy::writeShadowCopy`). 키트 폴더를 의존 순서로 들어가므로(Kits/CMakeLists.txt) 의존 키트 타깃이 먼저 서 있다.
	sw_get_module_dependencies_of_kind(${kit_name} Kit list_kit_dependency)
	foreach(kit_dependency IN LISTS list_kit_dependency)
		if(NOT TARGET ${kit_dependency})
			get_property(dependency_reason GLOBAL PROPERTY SW_MODULE_${kit_dependency}_REASON)
			sw_log(Build FATAL_ERROR "sw_add_game_framework_kit(${kit_name}): manifest dependency '${kit_dependency}' has no target (${dependency_reason})")
		endif()
		target_link_libraries(${kit_name} PUBLIC ${kit_dependency})
	endforeach()
	# 키트의 에디터 확장(언리얼 플러그인의 <X>Editor 모듈)은 키트 폴더의 Editor/ 다. 런타임 · 서버로 나뉜 키트는 `Runtime/` 이 이 함수를 부르고
	# 확장은 그 옆(`<기능>/Editor/`)에 있다.
	if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Editor/CMakeLists.txt")
		add_subdirectory(Editor)
	else()
		get_filename_component(kit_folder_name "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
		if(kit_folder_name STREQUAL "Runtime" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../Editor/CMakeLists.txt")
			add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../Editor" "${CMAKE_CURRENT_BINARY_DIR}/Editor")
		endif()
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_game_module — 게임 팩 모듈 하나. 게임 폴더의 CMakeLists 한 줄(`sw_add_game_module(SWGame)`), 인자는 모듈 이름(엔진과의 계약 `SWGame`)이다.
#
# 타깃은 `SWGame_<게임>` 이고 산출물 · 매니페스트 · ABI 다이제스트는 모듈 이름 그대로(`SWGame`)다 — 핫 리로드 · 모듈 호스트는 모듈 이름으로 찾는다.
# 게임은 `SW_GAME_NAME`(Hub) 하나다. 동적 모듈 레지스트리에 들어가고(App 이 먼저 짓고 Shipping 이 정적으로 링크한다) `Bin/Modules/SWGame` 이다.
#   타깃 이름은 전역 속성 `SW_ACTIVE_GAME_TARGET` 에 둔다 — 링크 · 테스트 의존은 이 속성으로 묻는다(이름을 적지 않는다).
# 링크하는 키트는 게임 매니페스트의 의존 가운데 Kit 인 것이다(CMake 에 다시 적지 않는다).
# ------------------------------------------------------------------------------
function(sw_add_game_module MODULE_NAME)
	get_filename_component(game_name "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
	set(target_name "${MODULE_NAME}_${game_name}")
	if(NOT game_name STREQUAL SW_GAME_NAME)
		sw_log(Build FATAL_ERROR "Games: Source/Game/Samples/${game_name} is not the game ${SW_GAME_NAME} - the only game is ${SW_GAME_NAME} (cmake/Modules/Config/GenerateConfigConstants.cmake)")
	endif()
	sw_get_module_dependencies_of_kind(${MODULE_NAME} Kit list_kit)

	sw_glob_source_tree(list_game_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
	# 게임의 에디터 확장(Editor/)은 따로 짓는 모듈이다(SWGameEditor). 게임 폴더 아래에 묶는다(키트와 같은 까닭).
	sw_get_module_folder_regex(game_directory_regex "${CMAKE_CURRENT_SOURCE_DIR}")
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
	sw_link_engine_dev_internal(${target_name})
	sw_link_game_framework_dev_internal(${target_name})

	set_property(GLOBAL PROPERTY SW_ACTIVE_GAME_TARGET ${target_name})
	if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Editor/CMakeLists.txt")
		add_subdirectory(Editor)
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_dev_feature — 개발 기능 DLL 하나(`Source/Dev/Features/<이름>/`, 매니페스트 종류 DevFeature). 폴더의 CMakeLists 한 줄이다(키트와 같다).
#   개발 기반 EngineDev(감시 값 · 개발 명령 · HUD 절 등록부)와 매니페스트 의존 가운데 키트 · GameFramework 를 링크한다(목록은 매니페스트가 원본, 에디터 확장과 같다).
#   키트의 개발 몫(감시 값 · 개발 명령)을 키트 DLL 밖에 두어 개발 구성의 키트 DLL 이 배포본과 같은 소스로 지어지고, 개발 몫만 따로 핫 리로드한다.
#   언리얼은 같은 자리를 런타임 모듈 안 `WITH_GAMEPLAY_DEBUGGER` 로 두지만, 여기는 모듈 단위 리로드가 있어 DLL 로 가른다.
#   바로 아래 `Client/` · `Server/` 는 대상이 다른 개발 기능 DLL(`DevFeature_Client_<이름>`, 키트의 Game_Client_<X> 짝)이라 빼고, Source/Dev 가 매니페스트로 따로 올린다.
#   LINK_PRIVATE · DEFINITIONS 는 그 기능만 더 쓰는 것(DevTools · SW_TOOL_INTERNAL)이다.
# ------------------------------------------------------------------------------
function(sw_add_dev_feature)
	sw_get_module_name_of_folder(dev_feature_name)
	cmake_parse_arguments(ARG "" "" "LINK_PRIVATE;DEFINITIONS" ${ARGN})
	sw_skip_inactive_module(${dev_feature_name} skip)
	if(skip)
		return()
	endif()
	sw_glob_source_tree(list_dev_feature_source RECURSE "*.cpp" "*.h")
	sw_get_module_folder_regex(dev_feature_directory_regex "${CMAKE_CURRENT_SOURCE_DIR}") # 짝 `Test/Unit/` 의 하위 모듈 테스트도 함께 뺀다
	list(FILTER list_dev_feature_source EXCLUDE REGEX "${dev_feature_directory_regex}/(Client|Server)/")
	set(list_dev_feature_cpp ${list_dev_feature_source})
	list(FILTER list_dev_feature_cpp INCLUDE REGEX "\\.cpp$")
	if(NOT list_dev_feature_cpp)
		# 등록할 것이 없는 개발 기능 DLL 은 빈 DLL 을 짓고 올린다 — 마지막 소스를 옮기면 폴더 · 매니페스트도 지운다
		sw_log(Build FATAL_ERROR "sw_add_dev_feature(${dev_feature_name}): ${CMAKE_CURRENT_SOURCE_DIR} 에 .cpp 가 없다 — 빈 개발 기능 폴더와 매니페스트를 지운다")
	endif()
	sw_get_module_dependencies_of_kind(${dev_feature_name} "Kit;GameFramework" list_linked_module)
	sw_add_module_library(${dev_feature_name}
		DEV_TYPE MODULE
		EXPORTS MODULE # 내보내는 형식이 없다 — 정적 등록(`SW_DEV_FEATURE` · `SW_DEV_COMMAND` · 감시 값)만 한다
		LOG_TAG "DevFeature"
		FOLDER "Source/Dev/Features"
		SOURCES ${list_dev_feature_source}
		LINK_PRIVATE EngineDev Engine ${list_linked_module} ${ARG_LINK_PRIVATE}
		DEFINITIONS ${ARG_DEFINITIONS}
		REFLECTION_EXCLUDE "${dev_feature_directory_regex}/(Client|Server)/"
	)
endfunction()

# ------------------------------------------------------------------------------
# 에디터 확장 모듈(Game_EditorPlugin_<이름> · SWGameEditor) — Dev 전용 SHARED. EditorModule 을 링크하고(언리얼 <X>Editor 모듈이 UnrealEd 를 링크하는 것과 같다),
# 매니페스트의 의존 가운데 키트 · GameFramework 를 링크한다(목록을 CMake 에 다시 적지 않는다 — 매니페스트가 원본). ImGui 결속 소스를 만들어 넣는다
# (손으로 빠뜨릴 수 없게 — `cmake/Templates/EditorExtensionUIBinder.cpp.in`). 다시 로드되는 DLL(EditorModule · 키트)도 일반 import 다(모듈 호스트가 이름을 바꾼다).
#
#   `Model` 밖 .cpp 는 모두 MVVM 패널 View 다. 따로 부분(`<TARGET>PanelView`)으로 짓고 에디터 패널 View 와 같은 모델 · 씬 헤더 가드를 받는다
#   (Source/Editor/CMakeLists.txt 2-2, 전역 속성 SW_EDITOR_PANEL_VIEW_GUARD_ROOT). 빠질 폴더 · 파일은 `EditorLayers.toml [extensionViewExempt]` 에 적는다
#   (손 목록이면 새 패널 파일이 목록에 오르기 전까지 가드를 받지 않는다).
#   `Model` 폴더 파일은 손으로 적지 않고 폴더로 골라 부분(`<TARGET>Model`)으로 짓는다. 에디터 Model 과 같은 View 헤더 가드를 받는다
#   (`EditorLayers.toml [modelViewExempt]` — 전역 속성 SW_EDITOR_MODEL_VIEW_GUARD_ROOT), 자기 모듈의 `Model` 밖 헤더 가드, ImGui 막기(SW_EDITOR_MODEL_IMGUI_BLOCK)를 받는다.
# ------------------------------------------------------------------------------
function(sw_add_editor_extension)
	sw_get_module_name_of_folder(extension_name)
	if(ARGN)
		sw_log(Build FATAL_ERROR "sw_add_editor_extension(${extension_name}): unexpected arguments '${ARGN}' - PANEL_VIEW_SOURCES is gone; every non-Model .cpp is a view, list exemptions in Config/Rules/Layers/EditorLayers.toml [extensionViewExempt]")
	endif()
	sw_glob_source_tree(list_extension_source RECURSE "*.cpp" "*.h")
	if(SW_STATIC_MODULES) # 에디터가 없는 구성(배포 · 웹 · Android 개발)
		sw_declare_excluded_sources(${list_extension_source})
		return()
	endif()
	sw_skip_inactive_module(${extension_name} skip)
	if(skip)
		return()
	endif()

	# View = `Model` 밖 .cpp 에서 테스트(SW_TEST_SOURCE_REGEX)와 빠짐 표의 이 모듈 줄을 뺀 것. 파일을 하나도 빼지 않은 줄은 낡은 줄이다.
	get_property(list_view_exempt GLOBAL PROPERTY SW_EDITOR_EXTENSION_VIEW_EXEMPT_PATHS)
	file(RELATIVE_PATH extension_relative "${CMAKE_SOURCE_DIR}/Source" "${CMAKE_CURRENT_SOURCE_DIR}")
	set(list_panel_view_source "")
	set(list_view_exempt_used "")
	foreach(source IN LISTS list_extension_source)
		if(NOT source MATCHES "\\.cpp$" OR source MATCHES "${SW_TEST_SOURCE_REGEX}")
			continue()
		endif()
		file(RELATIVE_PATH source_relative "${CMAKE_SOURCE_DIR}/Source" "${source}")
		if(source_relative MATCHES "(^|/)Model/")
			continue()
		endif()
		set(is_view TRUE)
		foreach(view_exempt IN LISTS list_view_exempt)
			string(FIND "${source_relative}/" "${view_exempt}/" exempt_position)
			if(exempt_position EQUAL 0)
				set(is_view FALSE)
				list(APPEND list_view_exempt_used "${view_exempt}")
				break()
			endif()
		endforeach()
		if(is_view)
			list(APPEND list_panel_view_source "${source}")
		endif()
	endforeach()
	foreach(view_exempt IN LISTS list_view_exempt)
		string(FIND "${view_exempt}/" "${extension_relative}/" own_position)
		if(own_position EQUAL 0 AND NOT view_exempt IN_LIST list_view_exempt_used)
			sw_log(Build FATAL_ERROR "sw_add_editor_extension(${extension_name}): EditorLayers.toml [extensionViewExempt] '${view_exempt}' exempts no view .cpp (Model folder only, headers only, or empty) - remove the row")
		endif()
	endforeach()

	set(SW_EDITOR_EXTENSION_NAME ${extension_name})
	set(binder_source "${CMAKE_CURRENT_BINARY_DIR}/${extension_name}UIBinder.cpp")
	configure_file("${CMAKE_SOURCE_DIR}/cmake/Templates/EditorExtensionUIBinder.cpp.in" "${binder_source}" @ONLY)

	sw_get_module_dependencies_of_kind(${extension_name} "Kit;GameFramework" list_linked_module)

	if(list_panel_view_source)
		list(REMOVE_ITEM list_extension_source ${list_panel_view_source}) # View 는 가드를 받는 부분이 짓는다(아래)
	endif()
	# `Model` 폴더 파일(Model · ViewModel)은 에디터 Model 과 같은 View 헤더 가드를 받는 부분이 짓는다(아래).
	set(list_model_source "")
	foreach(source IN LISTS list_extension_source)
		file(RELATIVE_PATH source_relative "${CMAKE_CURRENT_SOURCE_DIR}" "${source}")
		if(source_relative MATCHES "(^|/)Model/")
			list(APPEND list_model_source "${source}")
		endif()
	endforeach()
	if(list_model_source)
		list(REMOVE_ITEM list_extension_source ${list_model_source})
	endif()
	sw_add_module_library(${extension_name}
		DEV_TYPE SHARED
		EXPORTS MODULE_SHARED
		LOG_TAG "${extension_name}"
		FOLDER "Source/EditorExtensions"
		SOURCES ${list_extension_source} "${binder_source}"
		LINK_PRIVATE EditorModule Engine EngineDev ${list_linked_module} imgui implot imgui_nodeeditor
	)
	sw_apply_editor_input_guard(${extension_name}) # 확장 패널도 에디터 코드다 — ImGui 입력은 입력 맵 · EditorInputGUI 로
	if(list_panel_view_source)
		get_property(panel_view_guard_root GLOBAL PROPERTY SW_EDITOR_PANEL_VIEW_GUARD_ROOT)
		if(NOT panel_view_guard_root)
			sw_log(Build FATAL_ERROR "sw_add_editor_extension(${extension_name}): SW_EDITOR_PANEL_VIEW_GUARD_ROOT is not set - Source/Editor must be configured first")
		endif()
		sw_add_module_part(${extension_name}PanelView
			OWNER ${extension_name}
			SOURCES ${list_panel_view_source}
			LINK EditorModule Engine EngineDev ${list_linked_module} imgui implot imgui_nodeeditor
		)
		target_include_directories(${extension_name}PanelView BEFORE PRIVATE "${panel_view_guard_root}")
		target_compile_definitions(${extension_name}PanelView PRIVATE SW_EDITOR_PANEL_VIEW=1 SW_DEV_COMMAND_REGISTRATION=0) # 화면 도구 등록 줄(`SW_EDITOR_VISUALIZER_TOOL`)은 View 에서만 짓는다
		sw_apply_editor_input_guard(${extension_name}PanelView)
	endif()
	if(list_model_source)
		get_property(model_view_guard_root GLOBAL PROPERTY SW_EDITOR_MODEL_VIEW_GUARD_ROOT)
		get_property(model_imgui_block GLOBAL PROPERTY SW_EDITOR_MODEL_IMGUI_BLOCK)
		if(NOT model_view_guard_root OR NOT model_imgui_block)
			sw_log(Build FATAL_ERROR "sw_add_editor_extension(${extension_name}): SW_EDITOR_MODEL_VIEW_GUARD_ROOT / SW_EDITOR_MODEL_IMGUI_BLOCK is not set - Source/Editor must be configured first")
		endif()
		sw_add_module_part(${extension_name}Model
			OWNER ${extension_name}
			SOURCES ${list_model_source}
			LINK EditorModule Engine EngineDev ${list_linked_module}
		)
		target_include_directories(${extension_name}Model BEFORE PRIVATE "${model_view_guard_root}")
		# 자기 모듈의 `Model` 밖 헤더(View)도 가드한다 — 에디터 층과 같이 기본으로 막고 `[modelViewAllowed]` 에 오른 헤더만 연다.
		get_property(list_model_view_allowed GLOBAL PROPERTY SW_EDITOR_MODEL_VIEW_ALLOWED_HEADERS)
		set(own_view_guard_root "${CMAKE_CURRENT_BINARY_DIR}/${extension_name}ModelViewGuards")
		set(list_own_view_guard "")
		foreach(source IN LISTS list_extension_source)
			file(RELATIVE_PATH source_relative "${CMAKE_SOURCE_DIR}/Source" "${source}")
			if(NOT source MATCHES "\\.h$" OR source_relative IN_LIST list_model_view_allowed)
				continue()
			endif()
			sw_write_layer_guard(list_own_view_guard "${own_view_guard_root}/${source_relative}" "#error \"Editor extension model/view model (a Model folder file) cannot include the view header '${source_relative}' (Config/Rules/Layers/EditorLayers.toml [modelViewAllowed]). Queue a request the view applies, or move the shared value into a Model folder.\"\n")
		endforeach()
		sw_apply_layer_guards(${extension_name}Model "${own_view_guard_root}" ${list_own_view_guard})
		# 에디터 Model 과 같이 imgui 를 링크하지 않고, vcpkg 의 한 include 자리로 보이는 imgui.h 는 사용자 설정 자리의 #error 가 멈춘다(입력 금지 헤더는 그래서 필요 없다).
		target_compile_definitions(${extension_name}Model PRIVATE "IMGUI_USER_CONFIG=\"${model_imgui_block}\"")
	endif()
	add_dependencies(EditorAll ${extension_name})
endfunction()

# ------------------------------------------------------------------------------
# sw_apply_editor_input_guard — 에디터 코드 타깃에 `Source/Editor/Common/Input/EditorImGuiInputGuard.h` 를 imgui.h 의 사용자 헤더로 붙이고 사용 중단을 오류로 올린다
#
# 그 헤더가 ImGui 입력 · 팝업 · 끌어 놓기 함수(imgui_internal.h 의 다른 겹 포함)를 [[deprecated]] 로 다시 선언한다(`docs/agents/EditorUI.md` 입력 절).
# 금지를 받지 않는 파일(ImGui 입력 어댑터 둘 · 노드 캔버스 지우기 입구 EditorNodeGraph.cpp · 입력 위젯을 감싸는 EditorWidgets.cpp)의 표시는 이 함수가 소스 속성으로만 준다
# (SW_EDITOR_INPUT_ADAPTER=1 · SW_EDITOR_NODE_GRAPH_ADAPTER=1 · SW_EDITOR_WIDGET_ADAPTER=1). 나머지 파일은 강제 포함한 EditorImGuiInputGuardMacros.h 가 0 으로 정해 두므로 소스 안
# `#define` 은 다시 정의 오류(-Werror=macro-redefined)로 멈춘다 — 다른 파일이 매크로로 금지를 풀 수 없다. 소스 정의가 붙은 파일은 유니티 묶음에서 빠지고,
# 관문이 PCH 에 구워 둔 0 과 부딪히지 않게 PCH 도 쓰지 않는다. 끄는 옵션은 없다(금지가 꺼진 구성에서 쓴 직접 호출이 켠 구성에서야 드러난다).
# ------------------------------------------------------------------------------
function(sw_apply_editor_input_guard TARGET_NAME)
	target_compile_definitions(${TARGET_NAME} PRIVATE IMGUI_INCLUDE_IMGUI_USER_H
		"IMGUI_USER_H_FILENAME=\"${CMAKE_SOURCE_DIR}/Source/Editor/Common/Input/EditorImGuiInputGuard.h\"")
	target_compile_options(${TARGET_NAME} PRIVATE -Werror=deprecated-declarations -Werror=macro-redefined)
	set(guard_header "${CMAKE_SOURCE_DIR}/Source/Editor/Common/Input/EditorImGuiInputGuardMacros.h")
	if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
		target_compile_options(${TARGET_NAME} PRIVATE "/FI${guard_header}")
	else()
		target_compile_options(${TARGET_NAME} PRIVATE "SHELL:-include ${guard_header}")
	endif()
	# 어댑터는 파일 넷이다. 경로 끝 글자로 맞추면 확장 모듈의 같은 이름 파일까지 금지가 풀리므로 절대 경로로 맞춘다.
	set(editor_common_dir "${CMAKE_SOURCE_DIR}/Source/Editor/Common")
	set(list_input_adapter "${editor_common_dir}/Input/EditorInputGUI.cpp" "${editor_common_dir}/Backend/ImGuiKeyForward.cpp")
	get_target_property(target_source_dir ${TARGET_NAME} SOURCE_DIR)
	get_target_property(list_source ${TARGET_NAME} SOURCES)
	foreach(source IN LISTS list_source)
		get_filename_component(source_path "${source}" ABSOLUTE BASE_DIR "${target_source_dir}")
		set(adapter_mark "")
		if(source_path IN_LIST list_input_adapter)
			set(adapter_mark "SW_EDITOR_INPUT_ADAPTER=1")
		elseif(source_path STREQUAL "${editor_common_dir}/Widgets/EditorNodeGraph.cpp")
			set(adapter_mark "SW_EDITOR_NODE_GRAPH_ADAPTER=1")
		elseif(source_path STREQUAL "${editor_common_dir}/Widgets/EditorWidgets.cpp")
			set(adapter_mark "SW_EDITOR_WIDGET_ADAPTER=1")
		endif()
		if(adapter_mark)
			set_property(SOURCE ${source} TARGET_DIRECTORY ${TARGET_NAME} APPEND PROPERTY COMPILE_DEFINITIONS "${adapter_mark}")
			set_source_files_properties(${source} TARGET_DIRECTORY ${TARGET_NAME} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
		endif()
	endforeach()
endfunction()
