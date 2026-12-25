# 시나리오의 `<Launch>` 읽기 — 구성 때(CMakeLists.txt 의 혼자 도는 항목)와 실행 때(RunStateDirPair.cmake)가 함께 쓴다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")

# 시나리오 파일의 `<Launch>` 를 App 명령줄 인자(`-이름=값` 목록)로 읽는다. 게임이 기동하며 읽는 값이라 명령줄로 준다.
function(sw_read_scenario_launch OUT_VAR SCENARIO_FILE)
	file(STRINGS "${SCENARIO_FILE}" list_launch_line REGEX "^[ \t]*<Launch ")
	set(list_argument "")
	foreach(launch_line IN LISTS list_launch_line)
		if(NOT launch_line MATCHES "variable=\"([^\"]+)\"[ \t]+value=\"([^\"]*)\"")
			sw_log(Test FATAL_ERROR "${SCENARIO_FILE}: <Launch> must be <Launch variable=\"…\" value=\"…\"/> on one line — ${launch_line}")
		endif()
		list(APPEND list_argument "-${CMAKE_MATCH_1}=${CMAKE_MATCH_2}")
	endforeach()
	set(${OUT_VAR} "${list_argument}" PARENT_SCOPE)
endfunction()
