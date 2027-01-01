# ==============================================================================
# @file cmake/Modules/Environment/PythonScript.cmake
# @brief 스크립트 명령 실행(sw_run_scripts_command — 입구 `Scripts/__main__.py` 하나) — 파이썬 인터프리터는 여기 한 곳에서 찾는다
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 이 파일은 여러 곳에서 include 된다(상수 · vcpkg · 툴체인 · 에셋 타겟). 인터프리터는 한 번 찾으면 된다 — include 마다
# FindPython 을 다시 돌리면 configure 한 번에 그것만 1 초 가까이 쓴다. 가드 대신 결과 변수를 본다: `Python3_Interpreter_FOUND` 는 일반
# 변수라, 처음 찾은 스코프 밖(함수 안에서 처음 include 된 경우 등)에서는 다시 찾아야 한다.
if(NOT Python3_Interpreter_FOUND)
	find_package(Python3 QUIET COMPONENTS Interpreter)
endif()

# Git for Windows 기본 경로를 PATH 앞에(한 번 — include_guard).
include("${CMAKE_CURRENT_LIST_DIR}/HostPath.cmake")

# ------------------------------------------------------------------------------
# sw_run_scripts_command(<명령> [ARGS <인자>...]) — `py -3 -m Scripts <명령>` 과 같은 입구를 작업 폴더와 무관하게(`<python> <저장소>/Scripts <명령>`) 부른다
#   명령은 파일 줄기의 `_` 를 `-` 로 바꾼 이름이다(`run-generators`). 파이썬이 없거나 명령이 지면 구성을 세운다 — 모두 뒤 단계가 읽는 파일을 쓰는 명령이다.
# ------------------------------------------------------------------------------
function(sw_run_scripts_command COMMAND_NAME)
	cmake_parse_arguments(ARG "" "" "ARGS" ${ARGN})
	if(NOT Python3_Interpreter_FOUND)
		sw_log(Toolchain FATAL_ERROR "Python: Python3 interpreter required for ${COMMAND_NAME}")
	endif()

	# 부르는 쪽 파일이 아니라 이 함수가 있는 파일(cmake/Modules/Environment)에서 세 단계 위가 저장소 뿌리다.
	get_filename_component(root_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../.." ABSOLUTE)
	# 출력은 UTF-8 로 쓰고(파이썬 UTF-8 모드) UTF-8 로 읽는다 — Windows 의 execute_process 는 기본이 ANSI 코드 페이지(cp949)라 생성기의 한글 오류가 깨져 찍혔다.
	execute_process(
		COMMAND "${Python3_EXECUTABLE}" -X utf8 "${root_dir}/Scripts" ${COMMAND_NAME} ${ARG_ARGS}
		WORKING_DIRECTORY "${root_dir}"
		ENCODING UTF-8
		RESULT_VARIABLE result
		OUTPUT_VARIABLE output
		ERROR_VARIABLE error
		OUTPUT_STRIP_TRAILING_WHITESPACE
		ERROR_STRIP_TRAILING_WHITESPACE
	)
	if(NOT result EQUAL 0)
		# 명령의 출력은 따로 먼저 찍는다 — FATAL_ERROR 는 글을 들여 써서 `파일:줄: error:` 가 줄 처음에서 시작하지 않는다(IDE 가 그 줄로 가지 못한다).
		sw_log(Toolchain NOTICE "Python: ${COMMAND_NAME} 의 출력\n${output}\n${error}")
		sw_log(Toolchain FATAL_ERROR "Python: ${COMMAND_NAME} failed (${result})")
	endif()
endfunction()
