# ==============================================================================
# @file cmake/Modules/Build/SourceLineScan.cmake
# @brief 파일 목록에서 규칙에 맞는 줄이 있는 파일을 고른다 — `sw_filter_files_with_line(<OUT> <규칙> <파일>...)`
# @details 규칙 이름은 `project_constants.py` 의 상수 이름이고 정규식은 CMake 변수 `SW_<규칙>` 이다.
#          저장소 구성은 `Source/` · `Test/` 의 파일을 `run-generators` 가 한 번에 낸 표(SourceLineMatches.cmake, GenerateConfigConstants.cmake 가 올린다)로
#          본다(파일마다 묻지 않고 목록 연산으로 거른다). 그 밖의 파일 · 표가 없는 구성 · `cmake -P`(빌드 때 후보 검사)는 직접 읽는다.
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ARGN 가운데 규칙에 맞는 줄이 있는 파일을 받은 순서대로 OUT_VAR 에 담는다. 파일은 절대 경로로 준다.
function(sw_filter_files_with_line OUT_VAR RULE)
	if(NOT DEFINED SW_${RULE})
		sw_log(Build FATAL_ERROR "sw_filter_files_with_line: SW_${RULE} is not defined (Scripts/common/project_constants.py)")
	endif()
	# 표는 저장소 뿌리를 `//` 로 적는다 — 뿌리 경로를 정규식에 넣지 않고(이스케이프 없이) 글자 치환만으로 견준다.
	string(REPLACE "${CMAKE_SOURCE_DIR}/" "//" list_unscanned "${ARGN}")
	set(list_without "") # 맞는 줄이 없는 파일
	get_property(scanned_regex GLOBAL PROPERTY SW_LINE_SCAN_PATH_REGEX)
	if(scanned_regex)
		set(list_without ${list_unscanned})
		list(FILTER list_without INCLUDE REGEX "${scanned_regex}")
		list(FILTER list_without EXCLUDE REGEX "/\\.\\.?/") # `..` 가 든 경로는 표의 열쇠와 달라 직접 읽는다
		if(list_without)
			list(REMOVE_ITEM list_unscanned ${list_without})
			get_property(list_match GLOBAL PROPERTY "SW_LINE_MATCHES:${RULE}")
			if(list_match)
				list(REMOVE_ITEM list_without ${list_match})
			endif()
		endif()
	endif()
	foreach(path IN LISTS list_unscanned)
		string(REGEX REPLACE "^//" "${CMAKE_SOURCE_DIR}/" file_path "${path}")
		# ENCODING UTF-8: 없으면 file(STRINGS) 가 한글 바이트에서 줄을 끊어 주석 중간의 글이 `^` 에 맞는다.
		file(STRINGS "${file_path}" list_line ENCODING UTF-8 REGEX "${SW_${RULE}}")
		if(NOT list_line)
			list(APPEND list_without "${path}")
		endif()
	endforeach()
	set(list_result ${ARGN})
	if(list_without)
		string(REPLACE "//" "${CMAKE_SOURCE_DIR}/" list_without "${list_without}")
		list(REMOVE_ITEM list_result ${list_without})
	endif()
	set(${OUT_VAR} "${list_result}" PARENT_SCOPE)
endfunction()
