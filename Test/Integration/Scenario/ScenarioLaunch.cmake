# 시나리오의 `<Launch>` 읽기 — 구성 때(CMakeLists.txt 의 혼자 도는 항목)와 실행 때(RunStateDirPair.cmake)가 함께 쓴다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")

# 부하 시나리오 글의 `{scale}` · `{scale*K}`(K 는 양의 정수)를 규모 SCALE 로 바꾼다. 모양은 App 의 읽기(`AutomationScenario.cpp` 의 `expandScale`)와 같다.
# 틀린 모양(`{scale+1}` · `{scale*0}` · 닫히지 않음)이 남으면 구성을 세운다 — 안 바뀐 글이 명령줄로 가면 규모와 상관없는 부하를 잰다.
function(sw_expand_scenario_scale_internal OUT_VAR TEXT SCALE)
	string(REPLACE "{scale}" "${SCALE}" text "${TEXT}")
	while(text MATCHES "{scale\\*([1-9][0-9]*)}")
		math(EXPR scaled "${SCALE} * ${CMAKE_MATCH_1}")
		string(REPLACE "${CMAKE_MATCH_0}" "${scaled}" text "${text}")
	endwhile()
	if(text MATCHES "{scale")
		sw_log(Test FATAL_ERROR "write the scale as {scale} or {scale*K} with a positive whole number K — ${TEXT}")
	endif()
	set(${OUT_VAR} "${text}" PARENT_SCOPE)
endfunction()

# 시나리오 파일의 `<Launch>` 를 App 명령줄 인자(`-이름=값` 목록)로 읽는다. 게임이 기동하며 읽는 값이라 명령줄로 준다.
# 셋째 인자(규모)를 주면 값 안의 `{scale}` · `{scale*K}` 를 그 규모로 바꾼다(부하 시나리오). 안 주면 글 그대로다(자리 표시가 남으면 App 이 읽기 오류로 진다).
function(sw_read_scenario_launch OUT_VAR SCENARIO_FILE)
	file(STRINGS "${SCENARIO_FILE}" list_launch_line REGEX "^[ \t]*<Launch ")
	set(list_argument "")
	foreach(launch_line IN LISTS list_launch_line)
		if(NOT launch_line MATCHES "variable=\"([^\"]+)\"[ \t]+value=\"([^\"]*)\"")
			sw_log(Test FATAL_ERROR "${SCENARIO_FILE}: <Launch> must be <Launch variable=\"…\" value=\"…\"/> on one line — ${launch_line}")
		endif()
		set(launch_name "${CMAKE_MATCH_1}")
		set(launch_value "${CMAKE_MATCH_2}")
		if(ARGC GREATER 2)
			sw_expand_scenario_scale_internal(launch_value "${launch_value}" "${ARGV2}")
		endif()
		list(APPEND list_argument "-${launch_name}=${launch_value}")
	endforeach()
	set(${OUT_VAR} "${list_argument}" PARENT_SCOPE)
endfunction()
