# ==============================================================================
# @file cmake/ScriptMode/CheckReflectionCandidates.cmake
# @brief 구성 때 반사 매크로가 없던 헤더에 반사 매크로가 생겼는지 빌드 때 확인한다(cmake -P).
# @details sw_add_reflection_step 의 자동 훑기는 구성 시점에 굳는다. 새 헤더 · 옮긴 헤더는 소스 글롭(CONFIGURE_DEPENDS)이 다시 구성하게 하지만,
#          이미 있던 헤더에 REFLECT( · ENUM( 을 더하면 구성이 다시 돌지 않아 .gen.cpp 가 없는 채로 링크에서 깨진다.
#          이 스크립트는 그런 헤더(구성 때 매크로가 없던 것)가 바뀌었을 때만 돈다 — 매크로가 생겼으면 다시 구성하라고 알리고 빌드를 세운다.
# 인자: -DCANDIDATE_LIST=<줄마다 후보 경로> -DSTAMP=<스탬프 파일> -DTARGET_NAME=<타깃> -DSW_GENERATED_CMAKE_VARS=<ConfigVars.cmake — 매크로 판정 정규식>
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/ScriptArgs.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Build/SourceLineScan.cmake")
sw_require_script_args(SCRIPT CheckReflectionCandidates NON_EMPTY CANDIDATE_LIST STAMP TARGET_NAME SW_GENERATED_CMAKE_VARS)
include("${SW_GENERATED_CMAKE_VARS}") # 매크로 판정 정규식(SW_REFLECTION_MACRO_LINE_PATTERN) — 구성 때 훑기와 같은 값

file(STRINGS "${CANDIDATE_LIST}" list_candidate_header)
set(list_existing_header "")
foreach(hdr IN LISTS list_candidate_header)
	if(EXISTS "${hdr}")
		list(APPEND list_existing_header "${hdr}")
	endif()
endforeach()
sw_filter_files_with_line(list_newly_reflected REFLECTION_MACRO_LINE_PATTERN ${list_existing_header})
if(list_newly_reflected)
	string(REPLACE ";" "\n  " newly_reflected_text "${list_newly_reflected}")
	sw_log(Reflection FATAL_ERROR
		"${TARGET_NAME}: these files gained REFLECT/ENUM after the last configure and have no generated code yet:\n  ${newly_reflected_text}\n"
		"  Re-run the configure preset (cmake --preset <name>) so the reflection step picks them up.")
endif()
file(TOUCH "${STAMP}")
