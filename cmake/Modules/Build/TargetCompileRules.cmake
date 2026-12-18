# ==============================================================================
# @file cmake/Modules/Build/TargetCompileRules.cmake
# @brief 타깃 하나의 컴파일 규칙 — 내보내기 매크로 짝 · PCH(진입 헤더 include 경로 · 소스 폴더 include 경로 금지) · 결정성 TU(부동소수점 축약 끄기)
# ==============================================================================
include("${CMAKE_CURRENT_LIST_DIR}/../Environment/WriteFileIfChanged.cmake")

# ------------------------------------------------------------------------------
# 내보내기 매크로 — DLL 마다 `<X>_API` 를 CMake 가 정의한다(언리얼 UBT 가 모듈마다 `<MODULE>_API` 를 DLLEXPORT · DLLIMPORT 로 주는 자리).
#   값은 `Core/Base/Macros.h` 의 원시 매크로 이름이다(`-DSW_GAME_API=SW_DLL_IMPORT`). 플랫폼 갈래는 그 헤더 한 곳에 남고 헤더마다 3 갈래 조건문을 복사하지 않는다.
#   LIB_TYPE SHARED · MODULE: 자기는 내보내기(PRIVATE), 링크한 쪽은 가져오기(INTERFACE). STATIC(정적 모듈 구성): 둘 다 기본값(PUBLIC).
#   OBJECT: 그 종류의 DLL 안에 드는 오브젝트라 내보내기만 준다(PRIVATE). INTERFACE 를 주면 오브젝트를 링크한 DLL 에서 내보내기와 가져오기가 부딪힌다.
#   링크하지 않은 타깃에는 매크로가 없어 그 매크로를 쓴 선언에서 컴파일이 멈춘다(런타임 타깃은 TargetLayers 가드가 `Dev/` include 부터 막는다). 소스를 직접 컴파일해 기본값을 받는 타깃은 두지 않는다
#   (언리얼도 모듈 소스는 그 모듈만 짓는다). 그런 타깃은 라이브러리를 링크하거나 OBJECT 부분으로 그 DLL 에 넣는다.
#   ENGINE(`SW_API`) · MODULE · MODULE_SHARED(진입점 `SW_MODULE_API`)는 표지(`SW_EXPORTS` · `SW_IMPORTS` · `SW_MODULE_EXPORTS`)를 주고 Macros.h 가 고른다.
#   Core 헤더는 Engine 을 링크하지 않는 도구도 읽기 때문이다.
#   매크로는 DLL 마다 하나다. EngineDev 와 DevTools 를 한 매크로로 묶지 않는 까닭: DevTools 가 EngineDev 를 PUBLIC 링크하므로 DevTools 가 EngineDev 형식까지 dllexport 하게 된다.
#   DEV_GAME(GameFrameworkDev.dll)은 호스트가 올리는 공유 모듈이라 SHARED 면 C-ABI 진입점(`SW_MODULE_EXPORTS`)도 함께 내보낸다(EDITOR 와 같은 자리).
# ------------------------------------------------------------------------------
# sw_get_dll_api_macros — 종류 KIND 의 매크로 목록. 표지로 고르는 종류(ENGINE · MODULE · MODULE_SHARED)는 빈 목록이다.
#   KIT 은 키트 넷(런타임 · 클라이언트 · 서버 · Game_Server_OnlineCore)의 매크로다. 키트는 모두 가져오기로 받고 자기 몫만 강제 포함 헤더가 덮는다(`sw_configure_kit_module_compile`).
#   `<X>_API_EXTERN_TEMPLATE` 은 명시적 인스턴스화의 `extern template` 선언에 붙는 짝이다.
function(sw_get_dll_api_macros OUT_VAR KIND)
	if(KIND STREQUAL "GAME")
		set(list_macro SW_GAME_API SW_GAME_API_EXTERN_TEMPLATE)
	elseif(KIND STREQUAL "KIT")
		set(list_macro SW_KIT_API SW_KIT_API_EXTERN_TEMPLATE SW_KIT_CLIENT_API SW_KIT_SERVER_API SW_KIT_SERVER_API_EXTERN_TEMPLATE SW_ONLINE_CORE_SERVER_API)
	elseif(KIND STREQUAL "DEV_TOOLS")
		set(list_macro SW_DEV_TOOLS_API)
	elseif(KIND STREQUAL "DEV_ENGINE")
		set(list_macro SW_DEV_ENGINE_API)
	elseif(KIND STREQUAL "DEV_GAME")
		set(list_macro SW_DEV_GAME_API)
	elseif(KIND STREQUAL "MODULEMANAGER")
		set(list_macro SW_MODULEMANAGER_API)
	elseif(KIND STREQUAL "EDITOR")
		set(list_macro SW_EDITOR_API)
	elseif(KIND MATCHES "^(ENGINE|MODULE|MODULE_SHARED)$")
		set(list_macro "")
	else()
		message(FATAL_ERROR "sw_get_dll_api_macros: KIND 는 ENGINE | GAME | KIT | DEV_TOOLS | DEV_ENGINE | DEV_GAME | MODULEMANAGER | MODULE | MODULE_SHARED | EDITOR 이다 (받은 값: ${KIND})")
	endif()
	set(${OUT_VAR} ${list_macro} PARENT_SCOPE)
endfunction()

# sw_get_dll_api_definitions — 매크로(ARGN)마다 MODE(EXPORT | IMPORT | DEFAULT)의 값을 붙인 정의(`<매크로>=<원시 매크로>`) 목록.
#   `_EXTERN_TEMPLATE` 의 내보내기 값은 SW_DLL_EXPORT_EXTERN_TEMPLATE 다(인스턴스화 선언의 dllexport 는 clang 이 경고한다, Macros.h).
function(sw_get_dll_api_definitions OUT_VAR MODE)
	if(NOT MODE MATCHES "^(EXPORT|IMPORT|DEFAULT)$")
		message(FATAL_ERROR "sw_get_dll_api_definitions: MODE 는 EXPORT | IMPORT | DEFAULT 이다 (받은 값: ${MODE})")
	endif()
	set(list_definition "")
	foreach(macro IN LISTS ARGN)
		if(MODE STREQUAL "EXPORT" AND macro MATCHES "_EXTERN_TEMPLATE$")
			list(APPEND list_definition "${macro}=SW_DLL_EXPORT_EXTERN_TEMPLATE")
		else()
			list(APPEND list_definition "${macro}=SW_DLL_${MODE}")
		endif()
	endforeach()
	set(${OUT_VAR} ${list_definition} PARENT_SCOPE)
endfunction()

function(sw_configure_dll_exports TARGET_NAME LIB_TYPE KIND)
	if(NOT KIND MATCHES "^(ENGINE|GAME|DEV_TOOLS|DEV_ENGINE|DEV_GAME|MODULEMANAGER|MODULE|MODULE_SHARED|EDITOR)$")
		message(FATAL_ERROR "sw_configure_dll_exports(${TARGET_NAME}): KIND 는 ENGINE | GAME | DEV_TOOLS | DEV_ENGINE | DEV_GAME | MODULEMANAGER | MODULE | MODULE_SHARED | EDITOR 이다 (받은 값: ${KIND})")
	endif()
	if(NOT LIB_TYPE MATCHES "^(SHARED|MODULE|STATIC|OBJECT)$")
		message(FATAL_ERROR "sw_configure_dll_exports(${TARGET_NAME}): LIB_TYPE 은 SHARED | MODULE | STATIC | OBJECT 이다 (받은 값: ${LIB_TYPE})")
	endif()

	if(KIND STREQUAL "ENGINE")
		if(LIB_TYPE STREQUAL "SHARED")
			target_compile_definitions(${TARGET_NAME} PRIVATE SW_EXPORTS INTERFACE SW_IMPORTS)
		endif()
		return()
	endif()
	# 동적으로 올리는 모듈(RHI · 게임 · 에디터 · 에디터 확장 · GameFrameworkDev)의 C-ABI 진입점. EditorModule 은 확장 모듈이 링크하는 에디터 API(SW_EDITOR_API)도 함께 내보낸다.
	if((KIND MATCHES "^(MODULE|MODULE_SHARED|EDITOR)$" AND NOT LIB_TYPE STREQUAL "STATIC") OR (KIND STREQUAL "DEV_GAME" AND LIB_TYPE STREQUAL "SHARED"))
		target_compile_definitions(${TARGET_NAME} PRIVATE SW_MODULE_EXPORTS)
	endif()

	sw_get_dll_api_macros(list_macro ${KIND})
	if(NOT list_macro)
		return()
	endif()
	if(LIB_TYPE STREQUAL "STATIC")
		sw_get_dll_api_definitions(list_default_definition DEFAULT ${list_macro})
		target_compile_definitions(${TARGET_NAME} PUBLIC ${list_default_definition})
		return()
	endif()
	sw_get_dll_api_definitions(list_export_definition EXPORT ${list_macro})
	target_compile_definitions(${TARGET_NAME} PRIVATE ${list_export_definition})
	if(NOT LIB_TYPE STREQUAL "OBJECT")
		sw_get_dll_api_definitions(list_import_definition IMPORT ${list_macro})
		target_compile_definitions(${TARGET_NAME} INTERFACE ${list_import_definition})
	endif()
endfunction()

# SW_ENABLE_PCH 가 켜져 있을 때만 PCH 를 건다.
function(sw_configure_pch target_name header_path)
	if(SW_ENABLE_PCH)
		target_precompile_headers(${target_name} PRIVATE "${header_path}")
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_pch_entry_folder — `.cpp` 첫 줄 `#include "pch.h"` 를 푸는 include 경로를 타깃에 준다.
#   그 폴더에는 PCH 진입 헤더(ENTRY, `Source/` 기준 — `Engine/pch.h` · `Core/pch.h`)로 넘기는 생성 헤더 하나뿐이다. 소스 폴더(`Source/Engine`)를
#   include 경로로 내보내면 `#include "Scene/SceneSubsystem.h"` 같은 접두 없는 include 가 풀려 층 가드(`Engine/` 접두로 본다)를 비껴간다.
#   그래서 폴더가 아니라 이 헤더 하나만 내보낸다(`sw_require_source_include_roots` 가 소스 폴더 include 경로를 막는다). NAME 은 생성 폴더 이름이다.
# ------------------------------------------------------------------------------
function(sw_add_pch_entry_folder TARGET_NAME VISIBILITY NAME ENTRY)
	if(NOT EXISTS "${CMAKE_SOURCE_DIR}/Source/${ENTRY}")
		message(FATAL_ERROR "sw_add_pch_entry_folder(${TARGET_NAME}): no PCH entry header Source/${ENTRY}")
	endif()
	set(entry_dir "${CMAKE_BINARY_DIR}/generated/sw/pchentry/${NAME}")
	get_property(previous_entry GLOBAL PROPERTY SW_PCH_ENTRY_${NAME})
	if(NOT previous_entry)
		file(GENERATE OUTPUT "${entry_dir}/pch.h" CONTENT "// generated by sw_add_pch_entry_folder (cmake/Modules/Build/TargetCompileRules.cmake)\n#pragma once\n#include \"${ENTRY}\"\n")
		set_property(GLOBAL PROPERTY SW_PCH_ENTRY_${NAME} "${ENTRY}")
	elseif(NOT previous_entry STREQUAL ENTRY)
		message(FATAL_ERROR "sw_add_pch_entry_folder(${TARGET_NAME}): '${NAME}' already forwards to ${previous_entry}, not ${ENTRY}")
	endif()
	target_include_directories(${TARGET_NAME} ${VISIBILITY} "${entry_dir}")
endfunction()

# ------------------------------------------------------------------------------
# sw_require_source_include_roots — `Source/` 아래 폴더를 include 경로로 가진 타깃이 있으면 구성을 세운다.
#   include 는 `Source/` 기준 전체 경로(`Engine/Scene/SceneSubsystem.h`)로만 풀려야 층 가드가 경로 앞부분으로 층을 안다. `Source/Engine` · 모듈 폴더를
#   include 경로로 주면 접두 없는 include 가 다른 층으로 풀린다. 경로를 주는 줄은 CMake 어디에나 쓸 수 있어 형식으로 막지 못하므로 구성 끝에 여기서 본다.
#   남는 틈(그 파일의 폴더 기준 경로 — 컴파일러가 늘 먼저 본다)은 리뷰가 본다. 루트 CMakeLists 가 모든 타깃을 만든 뒤 부른다.
# ------------------------------------------------------------------------------
function(sw_require_source_include_roots)
	set(source_prefix "${CMAKE_SOURCE_DIR}/Source/")
	string(LENGTH "${source_prefix}" source_prefix_length)
	set(list_violation "")
	sw_get_all_targets(list_target)
	foreach(target IN LISTS list_target)
		foreach(property IN ITEMS INCLUDE_DIRECTORIES INTERFACE_INCLUDE_DIRECTORIES)
			get_target_property(list_include ${target} ${property})
			foreach(include_dir IN LISTS list_include)
				string(SUBSTRING "${include_dir}" 0 ${source_prefix_length} include_prefix)
				if(include_prefix STREQUAL source_prefix)
					list(APPEND list_violation "${target} (${property}): ${include_dir}")
				endif()
			endforeach()
		endforeach()
	endforeach()
	if(list_violation)
		list(JOIN list_violation "\n  " violation_text)
		message(FATAL_ERROR "A target puts a folder under Source/ on its include path — write includes as full Source/-rooted paths "
			"(the PCH entry goes through sw_add_pch_entry_folder):\n  ${violation_text}")
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_shared_pch_owner — 같은 정의를 가진 타깃들이 PCH 하나를 나눠 쓰게 하는 중립 소유자(쓰는 쪽은 `sw_use_shared_pch`).
#   clang 은 PCH 와 명령줄의 `-D` 가 하나라도 다르면 거부한다(`definition of macro 'SW_LOG_TAG' differs`). 소유자는 타깃 고유 정의가 없고
#   `LINK` 만 받아 공통 정의(`SW_IMPORTS` 등)를 물려받는다 — 특정 킷이 소유하면 그 킷의 정의가 PCH 에 구워져 나머지로 샌다.
# ------------------------------------------------------------------------------
function(sw_add_shared_pch_owner OWNER_NAME HEADER_PATH)
	cmake_parse_arguments(ARG "" "" "LINK;DEFINITIONS" ${ARGN})
	if(NOT SW_ENABLE_PCH OR TARGET ${OWNER_NAME})
		return()
	endif()
	set(owner_source "${CMAKE_BINARY_DIR}/generated/sw/pch/${OWNER_NAME}.cpp")
	file(GENERATE OUTPUT "${owner_source}" CONTENT "// ${OWNER_NAME}: shared PCH owner (no code)\n")
	add_library(${OWNER_NAME} OBJECT "${owner_source}")
	target_link_libraries(${OWNER_NAME} PRIVATE ${ARG_LINK})
	if(ARG_DEFINITIONS)
		target_compile_definitions(${OWNER_NAME} PRIVATE ${ARG_DEFINITIONS}) # 쓰는 타깃 모두가 같은 정의를 가질 때만(게임 팩의 `SW_LOG_TAG` · `SW_MODULE_EXPORTS` · 키트 매크로)
	endif()
	# clang 은 PIC 수준이 다른 PCH 를 거부한다 — 쓰는 쪽(동적 구성의 키트 SHARED · 게임 MODULE)이 PIC 이므로 소유자도 같게 짓는다.
	# 정적 모듈 구성은 쓰는 쪽이 STATIC 이라 플랫폼 값(CMAKE_POSITION_INDEPENDENT_CODE — Android 는 켬)을 따른다. COFF(Windows)는 무관하다.
	if(NOT SW_STATIC_MODULES OR CMAKE_POSITION_INDEPENDENT_CODE)
		set(owner_pic ON)
	else()
		set(owner_pic OFF)
	endif()
	set_target_properties(${OWNER_NAME} PROPERTIES FOLDER "Build/PCH" EXCLUDE_FROM_ALL ON POSITION_INDEPENDENT_CODE ${owner_pic})
	sw_enable_undefined_template_error(${OWNER_NAME}) # 쓰는 쪽(키트 · 게임)과 같은 옵션으로 PCH 를 굽는다
	target_precompile_headers(${OWNER_NAME} PRIVATE "${HEADER_PATH}")

	# 쓰는 쪽이 PCH 를 기다리고, PCH 가 바뀌면 다시 컴파일하게 하는 표지 헤더다(`sw_use_shared_pch` 가 강제 포함한다). 소스의 `OBJECT_DEPENDS` 는
	# 유니티 묶음 파일에 옮겨 가지 않아, 정적 구성에서 키트가 PCH 보다 먼저 컴파일됐다. 강제 포함한 헤더는 depfile 에 남는다.
	set(pch_stamp "${CMAKE_CURRENT_BINARY_DIR}/${OWNER_NAME}_built.h")
	if(NOT EXISTS "${pch_stamp}")
		file(WRITE "${pch_stamp}" "")
	endif()
	add_custom_command(OUTPUT "${pch_stamp}"
		COMMAND ${CMAKE_COMMAND} -E touch "${pch_stamp}"
		DEPENDS "$<TARGET_OBJECTS:${OWNER_NAME}>"
		VERBATIM)
	add_custom_target(${OWNER_NAME}_Built DEPENDS "${pch_stamp}")
	set_target_properties(${OWNER_NAME}_Built PROPERTIES FOLDER "Build/PCH")
	set_target_properties(${OWNER_NAME} PROPERTIES SW_PCH_STAMP "${pch_stamp}")
endfunction()

# ------------------------------------------------------------------------------
# sw_use_shared_pch — 타깃이 `sw_add_shared_pch_owner` 의 PCH 를 쓴다(clang-cl · GNU 드라이버 clang 둘 다 — 언리얼 UBT SharedPCH 자리).
#   CMake 의 `REUSE_PRECOMPILE_HEADERS_FROM` 을 쓰지 않는 까닭 둘:
#   - 속성만 세우면(`set_target_properties`) CMake 4.4 는 조용히 무시한다 — `target_precompile_headers( REUSE_FROM )` 이어야 붙는다.
#   - CMake 는 PCH 플래그(`/Yu` · `/FI<cmake_pch.hxx>`)를 명령줄 맨 끝에 둔다. clang-cl 은 PCH 헤더보다 **앞에** 강제 포함한 파일을 건너뛰므로
#     타깃 고유 정의 헤더(`sw_set_target_defs_header`)가 사라진다. 그래서 PCH 플래그를 타깃 옵션 맨 앞(`BEFORE`)에 직접 넣어 정의 헤더 ·
#     의존 타깃의 `FlagOps.gen.h` 가 PCH **뒤에** 읽히게 한다.
#   GNU 드라이버(Linux · Android)는 `-include-pch <소유자>/cmake_pch.hxx.pch`(CMake Compiler/Clang.cmake 의 USE_PCH 와 같은 파일)다 — clang 은 이 PCH 를
#     어떤 `-include` 보다 먼저 싣는다. 명령줄에서 소스 하나만 뺄 수 없으므로 `SKIP_PRECOMPILE_HEADERS` 소스(ABI 다이제스트 · 서버 전용 표시 TU)도
#     PCH 를 싣는다 — 같은 정의 · 옵션이라 결과는 같고 의존만 하나 는다. 소스별 옵션은 유니티 묶음에서 그 소스를 빼므로 쓰지 않는다.
#   PCH 안 헤더는 `/showIncludes` · depfile 에 나오지 않으므로 소유자의 표지 헤더(`SW_PCH_STAMP`)를 강제 포함해 순서와 재컴파일을 건다.
#   clang-cl 의 `SKIP_PRECOMPILE_HEADERS` 소스는 `/Y-` 로 PCH 를 끄므로, 소스가 다 붙은 뒤(리플렉션 단계 뒤) 부른다.
# ------------------------------------------------------------------------------
function(sw_use_shared_pch TARGET_NAME OWNER_NAME)
	if(NOT SW_ENABLE_PCH OR NOT TARGET ${OWNER_NAME})
		return()
	endif()
	get_target_property(owner_binary_dir ${OWNER_NAME} BINARY_DIR)
	set(pch_dir "${owner_binary_dir}/CMakeFiles/${OWNER_NAME}.dir")
	if(MSVC)
		set(pch_header "${pch_dir}/cmake_pch.hxx")
		target_compile_options(${TARGET_NAME} BEFORE PRIVATE "/Yu${pch_header}" "/Fp${pch_dir}/cmake_pch.cxx.pch" "/FI${pch_header}")
	elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
		set(pch_output "${pch_dir}/cmake_pch.hxx.pch")
		# 옵션과 값을 한 항목(SHELL:)으로 둔다. 둘로 나누면 CMake 의 옵션 중복 제거가 값만 떼어 낼 수 있고, 리플렉션 파서가 받는 옵션 목록에서 값이 홀로 남는다.
		target_compile_options(${TARGET_NAME} BEFORE PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include-pch ${pch_output}>")
	else()
		message(FATAL_ERROR "sw_use_shared_pch(${TARGET_NAME}): shared PCH needs clang (clang-cl or the GNU driver), got ${CMAKE_CXX_COMPILER_ID}")
	endif()
	get_target_property(pch_stamp ${OWNER_NAME} SW_PCH_STAMP)
	if(MSVC)
		target_compile_options(${TARGET_NAME} PRIVATE "/FI${pch_stamp}") # PCH 뒤에 읽힌다
	else()
		target_compile_options(${TARGET_NAME} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${pch_stamp}>")
	endif()
	add_dependencies(${TARGET_NAME} ${OWNER_NAME}_Built)
	get_target_property(list_source ${TARGET_NAME} SOURCES)
	foreach(src IN LISTS list_source)
		if(NOT src MATCHES "\\.(cpp|cxx|cc)$")
			continue()
		endif()
		get_source_file_property(skip_pch "${src}" TARGET_DIRECTORY ${TARGET_NAME} SKIP_PRECOMPILE_HEADERS)
		if(skip_pch AND MSVC)
			set_property(SOURCE "${src}" TARGET_DIRECTORY ${TARGET_NAME} APPEND PROPERTY COMPILE_OPTIONS "/Y-")
		endif()
	endforeach()
endfunction()

# ------------------------------------------------------------------------------
# sw_set_target_defs_header — 타깃 고유 정의(`SW_LOG_TAG` · 자기 키트의 내보내기 매크로)를 `-D` 대신 PCH 뒤에 강제 포함하는 헤더로 준다.
#   PCH 를 나눠 쓰려면 명령줄 정의가 같아야 하므로 타깃마다 다른 값은 여기로 옮긴다. `Logger.h` 가 PCH 안에서 기본 `SW_LOG_TAG` 를 정의해
#   두므로 `#undef` 로 덮는다. 인자: LOG_TAG, REGISTRAR_MODULE(등록자의 런타임 모듈 이름 `SW_REGISTRAR_MODULE` — 필수),
#   EXPORT_API(이 타깃이 내보내는 매크로 — 명령줄의 가져오기 값을 `#undef` 하고 내보내기 값으로 다시 정의한다).
#   PCH 안의 헤더가 읽는 정의는 여기서 바꿀 수 없다(PCH 를 만들 때 이미 정해졌다). 그래서 `SW_KIT_API` 를 쓰는 키트 헤더도 PCH 밖이다.
# ------------------------------------------------------------------------------
function(sw_set_target_defs_header TARGET_NAME)
	cmake_parse_arguments(ARG "" "LOG_TAG;REGISTRAR_MODULE" "EXPORT_API" ${ARGN})
	if(NOT ARG_REGISTRAR_MODULE)
		message(FATAL_ERROR "sw_set_target_defs_header(${TARGET_NAME}): REGISTRAR_MODULE <런타임 모듈 이름> 이 없다")
	endif()
	set(content "// ${TARGET_NAME}: per-target definitions (generated)\n#pragma once\n#undef SW_LOG_TAG\n#define SW_LOG_TAG \"${ARG_LOG_TAG}\"\n#define SW_REGISTRAR_MODULE \"${ARG_REGISTRAR_MODULE}\"\n")

	sw_get_dll_api_definitions(list_export_definition EXPORT ${ARG_EXPORT_API})
	foreach(export_definition IN LISTS list_export_definition)
		string(REGEX REPLACE "=.*$" "" export_macro "${export_definition}")
		string(REGEX REPLACE "^[^=]*=" "" export_value "${export_definition}")
		string(APPEND content "#undef ${export_macro}\n#define ${export_macro} ${export_value}\n")
	endforeach()
	set(header "${CMAKE_BINARY_DIR}/generated/sw/targetdefs/${TARGET_NAME}.h")
	file(GENERATE OUTPUT "${header}" CONTENT "${content}")
	if(MSVC)
		target_compile_options(${TARGET_NAME} PRIVATE "/FI${header}")
	else()
		target_compile_options(${TARGET_NAME} PRIVATE "-include${header}") # 붙여 쓴 꼴 — clang-cl 의 /FI 처럼 한 항목이다
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_set_target_identity — PCH 를 혼자 짓는 타깃의 로그 태그(`SW_LOG_TAG`)와 등록자 모듈 이름(`SW_REGISTRAR_MODULE`)을 명령줄 정의로 준다.
#   MODULE 은 그 오브젝트가 들어가는 런타임 이미지 이름이고 없으면 타깃 이름이다. LOG_TAG 가 없으면 MODULE 과 같다.
#   PCH 를 나눠 쓰는 타깃(키트 · 게임)은 `sw_set_target_defs_header` 나 공유 PCH 소유자 정의가 같은 두 값을 준다.
# ------------------------------------------------------------------------------
function(sw_set_target_identity TARGET_NAME)
	cmake_parse_arguments(ARG "" "LOG_TAG;MODULE" "" ${ARGN})
	if(NOT ARG_MODULE)
		set(ARG_MODULE "${TARGET_NAME}")
	endif()
	if(NOT ARG_LOG_TAG)
		set(ARG_LOG_TAG "${ARG_MODULE}")
	endif()
	target_compile_definitions(${TARGET_NAME} PRIVATE "SW_LOG_TAG=\"${ARG_LOG_TAG}\"" "SW_REGISTRAR_MODULE=\"${ARG_MODULE}\"")
endfunction()

# ------------------------------------------------------------------------------
# sw_collect_rollback_contract — 롤백 게임 계약(`IRollbackGame::saveState( vector<uint8>& )` 과 같은 서명)을 구현하는 모듈을 적어 둔다.
#   그 모듈은 결정성 표시가 필수다(표 적용 `sw_apply_deterministic_source_table` 이 끝에 대조한다). `sw_add_module_library` 가 모든 모듈 타깃에 부른다.
#   게이트인 이유: 부동소수점 축약은 컴파일 옵션이라 C++ 형식이 알 수 없고, 표시를 빠뜨려도 빌드는 서고 Debug ↔ Release 의 롤백 해시만 갈린다.
#   순수 가상 `= 0` 인 계약 선언 자체는 뺀다.
# ------------------------------------------------------------------------------
function(sw_collect_rollback_contract TARGET_NAME)
	set(list_rollback_header "")
	foreach(src IN LISTS ARGN)
		if(NOT src MATCHES "\\.h$" OR src MATCHES "^\\$<")
			continue()
		endif()
		if(NOT IS_ABSOLUTE "${src}")
			set(src "${CMAKE_CURRENT_SOURCE_DIR}/${src}")
		endif()
		file(STRINGS "${src}" list_save_state_line ENCODING UTF-8 REGEX "void[ \t]+saveState[ \t]*\\([ \t]*vector<uint8>[ \t]*&")
		list(FILTER list_save_state_line EXCLUDE REGEX "=[ \t]*0[ \t]*;")
		if(list_save_state_line)
			list(APPEND list_rollback_header "${src}")
		endif()
	endforeach()
	if(list_rollback_header)
		set_property(GLOBAL APPEND PROPERTY SW_ROLLBACK_CONTRACT_TARGETS ${TARGET_NAME})
		set_property(GLOBAL PROPERTY SW_ROLLBACK_CONTRACT_HEADERS_${TARGET_NAME} "${list_rollback_header}")
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_apply_deterministic_source_table — 표(`Config/Build/DeterministicSources.json`)의 시뮬레이션 TU 에 결정성 표시를 건다. 루트 CMakeLists 끝(모든 타깃이 선 뒤)에서 한 번 부른다.
#   같은 입력이면 구성 · 컴파일러 · 플랫폼을 넘어 같은 비트를 내야 하는 TU 다. Release 의 Haswell 수준(clang-cl /arch:AVX2 · GNU -march=haswell — X64.cmake)은
#   `a * b + c` 를 FMA 한 번으로 합쳐 반올림이 Debug(FMA 없음)와 달라진다. 씨앗과 사건만 보내고 받는 쪽이 같은 계산을 하는 파괴 네트워킹은 Debug 서버 ↔ Shipping 클라이언트에서 다른 그림이 된다.
#   clang-cl 의 기본 /fp:precise 는 축약을 허락하므로(-ffp-contract=on) 축약만 따로 끈다. 유니티 묶음에서 뺀다(묶음 파일은 묶음의 옵션 하나로 컴파일되어
#   파일별 옵션이 묶음 전체에 퍼지거나 빠진다). PCH 는 그대로 쓴다(축약 옵션은 PCH 호환 검사 대상이 아니다).
#   삼각함수는 `MathUtil` 의 float32 판이 결정적 구현이다(libm 은 CRT 판 · 벡터화 판이 끝 비트를 바꾼다).
#   표시는 그 소스를 짓는 모든 타깃(층 부분 포함)의 디렉터리에 건다. CMakeLists 마다 타깃 · 파일 이름을 손으로 적으면 파일을 옮길 때마다 구성이 한 곳씩 멈췄다.
#   줄의 경로가 없거나, 폴더에 .cpp 가 없거나, 줄의 .cpp 를 짓는 타깃이 없는데 이 구성이 짓지 않는다고 적지도 않았으면 멈춘다(결정성이 소리 없이 꺼지지 않게).
# ------------------------------------------------------------------------------
function(sw_apply_deterministic_source_table)
	set(table "${CMAKE_SOURCE_DIR}/Config/Build/DeterministicSources.json")
	set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${table}")
	file(READ "${table}" table_json)
	string(JSON entry_count ERROR_VARIABLE table_error LENGTH "${table_json}" _deterministicSources)
	if(table_error OR NOT entry_count GREATER 0)
		message(FATAL_ERROR "${table}: _deterministicSources 를 읽지 못했다 (${table_error})")
	endif()
	set(list_deterministic_source "")
	math(EXPR entry_last "${entry_count} - 1")
	foreach(entry_index RANGE ${entry_last})
		string(JSON entry_path MEMBER "${table_json}" _deterministicSources ${entry_index})
		set(entry_absolute "${CMAKE_SOURCE_DIR}/${entry_path}")
		if(entry_path MATCHES "^Source/.+/$" AND IS_DIRECTORY "${entry_absolute}")
			sw_glob_source_tree(list_folder_source RECURSE "${entry_absolute}*.cpp")
			list(FILTER list_folder_source EXCLUDE REGEX "${SW_TEST_SOURCE_REGEX}")
			if(NOT list_folder_source)
				message(FATAL_ERROR "${table}: '${entry_path}' 아래에 .cpp 가 없다 — 옮겼으면 줄도 고치세요")
			endif()
			list(APPEND list_deterministic_source ${list_folder_source})
		elseif(entry_path MATCHES "^Source/.+\\.cpp$" AND EXISTS "${entry_absolute}" AND NOT IS_DIRECTORY "${entry_absolute}")
			list(APPEND list_deterministic_source "${entry_absolute}")
		else()
			message(FATAL_ERROR "${table}: '${entry_path}' 는 있는 `Source/` 의 .cpp 나 폴더(끝에 /)가 아니다 — 옮겼으면 줄도 고치세요")
		endif()
	endforeach()
	list(REMOVE_DUPLICATES list_deterministic_source)

	if(MSVC)
		set(contract_off "/clang:-ffp-contract=off")
	else()
		set(contract_off "-ffp-contract=off")
	endif()
	set(list_unmarked ${list_deterministic_source})
	set(list_marked_directory "")
	sw_get_all_targets(list_target)
	foreach(target IN LISTS list_target)
		sw_get_target_compiled_sources(list_target_source ${target})
		if(NOT list_target_source)
			continue()
		endif()
		# 교집합 = 타깃 소스 − (타깃 소스 − 표의 소스)
		set(list_other_source ${list_target_source})
		list(REMOVE_ITEM list_other_source ${list_deterministic_source})
		set(list_hit ${list_target_source})
		if(list_other_source)
			list(REMOVE_ITEM list_hit ${list_other_source})
		endif()
		if(list_hit)
			set_source_files_properties(${list_hit} TARGET_DIRECTORY ${target} PROPERTIES
				COMPILE_OPTIONS "${contract_off}"
				SKIP_UNITY_BUILD_INCLUSION ON)
			get_target_property(target_source_dir ${target} SOURCE_DIR)
			list(APPEND list_marked_directory "${target_source_dir}")
			list(REMOVE_ITEM list_unmarked ${list_hit})
		endif()
	endforeach()

	get_property(list_excluded GLOBAL PROPERTY SW_EXCLUDED_SOURCES)
	if(list_unmarked AND list_excluded)
		list(REMOVE_ITEM list_unmarked ${list_excluded})
	endif()
	if(list_unmarked)
		list(JOIN list_unmarked "\n  " unmarked_text)
		message(FATAL_ERROR "${table}: no target builds these deterministic sources and this configuration does not declare them excluded "
			"(sw_declare_excluded_sources) — fix the table line or the target that should build them:\n  ${unmarked_text}")
	endif()

	# 롤백 계약 모듈은 자기 디렉터리에 표시한 소스가 있어야 한다(소스 속성은 디렉터리마다라 층 부분 · 모듈이 같은 디렉터리에서 받는다).
	get_property(list_rollback_target GLOBAL PROPERTY SW_ROLLBACK_CONTRACT_TARGETS)
	foreach(target IN LISTS list_rollback_target)
		get_target_property(target_source_dir ${target} SOURCE_DIR)
		if(NOT target_source_dir IN_LIST list_marked_directory)
			get_property(list_rollback_header GLOBAL PROPERTY SW_ROLLBACK_CONTRACT_HEADERS_${target})
			message(FATAL_ERROR "${target} implements the rollback contract (saveState( vector<uint8>& ) in ${list_rollback_header}) "
				"but builds no deterministic source - add its simulation .cpp files to ${table}")
		endif()
	endforeach()
endfunction()

# ------------------------------------------------------------------------------
# 층 경계 가드 — 아래 층 부분의 include 자리 맨 앞에, 위 층 헤더와 같은 경로의 `#error` 파일을 둔다. 아래 층이 위 층 헤더를 include 하면
# (헤더를 거쳐 닿는 전이 include 도) 진짜 헤더 대신 가드를 찾아 컴파일이 멈춘다. Engine 층 · Editor 층이 함께 쓴다.
#
# sw_write_layer_guard: sw_write_file_if_changed 로 쓰고 LIST_VAR 에 경로를 더한다.
# sw_apply_layer_guards: 이번 구성이 쓰지 않은 옛 가드(사라진 헤더)를 지우고 PART 의 include 자리 맨 앞에 GUARD_ROOT 를 둔다.
# ------------------------------------------------------------------------------
function(sw_write_layer_guard LIST_VAR GUARD_PATH CONTENT)
	sw_write_file_if_changed("${GUARD_PATH}" "${CONTENT}")
	list(APPEND ${LIST_VAR} "${GUARD_PATH}")
	set(${LIST_VAR} ${${LIST_VAR}} PARENT_SCOPE)
endfunction()

function(sw_apply_layer_guards PART GUARD_ROOT)
	set(list_new_guard ${ARGN})
	set(manifest_path "${GUARD_ROOT}.manifest")
	if(EXISTS "${manifest_path}")
		file(STRINGS "${manifest_path}" list_old_guard)
		if(list_new_guard)
			list(REMOVE_ITEM list_old_guard ${list_new_guard})
		endif()
		foreach(old_guard IN LISTS list_old_guard)
			file(REMOVE "${old_guard}")
		endforeach()
	endif()
	string(REPLACE ";" "
" manifest_content "${list_new_guard}")
	file(WRITE "${manifest_path}" "${manifest_content}
")
	target_include_directories(${PART} BEFORE PRIVATE "${GUARD_ROOT}")
endfunction()

# sw_add_layer_guards: 부분 PART(층 LAYER)의 include 자리 맨 앞에 모듈 MODULE(Engine · GameFramework · Core · Editor)의 LAYER 보다 위 층 가드 폴더를 모두 둔다.
#   폴더 `layer<N>` 는 층 N 의 헤더마다 `#error` 를 담는다. configure 생성기(`Scripts/generators/module_layer_guards.py` · `editor_layer_guards.py`)가 표(`Config/Rules/Layers/<MODULE>Layers.toml`)로 쓰고,
#   층 목록은 같은 생성기가 쓴 `SW_<MODULE>_LAYER_LIST` 다.
function(sw_add_layer_guards PART LAYER MODULE)
	string(TOUPPER "${MODULE}" module_upper)
	if(NOT DEFINED SW_${module_upper}_LAYER_LIST)
		message(FATAL_ERROR "sw_add_layer_guards(${PART}): SW_${module_upper}_LAYER_LIST is not set - include ${MODULE}Layers.cmake first")
	endif()
	set(list_guard_dir "")
	foreach(upper_layer IN LISTS SW_${module_upper}_LAYER_LIST)
		if(upper_layer GREATER LAYER)
			list(APPEND list_guard_dir "${CMAKE_BINARY_DIR}/generated/sw/${MODULE}LayerGuards/layer${upper_layer}")
		endif()
	endforeach()
	if(list_guard_dir)
		target_include_directories(${PART} BEFORE PRIVATE ${list_guard_dir})
	endif()
endfunction()

# sw_add_folder_guards: 층 표의 `[folderGuard]` 줄(`<VAR_PREFIX>_FOLDER_GUARD_<번호>_DIR` · `_SOURCES`, 모듈 폴더 ROOT_DIR 기준)마다 그 폴더의 .cpp 에만 가드 폴더를 둔다.
#   같은 층 부분 안의 폴더 하나(물리)가 아래 층 헤더(OS 시계)를 읽지 못하게 하는 자리다 — 층 가드는 위 층만 막는다. 소스의 include 자리는 타깃의 것보다 앞이라
#   가드의 `#error` 파일이 진짜 헤더보다 먼저 잡힌다(`sw_allow_dev_headers` 와 같은 소스 속성). 소스 속성이 다른 파일은 유니티 묶음에서 빠진다.
#   층 부분을 만드는 디렉터리에서 부른다(소스 속성은 디렉터리 범위다).
function(sw_add_folder_guards VAR_PREFIX ROOT_DIR)
	foreach(guard_index IN LISTS ${VAR_PREFIX}_FOLDER_GUARD_LIST)
		list(TRANSFORM ${VAR_PREFIX}_FOLDER_GUARD_${guard_index}_SOURCES PREPEND "${ROOT_DIR}/" OUTPUT_VARIABLE list_guarded_source)
		sw_normalize_source_paths(list_guarded_source)
		if(list_guarded_source)
			set_property(SOURCE ${list_guarded_source} APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/generated/sw/${${VAR_PREFIX}_FOLDER_GUARD_${guard_index}_DIR}")
		endif()
	endforeach()
endfunction()

# ------------------------------------------------------------------------------
# 타깃 경계 가드 — 위 층 가드와 같은 틀을 타깃 단위로 넓힌다. `Source/` 가 모든 타깃의 include 루트라 층 표 밖(Core → Engine, Engine → GameFramework, 키트 → 매니페스트 밖 키트)은
# 헤더만 쓰면 컴파일 · 링크가 되었다. 가드는 configure 의 `Scripts/generators/target_guards.py` 가 표(`Config/Rules/Layers/TargetLayers.toml`)와 매니페스트로 쓴다.
#
# sw_apply_target_layer_guard: 타깃의 include 자리 맨 앞에 가드들의 단위 폴더를 둔다. 부분(`sw_add_module_part`)은 디렉터리 끝에 소유 타깃의 include 자리를 받는다(DEFER).
#   가드 하나는 단위 폴더 목록이다(`SW_TARGET_LAYER_GUARD_UNITS_<가드>`). 단위는 모든 타깃이 나눠 쓰고 `#error` 만 담아 순서가 막는 헤더를 바꾸지 않는다.
# sw_apply_module_layer_guard: 모듈 종류의 공통 가드와 모듈별 가드(`module/<이름>` — 매니페스트 전이 폐쇄 밖 모듈의 헤더)를 건다.
# ------------------------------------------------------------------------------
include("${CMAKE_BINARY_DIR}/generated/sw/config/TargetLayers.cmake")
set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/Config/Rules/Layers/TargetLayers.toml")

function(sw_apply_target_layer_guard TARGET_NAME)
	set(list_guard ${ARGN})
	if(SW_TARGET_TYPE STREQUAL "Server")
		list(APPEND list_guard serverbuild) # 전용 서버 구성은 렌더러 · `Client/` 헤더를 읽지 않는다
	elseif(SW_TARGET_TYPE STREQUAL "Client")
		list(APPEND list_guard clientbuild) # 클라이언트 구성은 `Server/` 헤더를 읽지 않는다
	endif()
	set(list_unit_dir "")
	foreach(guard IN LISTS list_guard)
		if(NOT guard IN_LIST SW_TARGET_LAYER_GUARDS)
			message(FATAL_ERROR "sw_apply_target_layer_guard(${TARGET_NAME}): unknown guard '${guard}' (Config/Rules/Layers/TargetLayers.toml, or a module without a manifest)")
		endif()
		foreach(unit IN LISTS SW_TARGET_LAYER_GUARD_UNITS_${guard})
			list(APPEND list_unit_dir "${SW_TARGET_LAYER_GUARD_DIR}/${unit}")
		endforeach()
	endforeach()
	list(REMOVE_DUPLICATES list_unit_dir)
	if(list_unit_dir)
		target_include_directories(${TARGET_NAME} BEFORE PRIVATE ${list_unit_dir})
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_enable_undefined_template_error: 정의를 보지 못한 템플릿 함수를 부르면 컴파일이 멈춘다(clang `-Werror=undefined-func-template`).
# 템플릿 몸체를 `.inl` 로 뺀 헤더(`GameObjectManager.inl` — 헤더를 읽는 TU 400 여 개 중 부르는 TU 만 읽게)는 `.inl` 를 빠뜨리면 링크에서야 정의 없는 심볼로 섰고,
# 같은 이미지의 다른 TU 가 같은 인자로 실체화하면 링크도 지나 숨었다(W-S4). 다른 TU 에 실체화가 있는 템플릿은 `extern template` 선언으로 알린다(`SharedAssetCache`).
# 엔진 · GameFramework · 키트 · 게임만 건다 — 부분(`sw_add_module_part`)과 Jolt 오브젝트는 디렉터리 끝에 소유 타깃의 옵션을 받는다(DEFER). MSVC 에는 같은 진단이 없다.
# ------------------------------------------------------------------------------
function(sw_enable_undefined_template_error TARGET_NAME)
	if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
		target_compile_options(${TARGET_NAME} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Werror=undefined-func-template>)
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_allow_dev_headers: 소스 목록 가운데 개발 전용 `Dev/` · 테스트(SW_TEST_SOURCE_REGEX) C++ 파일에만 가드 GUARD 가 막은 개발용 헤더(`[devAllow]` 접두어)를 연다(TargetLayers.toml). 게임만 쓴다.
# 소스의 include 자리는 타깃의 것보다 앞이라 진짜 헤더를 잇는 파일이 `#error` 가드보다 먼저 잡힌다. 소스 속성이 다른 파일은 유니티 묶음에서 빠진다 — 묶음 안에서 다른 소스로 새지 않는다.
# 타깃을 만드는 디렉터리에서 부른다(층 부분도 같은 디렉터리라 함께 받는다).
# ------------------------------------------------------------------------------
function(sw_allow_dev_headers GUARD)
	if(NOT GUARD IN_LIST SW_TARGET_LAYER_DEV_ALLOW_GUARDS)
		message(FATAL_ERROR "sw_allow_dev_headers: '${GUARD}' opens no development header ([devAllow], Config/Rules/Layers/TargetLayers.toml)")
	endif()
	# `Dev/` 는 표(DevFolders.json → SW_DEV_ONLY_SOURCE_PATTERNS)에 적은 자리만이고 저장소 뿌리에 묶는다 — 앵커 없는 `/Dev/` 는 상위 폴더 이름에도 맞는다.
	sw_escape_regex(source_root_regex "${CMAKE_SOURCE_DIR}")
	set(list_dev_source "")
	foreach(dev_pattern IN LISTS SW_DEV_ONLY_SOURCE_PATTERNS)
		set(list_match ${ARGN})
		list(FILTER list_match INCLUDE REGEX "^${source_root_regex}${dev_pattern}.*\\.cpp$")
		list(APPEND list_dev_source ${list_match})
	endforeach()
	set(list_test_source ${ARGN}) # 테스트 자리는 판정 하나(SW_TEST_SOURCE_REGEX)로 본다 — `Test/` 뿌리로 옮긴 테스트도 연다
	list(FILTER list_test_source INCLUDE REGEX "${SW_TEST_SOURCE_REGEX}")
	list(FILTER list_test_source INCLUDE REGEX "\\.cpp$")
	list(APPEND list_dev_source ${list_test_source})
	list(REMOVE_DUPLICATES list_dev_source)
	if(list_dev_source)
		set_property(SOURCE ${list_dev_source} APPEND PROPERTY INCLUDE_DIRECTORIES "${SW_TARGET_LAYER_GUARD_DIR}/devallow/${GUARD}")
	endif()
	# 리플렉션 파서는 타깃 하나의 include 로 `Dev/` .cpp 도 읽어 소스 속성을 보지 못한다. 같은 디렉터리의 리플렉션 단계가 이 폴더를 앞에 둔다(막는 것은 컴파일의 소스별 가드다).
	set_property(DIRECTORY PROPERTY SW_REFLECTION_DEV_ALLOW_DIR "${SW_TARGET_LAYER_GUARD_DIR}/devallow/${GUARD}")
endfunction()

function(sw_apply_module_layer_guard TARGET_NAME KIND MODULE_NAME CONTENT_OWNER)
	if(KIND STREQUAL "rhi")
		sw_apply_target_layer_guard(${TARGET_NAME} engine)
	elseif(KIND STREQUAL "gameframework")
		# 개발 전용 공유 모듈(GameFrameworkDev)은 자기 폴더(`Dev/Game`)를 보는 제 가드를 표에 둔다 — 종류 가드는 그 폴더를 런타임에서 막는다.
		string(TOLOWER "${MODULE_NAME}" module_guard)
		if(module_guard IN_LIST SW_TARGET_LAYER_GUARDS)
			sw_apply_target_layer_guard(${TARGET_NAME} ${module_guard})
		else()
			sw_apply_target_layer_guard(${TARGET_NAME} gameframework)
		endif()
	elseif(KIND STREQUAL "editor")
		sw_apply_target_layer_guard(${TARGET_NAME} editor)
	elseif(KIND STREQUAL "kit" OR KIND STREQUAL "editorextension" OR KIND STREQUAL "devfeature")
		sw_apply_target_layer_guard(${TARGET_NAME} ${KIND} module/${MODULE_NAME})
	elseif(KIND STREQUAL "game")
		# 게임 모듈은 이름이 모두 SWGame 이라 콘텐츠 주인(`game:<폴더>`)으로 가른다.
		string(REPLACE "game:" "SWGame_" game_guard "${CONTENT_OWNER}")
		sw_apply_target_layer_guard(${TARGET_NAME} game module/${game_guard})
	else()
		message(FATAL_ERROR "sw_apply_module_layer_guard(${TARGET_NAME}): unknown module kind '${KIND}'")
	endif()
endfunction()
