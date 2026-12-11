# ==============================================================================
# @file cmake/Modules/Build/ShippingLinkCheck.cmake
# @brief 배포 구성의 실행 파일이 링크로 끌어오는 타깃에 Dev · Editor 종류가 섞이면 configure 를 멈춘다
# @details 배포는 Dev 모듈(EngineDev · DevTools · GameFrameworkDev)과 에디터를 짓지 않는다. 그래도 누가 배포에서 그 타깃을 다시 세우고 런타임이 링크하면
#          개발 코드가 조용히 배포본에 든다. 소스 자리 검사(`sw_require_built_sources`)는 파일을, 이 검사는 링크 폐쇄를 본다(언리얼 UBT 가 Shipping 에서
#          Developer · Editor 모듈 의존을 거절하는 자리). 종류 판정은 `Config/Rules/Build/DevFolders.json` 하나를 읽는다.
#          `cmake -P` 로도 부를 수 있게 include 때는 함수만 둔다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ==============================================================================

# ------------------------------------------------------------------------------
# sw_get_dev_kind_folder_regex — 표 TABLE 에서 Dev · Editor 종류 폴더의 정규식(저장소 기준 경로 + `/` 에 맞는다)을 OUT_VAR 에 돌려준다.
#   `_devModuleRoots` 는 그 폴더 통째로, `_devFolderAllowed` 는 그 아래 `Dev/`, `_editorFolderAllowed` 는 그 아래 `Editor/` 폴더다.
#   칸이 없거나 비면 멈춘다(빈 목록이면 검사가 아무것도 잡지 않는다). 파이썬 짝은 `is_dev_kind_path`(Scripts/generators/dev_source_folders.py)다.
# ------------------------------------------------------------------------------
function(sw_get_dev_kind_folder_regex TABLE OUT_VAR)
	file(READ "${TABLE}" table_json)
	set(list_regex "")
	set(folder_of_devFolderAllowed Dev)
	set(folder_of_editorFolderAllowed Editor)
	foreach(key IN ITEMS _devModuleRoots _devFolderAllowed _editorFolderAllowed)
		string(JSON entry_count ERROR_VARIABLE table_error LENGTH "${table_json}" ${key})
		if(table_error OR entry_count EQUAL 0)
			message(FATAL_ERROR "${TABLE}: ${key} 가 없거나 비었다 (${table_error})")
		endif()
		math(EXPR entry_last "${entry_count} - 1")
		foreach(entry_index RANGE ${entry_last})
			string(JSON folder_prefix MEMBER "${table_json}" ${key} ${entry_index})
			if(NOT folder_prefix MATCHES "^Source/[A-Za-z0-9_/]+/$")
				message(FATAL_ERROR "${TABLE}: ${key} 의 '${folder_prefix}' 는 `Source/` 폴더(끝에 /)가 아니다")
			endif()
			if(key STREQUAL "_devModuleRoots" OR folder_prefix MATCHES "/${folder_of${key}}/$")
				list(APPEND list_regex "^${folder_prefix}")
			else()
				list(APPEND list_regex "^${folder_prefix}(.*/)?${folder_of${key}}/")
			endif()
		endforeach()
	endforeach()
	set(${OUT_VAR} ${list_regex} PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# sw_find_dev_kind_links — 뿌리 타깃(ARGN)의 링크 폐쇄에서 Dev · Editor 종류 타깃을 "<뿌리> -> <타깃> (<폴더>)" 줄로 OUT_VAR 에 담는다.
#   그래프는 부르는 쪽의 변수로 받는다: `SW_LINK_GRAPH_<타깃>_LINKS`(LINK_LIBRARIES 와 INTERFACE_LINK_LIBRARIES), `SW_LINK_GRAPH_<타깃>_DIR`(저장소 기준 폴더 + `/`).
#   _DIR 이 없는 이름(가져온 타깃 · 시스템 라이브러리 · 링크 플래그)은 건너뛴다. 타깃이 없는 `cmake -P` 테스트가 가짜 그래프로 부른다.
# ------------------------------------------------------------------------------
function(sw_find_dev_kind_links OUT_VAR TABLE)
	sw_get_dev_kind_folder_regex("${TABLE}" list_dev_regex)
	set(list_violation "")
	foreach(root IN LISTS ARGN)
		set(list_pending ${root})
		set(list_seen ${root})
		while(list_pending)
			list(POP_FRONT list_pending node)
			# 생성기 식(`$<LINK_ONLY:X>` · `$<LINK_LIBRARY:기능,X>` · 중첩)은 configure 에서 풀 수 없다. 그 안의 낱말 가운데 그래프에 있는 타깃을 모두 링크로 센다
			# (한 모양만 풀면 나머지 모양 뒤의 타깃을 조용히 놓친다).
			set(list_item "")
			foreach(link IN LISTS SW_LINK_GRAPH_${node}_LINKS)
				if(link MATCHES "[<>]")
					string(REGEX MATCHALL "[A-Za-z0-9_.+-]+" list_word "${link}")
					list(APPEND list_item ${list_word})
				elseif(link MATCHES "^[A-Za-z0-9_.+-]+$")
					list(APPEND list_item "${link}")
				endif()
			endforeach()
			foreach(item IN LISTS list_item)
				if(item IN_LIST list_seen OR NOT DEFINED SW_LINK_GRAPH_${item}_DIR)
					continue()
				endif()
				list(APPEND list_seen ${item})
				list(APPEND list_pending ${item})
				foreach(dev_regex IN LISTS list_dev_regex)
					if(SW_LINK_GRAPH_${item}_DIR MATCHES "${dev_regex}")
						list(APPEND list_violation "${root} -> ${item} (${SW_LINK_GRAPH_${item}_DIR})")
						break()
					endif()
				endforeach()
			endforeach()
		endwhile()
	endforeach()
	set(${OUT_VAR} ${list_violation} PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# sw_require_shipping_link_closure — 구성 끝(모든 타깃이 선 뒤) 한 번. 배포 구성의 모든 실행 파일을 뿌리로 링크 폐쇄를 보고 Dev · Editor 종류가 있으면 멈춘다.
#   뿌리는 `sw_add_executable` 로 만든 타깃이다. 타깃 종류(EXECUTABLE)로 고르면 공유 라이브러리로 서는 Android 의 App 이 빠진다. 뿌리가 없으면 멈춘다(빈 검사).
#   배포가 아닌 구성은 개발 모듈을 링크하는 것이 정상이라 보지 않는다.
# ------------------------------------------------------------------------------
function(sw_require_shipping_link_closure)
	if(NOT SW_SHIPPING_BUILD)
		return()
	endif()
	get_property(list_root GLOBAL PROPERTY SW_EXECUTABLE_TARGETS)
	if(NOT list_root)
		message(FATAL_ERROR "sw_require_shipping_link_closure: no target was made with sw_add_executable, so the shipping link check would look at nothing")
	endif()
	sw_get_all_targets(list_target)
	foreach(target IN LISTS list_target)
		get_target_property(source_dir ${target} SOURCE_DIR)
		file(RELATIVE_PATH relative_dir "${CMAKE_SOURCE_DIR}" "${source_dir}")
		set(SW_LINK_GRAPH_${target}_DIR "${relative_dir}/")
		set(list_link "")
		foreach(property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
			get_target_property(list_value ${target} ${property})
			if(list_value)
				list(APPEND list_link ${list_value})
			endif()
		endforeach()
		set(SW_LINK_GRAPH_${target}_LINKS ${list_link})
	endforeach()
	sw_find_dev_kind_links(list_violation "${CMAKE_SOURCE_DIR}/Config/Rules/Build/DevFolders.json" ${list_root})
	if(list_violation)
		list(JOIN list_violation "\n  " violation_text)
		message(FATAL_ERROR "A shipping executable links a development or editor target (Config/Rules/Build/DevFolders.json) — "
			"keep that code in a Dev module the shipping configuration does not build:\n  ${violation_text}")
	endif()
endfunction()
