# ==============================================================================
# @file cmake/Modules/Build/ModuleOutputs.cmake
# @brief `Bin` 의 배치(실행 파일 · `Bin/Modules/<성격>` · `Bin/ThirdParty`)와, 이 트리가 짓는 이미지의 낡은 산출물을 configure 때 지우기
# ==============================================================================
# 스크립트 모드(`cmake -P`) 테스트도 include 한다(Test/Integration/Build/RunStaleModuleOutputs.cmake). include 할 때 하는 일은 명단 읽기(아래) 하나다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# `Bin` 최상위에는 실행 파일만 두고 DLL 을 두지 않는다(사용자 결정 2026-12-20). 폴더 이름은 C++ 의 `DynamicLibrary::kModuleFolder` · `kThirdPartyFolder` 와 같아야 한다.
#   Modules    : 이 트리가 짓는 공유 라이브러리 전부. 성격별 하위 폴더(`SW_MODULE_GROUPS`, `sw_get_module_group`)에 둔다 — `Lib` · `Symbols` 도 같은 이름이다.
#   ThirdParty : 서드파티 DLL 한 벌(vcpkg · DXC · Tracy)과 쿠킹 도구 tint.
# OS 는 실행 파일의 정적 import 를 실행 파일 폴더 · 시스템 폴더에서만 찾는다. 그래서 Windows 실행 파일은 시스템 DLL 만 import 하는 부트스트랩이다(`sw_add_host_executable`).
set(SW_MODULE_FOLDER_NAME Modules)
set(SW_THIRD_PARTY_FOLDER_NAME ThirdParty)
# 성격별 하위 폴더다. 키트마다 만들지 않는다(언리얼 `Binaries` 의 Engine · Plugins 구분 자리). C++ 로더는 이름을 적지 않고 `Bin/Modules` 의 하위 폴더를 훑고,
# Windows 부트스트랩 · 쿠킹 지문 · 낡은 산출물 지우기는 이 목록을 받는다.
set(SW_MODULE_GROUPS Engine RHI Editor Dev Game)

# 매니페스트가 없는 공유 라이브러리의 이름은 여기 적지 않는다. 그 라이브러리를 선언한 줄을 트리의 CMakeLists.txt 에서 글로 읽는다 — 라이브러리를 더할 때 고치는 곳은 그 선언 하나다.
#   sw_add_engine_library(<이름> …     Engine 계열(모듈 팩토리를 거치지 않는다). `Source/Dev/` 아래에서 선언한 것은 `Dev` 폴더, 나머지는 `Engine` 폴더에 둔다
#   sw_add_host_executable(<이름> …    Windows 호스트 실행 파일의 코드 이미지 `<이름>Main`(`Engine` 폴더)
#   sw_set_module_bin_output(<이름>)   프로그램 모듈(`ProgramModule` — 도구 실행 파일이 이름으로 올리는 DLL, `Dev` 폴더)
# 타깃 목록 대신 글을 읽는 까닭: 낡은 산출물 지우기(`sw_find_stale_module_outputs`)는 타깃을 만들기 전에 돌고, 이 구성이 선언하지 않는 이미지(테스트를 끈 구성의
# FuzzSaveHeaderCore, 배포 구성의 DevTools · EngineDev)도 알아야 구성을 바꾼 빌드 폴더에서 그 이미지를 "모르는 파일" 로 알리지 않고 옛 자리 사본을 지운다.
# 선언 줄은 이름을 글자로 적는다. 변수로 적은 줄은 읽히지 않고, 그 타깃의 출력 폴더를 정할 때 `sw_get_module_group` 이 멈춘다.
# TREE_ROOT 는 `Source/` · `Test/` 를 담은 폴더다(테스트는 가짜 트리를 준다 — Test/Integration/Build/RunStaleModuleOutputs.cmake).
function(sw_read_declared_libraries TREE_ROOT OUT_PROGRAM_MODULES OUT_DEV_ENGINE_LIBRARIES OUT_ENGINE_LIBRARIES)
	file(GLOB_RECURSE list_declaring_file LIST_DIRECTORIES false "${TREE_ROOT}/Source/CMakeLists.txt" "${TREE_ROOT}/Test/CMakeLists.txt")
	list(SORT list_declaring_file)
	set(list_program_module "")
	set(list_dev_engine_library "")
	set(list_engine_library "")
	foreach(path IN LISTS list_declaring_file)
		file(STRINGS "${path}" list_line REGEX "^[ \t]*(sw_add_engine_library|sw_add_host_executable|sw_set_module_bin_output)\\([ \t]*[A-Za-z0-9_]+([ \t)]|$)")
		foreach(line IN LISTS list_line)
			string(REGEX MATCH "^[ \t]*([a-z_]+)\\([ \t]*([A-Za-z0-9_]+)" matched "${line}")
			set(declaration "${CMAKE_MATCH_1}") # 아래 `MATCHES` 가 CMAKE_MATCH_<n> 을 덮는다
			set(library "${CMAKE_MATCH_2}")
			if(declaration STREQUAL "sw_set_module_bin_output")
				list(APPEND list_program_module ${library})
			elseif(declaration STREQUAL "sw_add_host_executable")
				list(APPEND list_engine_library ${library}Main)
			elseif(path MATCHES "/Source/Dev/")
				list(APPEND list_dev_engine_library ${library})
			else()
				list(APPEND list_engine_library ${library})
			endif()
		endforeach()
	endforeach()
	set(${OUT_PROGRAM_MODULES} "${list_program_module}" PARENT_SCOPE)
	set(${OUT_DEV_ENGINE_LIBRARIES} "${list_dev_engine_library}" PARENT_SCOPE)
	set(${OUT_ENGINE_LIBRARIES} "${list_engine_library}" PARENT_SCOPE)
endfunction()
# `Bin/Modules/Dev` 에 두는 프로그램 모듈 · Dev 쪽 Engine 계열과, Engine 계열 전체(뒤 명단이 Dev 쪽을 품는다).
get_filename_component(sw_tree_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
sw_read_declared_libraries("${sw_tree_root}" SW_PROGRAM_MODULE_NAMES SW_DEV_ENGINE_LIBRARY_NAMES sw_list_engine_folder_library)
set(SW_ENGINE_LIBRARY_NAMES ${sw_list_engine_folder_library} ${SW_DEV_ENGINE_LIBRARY_NAMES})

# 빌드가 더는 만들지 않는 `Bin` 최상위 파일(옛 자리) — configure 때 지운다. 팩 밖 JSON 이 산출 폴더에 남지 않게 한다.
#   ClientOnlyTypes.json : 표를 Engine 이미지에 굽는 방식(`ClientOnlyTypeNames.gen.h`)으로 바뀐 뒤 아무도 쓰지 않는다.
#   NodeEditor.json      : imgui-node-editor `Config` 의 기본 설정 파일 이름(작업 폴더에 쓴다). 지금은 `EditorNodeGraph::ensureContext` 가 늘 끈다.
#   VkLayer_khronos_validation.(json|dll) : `Bin/ThirdParty/` 로 옮겼다(`sw_copy_vulkan_validation_runtime_internal`).
#   libdxcompiler.so · libdxil.so · tint · tint.exe : `Bin/ThirdParty/` 로 옮겼다. Windows 의 `Bin` 최상위 DLL 은 이름을 적지 않고 모두 옛 자리로 본다(`sw_find_stale_module_outputs`).
#   ModuleTable.txt · SourceTree.txt : 모듈 표 · 소스 트리 루트는 실행 파일에 굽는다(`resolve-modules --header` · `BuildTree.gen.h`).
set(SW_RETIRED_BIN_FILES ClientOnlyTypes.json NodeEditor.json VkLayer_khronos_validation.json VkLayer_khronos_validation.dll
	libdxcompiler.so libdxil.so tint tint.exe ModuleTable.txt SourceTree.txt)
# `Bin` 최상위에 남는 DLL — 실행 파일의 import 라 OS 가 실행 파일 폴더에서만 찾는다. ASan 구성의 런타임(계측한 실행 파일이 import 한다, Sanitizer.cmake)뿐이다.
set(SW_BIN_TOP_LEVEL_DLL_REGEX "^clang_rt\\.asan_dynamic-[a-z0-9_]+\\.dll$")

# 모듈 MODULE_NAME 의 성격(`SW_MODULE_GROUPS` 하나)을 OUT_VAR 에. 모듈은 매니페스트 `_type` 로, 매니페스트 없는 것은 위에서 읽은 선언으로 정한다.
function(sw_get_module_group MODULE_NAME OUT_VAR)
	get_property(type GLOBAL PROPERTY SW_MODULE_${MODULE_NAME}_TYPE)
	if(MODULE_NAME IN_LIST SW_PROGRAM_MODULE_NAMES OR MODULE_NAME IN_LIST SW_DEV_ENGINE_LIBRARY_NAMES)
		set(group Dev)
	elseif(MODULE_NAME IN_LIST SW_ENGINE_LIBRARY_NAMES)
		set(group Engine)
	elseif(type STREQUAL "DevFeature")
		set(group Dev)
	elseif(type STREQUAL "RHI")
		set(group RHI)
	elseif(type MATCHES "^(Editor|EditorExtension)$")
		set(group Editor)
	elseif(type MATCHES "^(GameFramework|Kit|Game)$")
		set(group Game)
	else()
		sw_log(Build FATAL_ERROR "sw_get_module_group: module '${MODULE_NAME}' has no output group for manifest type '${type}' - add ${MODULE_NAME}.module.json with a known \"_type\" (a manifest-less library is read from its declaration line: write its name literally in sw_add_engine_library( · sw_add_host_executable( · sw_set_module_bin_output( of a CMakeLists.txt under Source/ or Test/)")
	endif()
	set(${OUT_VAR} ${group} PARENT_SCOPE)
endfunction()

# 모듈 MODULE_NAME 의 산출물 폴더 `Bin/Modules/<성격>` 을 OUT_VAR 에. 다른 폴더의 import 는 로더(`DynamicLibrary::loadAt`)가
# 부트스트랩이 등록한 사용자 폴더(성격 폴더마다 하나 · `Bin/ThirdParty`)에서, Linux 는 RPATH 로 찾는다.
function(sw_get_module_output_dir MODULE_NAME OUT_VAR)
	sw_get_module_group(${MODULE_NAME} group)
	set(${OUT_VAR} "${CMAKE_BINARY_DIR}/Bin/${SW_MODULE_FOLDER_NAME}/${group}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# sw_find_stale_module_outputs — `Bin` · `Bin/Modules` · `Bin/Modules/<성격>` 에서 지울 파일(OUT_STALE)과 모르는 이미지 파일(OUT_UNKNOWN)을 고른다.
#   지우는 것은 빌드가 만든 것으로 기록된 것뿐이다(ninja `-t cleandead`, UBT `.target` 영수증과 같은 기준). 기록은 이 트리의 매니페스트 명단 `SW_MODULE_NAMES`
#   · 선언에서 읽은 프로그램 모듈 · Engine 계열 명단과 배치 규칙(`Bin` 최상위에 DLL 이 없다)이다.
#     - 명단의 이미지 가운데 꺼졌거나(ACTIVE_MODULES 밖) 제 폴더(`sw_get_module_output_dir`) 밖에 있는 것
#     - 위 폴더들의 명단 모듈 매니페스트 사본(`<모듈>.module.json` — 실행은 모듈 표를 읽는다)
#     - `Bin` 의 옛 자리 파일(`SW_RETIRED_BIN_FILES`)과 `Bin` 최상위 DLL(`SW_BIN_TOP_LEVEL_DLL_REGEX` 밖 — 옛 배치에서 vcpkg applocal 이 실행 파일 옆에 둔 사본)
#     - `Bin/ThirdParty` 에 같은 이름이 있는 `Bin/Modules` 아래의 DLL(옛 applocal 이 모듈 옆에 둔 두 번째 사본)
#     - `Bin/Symbols/<성격>` 에 같은 이름이 있는 `Bin` 의 PDB(링크 PDB 의 옛 자리)
#   그 밖의 명단 밖 이미지는 무엇이 만들었는지 모르므로 지우지 않는다. `Bin/Modules` 아래의 것만 OUT_UNKNOWN 으로 알린다(`Bin` 에는 실행 파일이 산다).
#   리눅스 이미지 이름의 `lib` 는 플랫폼 접두(CMAKE_SHARED_LIBRARY_PREFIX · CMAKE_SHARED_MODULE_PREFIX)를 붙인 이름으로 맞춘다.
# ------------------------------------------------------------------------------
function(sw_find_stale_module_outputs ACTIVE_MODULES OUT_STALE OUT_UNKNOWN)
	set(bin_dir "${CMAKE_BINARY_DIR}/Bin")
	set(module_dir "${bin_dir}/${SW_MODULE_FOLDER_NAME}")
	set(third_party_dir "${bin_dir}/${SW_THIRD_PARTY_FOLDER_NAME}")
	set(image_suffixes ".dll;.pdb;.so;.exp;.lib;.ilk;.debug")
	get_property(list_module GLOBAL PROPERTY SW_MODULE_NAMES)
	# 접두를 목록으로 돌지 않는다. Windows 는 두 접두가 빈 글이라 목록이 비고 foreach 가 한 번도 돌지 않는다(모든 모듈 이미지가 "모르는 파일" 이 됐다).
	foreach(module IN LISTS list_module SW_PROGRAM_MODULE_NAMES SW_ENGINE_LIBRARY_NAMES)
		set("module_of_${module}" "${module}")
		set("module_of_${CMAKE_SHARED_LIBRARY_PREFIX}${module}" "${module}")
		set("module_of_${CMAKE_SHARED_MODULE_PREFIX}${module}" "${module}")
		set("manifest_of_${module}.module.json" "${module}")
	endforeach()

	set(list_stale "")
	set(list_unknown "")
	set(list_module_folder_pattern "${module_dir}/*") # 뿌리는 하위 폴더를 두기 전의 옛 자리다
	foreach(group IN LISTS SW_MODULE_GROUPS)
		list(APPEND list_module_folder_pattern "${module_dir}/${group}/*")
	endforeach()
	file(GLOB list_module_folder_file LIST_DIRECTORIES false ${list_module_folder_pattern})
	file(GLOB list_symbol_file LIST_DIRECTORIES false "${bin_dir}/Symbols/*/*.pdb")
	foreach(path IN LISTS list_symbol_file)
		get_filename_component(file_name "${path}" NAME)
		set("symbol_of_${file_name}" "${path}")
	endforeach()
	file(GLOB list_bin_file LIST_DIRECTORIES false "${bin_dir}/*")
	foreach(path IN LISTS list_module_folder_file list_bin_file)
		get_filename_component(directory "${path}" DIRECTORY)
		get_filename_component(file_name "${path}" NAME)
		get_filename_component(stem "${path}" NAME_WE)
		get_filename_component(suffix "${path}" LAST_EXT)
		string(TOLOWER "${suffix}" suffix)
		if(DEFINED "manifest_of_${file_name}" OR (directory STREQUAL bin_dir AND file_name IN_LIST SW_RETIRED_BIN_FILES))
			list(APPEND list_stale "${path}")
		elseif(NOT suffix IN_LIST image_suffixes)
			continue()
		elseif(directory STREQUAL bin_dir AND suffix STREQUAL ".pdb" AND DEFINED "symbol_of_${file_name}")
			list(APPEND list_stale "${path}")
		elseif(DEFINED "module_of_${stem}")
			set(module "${module_of_${stem}}")
			set(module_home "")
			if(module IN_LIST ACTIVE_MODULES OR module IN_LIST SW_PROGRAM_MODULE_NAMES OR module IN_LIST SW_ENGINE_LIBRARY_NAMES)
				sw_get_module_output_dir(${module} module_home)
			endif()
			if(NOT directory STREQUAL module_home)
				list(APPEND list_stale "${path}")
			endif()
		elseif(directory STREQUAL bin_dir AND suffix STREQUAL ".dll" AND NOT file_name MATCHES "${SW_BIN_TOP_LEVEL_DLL_REGEX}")
			list(APPEND list_stale "${path}")
		elseif(NOT directory STREQUAL bin_dir AND suffix STREQUAL ".dll" AND EXISTS "${third_party_dir}/${file_name}")
			list(APPEND list_stale "${path}")
		elseif(NOT directory STREQUAL bin_dir)
			list(APPEND list_unknown "${path}")
		endif()
	endforeach()
	# Windows 배포는 실행 파일 하나다 — 옛 배치(부트스트랩 + 동적 서드파티)의 DLL 을 모두 지운다.
	if(SW_SHIPPING_BUILD AND WIN32)
		file(GLOB_RECURSE list_shipping_dll "${module_dir}/*.dll" "${third_party_dir}/*.dll")
		list(APPEND list_stale ${list_shipping_dll})
		list(REMOVE_DUPLICATES list_stale)
	endif()
	set(${OUT_STALE} "${list_stale}" PARENT_SCOPE)
	set(${OUT_UNKNOWN} "${list_unknown}" PARENT_SCOPE)
endfunction()

# sw_remove_stale_binary_outputs — 위에서 고른 낡은 산출물을 지운다(ninja 는 지어 놓은 파일을 치우지 않는다). 모든 구성의 뿌리 CMakeLists 가 모듈을 만들기 전에 부른다.
#   실행 중인 App 이 DLL 을 쥐고 있으면 지우지 못한다. 경고만 하고 넘어간다(다음 configure 가 다시 지운다).
#   배포 구성은 `Bin/Modules` · `Bin/ThirdParty` 에 파일이 하나도 없으면 폴더도 지운다 — 배포 구성은 이 폴더를 만들지 않는다(OutputLayout.cmake). 파일이 남은 폴더는 둔다.
function(sw_remove_stale_binary_outputs ACTIVE_MODULES)
	sw_find_stale_module_outputs("${ACTIVE_MODULES}" list_stale list_unknown)
	if(list_unknown)
		list(JOIN list_unknown "\n  " unknown_text)
		sw_log(Build WARNING "Bin/Modules has files that are not outputs of a module this tree builds (SW_MODULE_NAMES) - left in place, delete them by hand:\n  ${unknown_text}")
	endif()
	set(removed_count 0)
	foreach(path IN LISTS list_stale)
		# file(REMOVE) 는 잠긴 파일에서 구성 오류를 낸다. 따로 된 프로세스로 지우고 결과만 본다.
		execute_process(COMMAND "${CMAKE_COMMAND}" -E rm -f "${path}" OUTPUT_QUIET ERROR_QUIET)
		if(EXISTS "${path}")
			sw_log(Build WARNING "Could not remove a stale output (in use?): ${path}")
		else()
			math(EXPR removed_count "${removed_count} + 1")
		endif()
	endforeach()
	if(removed_count GREATER 0)
		sw_log(Build STATUS "Removed ${removed_count} stale output(s) from Bin (old layout or modules this configuration turns off)")
	endif()
	if(SW_SHIPPING_BUILD)
		foreach(folder_name IN ITEMS "${SW_MODULE_FOLDER_NAME}" "${SW_THIRD_PARTY_FOLDER_NAME}")
			set(folder "${CMAKE_BINARY_DIR}/Bin/${folder_name}")
			file(GLOB_RECURSE list_left_file LIST_DIRECTORIES false "${folder}/*")
			if(IS_DIRECTORY "${folder}" AND "${list_left_file}" STREQUAL "")
				file(REMOVE_RECURSE "${folder}")
			endif()
		endforeach()
	endif()
endfunction()
