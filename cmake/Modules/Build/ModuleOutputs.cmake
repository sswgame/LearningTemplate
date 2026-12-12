# ==============================================================================
# @file cmake/Modules/Build/ModuleOutputs.cmake
# @brief 모듈 산출물의 자리(`Bin` · `Bin/Modules`)와, 이 트리가 짓는 모듈의 낡은 산출물을 configure 때 지우기
# ==============================================================================
# 함수만 정의한다. 스크립트 모드(`cmake -P`) 테스트도 include 한다(Test/Integration/Build/RunStaleModuleOutputs.cmake).
include_guard(GLOBAL)

# 모듈 MODULE_NAME 의 산출물 폴더를 OUT_VAR 에. 모두가 링크하는 GameFramework 종류는 `Bin/`, 나머지 모듈은 `Bin/Modules/` 다
# (런타임 `DynamicLibrary::findModuleLibraryPath` 가 Modules → Bin 순서로 찾는다). 종류는 매니페스트 `_kind` 다.
function(sw_get_module_output_dir MODULE_NAME OUT_VAR)
	get_property(kind GLOBAL PROPERTY SW_MODULE_${MODULE_NAME}_KIND)
	if(NOT kind)
		message(FATAL_ERROR "sw_get_module_output_dir: module '${MODULE_NAME}' has no manifest kind - add ${MODULE_NAME}.module.json with \"_kind\"")
	endif()
	if(kind STREQUAL "GameFramework")
		set(${OUT_VAR} "${CMAKE_BINARY_DIR}/Bin" PARENT_SCOPE)
	else()
		set(${OUT_VAR} "${CMAKE_BINARY_DIR}/Bin/Modules" PARENT_SCOPE)
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_find_stale_module_outputs — `Bin` · `Bin/Modules` 에서 지울 파일(OUT_STALE)과 모르는 이미지 파일(OUT_UNKNOWN)을 고른다.
#   지우는 것은 빌드가 만든 것으로 기록된 것뿐이다(ninja `-t cleandead`, UBT `.target` 영수증과 같은 기준). 기록은 이 트리의 매니페스트 명단 `SW_MODULE_NAMES` 다.
#     - 명단의 모듈 산출물 가운데 꺼졌거나(ACTIVE_MODULES 밖) 제 폴더(`sw_get_module_output_dir`) 밖에 있는 것
#     - `Bin` 의 명단 모듈 매니페스트(`<모듈>.module.json`, 제 자리는 `Bin/Modules`)
#     - `Bin/Symbols` 에 같은 이름이 있는 `Bin` 의 PDB(링크 PDB 의 옛 자리)
#   명단 밖 이미지는 무엇이 만들었는지 모르므로 지우지 않는다. `Bin/Modules` 의 것만 OUT_UNKNOWN 으로 알린다(`Bin` 에는 서드파티 DLL · 실행 파일이 산다).
#   리눅스 이미지 이름의 `lib` 는 플랫폼 접두(CMAKE_SHARED_LIBRARY_PREFIX · CMAKE_SHARED_MODULE_PREFIX)를 붙인 이름으로 맞춘다.
# ------------------------------------------------------------------------------
function(sw_find_stale_module_outputs ACTIVE_MODULES OUT_STALE OUT_UNKNOWN)
	set(bin_dir "${CMAKE_BINARY_DIR}/Bin")
	set(image_suffixes ".dll;.pdb;.so;.exp;.lib;.ilk;.debug")
	get_property(list_module GLOBAL PROPERTY SW_MODULE_NAMES)
	# 접두를 목록으로 돌지 않는다. Windows 는 두 접두가 빈 글이라 목록이 비고 foreach 가 한 번도 돌지 않는다(모든 모듈 이미지가 "모르는 파일" 이 됐다).
	foreach(module IN LISTS list_module)
		set("module_of_${module}" "${module}")
		set("module_of_${CMAKE_SHARED_LIBRARY_PREFIX}${module}" "${module}")
		set("module_of_${CMAKE_SHARED_MODULE_PREFIX}${module}" "${module}")
		set("manifest_of_${module}.module.json" "${module}")
	endforeach()

	set(list_stale "")
	set(list_unknown "")
	file(GLOB list_module_folder_file LIST_DIRECTORIES false "${bin_dir}/Modules/*")
	file(GLOB list_bin_file LIST_DIRECTORIES false "${bin_dir}/*")
	foreach(path IN LISTS list_module_folder_file list_bin_file)
		get_filename_component(directory "${path}" DIRECTORY)
		get_filename_component(file_name "${path}" NAME)
		get_filename_component(stem "${path}" NAME_WE)
		get_filename_component(suffix "${path}" LAST_EXT)
		if(directory STREQUAL bin_dir AND DEFINED "manifest_of_${file_name}")
			list(APPEND list_stale "${path}")
		elseif(NOT suffix IN_LIST image_suffixes)
			continue()
		elseif(directory STREQUAL bin_dir AND suffix STREQUAL ".pdb" AND EXISTS "${bin_dir}/Symbols/${file_name}")
			list(APPEND list_stale "${path}")
		elseif(DEFINED "module_of_${stem}")
			set(module "${module_of_${stem}}")
			set(module_home "")
			if(module IN_LIST ACTIVE_MODULES)
				sw_get_module_output_dir(${module} module_home)
			endif()
			if(NOT directory STREQUAL module_home)
				list(APPEND list_stale "${path}")
			endif()
		elseif(NOT directory STREQUAL bin_dir)
			list(APPEND list_unknown "${path}")
		endif()
	endforeach()
	set(${OUT_STALE} "${list_stale}" PARENT_SCOPE)
	set(${OUT_UNKNOWN} "${list_unknown}" PARENT_SCOPE)
endfunction()

# sw_remove_stale_binary_outputs — 위에서 고른 낡은 산출물을 지운다(ninja 는 지어 놓은 파일을 치우지 않는다). Dev 의 `sw_write_runtime_module_catalog` 가 부른다.
#   실행 중인 App 이 DLL 을 쥐고 있으면 지우지 못한다. 경고만 하고 넘어간다(다음 configure 가 다시 지운다).
function(sw_remove_stale_binary_outputs ACTIVE_MODULES)
	sw_find_stale_module_outputs("${ACTIVE_MODULES}" list_stale list_unknown)
	if(list_unknown)
		list(JOIN list_unknown "\n  " unknown_text)
		message(WARNING "[Module] Bin/Modules has files that are not outputs of a module this tree builds (SW_MODULE_NAMES) - left in place, delete them by hand:\n  ${unknown_text}")
	endif()
	set(removed_count 0)
	foreach(path IN LISTS list_stale)
		# file(REMOVE) 는 잠긴 파일에서 구성 오류를 낸다. 따로 된 프로세스로 지우고 결과만 본다.
		execute_process(COMMAND "${CMAKE_COMMAND}" -E rm -f "${path}" OUTPUT_QUIET ERROR_QUIET)
		if(EXISTS "${path}")
			message(WARNING "[Module] Could not remove a stale output (in use?): ${path}")
		else()
			math(EXPR removed_count "${removed_count} + 1")
		endif()
	endforeach()
	if(removed_count GREATER 0)
		message(STATUS "[Module] Removed ${removed_count} stale output(s) from Bin (old layout or modules this configuration turns off)")
	endif()
endfunction()
