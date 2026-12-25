# ==============================================================================
# @file cmake/Modules/Config/CMakeUtility.cmake
# @brief CMake 언어에 없는 작은 도구 — 정규식 이스케이프, 모든 타깃 모으기. 함수만 둔다
# ==============================================================================
include_guard(GLOBAL)

# 글을 정규식 안에 그대로 넣을 수 있게 특수 문자를 이스케이프한다(경로에 `.` · `+` 가 든다 — 워크트리 `.claude/`).
function(sw_escape_regex OUT_VAR TEXT)
	string(REGEX REPLACE "([][\\.+*?^$()|{}])" "\\\\\\1" escaped "${TEXT}")
	set(${OUT_VAR} "${escaped}" PARENT_SCOPE)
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
