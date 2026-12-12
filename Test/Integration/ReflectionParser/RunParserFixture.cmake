# 리플렉션 파서 사례 하나를 돈다 — 파서 실행 파일을 사례 헤더 하나로 실제 인자 그대로 돌리고, 헤더 안의 기대 줄과 대조한다.
# 왜 이 모양인가: 파서는 Engine 을 링크하지 못해(Engine 이 파서 산출물에 기댄다) `App --test` 틀에 들어가지 못하고, 핵심 규칙이 libclang AST 를 지난다. 로직을 라이브러리로 떼어 테스트 실행 파일을
# 따로 짓는 것보다 입력 헤더 → 출력 대조가 작고 실제 길을 그대로 지난다. 언리얼 UHT 의 테스트 하니스(`.uhttest` 입력 + 기대 출력)와 같은 자리다(기억에 의존).
# 기대 줄(헤더 맨 앞, `;` 는 쓰지 않는다 — CMake 목록 구분자다):
#   // EXPECT-ERROR: <글>      파서가 실패(0 이 아닌 종료)하고 출력에 이 글이 있다. 이 줄이 하나라도 있으면 실패를 기대하는 사례다.
#   // EXPECT-GEN: <글>        파서가 성공하고 <이름>.gen.cpp 에 이 글이 있다.
#   // EXPECT-NOT-GEN: <글>    <이름>.gen.cpp 에 이 글이 없다.
#   // EXPECT-META: <글>       <이름>.gen.meta.cpp(개발 전용 에디터 메타데이터 단위)에 이 글이 있다.
#   // EXPECT-NOT-ASSET-FIELD: <이름>  AssetReferenceFields.list 에 그 이름의 줄이 없다(대상 · 쓰임과 무관).
#   // EXPECT-TYPE: <FQN>      ReflectedTypes.list 에 `<FQN>\t<모듈>` 줄이 있다.
#   // EXPECT-ASSET-FIELD: <이름> <대상> <쓰임>  AssetReferenceFields.list 에 `<이름>\t<대상>\t<쓰임>` 줄이 있다(쓰임은 read · write).
#   // TARGET-DEFINE: <이름>=<값>  파서에 `-D<이름>=<값>` 을 대상 인자로 넘긴다(그 타깃의 컴파일 정의).
#   // TARGET-OPTION: <옵션>     파서에 `--target-option <옵션>` 을 넘긴다(그 타깃의 컴파일 옵션).
# 사례가 .cpp 면 산출물은 `<이름>.cpp.gen.inl` 하나라 EXPECT-GEN · EXPECT-NOT-GEN · EXPECT-META 가 모두 그 파일을 본다.
# 입력: TARGET_ARGS · PARSER · FIXTURE · WORK_DIR · SOURCE_ROOT · GENERATED_DIR · BUILTINS · TEMPLATES · CONFIG · TYPES_LIST_NAME · ASSET_FIELDS_LIST_NAME · GEN_CPP_SUFFIX · GEN_META_CPP_SUFFIX · GEN_INLINE_SUFFIX
foreach(required TARGET_ARGS PARSER FIXTURE WORK_DIR SOURCE_ROOT GENERATED_DIR BUILTINS TEMPLATES CONFIG TYPES_LIST_NAME ASSET_FIELDS_LIST_NAME GEN_CPP_SUFFIX GEN_META_CPP_SUFFIX GEN_INLINE_SUFFIX)
	if(NOT DEFINED ${required})
		message(FATAL_ERROR "RunParserFixture: ${required} is not given")
	endif()
endforeach()

set(module "ParserFixture")
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(list_expect_error "")
set(list_expect_gen "")
set(list_expect_not_gen "")
set(list_expect_meta "")
set(list_expect_type "")
set(list_expect_asset_field "")
set(list_expect_not_asset_field "")
file(STRINGS "${FIXTURE}" list_expect_line REGEX "^// EXPECT-")
foreach(line IN LISTS list_expect_line)
	string(REGEX MATCH "^// EXPECT-([A-Z-]+): (.*)$" matched "${line}")
	if(NOT matched)
		message(FATAL_ERROR "${FIXTURE}: malformed expectation line: ${line}")
	endif()
	if(CMAKE_MATCH_1 STREQUAL "ERROR")
		list(APPEND list_expect_error "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "GEN")
		list(APPEND list_expect_gen "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-GEN")
		list(APPEND list_expect_not_gen "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "META")
		list(APPEND list_expect_meta "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "TYPE")
		list(APPEND list_expect_type "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "ASSET-FIELD")
		list(APPEND list_expect_asset_field "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-ASSET-FIELD")
		list(APPEND list_expect_not_asset_field "${CMAKE_MATCH_2}")
	else()
		message(FATAL_ERROR "${FIXTURE}: unknown expectation: ${line}")
	endif()
endforeach()
get_filename_component(fixture_dir "${FIXTURE}" DIRECTORY)
set(batch_header "${fixture_dir}/Batch/Companion.h")
file(STRINGS "${FIXTURE}" list_batch_line REGEX "^// BATCH-WITH: ")
foreach(line IN LISTS list_batch_line)
	string(REGEX MATCH "^// BATCH-WITH: (.+)$" matched "${line}")
	set(batch_header "${fixture_dir}/${CMAKE_MATCH_1}")
endforeach()
if(NOT EXISTS "${batch_header}")
	message(FATAL_ERROR "${FIXTURE}: batch header '${batch_header}' does not exist")
endif()
if(NOT list_expect_error AND NOT list_expect_gen AND NOT list_expect_type)
	message(FATAL_ERROR "${FIXTURE}: no expectation - a fixture must say what it checks")
endif()

# 빌드와 같은 대상 인자 — Test/Integration/CMakeLists.txt 가 '|' 로 이어 넘긴다(sw_collect_reflection_target_args).
string(REPLACE "|" ";" list_target_arg_value "${TARGET_ARGS}")
set(list_target_arg "")
foreach(target_arg IN LISTS list_target_arg_value)
	list(APPEND list_target_arg --target-arg "${target_arg}")
endforeach()
# 사례의 대상 정의(`// TARGET-DEFINE: <이름>=<값>`). 빌드가 그 타깃의 COMPILE_DEFINITIONS 를 넘기는 자리(ReflectionParser.target.rsp)를 흉내 낸다.
file(STRINGS "${FIXTURE}" list_define_line REGEX "^// TARGET-DEFINE: ")
foreach(line IN LISTS list_define_line)
	string(REGEX MATCH "^// TARGET-DEFINE: (.+)$" matched "${line}")
	list(APPEND list_target_arg --target-arg "-D${CMAKE_MATCH_1}")
endforeach()
# 사례의 타깃 컴파일 옵션(`// TARGET-OPTION: <옵션>`) — 빌드가 COMPILE_OPTIONS 를 `--target-option` 으로 넘기는 자리다.
file(STRINGS "${FIXTURE}" list_option_line REGEX "^// TARGET-OPTION: ")
foreach(line IN LISTS list_option_line)
	string(REGEX MATCH "^// TARGET-OPTION: (.+)$" matched "${line}")
	list(APPEND list_target_arg --target-option "${CMAKE_MATCH_1}")
endforeach()

# 빌드의 인자(`sw_make_reflection_parser_args`)와 같은 모양이다. 파서 로그 파일이 소스 트리에 남지 않게 작업 폴더를 옮긴다.
# `pch.h` 진입 폴더도 빌드의 타깃처럼 넘긴다. .cpp 사례는 묶음 헤더와 함께 번역 단위가 둘이라 파서가 `pch.h` 를 PCH 로 굽는다.
execute_process(
	COMMAND "${PARSER}"
		--input "${FIXTURE}"
		--input "${batch_header}"
		--output "${WORK_DIR}"
		--builtins "${BUILTINS}"
		--emit-templates "${TEMPLATES}"
		--module "${module}"
		--module-local
		--config "${CONFIG}"
		--include "${GENERATED_DIR}"
		--include "${GENERATED_DIR}/sw/pchentry/engine"
		--include "${SOURCE_ROOT}/Content/engine/shaders"
		--include "${SOURCE_ROOT}/Source"
		${list_target_arg}
	WORKING_DIRECTORY "${WORK_DIR}"
	RESULT_VARIABLE exit_code
	OUTPUT_VARIABLE output_text
	ERROR_VARIABLE output_text)

get_filename_component(fixture_name "${FIXTURE}" NAME_WE)
if(list_expect_error)
	if(exit_code EQUAL 0)
		message(FATAL_ERROR "${fixture_name}: the parser accepted a bad header\n${output_text}")
	endif()
	foreach(needle IN LISTS list_expect_error)
		string(FIND "${output_text}" "${needle}" found)
		if(found EQUAL -1)
			message(FATAL_ERROR "${fixture_name}: the parser failed without saying '${needle}'\n${output_text}")
		endif()
	endforeach()
	return()
endif()

if(NOT exit_code EQUAL 0)
	message(FATAL_ERROR "${fixture_name}: the parser exited ${exit_code}\n${output_text}")
endif()
get_filename_component(fixture_file_name "${FIXTURE}" NAME)
if(FIXTURE MATCHES "\\.cpp$")
	set(gen_file "${WORK_DIR}/${fixture_file_name}${GEN_INLINE_SUFFIX}")
	set(meta_file "${gen_file}")
else()
	set(gen_file "${WORK_DIR}/${fixture_name}${GEN_CPP_SUFFIX}")
	set(meta_file "${WORK_DIR}/${fixture_name}${GEN_META_CPP_SUFFIX}")
endif()
file(READ "${gen_file}" gen_text)
foreach(needle IN LISTS list_expect_gen)
	string(FIND "${gen_text}" "${needle}" found)
	if(found EQUAL -1)
		message(FATAL_ERROR "${fixture_name}: '${needle}' is not in the generated code\n${gen_text}")
	endif()
endforeach()
foreach(needle IN LISTS list_expect_not_gen)
	string(FIND "${gen_text}" "${needle}" found)
	if(NOT found EQUAL -1)
		message(FATAL_ERROR "${fixture_name}: '${needle}' must not be in the generated code\n${gen_text}")
	endif()
endforeach()
file(READ "${meta_file}" meta_text)
foreach(needle IN LISTS list_expect_meta)
	string(FIND "${meta_text}" "${needle}" found)
	if(found EQUAL -1)
		message(FATAL_ERROR "${fixture_name}: '${needle}' is not in the editor metadata unit\n${meta_text}")
	endif()
endforeach()
file(READ "${WORK_DIR}/${TYPES_LIST_NAME}" types_text)
foreach(type_fqn IN LISTS list_expect_type)
	string(FIND "${types_text}" "${type_fqn}\t${module}\n" found)
	if(found EQUAL -1)
		message(FATAL_ERROR "${fixture_name}: '${type_fqn}' is not in ${TYPES_LIST_NAME}\n${types_text}")
	endif()
endforeach()
file(READ "${WORK_DIR}/${ASSET_FIELDS_LIST_NAME}" asset_fields_text)
# 앞에 줄바꿈을 붙여 줄 머리부터 견준다(`_path` 가 `_dataPath` 줄의 끝에 걸리지 않게).
set(asset_fields_text "\n${asset_fields_text}")
foreach(asset_field IN LISTS list_expect_asset_field)
	string(REPLACE " " "\t" asset_field_line "${asset_field}")
	string(FIND "${asset_fields_text}" "\n${asset_field_line}\n" found)
	if(found EQUAL -1)
		message(FATAL_ERROR "${fixture_name}: '${asset_field_line}' is not in ${ASSET_FIELDS_LIST_NAME}\n${asset_fields_text}")
	endif()
endforeach()
foreach(asset_field_name IN LISTS list_expect_not_asset_field)
	string(FIND "${asset_fields_text}" "\n${asset_field_name}\t" found)
	if(NOT found EQUAL -1)
		message(FATAL_ERROR "${fixture_name}: '${asset_field_name}' must not be in ${ASSET_FIELDS_LIST_NAME}\n${asset_fields_text}")
	endif()
endforeach()
