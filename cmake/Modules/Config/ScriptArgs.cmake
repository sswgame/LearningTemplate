# ==============================================================================
# @file cmake/Modules/Config/ScriptArgs.cmake
# @brief `cmake -P` 스크립트의 `-D` 인자 검사 하나 — 빠진 인자는 스크립트 이름과 인자 이름을 적고 멈춘다
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

# sw_require_script_args(SCRIPT <스크립트 이름> [DEFINED <변수>…] [NON_EMPTY <변수>…])
#   DEFINED 는 정의만 되면 된다(빈 글도 뜻이 있는 인자), NON_EMPTY 는 빈 글이면 멈춘다. 함수는 부른 쪽 변수를 읽는다.
function(sw_require_script_args)
	cmake_parse_arguments(ARG "" "SCRIPT" "DEFINED;NON_EMPTY" ${ARGN})
	foreach(name IN LISTS ARG_DEFINED)
		if(NOT DEFINED ${name})
			sw_log(Config FATAL_ERROR "${ARG_SCRIPT}: ${name} is not given (-D${name}=…)")
		endif()
	endforeach()
	foreach(name IN LISTS ARG_NON_EMPTY)
		if("${${name}}" STREQUAL "")
			sw_log(Config FATAL_ERROR "${ARG_SCRIPT}: ${name} is required (-D${name}=…)")
		endif()
	endforeach()
endfunction()
