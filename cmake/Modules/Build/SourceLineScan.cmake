# ==============================================================================
# @file cmake/Modules/Build/SourceLineScan.cmake
# @brief 소스에 규칙에 맞는 줄이 있는가 — `sw_file_has_line(<OUT> <파일> <규칙>)`
# @details 규칙 이름은 `project_constants.py` 의 상수 이름이고 정규식은 CMake 변수 `SW_<규칙>` 이다.
#          구성 때 `Source/` · `Test/` 의 파일은 `run-generators` 가 한 번에 낸 표(SourceLineMatches.cmake)를 본다(파일마다 시각 · 크기를 묻지 않는다).
#          그 밖의 파일과 `cmake -P`(빌드 때 후보 검사 — 바뀐 파일을 실제로 읽어야 한다)는 직접 읽는다.
# ==============================================================================
include_guard(GLOBAL)

function(sw_file_has_line OUT_VAR FILE_PATH RULE)
	# 표의 열쇠는 정규화한 절대 경로다 — `..` 가 든 경로가 조용히 "없음" 이 되지 않게 먼저 편다.
	# 대부분은 이미 편 경로다 — 부를 때마다 펴면 파일 수천 개에 초 단위가 든다.
	if(NOT IS_ABSOLUTE "${FILE_PATH}" OR FILE_PATH MATCHES "/\\.\\.?/")
		get_filename_component(FILE_PATH "${FILE_PATH}" ABSOLUTE)
	endif()
	if(NOT CMAKE_SCRIPT_MODE_FILE)
		get_property(loaded GLOBAL PROPERTY SW_LINE_MATCH_LOADED)
		if(NOT loaded)
			set_property(GLOBAL PROPERTY SW_LINE_MATCH_LOADED ON)
			include("${CMAKE_BINARY_DIR}/intermediate/config/SourceLineMatches.cmake")
		endif()
		get_property(scanned_path GLOBAL PROPERTY SW_LINE_SCAN_PATH_REGEX)
		string(FIND "${FILE_PATH}" "${CMAKE_SOURCE_DIR}/" source_position)
		if(source_position EQUAL 0 AND FILE_PATH MATCHES "${scanned_path}")
			get_property(matched GLOBAL PROPERTY "SW_LINE_MATCH:${RULE}:${FILE_PATH}" SET)
			set(${OUT_VAR} ${matched} PARENT_SCOPE)
			return()
		endif()
	endif()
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
