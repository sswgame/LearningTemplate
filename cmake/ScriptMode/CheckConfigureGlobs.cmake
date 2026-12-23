# ==============================================================================
# @file cmake/ScriptMode/CheckConfigureGlobs.cmake
# @brief `cmake -P` — 빌드마다 다시 훑는 글롭(VerifyGlobs.cmake) 가운데 뿌리(`Source/` · `Test/` · 시나리오 폴더) 아래를
#        `sw_glob_source_tree` 밖에서 훑는 것이 있으면 멈춘다(`sw_add_configure_glob_check` 가 부른다, 까닭은 SourceTree.cmake 머리말).
# 인자: -DVERIFY_GLOBS=<VerifyGlobs.cmake> -DROOTS=<뿌리|뿌리…> -DSOURCE_DIR=<저장소> -DSTAMP=<스탬프>
# ==============================================================================
cmake_minimum_required(VERSION 3.25)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Modules/Config/Log.cmake")

string(REPLACE "|" ";" list_root "${ROOTS}")
file(STRINGS "${VERIFY_GLOBS}" list_line REGEX "^(# .* at .*\\(file\\)|file\\(GLOB)")
# 글롭 항목 하나는 식 하나(`file(GLOB… "<식>")`)와 그 앞의 부른 자리 줄들이다. 같은 식을 여러 자리가 부르면 자리 줄이 여럿이라 모두 본다
# (마지막 자리만 보면 SourceTree.cmake 가 뒤에 적힌 항목의 다른 자리를 놓친다).
set(list_site "")
set(list_violation "")
foreach(line IN LISTS list_line)
	if(line MATCHES "^# [^ ]+ at (.+):[0-9]+ \\(file\\)")
		string(REGEX REPLACE "^# [^ ]+ at " "" site_text "${line}")
		string(REGEX REPLACE " \\(file\\)[ \t\r]*$" "" site_text "${site_text}")
		list(APPEND list_site "${site_text}")
		continue()
	endif()
	set(list_entry_site ${list_site})
	set(list_site "")
	if(NOT line MATCHES "\"([^\"]+)\"\\)[ \t\r]*$")
		continue()
	endif()
	set(pattern "${CMAKE_MATCH_1}")
	list(FILTER list_entry_site EXCLUDE REGEX "^cmake/Modules/Build/SourceTree\\.cmake:[0-9]+$")
	if(NOT list_entry_site)
		continue()
	endif()
	foreach(root IN LISTS list_root)
		string(FIND "${pattern}" "${root}/" root_position)
		if(root_position EQUAL 0)
			foreach(site_text IN LISTS list_entry_site)
				list(APPEND list_violation "${site_text}: ${pattern}")
			endforeach()
			break()
		endif()
	endforeach()
endforeach()

if(list_violation)
	list(REMOVE_DUPLICATES list_violation)
	string(REPLACE ";" "\n  " violation_text "${list_violation}")
	sw_log(Build FATAL_ERROR
		"SourceTree: these file(GLOB … CONFIGURE_DEPENDS) calls walk a source tree root on every build:\n  ${violation_text}\n"
		"  Use sw_glob_source_tree (cmake/Modules/Build/SourceTree.cmake) — it filters the one walk of each root.")
endif()
file(TOUCH "${STAMP}")
