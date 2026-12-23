# ==============================================================================
# @file cmake/Modules/Build/UnityBuild.cmake
# @brief Unity 빌드 헬퍼 — SW_ENABLE_UNITY_BUILD로 선택(기본 OFF)
# @note 헬퍼는 항상 정의하여 타겟이 호출할 수 있게 하고, 옵션이 꺼지면 no-op
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/SourceLineScan.cmake")

# ------------------------------------------------------------------------------
# 1) sw_set_unity_build — 타겟 UNITY_BUILD ON/OFF (크기는 SW_UNITY_BATCH_SIZE 한 값, OFF 는 묶을 수 없는 타깃)
#
# 묶음은 최상위 폴더(`Source/Engine` · `Test/Unit` …)를 넘지 않는다(사용자 2026-12-15). CMake 의 BATCH 모드는 소스 차례대로 자르므로
# 엔진 소스와 테스트가 한 묶음에 섞인다. 그래서 GROUP 모드로 묶음 이름을 직접 매긴다(`sw_assign_unity_groups_internal`).
# 매기는 때는 루트 CMakeLists 가 끝날 때다. 이 호출 뒤에 더한 소스와 빼기 표시(어댑터의 SKIP_UNITY_BUILD_INCLUSION)까지 본다.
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
# 1-0) sw_assign_unity_groups_internal — 묶을 소스를 최상위 폴더마다 경로 순으로 SW_UNITY_BATCH_SIZE 개씩 한 묶음(UNITY_GROUP)으로 매긴다
#
# 열쇠는 저장소 기준 경로의 앞 두 폴더(`Source/Engine` · `Test/Unit` · `Test/Framework`)이고, 빌드 폴더의 생성 파일은 `Generated` 하나다.
# 테스트 .cpp 는 본문을 파일 이름공간(`SW_TEST_FILE_BEGIN`, Test/Framework/TestCaseRegistration.h)으로 감싸 익명 이름이 묶음 안에서 부딪치지 않는다.
# 경로 순으로 자르므로 묶음 구성은 소스 목록 차례와 무관하다(구성 흉내 검사가 같은 묶음을 다시 만든다).
# ------------------------------------------------------------------------------
function(sw_assign_unity_groups_internal TARGET_NAME)
	sw_skip_unity_for_x11_sources_internal(${TARGET_NAME})

	get_target_property(list_source ${TARGET_NAME} SOURCES)
	get_target_property(source_dir ${TARGET_NAME} SOURCE_DIR)
	set(list_path "")
	foreach(source IN LISTS list_source)
		if(NOT source MATCHES "\\.(c|cc|cpp|cxx)$" OR source MATCHES "^\\$<")
			continue()
		endif()
		cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${source_dir}" NORMALIZE OUTPUT_VARIABLE source_path)
		# CMake 도 소스별 컴파일 속성이 있는 파일은 묶지 않는다 — 같이 빼야 묶음 칸 수가 맞는다. 저장소가 소스에 거는 속성만 묻는다(파일 수 × 속성 수만큼 돈다).
		set(b_separate OFF)
		foreach(property IN ITEMS SKIP_UNITY_BUILD_INCLUSION COMPILE_OPTIONS COMPILE_DEFINITIONS)
			get_source_file_property(property_value "${source_path}" TARGET_DIRECTORY ${TARGET_NAME} ${property})
			if(property_value)
				set(b_separate ON)
			endif()
		endforeach()
		if(NOT b_separate)
			list(APPEND list_path "${source_path}")
		endif()
	endforeach()
	list(REMOVE_DUPLICATES list_path)
	list(SORT list_path)

	foreach(source_path IN LISTS list_path)
		cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${source_path}" NORMALIZE b_generated)
		if(b_generated)
			set(group_key "Generated")
		else()
			file(RELATIVE_PATH relative_path "${CMAKE_SOURCE_DIR}" "${source_path}")
			string(REGEX MATCH "^[^/]+/[^/]+" group_key "${relative_path}")
		endif()
		string(MAKE_C_IDENTIFIER "${group_key}" group_key) # 묶음 이름이 유니티 파일 이름(`unity_<이름>_cxx.cxx`)이 된다
		if(NOT DEFINED count_${group_key})
			set(count_${group_key} 0)
		endif()
		math(EXPR batch_index "${count_${group_key}} / ${SW_UNITY_BATCH_SIZE}")
		set(group_name "${group_key}_${batch_index}")
		if(NOT DEFINED member_${group_name})
			list(APPEND list_group "${group_name}")
		endif()
		list(APPEND member_${group_name} "${source_path}")
		math(EXPR count_${group_key} "${count_${group_key}} + 1")
	endforeach()
	# 속성은 묶음마다 한 번에 건다.
	foreach(group_name IN LISTS list_group)
		set_source_files_properties(${member_${group_name}} TARGET_DIRECTORY ${TARGET_NAME} PROPERTIES UNITY_GROUP "${group_name}")
	endforeach()
endfunction()

# ------------------------------------------------------------------------------
# 1-1) sw_skip_unity_for_x11_sources_internal — X11 헤더를 include 하는 .cpp 를 Unity 배치에서 뺀다(리눅스만)
#
# X11 은 `Convex` · `None` · `KeyPress` 같은 흔한 단어를 매크로로 정의한다. 그 TU 가 묶음에 들어가면 매크로가 같은 묶음의
# 뒤 TU(서드파티 헤더 포함)로 샌다. 목록이 아니라 **소스의 include 줄**로 고른다 — X11 헤더는 .cpp 에서만 include 한다는
# 규칙이므로 .cpp 의 직접 include 만 보면 된다.
# ------------------------------------------------------------------------------
function(sw_skip_unity_for_x11_sources_internal TARGET_NAME)
	if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
		return()
	endif()

	get_target_property(list_source ${TARGET_NAME} SOURCES)
	get_target_property(source_dir ${TARGET_NAME} SOURCE_DIR)

	set(list_existing_source "")
	foreach(source IN LISTS list_source)
		if(NOT source MATCHES "\\.(c|cc|cpp|cxx)$" OR source MATCHES "^\\$<")
			continue()
		endif()

		if(IS_ABSOLUTE "${source}")
			set(source_path "${source}")
		else()
			set(source_path "${source_dir}/${source}")
		endif()

		# 생성 파일은 configure 때 아직 없다 — X11 을 include 하지도 않는다.
		if(EXISTS "${source_path}")
			list(APPEND list_existing_source "${source_path}")
		endif()
	endforeach()

	sw_filter_files_with_line(list_x11_source X11_INCLUDE_LINE_PATTERN ${list_existing_source})
	if(list_x11_source)
		set_source_files_properties(${list_x11_source} TARGET_DIRECTORY ${TARGET_NAME} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
	endif()
endfunction()
