# ==============================================================================
# @file Test/Integration/Build/RunBuildFolders.cmake
# @brief 옛 배치 지우기와 배치 검사(cmake/Modules/Config/BuildFolders.cmake · ScriptMode/CheckBuildFolders.cmake)를 가짜 빌드 폴더에서 돌려 본다.
# 인자: -DWORK_DIR=<비워도 되는 폴더>
# ==============================================================================
cmake_minimum_required(VERSION 3.24)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT RunBuildFolders NON_EMPTY WORK_DIR)
set(check_script "${CMAKE_CURRENT_LIST_DIR}/../../../cmake/ScriptMode/CheckBuildFolders.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/BuildFolders.cmake")

set(build "${WORK_DIR}/build")

function(sw_require_check_internal EXPECT_PASS LABEL)
	execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build}" -P "${check_script}" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
	if((result EQUAL 0 AND NOT EXPECT_PASS) OR (NOT result EQUAL 0 AND EXPECT_PASS))
		sw_log(Test FATAL_ERROR "RunBuildFolders: the layout check returned ${result} for ${LABEL}:\n${output}")
	endif()
endfunction()

function(sw_require_present_internal EXPECT_PRESENT)
	foreach(path IN LISTS ARGN)
		if((EXPECT_PRESENT AND NOT EXISTS "${build}/${path}") OR (NOT EXPECT_PRESENT AND EXISTS "${build}/${path}"))
			sw_log(Test FATAL_ERROR "RunBuildFolders: '${path}' should exist: ${EXPECT_PRESENT}")
		endif()
	endforeach()
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${build}/CMakeCache.txt" "CMAKE_HOME_DIRECTORY:INTERNAL=${WORK_DIR}/source\n")
file(MAKE_DIRECTORY "${WORK_DIR}/source")
foreach(path IN ITEMS build.ninja Bin/App.exe Bin/VulkanLayers/a.json CMakeFiles/a .cmake/api/a generated/sw/a.h BuildTools/a Lib/a.lib Cooked/a StateLayouts.json)
	file(WRITE "${build}/${path}" "x")
endforeach()
sw_require_check_internal(FALSE "an old layout")

sw_remove_retired_build_entries("${build}" "${WORK_DIR}/source")
sw_require_present_internal(FALSE generated BuildTools Lib Cooked StateLayouts.json Bin/VulkanLayers)
sw_require_present_internal(TRUE Bin/App.exe CMakeFiles/a .cmake/api/a CMakeCache.txt Intermediate/Layout.version)
sw_require_check_internal(TRUE "a clean layout")

# 같은 배치 번호면 `Intermediate` 를 남기고, 다른 번호면 통째로 지운다.
file(WRITE "${build}/Intermediate/Generated/a.h" "x")
sw_remove_retired_build_entries("${build}" "${WORK_DIR}/source")
sw_require_present_internal(TRUE Intermediate/Generated/a.h)
file(WRITE "${build}/Intermediate/Layout.version" "0")
sw_remove_retired_build_entries("${build}" "${WORK_DIR}/source")
sw_require_present_internal(FALSE Intermediate/Generated/a.h)

# 캐시가 없거나 다른 소스 트리를 가리키는 폴더는 지우지 않는다.
file(WRITE "${build}/Lib/a.lib" "x")
sw_remove_retired_build_entries("${build}" "${WORK_DIR}/other")
sw_require_present_internal(TRUE Lib/a.lib)
file(RENAME "${build}/CMakeCache.txt" "${WORK_DIR}/CMakeCache.kept")
sw_remove_retired_build_entries("${build}" "${WORK_DIR}/source")
sw_require_present_internal(TRUE Lib/a.lib)
file(RENAME "${WORK_DIR}/CMakeCache.kept" "${build}/CMakeCache.txt")
file(REMOVE_RECURSE "${build}/Lib")

# 옛 소문자 `intermediate` 만 있는 폴더(Windows 에서는 새 폴더와 같은 자리다)도 지운다.
file(REMOVE_RECURSE "${build}/Intermediate")
file(WRITE "${build}/intermediate/config/a.cmake" "x")
sw_remove_retired_build_entries("${build}" "${WORK_DIR}/source")
sw_require_present_internal(FALSE intermediate/config/a.cmake)
sw_require_check_internal(TRUE "a layout after removing the lowercase folder")

# 소스 트리에 구성한 빌드는 지우지 않는다.
file(WRITE "${build}/Lib/a.lib" "x")
sw_remove_retired_build_entries("${build}" "${build}")
sw_require_present_internal(TRUE Lib/a.lib)
file(REMOVE_RECURSE "${build}/Lib")

file(WRITE "${build}/Bin/ModuleTable.txt" "x")
sw_require_check_internal(FALSE "a module table in Bin")
file(REMOVE "${build}/Bin/ModuleTable.txt")
file(WRITE "${build}/NewFolder/a" "x")
sw_require_check_internal(FALSE "a new top-level folder")
