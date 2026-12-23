# ==============================================================================
# @file cmake/Modules/Build/SourceTree.cmake
# @brief 뿌리(`Source/` · 개발 구성의 `Test/` · 시나리오 폴더)를 구성마다 한 번 훑은 파일 목록과, 거기서 `file(GLOB)` 과 같은 결과를 걸러 내는 `sw_glob_source_tree`
# ==============================================================================

# ------------------------------------------------------------------------------
# 왜 한 번만 훑나
#
# `file(GLOB[_RECURSE] … CONFIGURE_DEPENDS)` 는 **패턴 하나가 폴더 훑기 하나**이고, Ninja 는 그 훑기를 **빌드마다** 모두 다시 한다
# (`<빌드>/CMakeFiles/VerifyGlobs.cmake`). 타깃 · 층 · 키트 · 짓지 않는 폴더마다 확장자 넷씩 따로 훑으니 Debug 트리에서 빌드 한 번에
# 405 번이었다 — 키트 · 층이 늘수록 아무것도 바뀌지 않은 빌드도 곱으로 느려지는 모양이다. 그래서 `Source/` 는 여기서 한 번만
# 훑고(CONFIGURE_DEPENDS — 빌드마다 훑기 한 번), 소스 · 헤더 목록은 모두 이 목록을 걸러 얻는다. 언리얼 UBT 도 모듈 폴더를 한 번 훑어
# 캐시(DirectoryItem)한 것을 나눠 쓴다. 대가는 뿌리 아래 아무 파일(.md 등)을 더하거나 지워도 다시 구성한다는 것이다.
#
# 뿌리는 `Source/` · 개발 구성의 `Test/` 와, 부르는 쪽이 `sw_add_source_tree_root` 로 더한 폴더(시나리오의 `Content_Dev/automation` — `Content/` 전체는
# 에셋이라 훑지 않는다)다. `Source/` 는 include 때 훑고(ExcludedSources 가 목록을 바로 읽는다) 나머지는 처음 걸러 낼 때 훑는다.
# 이 뿌리들 아래를 `file(GLOB … CONFIGURE_DEPENDS)` 로 직접 훑는 코드는 빌드가 멈춘다(`sw_add_configure_glob_check` — 생성된 VerifyGlobs.cmake 를 본다).
# ------------------------------------------------------------------------------
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

set(SW_SOURCE_TREE_ROOT "${CMAKE_SOURCE_DIR}/Source")
file(GLOB_RECURSE SW_SOURCE_TREE_FILES CONFIGURE_DEPENDS "${SW_SOURCE_TREE_ROOT}/*")
set_property(GLOBAL PROPERTY SW_SOURCE_TREE_ROOTS "${SW_SOURCE_TREE_ROOT}")
set_property(GLOBAL PROPERTY "SW_SOURCE_TREE_FILES:${SW_SOURCE_TREE_ROOT}" "${SW_SOURCE_TREE_FILES}")

# 테스트 뿌리 `Test/`: 단위 테스트(`Test/Unit/<Source 상대 경로>/`) · 테스트 틀(`Test/Framework/`) · CTest 항목(`Test/Integration/`). 개발 구성만 뿌리로 둔다.
# 배포 구성은 이 뿌리가 없어서 그 아래를 고르는 글롭이 구성을 세운다. 글자 패턴으로 빼지 않고 아예 훑지 않는다(언리얼이 테스트 모듈을 배포 대상에 올리지 않는 자리).
set(SW_TEST_ROOT "${CMAKE_SOURCE_DIR}/Test")
set(SW_UNIT_TEST_ROOT "${SW_TEST_ROOT}/Unit")
if(NOT SW_SHIPPING_BUILD)
	set_property(GLOBAL APPEND PROPERTY SW_SOURCE_TREE_ROOTS "${SW_TEST_ROOT}")
endif()

# 훑을 뿌리를 더한다(절대 경로). 이미 있는 뿌리 안이나 위면 구성이 선다 — 같은 파일을 두 뿌리가 훑지 않게.
function(sw_add_source_tree_root DIRECTORY)
	get_property(list_root GLOBAL PROPERTY SW_SOURCE_TREE_ROOTS)
	if(DIRECTORY IN_LIST list_root)
		return()
	endif()
	foreach(root IN LISTS list_root)
		string(FIND "${DIRECTORY}/" "${root}/" inside_position)
		string(FIND "${root}/" "${DIRECTORY}/" outside_position)
		if(inside_position EQUAL 0 OR outside_position EQUAL 0)
			sw_log(Build FATAL_ERROR "SourceTree: sw_add_source_tree_root: '${DIRECTORY}' overlaps the root '${root}'")
		endif()
	endforeach()
	set_property(GLOBAL APPEND PROPERTY SW_SOURCE_TREE_ROOTS "${DIRECTORY}")
endfunction()

# 뿌리의 파일 목록을 폴더마다 나눠 담는다(SW_TREE_FILES:<폴더> · SW_TREE_FOLDERS:<폴더>). 조회마다 뿌리 전체 목록을 정규식으로 거르면
# 조회 수 × 파일 수만큼 돌아 구성이 초 단위로 걸린다.
function(sw_index_source_root_internal ROOT)
	get_property(scanned GLOBAL PROPERTY "SW_SOURCE_TREE_FILES:${ROOT}" SET)
	if(scanned)
		get_property(list_file GLOBAL PROPERTY "SW_SOURCE_TREE_FILES:${ROOT}")
	else()
		file(GLOB_RECURSE list_file CONFIGURE_DEPENDS "${ROOT}/*")
		set_property(GLOBAL PROPERTY "SW_SOURCE_TREE_FILES:${ROOT}" "${list_file}")
	endif()
	# 저장소 구성은 `run-generators` 가 낸 색인(SourceTreeIndex.cmake)이 이미 올라 있다. 파일 수가 글롭과 다르면 표가 빠뜨린 것이라 멈춘다.
	get_property(table_count GLOBAL PROPERTY "SW_TREE_TABLE_COUNT:${ROOT}")
	if(DEFINED table_count AND NOT table_count STREQUAL "")
		list(LENGTH list_file glob_count)
		if(NOT table_count EQUAL glob_count)
			sw_log(Build FATAL_ERROR "SourceTree: ${ROOT} has ${glob_count} files but SourceTreeIndex.cmake has ${table_count} (Scripts/generators/source_scan.py)")
		endif()
		set_property(GLOBAL PROPERTY "SW_TREE_INDEXED:${ROOT}" ON)
		return()
	endif()
	foreach(path IN LISTS list_file)
		string(REGEX REPLACE "/[^/]*$" "" folder "${path}")
		set_property(GLOBAL APPEND PROPERTY "SW_TREE_FILES:${folder}" "${path}")
		# 처음 본 폴더는 뿌리까지 올라가며 부모의 하위 폴더 목록에 단다.
		while(NOT folder STREQUAL ROOT)
			get_property(linked GLOBAL PROPERTY "SW_TREE_LINKED:${folder}" SET)
			if(linked)
				break()
			endif()
			set_property(GLOBAL PROPERTY "SW_TREE_LINKED:${folder}" ON)
			string(REGEX REPLACE "/[^/]*$" "" parent "${folder}")
			set_property(GLOBAL APPEND PROPERTY "SW_TREE_FOLDERS:${parent}" "${folder}")
			set(folder "${parent}")
		endwhile()
	endforeach()
	set_property(GLOBAL PROPERTY "SW_TREE_INDEXED:${ROOT}" ON)
endfunction()

# 폴더 DIRECTORY 바로 아래(RECURSE 면 모든 깊이)의 파일(OUT_FILES). 처음 묻는 뿌리는 여기서 한 번 색인한다. 뿌리 밖이면 구성이 선다.
function(sw_get_source_tree_files_internal OUT_FILES DIRECTORY RECURSE)
	# 조회는 패턴마다 오고 대부분 같은 폴더다(2,148 번 가운데 서로 다른 것 494 번) — 색인은 구성 동안 바뀌지 않아 결과를 그대로 다시 쓴다.
	set(key "SW_TREE_RESULT:${RECURSE}:${DIRECTORY}")
	get_property(found GLOBAL PROPERTY "${key}" SET)
	if(found)
		get_property(list_file GLOBAL PROPERTY "${key}")
		set(${OUT_FILES} "${list_file}" PARENT_SCOPE)
		return()
	endif()
	get_property(list_root GLOBAL PROPERTY SW_SOURCE_TREE_ROOTS)
	foreach(root IN LISTS list_root)
		string(FIND "${DIRECTORY}/" "${root}/" root_position)
		if(root_position EQUAL 0)
			get_property(indexed GLOBAL PROPERTY "SW_TREE_INDEXED:${root}" SET)
			if(NOT indexed)
				sw_index_source_root_internal("${root}")
			endif()
			set(list_folder "${DIRECTORY}")
			set(list_file "")
			while(list_folder)
				list(POP_BACK list_folder folder)
				get_property(list_here GLOBAL PROPERTY "SW_TREE_FILES:${folder}")
				list(APPEND list_file ${list_here})
				if(RECURSE)
					get_property(list_child GLOBAL PROPERTY "SW_TREE_FOLDERS:${folder}")
					list(APPEND list_folder ${list_child})
				endif()
			endwhile()
			set_property(GLOBAL PROPERTY "${key}" "${list_file}")
			set(${OUT_FILES} "${list_file}" PARENT_SCOPE)
			return()
		endif()
	endforeach()
	sw_log(Build FATAL_ERROR "SourceTree: '${DIRECTORY}' is under no source tree root (${list_root}) — add one with sw_add_source_tree_root (cmake/Modules/Build/SourceTree.cmake)")
endfunction()

# 글을 정규식 안에 그대로 넣을 수 있게 특수 문자를 이스케이프한다(경로에 `.` · `+` 가 든다 — 워크트리 `.claude/`).
function(sw_escape_regex OUT_VAR TEXT)
	string(REGEX REPLACE "([][\\.+*?^$()|{}])" "\\\\\\1" escaped "${TEXT}")
	set(${OUT_VAR} "${escaped}" PARENT_SCOPE)
endfunction()

# 테스트 소스 판정 하나(절대 경로 정규식). `Test/` 아래 전부다.
# 파이썬 판정은 Scripts/common/project_paths.py 의 `is_test_path`, C++ 판정은 Core/Base/DevSourcePath.h 의 `isTestSourcePath` 이고 셋이 같은 자리를 본다.
sw_escape_regex(_sw_repository_regex "${CMAKE_SOURCE_DIR}")
set(SW_TEST_SOURCE_REGEX "^${_sw_repository_regex}/Test/")

# 경로 목록 VAR 의 `..` 조각을 접는다. 층 표 생성기가 짝 `Test/Unit/` 소스를 모듈 폴더 기준 `../../Test/Unit/…` 로 내므로, 소스 목록(절대 경로)과 견주기 전에 쓴다.
function(sw_normalize_source_paths VAR)
	set(list_normalized "")
	foreach(path IN LISTS ${VAR})
		if(NOT IS_ABSOLUTE "${path}" OR path MATCHES "/\\.\\.?/")
			get_filename_component(path "${path}" ABSOLUTE)
		endif()
		list(APPEND list_normalized "${path}")
	endforeach()
	set(${VAR} "${list_normalized}" PARENT_SCOPE)
endfunction()

# 폴더 DIRECTORY(절대 경로)에 묶는 정규식 앞머리(OUT_VAR, `^` 로 시작). `Source/` 아래 폴더면 그 단위 테스트를 비춘 `Test/Unit/` 짝도 맞는다.
# 모듈 폴더에 묶어 하위 모듈 · 층을 가르는 자리가 짝 폴더의 테스트도 같은 쪽으로 보내게 한다(sw_glob_source_tree 의 RECURSE 가 짝을 함께 고른다).
function(sw_get_module_folder_regex OUT_VAR DIRECTORY)
	sw_escape_regex(directory_regex "${DIRECTORY}")
	string(FIND "${DIRECTORY}/" "${SW_SOURCE_TREE_ROOT}/" source_position)
	if(source_position EQUAL 0)
		string(LENGTH "${SW_SOURCE_TREE_ROOT}" root_length)
		string(SUBSTRING "${DIRECTORY}" ${root_length} -1 relative_directory)
		sw_escape_regex(mirror_regex "${SW_UNIT_TEST_ROOT}${relative_directory}")
		set(directory_regex "(${directory_regex}|${mirror_regex})")
	endif()
	set(${OUT_VAR} "^${directory_regex}" PARENT_SCOPE)
endfunction()

# PATH(절대 경로)의 모듈 폴더 DIRECTORY(`Source/` 아래) 기준 상대 경로(OUT_VAR). PATH 가 짝 `Test/Unit/<같은 경로>` 아래면 그 짝 기준이다.
function(sw_get_module_relative_path OUT_VAR DIRECTORY PATH)
	string(LENGTH "${SW_SOURCE_TREE_ROOT}" root_length)
	string(SUBSTRING "${DIRECTORY}" ${root_length} -1 relative_directory)
	set(mirror_directory "${SW_UNIT_TEST_ROOT}${relative_directory}")
	string(FIND "${PATH}" "${mirror_directory}/" mirror_position)
	if(mirror_position EQUAL 0)
		file(RELATIVE_PATH relative_path "${mirror_directory}" "${PATH}")
	else()
		file(RELATIVE_PATH relative_path "${DIRECTORY}" "${PATH}")
	endif()
	set(${OUT_VAR} "${relative_path}" PARENT_SCOPE)
endfunction()

# sw_glob_source_tree(<OUT_VAR> [RECURSE] [RELATIVE <폴더>] <패턴>...)
#   `file(GLOB` · `GLOB_RECURSE <OUT_VAR> [RELATIVE <폴더>] <패턴>...)` 과 같은 결과(패턴을 모두 합쳐 정렬, 중복 없음)를 훑기 없이 낸다.
#   패턴은 `<폴더>/<파일 이름 글롭>` 이다 — 폴더에는 와일드카드가 없고(`CMAKE_CURRENT_SOURCE_DIR` 기준 상대 또는 절대) 뿌리 아래여야 하며,
#   파일 이름 글롭은 `*` · `?` 만 쓴다. RECURSE 면 폴더 아래 모든 깊이, 아니면 바로 아래 파일만이다. 다른 모양은 구성을 세운다.
#   개발 구성에서 RECURSE 로 `Source/<경로>` 를 고르면 단위 테스트 짝 `Test/Unit/<경로>` 도 함께 고른다. 모듈 타깃이 제 테스트를 같은 이미지에 짓는 길이고,
#   RELATIVE 를 주면 짝을 고르지 않는다(결과가 한 폴더 기준이라).
function(sw_glob_source_tree OUT_VAR)
	cmake_parse_arguments(ARG "RECURSE" "RELATIVE" "" ${ARGN})
	if(NOT ARG_UNPARSED_ARGUMENTS)
		sw_log(Build FATAL_ERROR "SourceTree: sw_glob_source_tree(${OUT_VAR}): no pattern")
	endif()
	set(list_pattern "")
	foreach(pattern IN LISTS ARG_UNPARSED_ARGUMENTS)
		if(NOT IS_ABSOLUTE "${pattern}")
			set(pattern "${CMAKE_CURRENT_SOURCE_DIR}/${pattern}")
		endif()
		list(APPEND list_pattern "${pattern}")
		string(FIND "${pattern}" "${SW_SOURCE_TREE_ROOT}/" source_position)
		if(ARG_RECURSE AND NOT DEFINED ARG_RELATIVE AND NOT SW_SHIPPING_BUILD AND source_position EQUAL 0)
			string(LENGTH "${SW_SOURCE_TREE_ROOT}" root_length)
			string(SUBSTRING "${pattern}" ${root_length} -1 relative_pattern)
			list(APPEND list_pattern "${SW_UNIT_TEST_ROOT}${relative_pattern}")
		endif()
	endforeach()
	set(list_result "")
	foreach(pattern IN LISTS list_pattern)
		get_filename_component(directory "${pattern}" DIRECTORY)
		get_filename_component(name_glob "${pattern}" NAME)
		if(directory MATCHES "[][*?]" OR name_glob MATCHES "[][]")
			sw_log(Build FATAL_ERROR "SourceTree: sw_glob_source_tree: '${pattern}' must be <folder without wildcards>/<name with * ?> (cmake/Modules/Build/SourceTree.cmake)")
		endif()
		sw_get_source_tree_files_internal(list_match "${directory}" ${ARG_RECURSE})
		if(NOT name_glob STREQUAL "*")
			sw_escape_regex(name_regex "${name_glob}")
			string(REPLACE "\\*" "[^/]*" name_regex "${name_regex}")   # 이스케이프된 `\*` · `\?` 를 글롭 뜻으로 되돌린다
			string(REPLACE "\\?" "[^/]" name_regex "${name_regex}")
			list(FILTER list_match INCLUDE REGEX "/${name_regex}$")
		endif()
		list(APPEND list_result ${list_match})
	endforeach()
	if(list_result)
		list(REMOVE_DUPLICATES list_result)
		list(SORT list_result)
	endif()
	if(DEFINED ARG_RELATIVE)
		sw_escape_regex(relative_regex "${ARG_RELATIVE}")
		list(TRANSFORM list_result REPLACE "^${relative_regex}/" "")
	endif()
	set(${OUT_VAR} ${list_result} PARENT_SCOPE)
endfunction()

# 폴더 DIRECTORY 의 단위 테스트 .cpp 전부(짝 `Test/Unit/<경로>/`, 판정은 SW_TEST_SOURCE_REGEX).
function(sw_glob_tests_under OUT_VAR DIRECTORY)
	sw_glob_source_tree(list_source RECURSE "${DIRECTORY}/*.cpp")
	list(FILTER list_source INCLUDE REGEX "${SW_TEST_SOURCE_REGEX}")
	set(${OUT_VAR} ${list_source} PARENT_SCOPE)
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

# 빌드가 생성된 `CMakeFiles/VerifyGlobs.cmake`(CMake 가 빌드마다 다시 훑는 글롭 목록)를 본다 — 뿌리 아래를 이 파일 밖의 `file(GLOB … CONFIGURE_DEPENDS)` 로
# 훑는 자리가 있으면 멈춘다. 그 목록은 생성 단계가 쓰므로 configure 안에서는 볼 수 없다. 그래서 그 파일이 바뀐 빌드에서만 한 번 돈다(스탬프).
# 모든 빌드가 거치는 Core 가 기다린다. 루트 CMakeLists 의 끝(모든 sw_add_source_tree_root 뒤)에서 부른다.
function(sw_add_configure_glob_check)
	get_property(list_root GLOBAL PROPERTY SW_SOURCE_TREE_ROOTS)
	string(REPLACE ";" "|" root_text "${list_root}")
	set(verify_globs "${CMAKE_BINARY_DIR}/CMakeFiles/VerifyGlobs.cmake")
	set(stamp "${CMAKE_BINARY_DIR}/CMakeFiles/swConfigureGlobCheck.stamp")
	add_custom_command(
		OUTPUT "${stamp}"
		COMMAND "${CMAKE_COMMAND}" "-DVERIFY_GLOBS=${verify_globs}" "-DROOTS=${root_text}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" "-DSTAMP=${stamp}"
			-P "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/CheckConfigureGlobs.cmake"
		DEPENDS "${verify_globs}" "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/CheckConfigureGlobs.cmake"
		COMMENT "Checking that source globs go through sw_glob_source_tree"
		VERBATIM
	)
	add_custom_target(SwConfigureGlobCheck DEPENDS "${stamp}")
	set_target_properties(SwConfigureGlobCheck PROPERTIES FOLDER "CMakePredefinedTargets")
	add_dependencies(Core SwConfigureGlobCheck)
endfunction()
