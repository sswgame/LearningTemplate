# 리플렉션 파서의 도구 입력 사례 하나를 돈다 — 산출물이 입력만으로 정해지는가(결정성)와, 도구 입력(설정)이 깨졌을 때 멈추는가.
# 내장 표(`ReflectBuiltins.xxx`)는 파서에 컴파일되어 칸 규칙을 파서 빌드의 static_assert 가 본다(`ParserSession.cpp`).
#   MODE=determinism        같은 입력으로 두 번 생성한다(둘째는 스탬프를 지워 다시 파싱하게 한다). 산출물 바이트가 같고, 내용이 같으면 다시 쓰지 않아 시각도 그대로다
#                           (`GeneratedFileUtil::writeIfChanged` — 다시 쓰면 그 파일을 include 하는 TU 가 모두 다시 컴파일된다).
#   MODE=args-changed       같은 입력 · 같은 도구로 `--module` 만 바꿔 다시 돈다. 파일 시각은 그대로라도 다시 파싱해야 한다(스탬프의 `args` 줄 — A-8).
#   MODE=broken-config      설정 파일이 JSON 이 아니다. 깨진 입력은 0 이 아닌 종료여야 한다 — 기본값으로 이어 가면 빌드가 틀린 생성 코드로 지나간다(폴백 없음).
# 입력: MODE · TARGET_ARGS · PARSER · FIXTURE · WORK_DIR · SOURCE_ROOT · GENERATED_DIR · CONFIG · GEN_CPP_SUFFIX

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT RunParserToolInputs DEFINED MODE TARGET_ARGS PARSER FIXTURE WORK_DIR SOURCE_ROOT GENERATED_DIR CONFIG GEN_CPP_SUFFIX)

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/out" "${WORK_DIR}/intermediate")
set(config "${CONFIG}")
set(module_name "ParserFixture")

# 빌드와 같은 대상 인자 — Test/Integration/CMakeLists.txt 가 '|' 로 이어 넘긴다(sw_collect_reflection_target_args).
string(REPLACE "|" ";" list_target_arg_value "${TARGET_ARGS}")
set(list_target_arg "")
foreach(target_arg IN LISTS list_target_arg_value)
	list(APPEND list_target_arg --target-arg "${target_arg}")
endforeach()

# 빌드의 인자(`sw_make_reflection_parser_args_internal`)와 같은 모양이다(RunParserFixture.cmake 와 같다).
function(sw_run_parser_internal out_exit_code out_text)
	execute_process(
		COMMAND "${PARSER}"
			--input "${FIXTURE}"
			--output "${WORK_DIR}/out"
			--intermediate "${WORK_DIR}/intermediate"
			--module "${module_name}"
			--module-local
			--config "${config}"
			--include "${GENERATED_DIR}"
			--include "${SOURCE_ROOT}/Content/engine/resource/shaders"
			--include "${SOURCE_ROOT}/Source"
			${list_target_arg}
		WORKING_DIRECTORY "${WORK_DIR}"
		RESULT_VARIABLE result_code
		OUTPUT_VARIABLE result_text
		ERROR_VARIABLE result_text)
	set(${out_exit_code} "${result_code}" PARENT_SCOPE)
	set(${out_text} "${result_text}" PARENT_SCOPE)
endfunction()

get_filename_component(fixture_name "${FIXTURE}" NAME_WE)
set(gen_cpp "${WORK_DIR}/out/${fixture_name}${GEN_CPP_SUFFIX}")
set(stamp "${WORK_DIR}/intermediate/${fixture_name}${GEN_CPP_SUFFIX}.stamp")

if(MODE STREQUAL "determinism")
	sw_run_parser_internal(exit_code output)
	if(NOT exit_code EQUAL 0)
		sw_log(Test FATAL_ERROR "first run exited ${exit_code}\n${output}")
	endif()
	file(GLOB list_generated "${WORK_DIR}/out/${fixture_name}.gen.*")
	if(NOT list_generated)
		sw_log(Test FATAL_ERROR "the first run wrote no ${fixture_name}.gen.* file")
	endif()
	set(list_hash "")
	set(list_time "")
	foreach(generated IN LISTS list_generated)
		file(SHA256 "${generated}" first_hash)
		file(TIMESTAMP "${generated}" first_time "%Y%m%d%H%M%S%f" UTC)
		list(APPEND list_hash "${first_hash}")
		list(APPEND list_time "${first_time}")
	endforeach()
	# 시각은 마이크로초(%f)까지 읽어, 다시 썼다면 기다리지 않아도 시각이 달라진다. 스탬프를 지워 증분 판정이 건너뛰지 못하게 한다.
	file(READ "${stamp}" first_stamp)
	file(REMOVE "${stamp}")
	sw_run_parser_internal(exit_code output)
	if(NOT exit_code EQUAL 0)
		sw_log(Test FATAL_ERROR "second run exited ${exit_code}\n${output}")
	endif()
	if(NOT EXISTS "${stamp}")
		sw_log(Test FATAL_ERROR "the second run did not parse again (no new stamp) - the check would prove nothing")
	endif()
	foreach(generated hash time IN ZIP_LISTS list_generated list_hash list_time)
		file(SHA256 "${generated}" hash_again)
		file(TIMESTAMP "${generated}" time_again "%Y%m%d%H%M%S%f" UTC)
		if(NOT hash_again STREQUAL hash)
			sw_log(Test FATAL_ERROR "${generated}: the same input gave different bytes - the generator is not deterministic")
		endif()
		if(NOT time_again STREQUAL time)
			sw_log(Test FATAL_ERROR "${generated}: same bytes were written again (time ${time} -> ${time_again}) - every includer recompiles")
		endif()
	endforeach()
	# 의존 줄(`dep <시각> <경로>`)은 경로마다 한 번이고, 아무것도 바뀌지 않았으면 순서 · 시각까지 같다(의존 중복 제거 · 쓰기 시각 캐시).
	file(READ "${stamp}" second_stamp)
	if(NOT second_stamp STREQUAL first_stamp)
		sw_log(Test FATAL_ERROR "the stamp changed between two runs over the same files\n--- first\n${first_stamp}\n--- second\n${second_stamp}")
	endif()
	string(REGEX MATCHALL "(^|\n)dep [0-9]+ [^\n]+" list_dep_line "${second_stamp}")
	if(NOT list_dep_line)
		sw_log(Test FATAL_ERROR "the stamp lists no dependency - the fixture includes project headers\n${second_stamp}")
	endif()
	set(list_dep_path "")
	foreach(dep_line IN LISTS list_dep_line)
		string(REGEX REPLACE "^\n?dep [0-9]+ " "" dep_path "${dep_line}")
		if(dep_path IN_LIST list_dep_path)
			sw_log(Test FATAL_ERROR "the stamp lists '${dep_path}' twice")
		endif()
		list(APPEND list_dep_path "${dep_path}")
	endforeach()
	return()
endif()

if(MODE STREQUAL "args-changed")
	sw_run_parser_internal(exit_code output)
	if(NOT exit_code EQUAL 0)
		sw_log(Test FATAL_ERROR "first run exited ${exit_code}\n${output}")
	endif()
	if(NOT EXISTS "${stamp}")
		sw_log(Test FATAL_ERROR "the first run wrote no stamp")
	endif()
	file(READ "${stamp}" first_stamp)
	set(module_name "ParserFixtureRenamed")
	sw_run_parser_internal(exit_code output)
	if(NOT exit_code EQUAL 0)
		sw_log(Test FATAL_ERROR "second run exited ${exit_code}\n${output}")
	endif()
	file(READ "${stamp}" second_stamp)
	if(second_stamp STREQUAL first_stamp)
		sw_log(Test FATAL_ERROR "--module changed but the parser kept the old output (the stamp did not record the command line)")
	endif()
	return()
endif()

if(MODE STREQUAL "broken-config")
	set(config "${WORK_DIR}/broken.json")
	file(WRITE "${config}" "{ \"tuning\": ")
else()
	sw_log(Test FATAL_ERROR "RunParserToolInputs: unknown MODE '${MODE}'")
endif()
sw_run_parser_internal(exit_code output)
if(exit_code EQUAL 0)
	sw_log(Test FATAL_ERROR "${MODE}: the parser accepted a broken tool input\n${output}")
endif()
if(DEFINED expected_text)
	string(FIND "${output}" "${expected_text}" expected_found)
	if(expected_found EQUAL -1)
		sw_log(Test FATAL_ERROR "${MODE}: the parser failed without saying '${expected_text}'\n${output}")
	endif()
endif()
