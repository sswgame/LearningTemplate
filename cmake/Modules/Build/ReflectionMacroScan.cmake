# ==============================================================================
# @file cmake/Modules/Build/ReflectionMacroScan.cmake
# @brief 리플렉션 입력의 확장자 — 구성 때 훑기와 빌드 때 후보 검사(`cmake -P`)가 같은 판정을 쓴다
# @details 리플렉션 입력은 확장자(`SW_REFLECTION_INPUT_EXTENSIONS`)가 맞고 줄 머리 매크로(`sw_filter_files_with_line( … REFLECTION_MACRO_LINE_PATTERN … )`)가 있는 파일이다.
#          두 값은 `Scripts/common/project_constants.py` 한 곳에 있고 파이썬 도구(`common.cpp_text.is_reflection_input`)도 같은 값을 쓴다. `cmake -P` 로 돌 때는 부르는 쪽이 `-DSW_GENERATED_CMAKE_VARS=<ConfigVars.cmake>` 를 준다.
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

if(NOT DEFINED SW_REFLECTION_MACRO_LINE_PATTERN)
	if(NOT SW_GENERATED_CMAKE_VARS OR NOT EXISTS "${SW_GENERATED_CMAKE_VARS}")
		sw_log(Reflection FATAL_ERROR "ReflectionMacroScan.cmake needs the project constants (SW_GENERATED_CMAKE_VARS = '${SW_GENERATED_CMAKE_VARS}')")
	endif()
	include("${SW_GENERATED_CMAKE_VARS}")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/SourceLineScan.cmake")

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
