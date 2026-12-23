# ==============================================================================
# @file cmake/Modules/Build/FileScanCache.cmake
# @brief 파일에 정규식에 맞는 줄이 있는가 — 구성 때는 파일의 고친 시각 · 크기가 같으면 지난 판정을 다시 쓴다
# @details configure 가 소스 트리에 비례해 파일을 읽는 판정(리플렉션 입력 · X11 include)은 모두 `sw_file_has_line` 을 지난다.
#          판정은 규칙(포함 · 제외 정규식)마다 따로 `<빌드>/CMakeFiles/swFileScan.cmake` 에 남는다. 이 파일이나 규칙이 바뀌면 그 판정을 버린다.
#          `cmake -P`(빌드 때 후보 검사)는 바뀐 파일을 실제로 읽어야 하고 저장할 자리도 없어 늘 읽는다.
# ==============================================================================

# FILE_PATH 에 PATTERN 에 맞고 EXCLUDE_PATTERN(없으면 "")에는 맞지 않는 줄이 있으면 OUT_VAR 가 ON 이다.
# EXCLUDE_PATTERN 은 생략하지 않는다: 넘기지 않은 `ARGV3` 은 부른 함수의 넷째 인자를 읽는다.
function(sw_file_has_line OUT_VAR FILE_PATH PATTERN EXCLUDE_PATTERN)
	if(CMAKE_SCRIPT_MODE_FILE)
		sw_read_file_has_line_internal(found "${FILE_PATH}" "${PATTERN}" "${EXCLUDE_PATTERN}")
	else()
		get_property(loaded GLOBAL PROPERTY SW_FILE_SCAN_LOADED)
		if(NOT loaded)
			set_property(GLOBAL PROPERTY SW_FILE_SCAN_LOADED ON)
			sw_load_file_scan_cache_internal("${CMAKE_BINARY_DIR}/CMakeFiles/swFileScan.cmake")
		endif()
		sw_find_file_line_cached_internal(found "${FILE_PATH}" "${PATTERN}" "${EXCLUDE_PATTERN}")
		# 뿌리 CMakeLists 를 다 읽은 뒤 저장한다(DEFER 의 인자는 부를 때 풀린다). 저장 뒤에 도는 다른 DEFER 의 훑기(유니티 묶음)는 저장을 다시 건다.
		get_property(save_pending GLOBAL PROPERTY SW_FILE_SCAN_SAVE_PENDING)
		if(NOT save_pending)
			set_property(GLOBAL PROPERTY SW_FILE_SCAN_SAVE_PENDING ON)
			cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL sw_save_file_scan_cache_internal "${CMAKE_BINARY_DIR}/CMakeFiles/swFileScan.cmake")
		endif()
	endif()
	set(${OUT_VAR} ${found} PARENT_SCOPE)
endfunction()

function(sw_read_file_has_line_internal OUT_VAR FILE_PATH PATTERN EXCLUDE_PATTERN)
	# ENCODING UTF-8: 없으면 file(STRINGS) 가 한글 바이트에서 줄을 끊어 주석 중간의 글이 `^` 에 맞는다.
	file(STRINGS "${FILE_PATH}" list_line ENCODING UTF-8 REGEX "${PATTERN}")
	if(NOT EXCLUDE_PATTERN STREQUAL "")
		list(FILTER list_line EXCLUDE REGEX "${EXCLUDE_PATTERN}")
	endif()
	if(list_line)
		set(${OUT_VAR} ON PARENT_SCOPE)
	else()
		set(${OUT_VAR} OFF PARENT_SCOPE)
	endif()
endfunction()

# 파일의 고친 시각(마이크로초) · 크기가 지난 판정 때와 같으면 그 판정이고, 아니면 읽는다. 판정은 전역 속성에 남는다.
function(sw_find_file_line_cached_internal OUT_VAR FILE_PATH PATTERN EXCLUDE_PATTERN)
	string(MD5 rule "${PATTERN}\n${EXCLUDE_PATTERN}")
	set(key "SW_FILE_SCAN:${rule}:${FILE_PATH}")
	file(TIMESTAMP "${FILE_PATH}" modified "%s.%f" UTC)
	file(SIZE "${FILE_PATH}" size)
	get_property(entry GLOBAL PROPERTY "${key}")
	if(entry STREQUAL "${modified}:${size}:ON")
		set(found ON)
	elseif(entry STREQUAL "${modified}:${size}:OFF")
		set(found OFF)
	else()
		sw_read_file_has_line_internal(found "${FILE_PATH}" "${PATTERN}" "${EXCLUDE_PATTERN}")
		set_property(GLOBAL PROPERTY "${key}" "${modified}:${size}:${found}")
		set_property(GLOBAL PROPERTY SW_FILE_SCAN_DIRTY ON)
	endif()
	set_property(GLOBAL APPEND PROPERTY SW_FILE_SCAN_SEEN "${key}")
	set(${OUT_VAR} ${found} PARENT_SCOPE)
endfunction()

function(sw_load_file_scan_cache_internal CACHE_FILE)
	if(EXISTS "${CACHE_FILE}")
		# 저장한 판정은 읽는 방법(이 파일)이 같을 때만 맞다. 규칙은 판정의 키에 들어 있다.
		file(MD5 "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" current_signature)
		include("${CACHE_FILE}")
	endif()
endfunction()

# 이번에 본 판정만 적는다(지운 파일 · 버린 규칙의 줄은 빠진다). 쓰다 끊긴 파일이 다음 구성을 세우지 않게 옆에 쓰고 바꿔 넣는다.
function(sw_save_file_scan_cache_internal CACHE_FILE)
	set_property(GLOBAL PROPERTY SW_FILE_SCAN_SAVE_PENDING OFF)
	file(MD5 "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" signature)
	get_property(list_key GLOBAL PROPERTY SW_FILE_SCAN_SEEN)
	list(REMOVE_DUPLICATES list_key)
	# 새로 읽은 파일도 빠진 파일도 없으면 다시 쓰지 않는다 — 판정 수천 줄을 잇는 값이 바뀐 것 없는 구성에도 초 단위로 들었다.
	list(LENGTH list_key key_count)
	get_property(dirty GLOBAL PROPERTY SW_FILE_SCAN_DIRTY)
	get_property(saved_count GLOBAL PROPERTY SW_FILE_SCAN_SAVED_COUNT)
	if(NOT dirty AND key_count STREQUAL "${saved_count}")
		return()
	endif()
	set_property(GLOBAL PROPERTY SW_FILE_SCAN_DIRTY OFF)
	set_property(GLOBAL PROPERTY SW_FILE_SCAN_SAVED_COUNT ${key_count})
	set(text "if(current_signature STREQUAL \"${signature}\")\nset_property(GLOBAL PROPERTY SW_FILE_SCAN_SAVED_COUNT ${key_count})\n")
	foreach(key IN LISTS list_key)
		get_property(entry GLOBAL PROPERTY "${key}")
		string(APPEND text "set_property(GLOBAL PROPERTY [==[${key}]==] [==[${entry}]==])\n")
	endforeach()
	string(APPEND text "endif()\n")
	file(WRITE "${CACHE_FILE}.tmp" "${text}")
	file(RENAME "${CACHE_FILE}.tmp" "${CACHE_FILE}")
endfunction()
