# ==============================================================================
# @file cmake/Modules/Build/SourceFolderTable.cmake
# @brief 뿌리 · 폴더 이름(`SW_*_FOLDER_NAME`)과, 자리 표(JSON 칸: `Source/` 폴더 → 까닭)를 폴더 경로 정규식으로 읽기 — 소스 목록 · 짓지 않는 소스 표 · 배포 링크 검사가 함께 쓴다
# @details `cmake -P` 로도 부를 수 있게 함수만 둔다(Scripts/Test/environment_setup/test_cmake_build_rules.py). 표를 configure 의존에 올리는 일은
#          부르는 쪽이 한다(스크립트 모드에는 디렉터리 속성이 없다).
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../Config/JsonValue.cmake")

# 소스 · 테스트 뿌리와 `Dev` · `Editor` 폴더 이름(`DevFolders.json` 의 `_folderNames` — 파이썬 `common.project_paths` · C++ 생성 헤더가 읽는 같은 칸).
# include 때 읽는다. 처음 include 하는 곳(루트 CMakeLists 의 SourceTree.cmake · `cmake -P` 의 스크립트 최상위) 아래 모든 폴더가 본다.
foreach(name_pair IN ITEMS SOURCE=_source TEST=_test UNIT_TEST=_unitTest TEST_FRAMEWORK=_testFramework DEV=_dev EDITOR=_editor)
	string(REPLACE "=" ";" name_pair "${name_pair}")
	list(GET name_pair 0 folder_role)
	list(GET name_pair 1 folder_key)
	sw_require_json_value(SW_${folder_role}_FOLDER_NAME "${CMAKE_CURRENT_LIST_DIR}/../../../Config/Build/DevFolders.json" _folderNames ${folder_key})
endforeach()
unset(name_pair)
unset(folder_role)
unset(folder_key)

# ------------------------------------------------------------------------------
# sw_read_source_folder_table — TABLE 의 KEY 칸을 읽어 이름이 FOLDER_NAME 인 폴더의 경로 정규식을 OUT_VAR 에 돌려준다.
#   값이 `<FOLDER_NAME>/` 로 끝나면 그 폴더 하나, 아니면 그 아래 어느 `<FOLDER_NAME>/` 든이다. FOLDER_NAME 이 빈 글이면 그 폴더 통째다.
#   정규식은 ANCHOR(`/` 면 저장소 기준 경로 앞에 `/` 를 붙인 모양, `^` 면 저장소 기준 경로 자체) 뒤에 값이 붙은 꼴이다.
#   칸이 없거나 비었거나 값의 꼴이 틀리면 멈춘다. 표가 실제 폴더와 맞는지(표 밖 `<FOLDER_NAME>/` · 가리키는 폴더가 없는 줄)는 린트 `folder-layout` 이 본다.
#   폴더 이름만 보고 빼면 옮기거나 이름을 바꿀 때 다른 구성이 조용히 짓는다(언리얼 UBT 가 모듈 규칙 `Type` 으로 가르는 자리를 표로 둔다).
# ------------------------------------------------------------------------------
function(sw_read_source_folder_table TABLE KEY FOLDER_NAME ANCHOR OUT_VAR)
	sw_require_json_value(entry_count "${TABLE}" LENGTH ${KEY})
	# 빈 표는 멈춘다(빈 목록이면 빼거나 잡는 것이 조용히 없어진다). 표를 다 비웠으면 그 표를 읽는 줄도 함께 지운다.
	if(entry_count EQUAL 0)
		sw_log(Build FATAL_ERROR "${TABLE}: ${KEY} 가 비었다 — 자리가 없으면 이 표를 읽는 sw_read_source_folder_table 줄도 지운다")
	endif()
	set(list_pattern "")
	math(EXPR entry_last "${entry_count} - 1")
	foreach(entry_index RANGE ${entry_last})
		sw_require_json_value(folder_prefix "${TABLE}" MEMBER ${KEY} ${entry_index})
		if(NOT folder_prefix MATCHES "^${SW_SOURCE_FOLDER_NAME}/[A-Za-z0-9_/]+/$")
			sw_log(Build FATAL_ERROR "${TABLE}: ${KEY} 의 '${folder_prefix}' 는 `${SW_SOURCE_FOLDER_NAME}/` 폴더(끝에 /)가 아니다")
		endif()
		if(FOLDER_NAME STREQUAL "" OR folder_prefix MATCHES "/${FOLDER_NAME}/$")
			list(APPEND list_pattern "${ANCHOR}${folder_prefix}")
		else()
			list(APPEND list_pattern "${ANCHOR}${folder_prefix}(.*/)?${FOLDER_NAME}/")
		endif()
	endforeach()
	set(${OUT_VAR} ${list_pattern} PARENT_SCOPE)
endfunction()
