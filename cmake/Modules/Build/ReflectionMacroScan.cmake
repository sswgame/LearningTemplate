# ==============================================================================
# @file cmake/Modules/Build/ReflectionMacroScan.cmake
# @brief 파일이 리플렉션 입력인지 — 구성 때 훑기와 빌드 때 후보 검사(`cmake -P`)가 같은 판정을 쓴다
# @details 확장자(`SW_REFLECTION_INPUT_EXTENSIONS`)와 줄 머리 매크로(`SW_REFLECTION_MACRO_LINE_PATTERN`)는 `Scripts/common/project_constants.py` 한 곳에 있고,
#          파이썬 도구(`common.cpp_text.is_reflection_input`)도 같은 값을 쓴다. `cmake -P` 로 돌 때는 부르는 쪽이 `-DSW_GENERATED_CMAKE_VARS=<ConfigVars.cmake>` 를 준다.
# ==============================================================================

if(NOT DEFINED SW_REFLECTION_MACRO_LINE_PATTERN)
	if(NOT SW_GENERATED_CMAKE_VARS OR NOT EXISTS "${SW_GENERATED_CMAKE_VARS}")
		message(FATAL_ERROR "[Reflection] ReflectionMacroScan.cmake needs the project constants (SW_GENERATED_CMAKE_VARS = '${SW_GENERATED_CMAKE_VARS}')")
	endif()
	include("${SW_GENERATED_CMAKE_VARS}")
endif()

# 줄 머리에 반사 매크로가 있으면 OUT_VAR 가 ON 이다. 확장자는 보지 않는다(입력 판정은 `sw_is_reflection_input`).
# 구성 때는 지난 판정을 다시 쓴다(감사 104-11). 입력 약 6000 개 · 71 MB 를 파이썬으로 읽어 재면 디스크 캐시가 찬 상태 2 초, 빈 상태 18 초였다.
# `cmake -P`(빌드 때 후보 검사)는 바뀐 헤더를 실제로 읽어야 하고 저장할 자리도 없어 늘 읽는다.
function(sw_has_reflection_macro OUT_VAR FILE_PATH)
	if(CMAKE_SCRIPT_MODE_FILE)
		sw_read_reflection_macro(reflected "${FILE_PATH}")
	else()
		get_property(loaded GLOBAL PROPERTY SW_REFLECTION_SCAN_LOADED)
		if(NOT loaded)
			set_property(GLOBAL PROPERTY SW_REFLECTION_SCAN_LOADED ON)
			set(cache_file "${CMAKE_BINARY_DIR}/CMakeFiles/swReflectionScan.cmake")
			sw_load_reflection_scan_cache("${cache_file}")
			# 뿌리 CMakeLists 를 다 읽은 뒤 한 번 저장한다(DEFER 의 인자는 부를 때 풀린다).
			cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL sw_save_reflection_scan_cache "${CMAKE_BINARY_DIR}/CMakeFiles/swReflectionScan.cmake")
		endif()
		sw_find_reflection_macro_cached(reflected "${FILE_PATH}")
	endif()
	set(${OUT_VAR} ${reflected} PARENT_SCOPE)
endfunction()

function(sw_read_reflection_macro OUT_VAR FILE_PATH)
	# ENCODING UTF-8: 없으면 file(STRINGS) 가 한글 바이트에서 줄을 끊어 주석 중간의 `ENUM(` 도 `^` 에 맞는다.
	file(STRINGS "${FILE_PATH}" list_reflect_line ENCODING UTF-8 REGEX "${SW_REFLECTION_MACRO_LINE_PATTERN}")
	if(list_reflect_line)
		set(${OUT_VAR} ON PARENT_SCOPE)
	else()
		set(${OUT_VAR} OFF PARENT_SCOPE)
	endif()
endfunction()

# 파일의 고친 시각(마이크로초) · 크기가 지난 판정 때와 같으면 그 판정이고, 아니면 읽는다. 판정은 전역 속성에 남는다.
function(sw_find_reflection_macro_cached OUT_VAR FILE_PATH)
	file(TIMESTAMP "${FILE_PATH}" modified "%s.%f" UTC)
	file(SIZE "${FILE_PATH}" size)
	get_property(entry GLOBAL PROPERTY "SW_REFLECTION_SCAN:${FILE_PATH}")
	if(entry STREQUAL "${modified}:${size}:ON")
		set(reflected ON)
	elseif(entry STREQUAL "${modified}:${size}:OFF")
		set(reflected OFF)
	else()
		sw_read_reflection_macro(reflected "${FILE_PATH}")
		set_property(GLOBAL PROPERTY "SW_REFLECTION_SCAN:${FILE_PATH}" "${modified}:${size}:${reflected}")
	endif()
	set_property(GLOBAL APPEND PROPERTY SW_REFLECTION_SCAN_SEEN "${FILE_PATH}")
	set(${OUT_VAR} ${reflected} PARENT_SCOPE)
endfunction()

# 저장한 판정이 아직 맞는 조건 — 매크로 패턴과 이 파일(읽는 방법)이 같아야 한다.
function(sw_get_reflection_scan_signature OUT_VAR)
	file(MD5 "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" rule_digest)
	set(${OUT_VAR} "${rule_digest} ${SW_REFLECTION_MACRO_LINE_PATTERN}" PARENT_SCOPE)
endfunction()

function(sw_load_reflection_scan_cache CACHE_FILE)
	if(EXISTS "${CACHE_FILE}")
		sw_get_reflection_scan_signature(current_signature)
		include("${CACHE_FILE}")
	endif()
endfunction()

# 이번에 본 파일만 적는다(지운 파일의 줄은 빠진다). 쓰다 끊긴 파일이 다음 구성을 세우지 않게 옆에 쓰고 바꿔 넣는다.
function(sw_save_reflection_scan_cache CACHE_FILE)
	sw_get_reflection_scan_signature(signature)
	get_property(list_path GLOBAL PROPERTY SW_REFLECTION_SCAN_SEEN)
	set(text "if(current_signature STREQUAL [==[${signature}]==])\n")
	foreach(path IN LISTS list_path)
		get_property(entry GLOBAL PROPERTY "SW_REFLECTION_SCAN:${path}")
		string(APPEND text "set_property(GLOBAL PROPERTY [==[SW_REFLECTION_SCAN:${path}]==] [==[${entry}]==])\n")
	endforeach()
	string(APPEND text "endif()\n")
	file(WRITE "${CACHE_FILE}.tmp" "${text}")
	file(RENAME "${CACHE_FILE}.tmp" "${CACHE_FILE}")
endfunction()

# 리플렉션 입력의 확장자에 맞는 경로 정규식(`\.(h|hpp|cpp)$`)을 OUT_VAR 에 담는다 — 소스 목록에서 입력 후보를 고를 때 쓴다.
function(sw_get_reflection_input_regex OUT_VAR)
	set(list_alternative "")
	foreach(extension IN LISTS SW_REFLECTION_INPUT_EXTENSIONS)
		string(SUBSTRING "${extension}" 1 -1 extension_name)
		list(APPEND list_alternative "${extension_name}")
	endforeach()
	list(JOIN list_alternative "|" alternative_text)
	set(${OUT_VAR} "\\.(${alternative_text})$" PARENT_SCOPE)
endfunction()

# DIRECTORY 아래(재귀) 리플렉션 입력 확장자의 glob 패턴들을 OUT_VAR 에 담는다(`sw_glob_source_tree` 에 넘긴다).
function(sw_get_reflection_input_globs OUT_VAR DIRECTORY)
	set(list_glob "")
	foreach(extension IN LISTS SW_REFLECTION_INPUT_EXTENSIONS)
		list(APPEND list_glob "${DIRECTORY}/*${extension}")
	endforeach()
	set(${OUT_VAR} ${list_glob} PARENT_SCOPE)
endfunction()

# 리플렉션 입력(입력 확장자 + 줄 머리 반사 매크로)이면 OUT_VAR 가 ON 이다.
function(sw_is_reflection_input OUT_VAR FILE_PATH)
	sw_get_reflection_input_regex(input_regex)
	if(NOT FILE_PATH MATCHES "${input_regex}")
		set(${OUT_VAR} OFF PARENT_SCOPE)
		return()
	endif()
	sw_has_reflection_macro(reflected "${FILE_PATH}")
	set(${OUT_VAR} ${reflected} PARENT_SCOPE)
endfunction()
