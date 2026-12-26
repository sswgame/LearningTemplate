# ==============================================================================
# @file cmake/Modules/Config/BuildFolders.cmake
# @brief 빌드 폴더의 배치 — 경로 변수, 옛 배치 지우기, 맨 위에 둘 수 있는 이름 목록
# ==============================================================================
# 빌드 폴더 맨 위에는 `Bin/`(실행 파일 · DLL · PDB · 팩), `Intermediate/`(지우면 빌드가 다시 만드는 것 전부), CMake · Ninja · CTest 가 스스로 쓰는 것만 둔다
# (언리얼 `Binaries` · `Intermediate` 의 나눔). 실행 산출물(`Logs` · `Automation` 등)도 `Bin/` 아래다. `Source/` · `Test/` · `ThirdParty/` 는 CMake 의 바이너리 미러라 옮기지 않는다.
# `Intermediate/` 아래:
#   Generated/          include 루트 — `sw/`(configure 헤더) · `engineabi/` · `moduleidentity/` · `moduletarget/` · `Reflection/<묶음>/<타깃>`(생성 C++)
#   Config/             configure 가 쓰는 CMake 표 · 입력 목록
#   Reflection/         빌드 도구만 읽는 리플렉션 목록 · 스탬프 · 응답 파일
#   BuildTools/ Lib/ Cook/ ModuleRuntimeStage/ LTOCache/ EngineABI/ vcpkg_triplets/ vcpkg_plan/
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

set(SW_INTERMEDIATE_DIR "${CMAKE_BINARY_DIR}/Intermediate")
set(SW_GENERATED_DIR "${SW_INTERMEDIATE_DIR}/Generated")
set(SW_CONFIG_TABLE_DIR "${SW_INTERMEDIATE_DIR}/Config")
set(SW_BUILD_TOOL_SUBDIR "Intermediate/BuildTools") # 교차 빌드가 호스트 빌드 폴더에 붙인다(HostTools.cmake)
set(SW_BUILD_TOOL_DIR "${CMAKE_BINARY_DIR}/${SW_BUILD_TOOL_SUBDIR}")
set(SW_LINK_LIBRARY_DIR "${SW_INTERMEDIATE_DIR}/Lib")
set(SW_COOK_DIR "${SW_INTERMEDIATE_DIR}/Cook")

# 옛 배치가 맨 위에 만들던 것. 대소문자까지 같은 이름만 지운다 — Windows 에서 `intermediate` 와 `Intermediate` 는 같은 폴더다.
set(SW_RETIRED_BUILD_ENTRIES generated intermediate BuildTools Lib Cooked ImportLibraryStage ModuleRuntimeStage Symbols LTOCache vcpkg_triplets StateLayouts.json CookAssets.inputs)
# 옛 배치가 `Bin` 아래에 만들던 폴더(검증 레이어는 `Bin/ThirdParty` 로 옮겼다). 파일은 ModuleOutputs.cmake 가 지운다.
set(SW_RETIRED_BIN_FOLDERS VulkanLayers ThirdParty/VulkanLayers)
# 맨 위에 있어도 되는 이름. 새 산출물은 `Bin` 이나 `Intermediate` 아래에 둔다(`cmake/ScriptMode/CheckBuildFolders.cmake`).
set(SW_BUILD_TOP_LEVEL_ENTRIES Bin Intermediate Testing Source Test ThirdParty CMakeFiles .cmake .cache CMakeCache.txt CTestTestfile.cmake cmake_install.cmake
	install_manifest.txt build.ninja .ninja_deps .ninja_log .ninja_lock compile_commands.json vcpkg-manifest-install.log)
# `Intermediate` 의 배치 번호 — 안쪽 자리를 옮기면 올린다. 다르면 configure 가 `Intermediate` 를 통째로 지워, 옮기기 전의 생성 헤더가 include 경로에 남지 않는다.
set(SW_INTERMEDIATE_LAYOUT_VERSION 1)

# 옛 배치의 산출물을 지운다. 지우는 것은 빌드 폴더 바로 아래의 위 목록 · `Bin` 의 옛 폴더 · `Intermediate` 뿐이다. 소유 증거 — 디스크의 `CMakeCache.txt` 가
# 이 소스 트리를 가리키는 것 — 가 없는 폴더(남의 `Lib/` 가 있는 곳에 처음 구성한 경우 포함)와 소스 트리에 구성한 경우는 지우지 않는다.
function(sw_remove_retired_build_entries BUILD_DIR SOURCE_DIR)
	get_filename_component(build_dir "${BUILD_DIR}" REALPATH)
	get_filename_component(source_dir "${SOURCE_DIR}" REALPATH)
	if(build_dir STREQUAL source_dir)
		return()
	endif()
	set(stamp "${build_dir}/Intermediate/Layout.version")
	set(home "")
	if(EXISTS "${build_dir}/CMakeCache.txt")
		file(STRINGS "${build_dir}/CMakeCache.txt" home_line REGEX "^CMAKE_HOME_DIRECTORY:INTERNAL=")
		string(REGEX REPLACE "^CMAKE_HOME_DIRECTORY:INTERNAL=" "" home "${home_line}")
	endif()
	if(NOT home STREQUAL "")
		get_filename_component(home "${home}" REALPATH)
	endif()
	if(NOT home STREQUAL source_dir)
		# 새 폴더에는 번호를 적는다. 이미 있는 `Intermediate` 는 낡았을 수 있어 적지 않는다 — 소유가 확인되는 다음 configure 가 지운다.
		if(NOT EXISTS "${build_dir}/Intermediate")
			file(WRITE "${stamp}" "${SW_INTERMEDIATE_LAYOUT_VERSION}")
		endif()
		return()
	endif()
	set(list_remove "")
	file(GLOB list_entry RELATIVE "${build_dir}" "${build_dir}/*")
	foreach(entry IN LISTS list_entry)
		if(entry IN_LIST SW_RETIRED_BUILD_ENTRIES)
			list(APPEND list_remove "${build_dir}/${entry}")
		endif()
	endforeach()
	foreach(folder IN LISTS SW_RETIRED_BIN_FOLDERS)
		if(EXISTS "${build_dir}/Bin/${folder}")
			list(APPEND list_remove "${build_dir}/Bin/${folder}")
		endif()
	endforeach()
	set(version "")
	if(EXISTS "${stamp}")
		file(READ "${stamp}" version)
	endif()
	if(NOT version STREQUAL SW_INTERMEDIATE_LAYOUT_VERSION AND EXISTS "${build_dir}/Intermediate")
		list(APPEND list_remove "${build_dir}/Intermediate")
	endif()
	if(list_remove)
		list(JOIN list_remove "\n  " remove_text)
		sw_log(Config STATUS "BuildFolders: removing outputs of an older build layout:\n  ${remove_text}")
		file(REMOVE_RECURSE ${list_remove})
	endif()
	file(WRITE "${stamp}" "${SW_INTERMEDIATE_LAYOUT_VERSION}")
endfunction()

# 맨 위의 낯선 이름과 `Bin` 의 모듈 표 · 소스 트리 txt(실행 파일에 굽는다)를 OUT_VAR 에 고른다.
function(sw_find_unexpected_build_entries BUILD_DIR OUT_VAR)
	set(list_unexpected "")
	file(GLOB list_entry RELATIVE "${BUILD_DIR}" "${BUILD_DIR}/*")
	foreach(entry IN LISTS list_entry)
		if(NOT entry IN_LIST SW_BUILD_TOP_LEVEL_ENTRIES)
			list(APPEND list_unexpected "${entry}")
		endif()
	endforeach()
	foreach(retired_file IN ITEMS ModuleTable.txt SourceTree.txt)
		if(EXISTS "${BUILD_DIR}/Bin/${retired_file}")
			list(APPEND list_unexpected "Bin/${retired_file}")
		endif()
	endforeach()
	set(${OUT_VAR} "${list_unexpected}" PARENT_SCOPE)
endfunction()
