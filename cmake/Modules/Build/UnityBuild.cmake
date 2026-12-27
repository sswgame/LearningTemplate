# ==============================================================================
# @file cmake/Modules/Build/UnityBuild.cmake
# @brief Unity 빌드 헬퍼 — SW_ENABLE_UNITY_BUILD로 선택(기본 OFF)
# @note 헬퍼는 항상 정의하여 타겟이 호출할 수 있게 하고, 옵션이 꺼지면 no-op
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Config/CMakeUtility.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/SourceLineScan.cmake")

# ------------------------------------------------------------------------------
# 1) sw_set_unity_build — 타겟 UNITY_BUILD ON/OFF (크기는 SW_UNITY_BATCH_SIZE 한 값, OFF 는 묶을 수 없는 타깃)
#
# 묶음은 최상위 폴더(`Source/Engine` · `Test/Unit` …)를 넘지 않는다(사용자 2026-12-15). CMake 의 BATCH 모드는 소스 차례대로 자르므로
# 엔진 소스와 테스트가 한 묶음에 섞인다. 그래서 GROUP 모드로 묶음 이름을 직접 매긴다(`sw_assign_unity_groups_internal`).
# 매기는 때는 루트 CMakeLists 가 끝날 때다. 이 호출 뒤에 더한 소스와 묶음에서 뺀 소스(`sw_exclude_sources_from_unity`)까지 본다.
# GROUP 모드에서 이름이 없는 소스는 따로 컴파일되므로, 늦게 붙은 소스가 조용히 묶음에서 빠지지 않게 한다.
# ------------------------------------------------------------------------------
function(sw_set_unity_build TARGET_NAME)
	if(NOT TARGET ${TARGET_NAME})
		return()
	endif()

	cmake_parse_arguments(ARG "OFF" "" "" ${ARGN})

	if(ARG_OFF OR NOT SW_ENABLE_UNITY_BUILD)
		set_target_properties(${TARGET_NAME} PROPERTIES UNITY_BUILD OFF)
		return()
	endif()

	if(NOT SW_UNITY_BATCH_SIZE GREATER 1)
		sw_log(Build FATAL_ERROR "UnityBuild: SW_UNITY_BATCH_SIZE='${SW_UNITY_BATCH_SIZE}' must be 2 or more (turn unity off with SW_ENABLE_UNITY_BUILD=OFF)")
	endif()

	set_target_properties(${TARGET_NAME} PROPERTIES
		UNITY_BUILD ON
		UNITY_BUILD_MODE GROUP
	)
	cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL sw_assign_unity_groups_internal [[${TARGET_NAME}]])")
endfunction()

# ------------------------------------------------------------------------------
# sw_exclude_sources_from_unity — 타깃 TARGET_NAME 의 소스(ARGN, 절대 경로)를 유니티 묶음에서 빼 따로 컴파일한다.
#   따로 컴파일할 소스는 모두 이 함수로 뺀다: 속성(SKIP_UNITY_BUILD_INCLUSION)과 함께 타깃에 적어 두어, 묶음 나누기가 소스마다 속성을 묻지 않고 이 목록만 뺀다.
#   소스별 속성(COMPILE_OPTIONS · COMPILE_DEFINITIONS · SKIP_PRECOMPILE_HEADERS …)을 거는 자리는 아래 `sw_set_separate_source_properties` 를 쓴다.
# ------------------------------------------------------------------------------
function(sw_exclude_sources_from_unity TARGET_NAME)
	if(NOT ARGN)
		return()
	endif()
	set_source_files_properties(${ARGN} TARGET_DIRECTORY ${TARGET_NAME} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
	set_property(TARGET ${TARGET_NAME} APPEND PROPERTY SW_UNITY_EXCLUDED_SOURCES ${ARGN})
endfunction()

# ------------------------------------------------------------------------------
# sw_set_separate_source_properties — 타깃 TARGET_NAME 의 소스(SOURCES …)에 소스별 속성(PROPERTIES <이름> <값> …)을 걸고 유니티 묶음에서 뺀다.
#   CMake 는 소스별 COMPILE_OPTIONS · COMPILE_DEFINITIONS 가 있는 소스를 묶지 않는다. 속성과 배제를 한 호출로 걸어, 속성만 걸고 배제를 빠뜨린 자리
#   (그 소스 몫의 칸이 빈 묶음이 생긴다)가 생길 수 없다. 속성 값은 인자 하나로 넘긴다(목록 값은 따옴표로 묶는다).
# ------------------------------------------------------------------------------
function(sw_set_separate_source_properties TARGET_NAME)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;PROPERTIES")
	if(ARG_UNPARSED_ARGUMENTS OR NOT ARG_PROPERTIES)
		sw_log(Build FATAL_ERROR "sw_set_separate_source_properties(${TARGET_NAME}): SOURCES <소스 …> PROPERTIES <이름> <값> … 꼴로 부른다(남은 인자 '${ARG_UNPARSED_ARGUMENTS}')")
	endif()
	if(NOT ARG_SOURCES)
		return()
	endif()
	set_source_files_properties(${ARG_SOURCES} TARGET_DIRECTORY ${TARGET_NAME} PROPERTIES ${ARG_PROPERTIES})
	sw_exclude_sources_from_unity(${TARGET_NAME} ${ARG_SOURCES})
endfunction()

# ------------------------------------------------------------------------------
# 1-0) sw_assign_unity_groups_internal — 타깃의 묶을 소스에 묶음 이름(UNITY_GROUP)을 매긴다. 묶음은 `sw_compute_unity_groups_internal` 이 나눈다.
#
# 테스트 .cpp 는 본문을 파일 이름공간(`SW_TEST_FILE_BEGIN`, Test/Framework/TestCaseRegistration.h)으로 감싸 익명 이름이 묶음 안에서 부딪치지 않는다.
# ------------------------------------------------------------------------------
function(sw_assign_unity_groups_internal TARGET_NAME)
	sw_skip_unity_for_x11_sources_internal(${TARGET_NAME})

	sw_get_target_compiled_sources(list_path ${TARGET_NAME})
	# 묶음에서 뺀 소스는 칸을 차지하지 않는다 — 같이 빼야 묶음마다 SW_UNITY_BATCH_SIZE 개가 찬다.
	get_target_property(list_excluded ${TARGET_NAME} SW_UNITY_EXCLUDED_SOURCES)
	if(list_path AND list_excluded)
		list(REMOVE_ITEM list_path ${list_excluded})
	endif()

	sw_get_unverified_sources_internal(list_unverified)
	sw_compute_unity_groups_internal(unity "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}" ${SW_UNITY_BATCH_SIZE} ${list_path} SEPARATE ${list_unverified})
	# 속성은 묶음마다 한 번에 건다.
	foreach(group_name IN LISTS unity_GROUPS)
		set_source_files_properties(${unity_MEMBERS_${group_name}} TARGET_DIRECTORY ${TARGET_NAME} PROPERTIES UNITY_GROUP "${group_name}")
	endforeach()
endfunction()

# ------------------------------------------------------------------------------
# sw_compute_unity_groups_internal — 소스(ARGN, 절대 경로)를 열쇠마다 경로 순으로 BATCH_SIZE 개씩 나눈다. `SEPARATE <소스 …>` 뒤의 소스는 묶음에 넣지 않는다.
#   결과는 부른 쪽의 `<OUT_PREFIX>_GROUPS`(묶음 이름 목록)와 `<OUT_PREFIX>_MEMBERS_<묶음 이름>`(그 묶음의 소스)다. 묶음 이름 `<열쇠>_<번호>` 가 유니티 파일 이름(`unity_<이름>_cxx.cxx`)이 된다.
#   SEPARATE 소스는 제 칸을 지킨 채 빠진다 — 남은 소스의 묶음 이름과 구성이 그대로라, 소스 하나가 빠지고 돌아올 때 다시 컴파일되는 묶음은 그 하나다.
#   열쇠는 SOURCE_DIR 기준 경로의 앞 두 폴더(`Source/Engine` · `Test/Unit` · `Test/Framework`)이고, BINARY_DIR 아래의 생성 파일은 `Generated`, 그 밖(앞 두 폴더가 없는 경로 포함)은 `External` 이다.
#   경로 순으로 자르므로 묶음 구성은 소스 목록 차례와 무관하다. 소스마다 돌지 않고 열쇠마다 목록을 걸러 자른다 — 소스마다 명령 스무 개씩 돌던 때는
#   소스 5 천 개에서 구성 시간의 1/5(약 1 초)이 이 함수였다. `cmake -P` 로도 부른다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ------------------------------------------------------------------------------
function(sw_compute_unity_groups_internal OUT_PREFIX SOURCE_DIR BINARY_DIR BATCH_SIZE)
	set(${OUT_PREFIX}_GROUPS "" PARENT_SCOPE)
	cmake_parse_arguments(PARSE_ARGV 4 ARG "" "" "SEPARATE")
	if(NOT ARG_UNPARSED_ARGUMENTS)
		return()
	endif()
	set(list_path "${ARG_UNPARSED_ARGUMENTS}")
	list(REMOVE_DUPLICATES list_path)
	# 이 소스들 가운데 따로 컴파일할 것만 남긴다 — 묶음마다 SEPARATE 전체(바뀐 파일 모두)를 견주지 않는다.
	set(list_separate "")
	if(ARG_SEPARATE)
		set(list_grouped "${list_path}")
		list(REMOVE_ITEM list_grouped ${ARG_SEPARATE})
		set(list_separate "${list_path}")
		if(list_grouped)
			list(REMOVE_ITEM list_separate ${list_grouped})
		endif()
	endif()
	list(SORT list_path)
	sw_escape_regex(source_regex "${SOURCE_DIR}")
	sw_escape_regex(binary_regex "${BINARY_DIR}")

	# 빌드 폴더는 저장소 안(`build/<프리셋>`)에 있다 — 생성 파일을 먼저 가른다.
	set(members_Generated "${list_path}")
	list(FILTER members_Generated INCLUDE REGEX "^${binary_regex}/")
	list(FILTER list_path EXCLUDE REGEX "^${binary_regex}/")
	set(tree_path_regex "^${source_regex}/([^/]+/[^/]+)/.*$")
	set(members_External "${list_path}")
	list(FILTER members_External EXCLUDE REGEX "${tree_path_regex}")
	list(FILTER list_path INCLUDE REGEX "${tree_path_regex}")

	list(TRANSFORM list_path REPLACE "${tree_path_regex}" "\\1" OUTPUT_VARIABLE list_folder_pair)
	list(REMOVE_DUPLICATES list_folder_pair)
	set(list_key "")
	foreach(folder_pair IN LISTS list_folder_pair)
		string(MAKE_C_IDENTIFIER "${folder_pair}" key)
		sw_escape_regex(folder_pair_regex "${folder_pair}")
		set(list_member "${list_path}")
		list(FILTER list_member INCLUDE REGEX "^${source_regex}/${folder_pair_regex}/")
		if(key IN_LIST list_key) # 다른 폴더 쌍이 같은 식별자가 됐다(`a-b` · `a_b`) — 한 열쇠로 합친다
			list(APPEND members_${key} ${list_member})
			list(SORT members_${key})
		else()
			list(APPEND list_key ${key})
			set(members_${key} "${list_member}")
		endif()
	endforeach()

	set(list_group "")
	foreach(key IN LISTS list_key ITEMS Generated External)
		list(LENGTH members_${key} member_count)
		set(batch_index 0)
		set(batch_begin 0)
		while(batch_begin LESS member_count)
			list(SUBLIST members_${key} ${batch_begin} ${BATCH_SIZE} list_member)
			set(group_name "${key}_${batch_index}")
			if(list_separate)
				list(REMOVE_ITEM list_member ${list_separate})
			endif()
			if(list_member)
				list(APPEND list_group "${group_name}")
				set(${OUT_PREFIX}_MEMBERS_${group_name} "${list_member}" PARENT_SCOPE)
			endif()
			math(EXPR batch_index "${batch_index} + 1")
			math(EXPR batch_begin "${batch_begin} + ${BATCH_SIZE}")
		endwhile()
	endforeach()
	set(${OUT_PREFIX}_GROUPS "${list_group}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# 1-1) 검증한 커밋 뒤에 바뀐 소스는 묶지 않는다 — `SW_UNITY_VERIFIED_COMMIT`(BuildOptions.cmake, 빈 값이면 모두 묶는다)
#
# 묶은 TU 는 앞 소스의 include · using · 매크로를 빌려, 제 include 가 빠진 소스도 컴파일된다. 파일 범위의 안 쓰는 상수 · 함수 경고도 주 파일이 아니라서 나지 않는다.
# 그 결함은 TU 를 하나씩 짓는 구성(Linux)에서야 드러났다(2026-12-25 한 번에 35 TU, 그 가운데 20 은 전날 만든 파일).
# 빌드가 통과한 커밋 뒤에 바뀐 소스만 따로 컴파일하면 새 결함은 그 묶음의 Windows 빌드에서 멈추고, 드는 값은 바뀐 소스 수에 비례한다
# (언리얼 UBT 의 adaptive unity 가 작업 중인 파일을 유니티에서 빼는 자리).
# ------------------------------------------------------------------------------
function(sw_get_unverified_sources_internal OUT_VAR)
	get_property(is_read GLOBAL PROPERTY SW_UNITY_UNVERIFIED_SOURCES_READ)
	if(NOT is_read)
		set(list_changed "")
		if(SW_UNITY_VERIFIED_COMMIT)
			sw_list_changed_sources_internal(list_changed "${CMAKE_SOURCE_DIR}" "${SW_UNITY_VERIFIED_COMMIT}")
			list(LENGTH list_changed changed_count)
			sw_log(Build STATUS "UnityBuild: ${SW_UNITY_VERIFIED_COMMIT} 뒤에 바뀐 파일 ${changed_count} 개 - 그 가운데 소스는 묶지 않고 따로 컴파일한다")
		endif()
		set_property(GLOBAL PROPERTY SW_UNITY_UNVERIFIED_SOURCES "${list_changed}")
		set_property(GLOBAL PROPERTY SW_UNITY_UNVERIFIED_SOURCES_READ ON)
	endif()
	get_property(list_changed GLOBAL PROPERTY SW_UNITY_UNVERIFIED_SOURCES)
	set(${OUT_VAR} "${list_changed}" PARENT_SCOPE)
endfunction()

# SOURCE_DIR 저장소에서 COMMIT 뒤에(작업 트리까지) 더하거나 고친 `Source/` · `Test/` 파일을 절대 경로로 OUT_VAR 에 담는다. COMMIT 을 읽지 못하면 구성을 세운다.
#   커밋하지 않은 새 파일은 `git diff` 에 나오지 않는다 — 묶음 검증은 커밋을 짓는다.
function(sw_list_changed_sources_internal OUT_VAR SOURCE_DIR COMMIT)
	find_program(SW_GIT_EXE NAMES git REQUIRED)
	execute_process(
		COMMAND "${SW_GIT_EXE}" -c core.quotePath=false diff --name-only --no-renames --diff-filter=ACM "${COMMIT}" -- Source Test
		WORKING_DIRECTORY "${SOURCE_DIR}"
		OUTPUT_VARIABLE changed_text
		ERROR_VARIABLE error_text
		RESULT_VARIABLE exit_code
		OUTPUT_STRIP_TRAILING_WHITESPACE
		ENCODING UTF8 # git 은 경로를 UTF-8 로 낸다(Windows 의 기본은 콘솔 코드 페이지로 읽는다)
	)
	if(NOT exit_code EQUAL 0)
		sw_log(Build FATAL_ERROR "UnityBuild: SW_UNITY_VERIFIED_COMMIT='${COMMIT}' 뒤에 바뀐 파일을 읽지 못했다(git diff ${exit_code}): ${error_text}")
	endif()
	string(REPLACE "\n" ";" list_changed "${changed_text}")
	list(TRANSFORM list_changed PREPEND "${SOURCE_DIR}/")
	set(${OUT_VAR} "${list_changed}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# 1-2) sw_skip_unity_for_x11_sources_internal — X11 헤더를 include 하는 .cpp 를 Unity 배치에서 뺀다(리눅스만)
#
# X11 은 `Convex` · `None` · `KeyPress` 같은 흔한 단어를 매크로로 정의한다. 그 TU 가 묶음에 들어가면 매크로가 같은 묶음의
# 뒤 TU(서드파티 헤더 포함)로 샌다. 목록이 아니라 **소스의 include 줄**로 고른다 — X11 헤더는 .cpp 에서만 include 한다는
# 규칙이므로 .cpp 의 직접 include 만 보면 된다.
# ------------------------------------------------------------------------------
function(sw_skip_unity_for_x11_sources_internal TARGET_NAME)
	if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
		return()
	endif()

	# 저장소 소스(`Source/` · `Test/`)만 본다 — 줄 판정 표(SourceLineMatches.cmake)가 있는 파일이라 읽지 않고 거른다. 생성 파일은 configure 때 아직 없고 X11 을 include 하지도 않는다.
	sw_get_target_compiled_sources(list_source ${TARGET_NAME})
	sw_escape_regex(source_regex "${CMAKE_SOURCE_DIR}")
	list(FILTER list_source INCLUDE REGEX "^${source_regex}/(Source|Test)/")
	sw_filter_files_with_line(list_x11_source X11_INCLUDE_LINE_PATTERN ${list_source})
	sw_exclude_sources_from_unity(${TARGET_NAME} ${list_x11_source})
endfunction()
