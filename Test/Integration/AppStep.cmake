# `cmake -P` 드라이버(`<영역>/Run*.cmake`)가 App 을 한 번 띄우는 자리 — 창 없는 실행 인자 · 로그 자리 · 종료 코드 판정을 한 곳에 둔다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Modules/Config/Log.cmake")

# sw_run_app_step(<로그 이름> [WORKING_DIRECTORY <폴더>] [SKIP_CODE <코드>] ARGS <App 인자>…)
#   부른 스크립트의 APP(실행 파일) · LOG_DIR 를 쓰고 로그는 `<LOG_DIR>/<로그 이름>.log` 다. 0 이 아닌 종료는 로그 자리를 적고 멈춘다. SKIP_CODE 로 끝나면 스크립트도 그 코드로 끝낸다(ctest 의 건너뜀).
function(sw_run_app_step LOG_NAME)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "" "WORKING_DIRECTORY;SKIP_CODE" "ARGS")
	set(list_working_directory "")
	if(ARG_WORKING_DIRECTORY)
		set(list_working_directory WORKING_DIRECTORY "${ARG_WORKING_DIRECTORY}")
	endif()
	set(log_path "${LOG_DIR}/${LOG_NAME}.log")
	execute_process(COMMAND "${APP}" ${ARG_ARGS} -unattended "-log-file=${log_path}" ${list_working_directory} RESULT_VARIABLE exit_code)
	if(exit_code EQUAL 0)
		return()
	endif()
	if(DEFINED ARG_SKIP_CODE AND exit_code EQUAL ARG_SKIP_CODE)
		sw_log(Test STATUS "${LOG_NAME} was skipped (${exit_code}) - see ${log_path}")
		cmake_language(EXIT ${ARG_SKIP_CODE})
	endif()
	sw_log(Test FATAL_ERROR "${LOG_NAME} exited ${exit_code} - see ${log_path}")
endfunction()
