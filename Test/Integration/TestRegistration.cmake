# ==============================================================================
# @file Test/Integration/TestRegistration.cmake
# @brief CTest 항목 등록 둘 — 아무 명령 하나(`sw_add_test`)와 App 을 무인으로 띄우는 항목(`sw_add_app_test`)
# @details 항목마다 add_test + set_tests_properties 두 줄을 손으로 쓰면 라벨 · 시한이 빠진다(`Fuzz.*.Smoke` 가 라벨 없이 `-L` 실행에서 빠졌다).
#          라벨과 시한을 필수 인자로 받아 빠지면 구성이 멈춘다. 작업 폴더 기본은 실행 파일 옆 `<빌드>/Bin` 이다.
#          라벨은 여럿일 수 있다(`LABEL nogpu unit`). 스크립트는 항목 이름 대신 라벨로 종류를 고른다(`unit` · `unit-editor` · `import` · `linux-chain`).
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Modules/Config/Log.cmake")

# sw_add_test(<이름> LABEL <라벨 …> TIMEOUT <초> COMMAND <명령 …> [WORKING_DIRECTORY <폴더>] [PROPERTIES <속성> <값> …])
function(sw_add_test TEST_NAME)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "" "TIMEOUT;WORKING_DIRECTORY" "LABEL;COMMAND;PROPERTIES")
	if(NOT ARG_LABEL OR NOT ARG_TIMEOUT OR NOT ARG_COMMAND OR ARG_UNPARSED_ARGUMENTS)
		sw_log(Test FATAL_ERROR "sw_add_test(${TEST_NAME}): LABEL · TIMEOUT · COMMAND are required (unknown arguments: ${ARG_UNPARSED_ARGUMENTS})")
	endif()
	if(NOT DEFINED ARG_WORKING_DIRECTORY)
		set(ARG_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
	endif()
	add_test(NAME ${TEST_NAME} COMMAND ${ARG_COMMAND} WORKING_DIRECTORY "${ARG_WORKING_DIRECTORY}")
	set_tests_properties(${TEST_NAME} PROPERTIES LABELS "${ARG_LABEL}" TIMEOUT ${ARG_TIMEOUT} ${ARG_PROPERTIES})
endfunction()

# sw_add_app_test(<이름> LABEL <라벨 …> TIMEOUT <초> ARGS <App 인자 …> [REPORT] [PROPERTIES <속성> <값> …])
#   App 을 무인(`-unattended`)으로 띄운다. 로그는 `Testing/Logs/<이름>.log`, REPORT 면 단위 테스트 JSON 보고를 `Testing/Reports/<이름>.json` 에 쓴다.
function(sw_add_app_test TEST_NAME)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "REPORT" "TIMEOUT" "LABEL;ARGS;PROPERTIES")
	if(ARG_UNPARSED_ARGUMENTS)
		sw_log(Test FATAL_ERROR "sw_add_app_test(${TEST_NAME}): unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
	endif()
	set(list_report_argument "")
	if(ARG_REPORT)
		set(list_report_argument "--test-report=${CMAKE_BINARY_DIR}/Testing/Reports/${TEST_NAME}.json")
	endif()
	sw_add_test(${TEST_NAME} LABEL ${ARG_LABEL} TIMEOUT "${ARG_TIMEOUT}"
		COMMAND $<TARGET_FILE:App> ${ARG_ARGS} -unattended -log-file=${CMAKE_BINARY_DIR}/Testing/Logs/${TEST_NAME}.log ${list_report_argument}
		PROPERTIES ${ARG_PROPERTIES})
endfunction()
