# 빌드 폴더의 배치 검사(cmake -P) — 맨 위에 낯선 이름이 있거나 `Bin` 에 모듈 표 · 소스 트리 txt 가 있으면 진다. CTest `Build.Layout` 과 shipping-check 가 부른다.
# 입력: BUILD_DIR
cmake_minimum_required(VERSION 3.24)

include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT CheckBuildFolders NON_EMPTY BUILD_DIR)
include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/BuildFolders.cmake")

if(NOT EXISTS "${BUILD_DIR}/CMakeCache.txt")
	sw_log(Build FATAL_ERROR "CheckBuildFolders: '${BUILD_DIR}' is not a configured build folder (no CMakeCache.txt)")
endif()
sw_find_unexpected_build_entries("${BUILD_DIR}" list_unexpected)
if(list_unexpected)
	list(JOIN list_unexpected "\n  " unexpected_text)
	sw_log(Build FATAL_ERROR "CheckBuildFolders: '${BUILD_DIR}' has entries the build layout does not allow - put outputs under Bin/ or Intermediate/ (cmake/Modules/Config/BuildFolders.cmake):\n  ${unexpected_text}")
endif()
