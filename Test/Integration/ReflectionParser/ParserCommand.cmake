# 파서 사례 드라이버(RunParserFixture · RunParserToolInputs)가 함께 쓰는 파서 실행 — 빌드의 인자(`sw_make_reflection_parser_args_internal`)와 같은 모양을 한 곳에 둔다.
include_guard(GLOBAL)

# sw_run_reflection_parser(<종료 코드 변수> <출력 변수> INPUTS <파일>… OUTPUT <폴더> INTERMEDIATE <폴더> MODULE <이름> CONFIG <설정 파일> [OPTIONS <파서 옵션>…])
#   부른 스크립트의 PARSER · WORK_DIR · SOURCE_ROOT · GENERATED_DIR · TARGET_ARGS 를 쓴다. 대상 인자는 Test/Integration/CMakeLists.txt 가 '|' 로 이어 넘긴다(sw_collect_reflection_target_args).
#   작업 폴더는 WORK_DIR 다(파서 로그 파일이 소스 트리에 남지 않는다). `pch.h` 진입 폴더도 빌드의 타깃처럼 넘긴다 — .cpp 입력이 문턱(`tuning.min_translation_units_for_pch`) 이상이면 파서가 `pch.h` 를 PCH 로 굽는다.
function(sw_run_reflection_parser OUT_EXIT_CODE OUT_TEXT)
	cmake_parse_arguments(PARSE_ARGV 2 ARG "" "OUTPUT;INTERMEDIATE;MODULE;CONFIG" "INPUTS;OPTIONS")
	set(list_input_argument "")
	foreach(input IN LISTS ARG_INPUTS)
		list(APPEND list_input_argument --input "${input}")
	endforeach()
	string(REPLACE "|" ";" list_target_value "${TARGET_ARGS}")
	set(list_target_argument "")
	foreach(target_value IN LISTS list_target_value)
		list(APPEND list_target_argument --target-arg "${target_value}")
	endforeach()
	execute_process(
		COMMAND "${PARSER}"
			${list_input_argument}
			--output "${ARG_OUTPUT}"
			--intermediate "${ARG_INTERMEDIATE}"
			--module "${ARG_MODULE}"
			--module-local
			--config "${ARG_CONFIG}"
			--include "${GENERATED_DIR}"
			--include "${GENERATED_DIR}/sw/pchentry/engine"
			--include "${SOURCE_ROOT}/Content/engine/resource/shaders"
			--include "${SOURCE_ROOT}/Source"
			${list_target_argument}
			${ARG_OPTIONS}
		WORKING_DIRECTORY "${WORK_DIR}"
		RESULT_VARIABLE exit_code
		OUTPUT_VARIABLE output_text
		ERROR_VARIABLE output_text
		ENCODING UTF-8) # 파서 로그는 UTF-8 이다. 없으면 Windows 가 콘솔 코드 페이지로 풀어 한글 오류 글이 깨진다
	set(${OUT_EXIT_CODE} "${exit_code}" PARENT_SCOPE)
	set(${OUT_TEXT} "${output_text}" PARENT_SCOPE)
endfunction()
