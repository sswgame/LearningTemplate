# 리플렉션 파서 사례 하나를 돈다 — 파서 실행 파일을 사례 헤더 하나로 실제 인자 그대로 돌리고, 헤더 안의 기대 줄과 대조한다.
# 왜 이 모양인가: 파서는 Engine 을 링크하지 못해(Engine 이 파서 산출물에 기댄다) `App --test` 틀에 들어가지 못하고, 핵심 규칙이 libclang AST 를 지난다. 로직을 라이브러리로 떼어 테스트 실행 파일을
# 따로 짓는 것보다 입력 헤더 → 출력 대조가 작고 실제 길을 그대로 지난다. 언리얼 UHT 의 테스트 하니스(`.uhttest` 입력 + 기대 출력)와 같은 자리다(기억에 의존).
# 기대 줄(헤더 맨 앞, `;` 는 쓰지 않는다 — CMake 목록 구분자다):
#   // EXPECT-ERROR: <글>      파서가 실패(0 이 아닌 종료)하고 출력에 이 글이 있다. 이 줄이 하나라도 있으면 실패를 기대하는 사례다.
#   // EXPECT-GEN: <글>        파서가 성공하고 <이름>.gen.cpp 에 이 글이 있다.
#   // EXPECT-NOT-GEN: <글>    <이름>.gen.cpp 에 이 글이 없다.
#   // EXPECT-SHIPPING: <글>       <이름>.gen.cpp 에서 `#if !defined( SW_SHIPPING )` 구간을 뺀 글(배포 구성이 짓는 코드)에 이 글이 있다.
#   // EXPECT-NOT-SHIPPING: <글>   그 글에 이 글이 없다. 개발 구성에는 있어야 하는 글이면 EXPECT-GEN 을 함께 적는다.
#   // EXPECT-META: <글>       <이름>.gen.meta.cpp(개발 전용 에디터 메타데이터 단위)에 이 글이 있다.
#   // EXPECT-NOT-ASSET-FIELD: <이름>  AssetReferenceFields.list 에 그 이름의 줄이 없다(대상 · 쓰임과 무관).
#   // EXPECT-TYPE: <정규 이름>      ReflectedTypes.list 에 `<정규 이름>\t<모듈>` 줄이 있다.
#   // EXPECT-NOT-TYPE: <정규 이름>  ReflectedTypes.list 에 `<정규 이름>\t<모듈>` 줄이 없다(개발 전용 형식은 배포 구성이 모르니 목록에 싣지 않는다).
#   // EXPECT-ASSET-FIELD: <이름> <대상> <쓰임>  AssetReferenceFields.list 에 `<이름>\t<대상>\t<쓰임>` 줄이 있다(쓰임은 read · write).
#   // TARGET-DEFINE: <이름>=<값>  파서에 `-D<이름>=<값>` 을 대상 인자로 넘긴다(그 타깃의 컴파일 정의).
#   // TARGET-OPTION: <옵션>     파서에 `--target-option <옵션>` 을 넘긴다(그 타깃의 컴파일 옵션).
#   // OMIT-FLAG-OPS             `--flag-ops` 를 넘기지 않는다(CMake 가 플래그 열거를 못 본 타깃).
#   // BELOW-ENGINE              `--below-engine` 을 넘긴다(Engine 아래 층 타깃).
#   // EXPECT-FLAG-OPS: <글>     ENUM(Flags) 우산(FlagOps.gen.h)에 이 글이 있다.
#   // EXPECT-NOT-FLAG-OPS: <글> ENUM(Flags) 우산에 이 글이 없다.
# 사례가 .cpp 면 산출물은 `<이름>.cpp.gen.inl` 하나라 EXPECT-GEN · EXPECT-SHIPPING(과 그 NOT) · EXPECT-META 가 모두 그 파일을 본다.
# 입력: TARGET_ARGS · PARSER · FIXTURE · WORK_DIR · SOURCE_ROOT · GENERATED_DIR · CONFIG · TYPES_LIST_NAME · ASSET_FIELDS_LIST_NAME · FLAG_OPS_NAME · GEN_CPP_SUFFIX · GEN_META_CPP_SUFFIX · GEN_INLINE_SUFFIX

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ParserCommand.cmake")
sw_require_script_args(SCRIPT RunParserFixture DEFINED TARGET_ARGS PARSER FIXTURE WORK_DIR SOURCE_ROOT GENERATED_DIR CONFIG
	TYPES_LIST_NAME ASSET_FIELDS_LIST_NAME FLAG_OPS_NAME GEN_CPP_SUFFIX GEN_META_CPP_SUFFIX GEN_INLINE_SUFFIX)

set(module "ParserFixture")
file(REMOVE_RECURSE "${WORK_DIR}")
set(intermediate_dir "${WORK_DIR}/intermediate")
file(MAKE_DIRECTORY "${WORK_DIR}" "${intermediate_dir}")

set(list_expect_error "")
set(list_expect_gen "")
set(list_expect_not_gen "")
set(list_expect_shipping "")
set(list_expect_not_shipping "")
set(list_expect_meta "")
set(list_expect_type "")
set(list_expect_not_type "")
set(list_expect_asset_field "")
set(list_expect_not_asset_field "")
set(list_expect_flag_ops "")
set(list_expect_not_flag_ops "")
# ENCODING 이 없으면 CMake 가 ASCII 밖의 글자에서 줄을 끊어 한글 기대 글의 뒤가 검사에서 빠진다.
file(STRINGS "${FIXTURE}" list_expect_line REGEX "^// EXPECT-" ENCODING UTF-8)
foreach(line IN LISTS list_expect_line)
	string(REGEX MATCH "^// EXPECT-([A-Z-]+): (.*)$" matched "${line}")
	if(NOT matched)
		sw_log(Test FATAL_ERROR "${FIXTURE}: malformed expectation line: ${line}")
	endif()
	if(CMAKE_MATCH_1 STREQUAL "ERROR")
		list(APPEND list_expect_error "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "GEN")
		list(APPEND list_expect_gen "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-GEN")
		list(APPEND list_expect_not_gen "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "SHIPPING")
		list(APPEND list_expect_shipping "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-SHIPPING")
		list(APPEND list_expect_not_shipping "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "META")
		list(APPEND list_expect_meta "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "TYPE")
		list(APPEND list_expect_type "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-TYPE")
		list(APPEND list_expect_not_type "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "ASSET-FIELD")
		list(APPEND list_expect_asset_field "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-ASSET-FIELD")
		list(APPEND list_expect_not_asset_field "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "FLAG-OPS")
		list(APPEND list_expect_flag_ops "${CMAKE_MATCH_2}")
	elseif(CMAKE_MATCH_1 STREQUAL "NOT-FLAG-OPS")
		list(APPEND list_expect_not_flag_ops "${CMAKE_MATCH_2}")
	else()
		sw_log(Test FATAL_ERROR "${FIXTURE}: unknown expectation: ${line}")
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
	sw_log(Test FATAL_ERROR "${FIXTURE}: batch header '${batch_header}' does not exist")
endif()
if(NOT list_expect_error AND NOT list_expect_gen AND NOT list_expect_type)
	sw_log(Test FATAL_ERROR "${FIXTURE}: no expectation - a fixture must say what it checks")
endif()

set(list_parser_option "")
# 사례의 대상 정의(`// TARGET-DEFINE: <이름>=<값>`). 빌드가 그 타깃의 COMPILE_DEFINITIONS 를 넘기는 자리(ReflectionParser.target.rsp)를 흉내 낸다.
file(STRINGS "${FIXTURE}" list_define_line REGEX "^// TARGET-DEFINE: ")
foreach(line IN LISTS list_define_line)
	string(REGEX MATCH "^// TARGET-DEFINE: (.+)$" matched "${line}")
	list(APPEND list_parser_option --target-arg "-D${CMAKE_MATCH_1}")
endforeach()
# 사례의 타깃 컴파일 옵션(`// TARGET-OPTION: <옵션>`) — 빌드가 COMPILE_OPTIONS 를 `--target-option` 으로 넘기는 자리다.
file(STRINGS "${FIXTURE}" list_option_line REGEX "^// TARGET-OPTION: ")
foreach(line IN LISTS list_option_line)
	string(REGEX MATCH "^// TARGET-OPTION: (.+)$" matched "${line}")
	list(APPEND list_parser_option --target-option "${CMAKE_MATCH_1}")
endforeach()

file(STRINGS "${FIXTURE}" list_omit_line REGEX "^// OMIT-FLAG-OPS")
if(NOT list_omit_line)
	list(APPEND list_parser_option --flag-ops)
endif()
file(STRINGS "${FIXTURE}" list_below_line REGEX "^// BELOW-ENGINE")
if(list_below_line)
	list(APPEND list_parser_option --below-engine)
endif()

# 묶음 헤더를 함께 넘겨 헤더 사례가 묶음 TU 의 길을 지나게 한다. PCH 는 번역 단위가 문턱 이상일 때만 구우므로 그 길은 `ToolInputs.shared-dependencies` 가 지난다.
sw_run_reflection_parser(exit_code output_text
	INPUTS "${FIXTURE}" "${batch_header}"
	OUTPUT "${WORK_DIR}"
	INTERMEDIATE "${intermediate_dir}"
	MODULE "${module}"
	CONFIG "${CONFIG}"
	OPTIONS ${list_parser_option})

get_filename_component(fixture_name "${FIXTURE}" NAME_WE)

# 기대 글(ARGN)마다 TEXT 에 `<PREFIX><글><SUFFIX>` 가 있는지(MODE PRESENT) 없는지(ABSENT) 보고, 어긋나면 WHAT 을 적고 멈춘다.
function(sw_expect_fixture_text_internal TEXT MODE WHAT PREFIX SUFFIX)
	foreach(needle IN LISTS ARGN)
		string(FIND "${TEXT}" "${PREFIX}${needle}${SUFFIX}" found)
		if(MODE STREQUAL "PRESENT" AND found EQUAL -1)
			sw_log(Test FATAL_ERROR "${fixture_name}: '${needle}' is not in ${WHAT}\n${TEXT}")
		elseif(MODE STREQUAL "ABSENT" AND NOT found EQUAL -1)
			sw_log(Test FATAL_ERROR "${fixture_name}: '${needle}' must not be in ${WHAT}\n${TEXT}")
		endif()
	endforeach()
endfunction()

# TEXT 에서 `#if !defined( SW_SHIPPING )` 구간(안에 든 `#if` 짝까지)을 뺀 글을 OUT 에 담습니다. 생성 코드에는 `#else` 가 없다.
function(sw_strip_not_shipping_internal OUT TEXT)
	set(guard "#if !defined( SW_SHIPPING )")
	set(kept "")
	string(FIND "${TEXT}" "${guard}" begin)
	while(NOT begin EQUAL -1)
		string(SUBSTRING "${TEXT}" 0 ${begin} head)
		string(APPEND kept "${head}")
		string(SUBSTRING "${TEXT}" ${begin} -1 TEXT)
		set(depth 0)
		while(TRUE)
			string(REGEX MATCH "#(if|endif)" directive "${TEXT}")
			if(NOT directive)
				sw_log(Test FATAL_ERROR "${fixture_name}: '${guard}' has no matching #endif")
			endif()
			string(FIND "${TEXT}" "${directive}" position)
			string(LENGTH "${directive}" length)
			math(EXPR position "${position} + ${length}")
			string(SUBSTRING "${TEXT}" ${position} -1 TEXT)
			if(directive STREQUAL "#if")
				math(EXPR depth "${depth} + 1")
			else()
				math(EXPR depth "${depth} - 1")
			endif()
			if(depth EQUAL 0)
				break()
			endif()
		endwhile()
		string(FIND "${TEXT}" "${guard}" begin)
	endwhile()
	set(${OUT} "${kept}${TEXT}" PARENT_SCOPE)
endfunction()

if(list_expect_error)
	if(exit_code EQUAL 0)
		sw_log(Test FATAL_ERROR "${fixture_name}: the parser accepted a bad header\n${output_text}")
	endif()
	sw_expect_fixture_text_internal("${output_text}" PRESENT "the output of the failed parser" "" "" ${list_expect_error})
	return()
endif()

if(NOT exit_code EQUAL 0)
	sw_log(Test FATAL_ERROR "${fixture_name}: the parser exited ${exit_code}\n${output_text}")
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
sw_expect_fixture_text_internal("${gen_text}" PRESENT "the generated code" "" "" ${list_expect_gen})
sw_expect_fixture_text_internal("${gen_text}" ABSENT "the generated code" "" "" ${list_expect_not_gen})
if(list_expect_shipping OR list_expect_not_shipping)
	sw_strip_not_shipping_internal(shipping_text "${gen_text}")
	sw_expect_fixture_text_internal("${shipping_text}" PRESENT "the shipping part of the generated code" "" "" ${list_expect_shipping})
	sw_expect_fixture_text_internal("${shipping_text}" ABSENT "the shipping part of the generated code" "" "" ${list_expect_not_shipping})
endif()
file(READ "${meta_file}" meta_text)
sw_expect_fixture_text_internal("${meta_text}" PRESENT "the editor metadata unit" "" "" ${list_expect_meta})
file(READ "${intermediate_dir}/${TYPES_LIST_NAME}" types_text)
sw_expect_fixture_text_internal("${types_text}" PRESENT "${TYPES_LIST_NAME}" "" "\t${module}\n" ${list_expect_type})
sw_expect_fixture_text_internal("${types_text}" ABSENT "${TYPES_LIST_NAME}" "" "\t${module}\n" ${list_expect_not_type})
file(READ "${intermediate_dir}/${ASSET_FIELDS_LIST_NAME}" asset_fields_text)
# 앞에 줄바꿈을 붙여 줄 머리부터 견준다(`_path` 가 `_dataPath` 줄의 끝에 걸리지 않게).
set(asset_fields_text "\n${asset_fields_text}")
string(REPLACE " " "\t" list_expect_asset_field "${list_expect_asset_field}")
sw_expect_fixture_text_internal("${asset_fields_text}" PRESENT "${ASSET_FIELDS_LIST_NAME}" "\n" "\n" ${list_expect_asset_field})
sw_expect_fixture_text_internal("${asset_fields_text}" ABSENT "${ASSET_FIELDS_LIST_NAME}" "\n" "\t" ${list_expect_not_asset_field})
if(list_expect_flag_ops OR list_expect_not_flag_ops)
	file(READ "${WORK_DIR}/${FLAG_OPS_NAME}" flag_ops_text)
	sw_expect_fixture_text_internal("${flag_ops_text}" PRESENT "${FLAG_OPS_NAME}" "" "" ${list_expect_flag_ops})
	sw_expect_fixture_text_internal("${flag_ops_text}" ABSENT "${FLAG_OPS_NAME}" "" "" ${list_expect_not_flag_ops})
endif()
