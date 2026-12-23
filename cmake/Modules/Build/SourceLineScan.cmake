# ==============================================================================
# @file cmake/Modules/Build/SourceLineScan.cmake
# @brief 소스에 규칙에 맞는 줄이 있는가 — `sw_file_has_line(<OUT> <파일> <규칙>)`
# @details 규칙 이름은 `project_constants.py` 의 상수 이름이고 정규식은 CMake 변수 `SW_<규칙>` 이다.
#          저장소 구성은 `Source/` · `Test/` 의 파일을 `run-generators` 가 한 번에 낸 표(SourceLineMatches.cmake, GenerateConfigConstants.cmake 가 올린다)로
#          본다(파일마다 시각 · 크기를 묻지 않는다). 그 밖의 파일 · 표가 없는 구성 · `cmake -P`(빌드 때 후보 검사)는 직접 읽는다.
# ==============================================================================
include_guard(GLOBAL)

function(sw_file_has_line OUT_VAR FILE_PATH RULE)
	# 표의 열쇠는 정규화한 절대 경로다 — `..` 가 든 경로가 조용히 "없음" 이 되지 않게 먼저 편다.
	# 대부분은 이미 편 경로다 — 부를 때마다 펴면 파일 수천 개에 초 단위가 든다.
	if(NOT IS_ABSOLUTE "${FILE_PATH}" OR FILE_PATH MATCHES "/\\.\\.?/")
		get_filename_component(FILE_PATH "${FILE_PATH}" ABSOLUTE)
	endif()
	# 표가 훑은 뿌리 아래의 파일만 표를 본다. 표를 올리지 않은 구성(작은 테스트 프로젝트 · `-P`)은 뿌리가 비어 모두 직접 읽는다.
	get_property(list_scanned_root GLOBAL PROPERTY SW_LINE_SCAN_ROOTS)
	get_property(suffix_regex GLOBAL PROPERTY SW_LINE_SCAN_SUFFIX_REGEX)
	foreach(root IN LISTS list_scanned_root)
		string(FIND "${FILE_PATH}" "${root}" root_position)
		if(root_position EQUAL 0 AND FILE_PATH MATCHES "${suffix_regex}")
			get_property(matched GLOBAL PROPERTY "SW_LINE_MATCH:${RULE}:${FILE_PATH}" SET)
			if(matched)
				set(${OUT_VAR} ON PARENT_SCOPE)
			else()
				set(${OUT_VAR} OFF PARENT_SCOPE)
			endif()
			return()
		endif()
	endforeach()
	if(NOT DEFINED SW_${RULE})
		sw_log(Build FATAL_ERROR "sw_file_has_line: SW_${RULE} is not defined (Scripts/common/project_constants.py)")
	endif()
	# ENCODING UTF-8: 없으면 file(STRINGS) 가 한글 바이트에서 줄을 끊어 주석 중간의 글이 `^` 에 맞는다.
	file(STRINGS "${FILE_PATH}" list_line ENCODING UTF-8 REGEX "${SW_${RULE}}")
	if(list_line)
		set(${OUT_VAR} ON PARENT_SCOPE)
	else()
		set(${OUT_VAR} OFF PARENT_SCOPE)
	endif()
endfunction()

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")
