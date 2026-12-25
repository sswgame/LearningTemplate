# 두 번 기동 쌍 하나를 돈다 — 빈 상태 폴더(STATE_DIR)로 첫 시나리오를 돌려 끝낼 때 상태를 쓰게 하고, 같은 폴더로 둘째 시나리오를 띄워 돌아왔는지 본다.
# 입력: APP · SCENARIO_FILES(두 시나리오의 디스크 파일을 쉼표로) · SCENARIOS(에셋 id 둘을 쉼표로, 도는 차례. 스크립트도 이 칸으로 항목의 시나리오를 읽는다 — changed_tests.read_item_scenarios)
#       · STATE_DIR · STATE_ARG(상태 자리를 가리키는 App 인자 — 편집기 `-gv_editorStateDir=…` · 게임 `-gv_userSettingsFile=…`)
#       · USER_DATA_DIR(두 단계가 함께 쓰는 사용자 데이터 뿌리 — `<Bin>/Automation/UserData/` 아래여야 한다, App 이 밖이면 거절한다 `AutomationUserDataRoot`)
#       · EDITOR(ON 이면 `-EnableEditor`) · LOG_NAME · LOG_DIR · SKIP_CODE. 앞 단계가 지면(건너뜀 포함) 뒤는 돌지 않고 그 코드로 끝낸다.

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
# 두 단계가 한 사용자 데이터 뿌리를 함께 써야 .1 의 저장이 .2 로 넘어간다.
sw_require_script_args(SCRIPT RunStateDirPair NON_EMPTY USER_DATA_DIR)
string(REPLACE "," ";" list_scenario "${SCENARIOS}")
string(REPLACE "," ";" list_scenario_file "${SCENARIO_FILES}")
list(LENGTH list_scenario scenario_count)
list(LENGTH list_scenario_file file_count)
if(NOT scenario_count EQUAL 2 OR NOT file_count EQUAL 2)
	sw_log(Test FATAL_ERROR "RunStateDirPair: SCENARIOS and SCENARIO_FILES must name two scenarios (first, second) - got '${SCENARIOS}' and '${SCENARIO_FILES}'")
endif()
file(REMOVE_RECURSE "${STATE_DIR}" "${USER_DATA_DIR}")
file(MAKE_DIRECTORY "${STATE_DIR}")
# 세이브 · 로컬 저장을 묶음 단위로 잇는다(hub velmora_carry · velmora_release) — 프로세스마다 새 뿌리(`run_p<pid>`)면 .2 가 .1 의 세이브를 못 본다. 자식 App 이 이 환경을 물려받는다.
set(ENV{SW_USER_DATA_ROOT} "${USER_DATA_DIR}")
set(list_editor_argument "")
if(EDITOR)
	set(list_editor_argument -EnableEditor)
endif()
set(stage 0)
foreach(scenario scenario_file IN ZIP_LISTS list_scenario list_scenario_file)
	math(EXPR stage "${stage} + 1")
	# 단계의 `<Launch>` 는 게임이 기동하며 읽는 값이라 명령줄로 준다(체인의 sw_read_scenario_launch_internal 와 같은 규칙).
	file(STRINGS "${scenario_file}" list_launch_line REGEX "^[ 	]*<Launch ")
	set(list_launch_argument "")
	foreach(launch_line IN LISTS list_launch_line)
		if(NOT launch_line MATCHES "variable=\"([^\"]+)\"[ 	]+value=\"([^\"]*)\"")
			sw_log(Test FATAL_ERROR "${scenario}: <Launch> must be <Launch variable=\"…\" value=\"…\"/> on one line — ${launch_line}")
		endif()
		list(APPEND list_launch_argument "-${CMAKE_MATCH_1}=${CMAKE_MATCH_2}")
	endforeach()
	execute_process(
		COMMAND "${APP}" ${list_editor_argument} "${STATE_ARG}" "-scenario=${scenario}" -unattended ${list_launch_argument}
			"-log-file=${LOG_DIR}/${LOG_NAME}.${stage}.log"
		RESULT_VARIABLE exit_code)
	if(NOT exit_code EQUAL 0)
		sw_log(Test STATUS "${scenario} exited ${exit_code} - see ${LOG_DIR}/${LOG_NAME}.${stage}.log")
		if(exit_code EQUAL SKIP_CODE)
			cmake_language(EXIT ${SKIP_CODE})
		endif()
		sw_log(Test FATAL_ERROR "${scenario} failed")
	endif()
endforeach()
