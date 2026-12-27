# ==============================================================================
# @file cmake/Modules/Config/CMakeUtility.cmake
# @brief CMake 언어에 없는 작은 도구 — 정규식 이스케이프, 바뀐 때만 파일 쓰기, 경로 표로 목록 거르기, 모든 타깃 모으기, 타깃의 컴파일 소스. 함수만 둔다
# ==============================================================================
include_guard(GLOBAL)

# 글을 정규식 안에 그대로 넣을 수 있게 특수 문자를 이스케이프한다(경로에 `.` · `+` 가 든다 — 워크트리 `.claude/`).
function(sw_escape_regex OUT_VAR TEXT)
	string(REGEX REPLACE "([][\\.+*?^$()|{}])" "\\\\\\1" escaped "${TEXT}")
	set(${OUT_VAR} "${escaped}" PARENT_SCOPE)
endfunction()

# 내용이 달라졌을 때만 파일을 쓴다 — 같으면 mtime 이 그대로라 그 파일에 건 빌드 단계가 다시 돌지 않는다.
# 언리얼 UBT 의 FileReference.WriteAllText 와 같은 자리다. 읽어 비교하고 임시 파일을 남기지 않는다.
function(sw_write_file_if_changed PATH CONTENT)
	if(EXISTS "${PATH}")
		file(READ "${PATH}" old_content)
		if(old_content STREQUAL CONTENT)
			return()
		endif()
	endif()
	file(WRITE "${PATH}" "${CONTENT}")
endfunction()

# 줄(ARGN — 인자 여럿이나 목록 하나)을 LF 로 잇고 끝에 LF 를 붙여 sw_write_file_if_changed 로 쓴다(목록 파일 · 응답 파일 · 생성한 triplet).
function(sw_write_lines_if_changed PATH)
	string(REPLACE ";" "\n" text "${ARGN}")
	sw_write_file_if_changed("${PATH}" "${text}\n")
endfunction()

# 경로 목록(ARGN, 절대 경로)에서 BASE_DIR 기준 경로가 LIST_PREFIX 의 줄(폴더나 파일 — 마디 경계로 맞춘다) 아래인 것을 뺀다.
#   OUT_KEPT: 남은 경로(받은 차례 그대로). OUT_USED: 경로를 하나라도 뺀 줄 — 부르는 쪽이 한 번도 쓰이지 않은 줄을 낡은 줄로 멈춘다.
#   경로마다 줄을 돌지 않고 줄마다 목록을 한 번 거른다(경로 수 × 줄 수만큼 돌던 자리다 — 에디터 View 의 빠짐 표). 경로 하나에 줄 둘이 맞으면 앞 줄만 쓰인 것으로 센다.
function(sw_remove_paths_under OUT_KEPT OUT_USED BASE_DIR LIST_PREFIX)
	set(list_kept "${ARGN}")
	set(list_used "")
	sw_escape_regex(base_regex "${BASE_DIR}")
	foreach(prefix IN LISTS LIST_PREFIX)
		sw_escape_regex(prefix_regex "${prefix}")
		set(list_match "${list_kept}")
		list(FILTER list_match INCLUDE REGEX "^${base_regex}/${prefix_regex}(/|$)")
		if(list_match)
			list(APPEND list_used "${prefix}")
			list(REMOVE_ITEM list_kept ${list_match})
		endif()
	endforeach()
	set(${OUT_KEPT} "${list_kept}" PARENT_SCOPE)
	set(${OUT_USED} "${list_used}" PARENT_SCOPE)
endfunction()

# 이 구성의 모든 빌드 타깃(OUT_VAR). 루트부터 모든 디렉터리의 BUILDSYSTEM_TARGETS 를 모은다(구성 끝 검사와 표 적용이 이 함수로 훑는다).
# `Source/` 에서 시작하면 `Source/Engine` · `Source/Editor` 를 놓친다. 루트가 직접 add_subdirectory 해서 `Source/` 의 SUBDIRECTORIES 에 없다.
function(sw_get_all_targets OUT_VAR)
	set(list_directory "${CMAKE_SOURCE_DIR}")
	set(list_all_target "")
	while(list_directory)
		list(POP_FRONT list_directory directory)
		get_property(list_subdirectory DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
		list(APPEND list_directory ${list_subdirectory})
		get_property(list_target DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
		list(APPEND list_all_target ${list_target})
	endwhile()
	set(${OUT_VAR} ${list_all_target} PARENT_SCOPE)
endfunction()

# 타깃 TARGET_NAME 의 SOURCES 가운데 컴파일하는 소스(.c · .cc · .cpp · .cxx)를 절대 경로(정규화)로 OUT_VAR 에 담는다. 생성기 식(`$<…>`)은 뺀다.
# 소스는 거의 모두 sw_glob_source_tree 가 낸 정규화된 절대 경로라 그대로 받고, 상대 경로와 `.` · `..` 마디가 든 것만 하나씩 푼다
# (소스마다 cmake_path 를 부르면 소스 5 천 개에서 호출 수만 번이 구성 시간에 얹힌다 — 구성 끝 검사와 유니티 묶음이 타깃마다 부른다).
function(sw_get_target_compiled_sources OUT_VAR TARGET_NAME)
	set(list_source_path "")
	get_target_property(list_source ${TARGET_NAME} SOURCES)
	if(list_source)
		list(FILTER list_source INCLUDE REGEX "\\.(c|cc|cpp|cxx)$")
		list(FILTER list_source EXCLUDE REGEX "^\\$<")
		set(list_source_path "${list_source}")
		list(FILTER list_source_path INCLUDE REGEX "^(/|[A-Za-z]:/)")
		list(FILTER list_source_path EXCLUDE REGEX "/\\.\\.?/")
		if(list_source_path)
			list(REMOVE_ITEM list_source ${list_source_path})
		endif()
		get_target_property(target_source_dir ${TARGET_NAME} SOURCE_DIR)
		foreach(source IN LISTS list_source)
			cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${target_source_dir}" NORMALIZE OUTPUT_VARIABLE source_path)
			list(APPEND list_source_path "${source_path}")
		endforeach()
	endif()
	set(${OUT_VAR} "${list_source_path}" PARENT_SCOPE)
endfunction()
