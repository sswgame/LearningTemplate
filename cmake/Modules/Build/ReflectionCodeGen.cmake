# ==============================================================================
# @file cmake/Modules/Build/ReflectionCodeGen.cmake
# @brief ReflectionParser로 .gen.cpp를 생성하는 CMake 코드젠 파이프라인
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Config/BuildFolders.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/SourceLineScan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/UnityBuild.cmake") # 생성 TU 를 유니티 묶음에서 뺀다(sw_exclude_sources_from_unity)
include("${CMAKE_CURRENT_LIST_DIR}/../Config/CMakeUtility.cmake") # sw_write_lines_if_changed

# 리플렉션 입력은 확장자(`SW_REFLECTION_INPUT_EXTENSIONS`)가 맞고 줄 머리 매크로(`sw_filter_files_with_line( … REFLECTION_MACRO_LINE_PATTERN … )`)가 있는 파일이다.
# 두 값은 `Scripts/common/project_constants.py` 한 곳에 있고 파이썬 도구(`common.cpp_text.is_reflection_input`)와 빌드 때 후보 검사(cmake/ScriptMode/CheckReflectionCandidates.cmake)도 같은 값을 쓴다.
if(NOT DEFINED SW_REFLECTION_MACRO_LINE_PATTERN OR NOT DEFINED SW_REFLECTION_INPUT_EXTENSIONS)
	sw_log(Reflection FATAL_ERROR "ReflectionCodeGen.cmake: 프로젝트 상수(ConfigVars.cmake)를 먼저 include 한다 — 저장소 구성은 LoadConfigConstants.cmake, 따로 서는 작은 프로젝트는 SW_GENERATED_CMAKE_VARS")
endif()

# 리플렉션 입력의 확장자에 맞는 경로 정규식(`\.(h|hpp|cpp)$`)을 OUT_VAR 에 담는다 — 소스 목록에서 입력 후보를 고를 때 쓴다.
function(sw_get_reflection_input_regex OUT_VAR)
	set(list_alternative "")
	foreach(extension IN LISTS SW_REFLECTION_INPUT_EXTENSIONS)
		string(SUBSTRING "${extension}" 1 -1 extension_name)
		list(APPEND list_alternative "${extension_name}")
	endforeach()
	list(JOIN list_alternative "|" alternative_text)
	set(${OUT_VAR} "\\.(${alternative_text})$" PARENT_SCOPE)
endfunction()

# DIRECTORY 아래(재귀) 리플렉션 입력 확장자의 glob 패턴들을 OUT_VAR 에 담는다(`sw_glob_source_tree` 에 넘긴다).
function(sw_get_reflection_input_globs OUT_VAR DIRECTORY)
	set(list_glob "")
	foreach(extension IN LISTS SW_REFLECTION_INPUT_EXTENSIONS)
		list(APPEND list_glob "${DIRECTORY}/*${extension}")
	endforeach()
	set(${OUT_VAR} ${list_glob} PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# 0) 파서 타깃이 없으면 구성을 세운다. 리플렉션 없이 지은 엔진은 타입 등록이 비어 로드에서야 깨지므로 건너뛰는 길을 두지 않는다.
# ------------------------------------------------------------------------------
function(sw_require_reflection_parser_internal TARGET_NAME)
	if(NOT TARGET ReflectionParser)
		sw_log(Reflection FATAL_ERROR
			"ReflectionParser target missing (${TARGET_NAME}).\n"
			"  Install LLVM/libclang (build/Environment/ToolchainConfig.json llvm_path).")
	endif()
endfunction()

# 폴더 SOURCE_DIR 를 훑어 반사 매크로가 있는 헤더 · .cpp(OUT_HEADERS)와 없는 것(OUT_OTHERS)으로 가른다.
# .cpp 도 입력이다. 다른 파일이 쓰지 않는 형식은 헤더 없이 .cpp 하나에 두고, 그 .cpp 가 끝에서 자기 산출물(`<이름>.cpp.gen.inl`)을 include 한다
# (언리얼 UHT 는 헤더만 읽어 이런 형식도 헤더에 남는다). 아래 제외 규칙은 헤더와 .cpp 에 똑같이 걸린다.
# ARGN 은 함께 훑을 다른 소스 폴더다(`SCAN_DIRS`). 그 폴더의 .cpp 는 다른 타깃이 지으므로, 반사 매크로가 있는 것은 그 타깃의 단계가 맡고 여기서는 뺀다
# (남은 것은 후보 검사가 지켜본다 — 매크로가 생기면 다시 구성하라고 멈춘다).
function(sw_scan_reflection_inputs_internal OUT_HEADERS OUT_OTHERS TARGET_NAME SOURCE_DIR EXCLUDE_REGEX)
	sw_log(Reflection VERBOSE "No HEADERS specified for target: ${TARGET_NAME}, auto-scanning for REFLECT macros...")
	sw_get_reflection_input_globs(list_input_glob "${SOURCE_DIR}")
	sw_glob_source_tree(list_candidate_header RECURSE ${list_input_glob})
	foreach(scan_dir IN LISTS ARGN)
		sw_get_reflection_input_globs(list_scan_glob "${scan_dir}")
		sw_glob_source_tree(list_scan_input RECURSE ${list_scan_glob})
		set(list_scan_source ${list_scan_input})
		list(FILTER list_scan_source INCLUDE REGEX "\\.cpp$")
		sw_filter_files_with_line(list_reflected_source REFLECTION_MACRO_LINE_PATTERN ${list_scan_source})
		if(list_reflected_source)
			list(REMOVE_ITEM list_scan_input ${list_reflected_source})
		endif()
		list(APPEND list_candidate_header ${list_scan_input})
	endforeach()
	# 하위 폴더의 다른 모듈(키트 · 게임의 Editor/ 확장)은 그 모듈이 따로 훑는다.
	if(EXCLUDE_REGEX)
		list(FILTER list_candidate_header EXCLUDE REGEX "${EXCLUDE_REGEX}")
	endif()
	# 이 구성이 짓지 않는 소스(배포의 `Dev/`, 반대쪽 대상 전용, 다른 플랫폼 폴더)의 반사 타입은 코드젠하지 않는다
	# (빼지 않으면 테스트 타입이 배포 이미지의 타입 목록에 오른다). 타깃 소스를 거르는 것과 같은 표(`SW_EXCLUDED_SOURCE_PATTERNS`)다.
	foreach(excluded_pattern IN LISTS SW_EXCLUDED_SOURCE_PATTERNS)
		list(FILTER list_candidate_header EXCLUDE REGEX "${excluded_pattern}")
	endforeach()

	# 타깃마다 따로 뺀 소스(`sw_remove_excluded_sources` · `sw_declare_excluded_sources` — 헤더도 적힌다)도 코드젠하지 않는다.
	# 훑기는 타깃 소스 목록과 따로 glob 하므로 그 자리의 정규식을 여기에 다시 적지 않고 적어 둔 목록을 읽는다.
	get_property(list_excluded GLOBAL PROPERTY SW_EXCLUDED_SOURCES)
	if(list_excluded)
		list(REMOVE_ITEM list_candidate_header ${list_excluded})
	endif()

	sw_filter_files_with_line(list_header REFLECTION_MACRO_LINE_PATTERN ${list_candidate_header})
	set(list_other ${list_candidate_header})
	if(list_header)
		list(REMOVE_ITEM list_other ${list_header})
	endif()
	set(${OUT_HEADERS} ${list_header} PARENT_SCOPE)
	set(${OUT_OTHERS} ${list_other} PARENT_SCOPE)
endfunction()

# 대상의 폴더 둘. 생성 C++(.cpp · .inl · .h)는 `Intermediate/Generated/Reflection/<묶음>/<타깃>`, 빌드 도구만 읽는 것(목록 · 스탬프 · 응답 파일 · depfile)은
# `Intermediate/Reflection/<묶음>/<타깃>` 이다(언리얼 `Intermediate/Build` 와 `Inc` 의 나눔). 묶음은 모듈 종류 TYPE(매니페스트 `_type` 의 소문자)가 정한다 — 타깃 이름으로 추측하지 않는다.
# 묶음을 더할 때 고치는 곳은 아래 표 한 줄이다. 줄이 없는 종류(gameframework · editor · devfeature)와 종류 없는 타깃(Engine 계열 · 실행 파일, TYPE 가 빈 글)은 Engine 이다.
function(sw_get_reflection_dirs_internal OUT_GENERATED OUT_INTERMEDIATE TARGET_NAME TYPE)
	set(group_of_game Game)
	set(group_of_kit Kits)
	set(group_of_editorextension EditorPlugin)
	set(group Engine)
	if(DEFINED group_of_${TYPE})
		set(group ${group_of_${TYPE}})
	endif()
	set(${OUT_GENERATED} "${SW_GENERATED_DIR}/Reflection/${group}/${TARGET_NAME}" PARENT_SCOPE)
	set(${OUT_INTERMEDIATE} "${SW_INTERMEDIATE_DIR}/Reflection/${group}/${TARGET_NAME}" PARENT_SCOPE)
endfunction()

# 교차 컴파일러의 `#include <...>` 검색 목록을 `-E -v` 로 읽어 내장 헤더(lib/clang/<판>) 앞 · 뒤로 나눈다. 컴파일러 · 판 · 대상 · sysroot 가 같으면 한 번(캐시 변수).
# 열쇠 없이 한 번만 물으면 NDK · emsdk 를 올려도 옛 판의 헤더 폴더를 파서에 넘겼다.
function(sw_query_compiler_system_includes_internal OUT_BEFORE OUT_AFTER)
	set(probe_key "${CMAKE_CXX_COMPILER}|${CMAKE_CXX_COMPILER_VERSION}|${CMAKE_CXX_COMPILER_TARGET}|${CMAKE_SYSROOT}")
	if(NOT DEFINED SW_CROSS_SYSTEM_INCLUDES_BEFORE OR NOT "${SW_CROSS_SYSTEM_INCLUDES_KEY}" STREQUAL "${probe_key}")
		set(list_query_arg -E -v -x c++)
		if(CMAKE_CXX_COMPILER_TARGET)
			list(APPEND list_query_arg "--target=${CMAKE_CXX_COMPILER_TARGET}")
		endif()
		if(CMAKE_SYSROOT)
			list(APPEND list_query_arg "--sysroot=${CMAKE_SYSROOT}")
		endif()
		file(WRITE "${CMAKE_BINARY_DIR}/CMakeFiles/swIncludeProbe.cpp" "")
		execute_process(
			COMMAND "${CMAKE_CXX_COMPILER}" ${list_query_arg} "${CMAKE_BINARY_DIR}/CMakeFiles/swIncludeProbe.cpp"
			OUTPUT_QUIET ERROR_VARIABLE probe_output RESULT_VARIABLE probe_result)
		if(NOT probe_result EQUAL 0)
			sw_log(Reflection FATAL_ERROR "'${CMAKE_CXX_COMPILER} -E -v' failed (${probe_result}) - the parser cannot learn the target's include order:\n${probe_output}")
		endif()
		string(REPLACE "\\" "/" probe_output "${probe_output}")
		string(REGEX MATCH "#include <\\.\\.\\.> search starts here:\n(.*)\nEnd of search list" _ "${probe_output}")
		if(NOT CMAKE_MATCH_1)
			sw_log(Reflection FATAL_ERROR "no include search list in '${CMAKE_CXX_COMPILER} -E -v' output:\n${probe_output}")
		endif()
		string(REPLACE "\n" ";" list_line "${CMAKE_MATCH_1}")
		set(list_before "")
		set(list_after "")
		set(after_builtin FALSE)
		foreach(line IN LISTS list_line)
			string(STRIP "${line}" dir)
			if(dir STREQUAL "")
				continue()
			endif()
			if(dir MATCHES "/lib/clang/[0-9]")
				set(after_builtin TRUE)
			elseif(after_builtin)
				list(APPEND list_after "${dir}")
			else()
				list(APPEND list_before "${dir}")
			endif()
		endforeach()
		set(SW_CROSS_SYSTEM_INCLUDES_BEFORE "${list_before}" CACHE INTERNAL "cross compiler system includes before the builtin headers")
		set(SW_CROSS_SYSTEM_INCLUDES_AFTER "${list_after}" CACHE INTERNAL "cross compiler system includes after the builtin headers")
		set(SW_CROSS_SYSTEM_INCLUDES_KEY "${probe_key}" CACHE INTERNAL "compiler, version, target and sysroot the two lists above came from")
	endif()
	set(${OUT_BEFORE} "${SW_CROSS_SYSTEM_INCLUDES_BEFORE}" PARENT_SCOPE)
	set(${OUT_AFTER} "${SW_CROSS_SYSTEM_INCLUDES_AFTER}" PARENT_SCOPE)
endfunction()

# 파서에 넘길 빌드 대상 인자(`--target-arg`) — 타깃 매크로(플랫폼 · 아키텍처 · 클라이언트/서버 코드)와, 교차 빌드면 트리플 · sysroot · 시스템 헤더.
# 파서는 호스트에서 지어 대상(웹 · Android)을 읽으므로 자기 매크로로 추측하지 않는다(언리얼 UHT 도 대상 정의를 받는다). 값은 컴파일러가 받는 것과 같은 출처다.
function(sw_collect_reflection_target_args OUT_VAR)
	set(list_arg "")
	foreach(flag_lib IN ITEMS sw_global_options ${SW_FLAG_LIBRARIES})
		get_target_property(list_def ${flag_lib} INTERFACE_COMPILE_DEFINITIONS)
		if(NOT list_def)
			continue()
		endif()
		foreach(def IN LISTS list_def)
			if(def MATCHES "^SW_(PLATFORM_[A-Z]+|X64|ARM64|WASM32|WITH_[A-Z]+_CODE)$")
				list(APPEND list_arg "-D${def}")
			endif()
		endforeach()
	endforeach()
	list(REMOVE_DUPLICATES list_arg)
	# MSVC 꼴 컴파일러(cl · clang-cl)는 드라이버가 MS 호환을 켠다. 타깃 옵션에 나오지 않으므로 그 판(major.minor)으로 libclang 에 같은 호환을 켠다.
	if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
		if(CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
			set(msvc_version "${CMAKE_CXX_SIMULATE_VERSION}")
		else()
			set(msvc_version "${CMAKE_CXX_COMPILER_VERSION}")
		endif()
		if(NOT msvc_version MATCHES "^([0-9]+)\\.([0-9]+)")
			sw_log(Reflection FATAL_ERROR "cannot read the MSVC version for -fms-compatibility-version (got '${msvc_version}')")
		endif()
		list(APPEND list_arg "-fms-compatibility" "-fms-extensions" "-fms-compatibility-version=${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
	endif()
	if(CMAKE_CROSSCOMPILING)
		if(CMAKE_CXX_COMPILER_TARGET)
			list(APPEND list_arg "--target=${CMAKE_CXX_COMPILER_TARGET}")
		elseif(EMSCRIPTEN)
			list(APPEND list_arg "--target=wasm32-unknown-emscripten") # emcc 는 트리플을 CMake 에 알리지 않는다
		else()
			sw_log(Reflection FATAL_ERROR "cross build without CMAKE_CXX_COMPILER_TARGET - the parser cannot read the target's headers")
		endif()
		if(CMAKE_SYSROOT)
			list(APPEND list_arg "--sysroot=${CMAKE_SYSROOT}")
		endif()
		# 대상 컴파일러의 시스템 헤더 검색 순서를 컴파일러에게 직접 묻는다 — CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES 는 순서를 바꾸고 일부를 뺀다
		# (Emscripten 의 include/compat 이 빠지고 C 헤더가 libc++ 앞에 와서 파서가 <cstdio> 의 짝을 못 찾았다).
		# 컴파일러 내장 헤더(lib/clang/<판>)는 빼고 파서(libclang)의 것을 쓴다 — 두 판이 섞이면 내장 매크로가 어긋난다.
		# 내장 헤더 앞의 폴더는 -isystem, 뒤의 폴더는 -idirafter 로 넘겨 컴파일러와 같은 순서가 되게 한다.
		sw_query_compiler_system_includes_internal(list_before list_after)
		foreach(dir IN LISTS list_before)
			list(APPEND list_arg "-isystem${dir}")
		endforeach()
		foreach(dir IN LISTS list_after)
			list(APPEND list_arg "-idirafter${dir}")
		endforeach()
	endif()
	set(${OUT_VAR} ${list_arg} PARENT_SCOPE)
endfunction()

# 파서 명령줄 인자(입력 헤더 ARGN · 산출 폴더 둘 · 런타임 모듈 이름 · 빌드 대상)를 OUT_VAR 에. MODULE_LOCAL 이 참이면 타입이 모듈 경계를 넘지 않는 타깃이다.
# BELOW_ENGINE 이 참이면 Engine 아래 층 타깃이라 생성 코드가 Engine 헤더를 쓰지 않는다.
function(sw_make_reflection_parser_args_internal OUT_VAR TARGET_NAME MODULE MODULE_LOCAL BELOW_ENGINE OUT_DIR INTERMEDIATE_DIR)
	set(parser_args "")
	if(BELOW_ENGINE)
		list(APPEND parser_args "--below-engine")
	endif()

	foreach(header IN LISTS ARGN)
		list(APPEND parser_args "--input" "${header}")
	endforeach()

	list(APPEND parser_args "--output" "${OUT_DIR}" "--intermediate" "${INTERMEDIATE_DIR}" "--module" "${MODULE}")
	sw_collect_reflection_target_args(list_target_arg)
	if(NOT list_target_arg)
		sw_log(Reflection FATAL_ERROR "no target macros found on sw_global_options / SW_FLAG_LIBRARIES (${TARGET_NAME})")
	endif()
	foreach(target_arg IN LISTS list_target_arg)
		list(APPEND parser_args "--target-arg" "${target_arg}")
	endforeach()
	# 설정은 절대 경로로 넘긴다(파서가 작업 폴더 · 프로젝트 루트를 추측하지 않는다).
	list(APPEND parser_args "--config" "${CMAKE_SOURCE_DIR}/${SW_DIR_CONFIG_ENV}/${SW_FILE_PARSER_CONFIG}")

	# 실행 파일과 게임 모듈의 타입은 모듈 경계를 넘지 않는다. 그래서 생성기가 서버 버스 본문 타입(`kBusVersion`)에 내보내기 매크로를 요구하지 않게 알린다.
	# 그 밖의 라이브러리(Base · 키트, STATIC 배포 포함)는 늘 검사한다. 정적 배포에서도 같은 헤더가 DLL 빌드로 쓰이기 때문이다.
	get_target_property(target_type ${TARGET_NAME} TYPE)
	if(MODULE_LOCAL OR target_type STREQUAL "EXECUTABLE")
		list(APPEND parser_args "--module-local")
	endif()

	# 리플렉션 대상 헤더가 생성 헤더(sw/config/*.gen.h 등)를 include 할 수 있으므로 항상 넣어준다.
	# 없으면 libclang 파싱이 "file not found" 로 실패한다.
	if(EXISTS "${SW_GENERATED_DIR}")
		list(APPEND parser_args "--include" "${SW_GENERATED_DIR}")
	endif()
	# 나머지 include 자리(`Source/` · 셰이더 바인딩 계약 · `pch.h` 진입 폴더 · 서드파티)는 타깃의 INCLUDE_DIRECTORIES 그대로다(아래 ReflectionParser.target.rsp).
	set(${OUT_VAR} ${parser_args} PARENT_SCOPE)
endfunction()

# 반사 입력 이름 STEM 을 TARGET_NAME 의 것으로 적는다. STEM 은 생성 파일 이름의 앞부분이다(헤더는 확장자를 뺀 이름, .cpp 는 확장자까지 넣은 이름이라 `Foo.h` 와 `Foo.cpp` 는 부딪히지 않는다).
# 생성 파일 이름은 입력 이름뿐이다 — 같은 이름의 반사 헤더가 둘이면 같은 타깃에서는 서로의 .gen.cpp 를 덮어쓰고,
# 다른 타깃(코어 ↔ 모듈, 키트 ↔ 플러그인 에디터 등 gen 폴더를 나눠 쓰는 쌍)에서는 둘 다 include 경로에 있어 생성 파일이 서로를 가린다.
# 어느 쌍이 include 경로를 공유하는지는 타깃 그래프에 달려 있어 여기서 가려내지 않는다 - 전역 레지스트리(stem → 소유 타깃 · 헤더)로 모든 쌍을 막는다.
# 예외 · 별칭은 없다: 걸리면 헤더 이름을 고친다. 레지스트리는 구성마다 비어 시작한다(전역 속성).
function(sw_claim_reflection_stem_internal STEM TARGET_NAME HEADER)
	get_property(stem_owner GLOBAL PROPERTY SW_REFLECTION_STEM_${STEM})
	if(NOT stem_owner)
		set_property(GLOBAL PROPERTY SW_REFLECTION_STEM_${STEM} "${TARGET_NAME}|${HEADER}")
		return()
	endif()
	string(REPLACE "|" ";" stem_owner_parts "${stem_owner}")
	list(GET stem_owner_parts 0 stem_owner_target)
	list(GET stem_owner_parts 1 stem_owner_header)
	if(NOT stem_owner_header STREQUAL HEADER)
		sw_log(Reflection FATAL_ERROR "two reflection inputs share the name '${STEM}' (their generated files would overwrite or shadow each other):\n  ${stem_owner_target}: ${stem_owner_header}\n  ${TARGET_NAME}: ${HEADER}\n  Rename one of them.")
	endif()
endfunction()

# 생성 TU 묶음 하나에 넣는 헤더 수. 헤더당 TU 하나면 PCH 를 헤더 수만큼 열고 같은 템플릿을 TU 마다 인스턴스화한다 —
# 생성 TU 가 Debug 컴파일 CPU 의 약 30 % 였다. 언리얼 UHT 가 모듈의 .gen.cpp 를 Module.<이름>.N.cpp 묶음으로 짓는 자리와 같다.
# 크게 잡을수록 TU 수가 줄지만 한 헤더 변경이 다시 짓는 양이 는다 — 8~16 의 가운데.
set(SW_REFLECTION_BUNDLE_SIZE 12)

# @p FILES 를 SW_REFLECTION_BUNDLE_SIZE 개씩 묶은 TU(`<OUTPUT_DIR>/<PREFIX><번호>.cpp`, 생성 파일을 #include 만 한다)를 구성 때 쓰고 OUT_BUNDLES 에 담는다.
# 묶음은 자기가 include 하는 생성 파일에 기대 다시 지어진다(OBJECT_DEPENDS — 첫 빌드에도 생성이 먼저 돈다). 남는 옛 묶음 파일은 소스에 들지 않아 무해하다.
function(sw_write_reflection_bundles_internal OUT_BUNDLES OUTPUT_DIR PREFIX)
	set(list_bundle "")
	set(list_member "")
	set(bundle_count 0)
	list(LENGTH ARGN file_count)
	set(file_index 0)
	foreach(gen_file IN LISTS ARGN)
		list(APPEND list_member "${gen_file}")
		math(EXPR file_index "${file_index} + 1")
		list(LENGTH list_member member_count)
		if(member_count EQUAL SW_REFLECTION_BUNDLE_SIZE OR file_index EQUAL file_count)
			set(bundle_file "${OUTPUT_DIR}/${PREFIX}${bundle_count}.cpp")
			set(bundle_text "// AUTO-GENERATED -- reflection bundle (cmake/Modules/Build/ReflectionCodeGen.cmake)")
			foreach(member IN LISTS list_member)
				string(APPEND bundle_text "\n#include \"${member}\"")
			endforeach()
			sw_write_file_if_changed("${bundle_file}" "${bundle_text}
")
			set_source_files_properties("${bundle_file}" PROPERTIES OBJECT_DEPENDS "${list_member}")
			list(APPEND list_bundle "${bundle_file}")
			math(EXPR bundle_count "${bundle_count} + 1")
			set(list_member "")
		endif()
	endforeach()
	set(${OUT_BUNDLES} ${list_bundle} PARENT_SCOPE)
endfunction()

# 입력마다의 생성 파일을 OUT_FILES(전부) 에 담고, 컴파일할 묶음 TU 를 OUT_CPP_FILES(.gen.cpp 묶음) · OUT_META_FILES(.gen.meta.cpp 묶음 — 개발 전용 에디터 메타데이터) 에 담는다.
# 스탬프(파서가 INTERMEDIATE_DIR 에 `<생성 파일 이름>.stamp` 로 쓴다)는 자리 표시자를 심을 때 지운다.
# 없는 생성 파일은 자리 표시자를 심는다 — 묶음이 구성 때 include 할 파일이 있어야 한다.
# .cpp 입력의 산출물(`<이름>.cpp.gen.inl`)은 그 .cpp 가 include 하므로 묶음 · 컴파일 대상에 넣지 않고, 그 .cpp 의 OBJECT_DEPENDS 로만 잇는다.
function(sw_plan_reflection_outputs_internal OUT_FILES OUT_CPP_FILES OUT_META_FILES TARGET_NAME OUTPUT_DIR INTERMEDIATE_DIR)
	set(list_file "")
	set(list_cpp "")
	set(list_meta "")
	foreach(header IN LISTS ARGN)
		if(header MATCHES "\\.cpp$")
			get_filename_component(source_name "${header}" NAME)
			sw_claim_reflection_stem_internal(${source_name} ${TARGET_NAME} "${header}")
			set(gen_inline "${OUTPUT_DIR}/${source_name}${SW_EXT_REFLECTION_GEN_INLINE}")
			list(APPEND list_file "${gen_inline}")
			if(NOT EXISTS "${gen_inline}")
				file(WRITE "${gen_inline}" "// AUTO-GENERATED placeholder — regenerated by ReflectionParser\n")
				file(REMOVE "${INTERMEDIATE_DIR}/${source_name}${SW_EXT_REFLECTION_GEN_INLINE}${SW_EXT_REFLECTION_MANIFEST}")
			endif()
			# 소스 속성은 디렉터리마다라, 그 .cpp 를 짓는 타깃이 이 디렉터리에 서야 한다(모듈의 부분 타깃 `sw_add_module_part` 도 모듈과 같은 디렉터리에 선다).
			set_property(SOURCE "${header}" APPEND PROPERTY OBJECT_DEPENDS "${gen_inline}")
			continue()
		endif()
		get_filename_component(stem "${header}" NAME_WE)
		sw_claim_reflection_stem_internal(${stem} ${TARGET_NAME} "${header}")
		set(gen_file "${OUTPUT_DIR}/${stem}${SW_EXT_REFLECTION_GEN_CPP}")
		set(gen_meta "${OUTPUT_DIR}/${stem}${SW_EXT_REFLECTION_GEN_META_CPP}")
		list(APPEND list_file "${gen_file}" "${gen_meta}")
		list(APPEND list_cpp "${gen_file}")
		list(APPEND list_meta "${gen_meta}")

		# 자리 표시자 = 스탬프 없음 — 자리 표시자를 심으면 그 입력의 스탬프를 지운다. 파서는 스탬프가 없는 입력을 다시 만들고, 생성 글을 읽어 자리 표시자인지 추측하지 않는다.
		if(NOT EXISTS "${gen_file}" OR NOT EXISTS "${gen_meta}")
			file(WRITE "${gen_file}" "// AUTO-GENERATED placeholder — regenerated by ReflectionParser\n")
			file(WRITE "${gen_meta}" "// AUTO-GENERATED placeholder — regenerated by ReflectionParser\n")
			file(REMOVE "${INTERMEDIATE_DIR}/${stem}${SW_EXT_REFLECTION_GEN_CPP}${SW_EXT_REFLECTION_MANIFEST}")
		endif()
	endforeach()
	# 입력에서 빠진 .cpp 의 옛 산출물을 지운다(출력 폴더는 타깃마다 하나다). 반사 매크로를 지우고 `#include "<이름>.cpp.gen.inl"` 을 남긴 .cpp 가
	# 빌드 폴더에 남은 낡은 등록을 컴파일하지 않고, 깨끗한 빌드 폴더와 똑같이 "파일 없음" 으로 멈춘다.
	file(GLOB list_stale_inline "${OUTPUT_DIR}/*.cpp${SW_EXT_REFLECTION_GEN_INLINE}")
	if(list_stale_inline AND list_file)
		list(REMOVE_ITEM list_stale_inline ${list_file})
	endif()
	if(list_stale_inline)
		file(REMOVE ${list_stale_inline})
	endif()
	sw_write_reflection_bundles_internal(list_cpp_bundle "${OUTPUT_DIR}" "ReflectionBundle." ${list_cpp})
	sw_write_reflection_bundles_internal(list_meta_bundle "${OUTPUT_DIR}" "ReflectionMetaBundle." ${list_meta})
	set(${OUT_FILES} ${list_file} PARENT_SCOPE)
	set(${OUT_CPP_FILES} ${list_cpp_bundle} PARENT_SCOPE)
	set(${OUT_META_FILES} ${list_meta_bundle} PARENT_SCOPE)
endfunction()

# 자동 훑기는 구성 때 굳는다. 매크로가 없던 헤더가 바뀌면 그것만 다시 읽어 매크로가 생겼는지 본다(바뀐 헤더가 없으면 돌지 않는다).
# 후보 검사는 타깃 컴파일을 막지 않는 별도 ALL 타깃이다. 예전에는 _ReflectionGen 에 묶여 평범한 헤더 하나만 고쳐도
# 수천 개 후보를 다시 훑는 동안 컴파일이 기다렸다. 계약: ALL 에 들어 있으므로 기본 빌드(all)에서 검사가 FATAL_ERROR 로
# 실패하면 빌드 전체가 실패한다(컴파일과 병렬로 돌 뿐 결과는 같다). `--target <타깃>` 만 지으면 검사는 돌지 않는다 —
# 그때 새 매크로 헤더는 링크의 미해결 기호로 드러난다. 같은 이름 반사 헤더 FATAL 은 구성 때 판정이라 영향이 없다.
function(sw_add_reflection_candidate_check_internal TARGET_NAME INTERMEDIATE_DIR)
	if(NOT ARGN)
		return()
	endif()
	set(reflect_candidate_list "${INTERMEDIATE_DIR}/ReflectionCandidates.list")
	sw_write_lines_if_changed("${reflect_candidate_list}" "${ARGN}")
	set(reflect_scan_stamp "${INTERMEDIATE_DIR}/ReflectionCandidates.stamp")
	add_custom_command(
		OUTPUT "${reflect_scan_stamp}"
		COMMAND ${CMAKE_COMMAND} "-DCANDIDATE_LIST=${reflect_candidate_list}" "-DSTAMP=${reflect_scan_stamp}" "-DTARGET_NAME=${TARGET_NAME}" "-DSW_GENERATED_CMAKE_VARS=${SW_GENERATED_CMAKE_VARS}"
			-P "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/CheckReflectionCandidates.cmake"
		DEPENDS ${ARGN} "${reflect_candidate_list}" "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/CheckReflectionCandidates.cmake"
		COMMENT "[Reflection] Checking ${TARGET_NAME} headers for new reflection macros"
		VERBATIM
	)
	add_custom_target(${TARGET_NAME}_ReflectionCandidateCheck ALL DEPENDS "${reflect_scan_stamp}")
endfunction()

# TARGET_NAME 의 컴파일 정의와 include 자리 전부(자기 것 + 링크한 타깃의 INTERFACE)를 파서 인자 줄(`--target-arg -D…` · `--include <폴더>`)로 OUTPUT_FILE 에 쓴다.
# 둘 다 생성 때 정해지므로 생성기 식으로 쓴다(file(GENERATE) 는 내용이 같으면 파일을 건드리지 않는다). 인자 꼴은 구성 때만 드러나 파서 사례가 지나지 않는다 —
# ctest `ReflectionParser.TargetArgs` 가 작은 프로젝트를 구성해 이 함수의 산출물을 본다(Test/Integration/ReflectionParser/TargetArgs).
function(sw_write_reflection_target_args TARGET_NAME OUTPUT_FILE)
	set(target_definitions "$<FILTER:$<TARGET_PROPERTY:${TARGET_NAME},COMPILE_DEFINITIONS>;$<TARGET_PROPERTY:${TARGET_NAME},SW_PARSER_DEFINITIONS>,EXCLUDE,^$>")
	set(target_includes "$<FILTER:$<TARGET_PROPERTY:${TARGET_NAME},INCLUDE_DIRECTORIES>,EXCLUDE,^$>")
	# 언어 판과 컴파일 옵션도 타깃 것이다. 옵션은 그대로 넘기고 파서가 설정의 `target_options` 표로 libclang 인자로 바꾼다(clang-cl 의 `/GR-` 등).
	set(target_standard "$<TARGET_PROPERTY:${TARGET_NAME},CXX_STANDARD>")
	set(target_options "$<FILTER:$<TARGET_PROPERTY:${TARGET_NAME},COMPILE_OPTIONS>,EXCLUDE,^$>")
	string(CONCAT target_args_text
		"$<$<BOOL:${target_definitions}>:--target-arg\n-D$<JOIN:${target_definitions},\n--target-arg\n-D>\n>"
		"$<$<BOOL:${target_standard}>:--target-arg\n-std=c++${target_standard}\n>"
		"$<$<BOOL:${target_options}>:--target-option\n$<JOIN:${target_options},\n--target-option\n>\n>"
		"$<$<BOOL:${target_includes}>:--include\n$<JOIN:${target_includes},\n--include\n>\n>")
	# file(GENERATE) 는 켠 언어(C · CXX · RC …)마다 따로 평가한다. 옵션 · 정의의 `$<COMPILE_LANGUAGE:…>` 때문에 내용이 언어마다 달라 같은 파일을 여러 벌로 쓰려다 멈춘다.
	# 파서는 C++ 로만 읽으므로 CXX 평가 하나만 쓴다(CONDITION 이 거짓인 평가는 파일을 쓰지 않는다).
	file(GENERATE OUTPUT "${OUTPUT_FILE}"
		CONTENT "${target_args_text}"
		CONDITION "$<COMPILE_LANGUAGE:CXX>"
		TARGET ${TARGET_NAME})
endfunction()

# 컴파일 PCH 소유자 OWNER_NAME(`sw_add_shared_pch_owner`)의 정의 · include 자리 · 옵션으로 파서가 읽을 PCH 를 한 번 굽는 단계를 세우고 그 경로를 OUT_PCH_FILE 에 담는다.
# 소유자를 나눠 쓰는 타깃은 명령줄 정의가 같으므로 파서 PCH 도 나눠 쓸 수 있다. 소유자가 없으면(`SW_ENABLE_PCH` 꺼짐) 빈 값이고 타깃마다 따로 읽는다.
# 최신인지는 ninja 가 본다: PCH 를 구울 때 include 한 헤더가 depfile 에 있고, 읽는 단계는 PCH 에 기댄다.
function(sw_add_reflection_pch_internal OUT_PCH_FILE OWNER_NAME)
	if(NOT TARGET ${OWNER_NAME})
		set(${OUT_PCH_FILE} "" PARENT_SCOPE)
		return()
	endif()
	sw_get_reflection_dirs_internal(out_dir intermediate_dir ${OWNER_NAME} "")
	set(pch_file "${intermediate_dir}/ReflectionParser.pch") # 이름은 파서가 정한다(`ReflectionPipeline.cpp` 의 kModulePCHName)
	set(${OUT_PCH_FILE} "${pch_file}" PARENT_SCOPE)
	if(TARGET ${OWNER_NAME}_ReflectionPCH)
		return()
	endif()

	file(MAKE_DIRECTORY "${intermediate_dir}")
	# PCH 는 컴파일하지 않으므로 산출 폴더도 중간 폴더다(생성 폴더에는 컴파일되는 것만 둔다).
	sw_make_reflection_parser_args_internal(parser_args ${OWNER_NAME} ${OWNER_NAME} FALSE FALSE "${intermediate_dir}" "${intermediate_dir}")
	set(pch_depfile "${intermediate_dir}/ReflectionParser.d")
	set(pch_response_file "${intermediate_dir}/ReflectionParser.rsp")
	sw_write_lines_if_changed("${pch_response_file}" --bake-pch ${parser_args} --depfile "${pch_depfile}")
	set(pch_target_file "${intermediate_dir}/ReflectionParser.target.rsp")
	sw_write_reflection_target_args(${OWNER_NAME} "${pch_target_file}")
	add_custom_command(
		OUTPUT "${pch_file}"
		COMMAND "$<TARGET_FILE:ReflectionParser>" "@${pch_response_file}" "@${pch_target_file}"
		DEPFILE "${pch_depfile}"
		DEPENDS "${pch_response_file}" "${pch_target_file}" ReflectionParser "$<TARGET_FILE:ReflectionParser>"
		"${CMAKE_SOURCE_DIR}/${SW_DIR_CONFIG_ENV}/${SW_FILE_PARSER_CONFIG}"
		COMMENT "[Reflection] Baking the parser PCH for ${OWNER_NAME}"
		VERBATIM
	)
	add_custom_target(${OWNER_NAME}_ReflectionPCH DEPENDS "${pch_file}")
	set_target_properties(${OWNER_NAME}_ReflectionPCH PROPERTIES FOLDER "Reflection")
	if(TARGET SwHostReflectionParser)
		add_dependencies(${OWNER_NAME}_ReflectionPCH SwHostReflectionParser) # 교차 빌드 — 호스트 파서를 먼저 다시 짓는다(HostTools.cmake)
	endif()
endfunction()

# ------------------------------------------------------------------------------
# 1) sw_add_reflection_step — REFLECT · ENUM 헤더 → .gen.cpp / .gen.meta.cpp, REFLECT · ENUM .cpp → .cpp.gen.inl(그 .cpp 끝에서 include)
# TYPE: 모듈 종류(매니페스트 `_type` 의 소문자) — 산출 폴더 묶음을 정한다(`sw_get_reflection_dirs_internal`). 모듈 팩토리만 주고, 비우면 Engine 묶음이다.
# HEADERS. 정의 · include 자리는 타깃 속성에서 온다(ReflectionParser.target.rsp). .gen.cpp는 Unity 배치에서 제외 (ODR)
# 루트가 Tools(ReflectionParser) 이후 Engine을 호출해야 이 스텝이 살아 있음
# MODULE_LOCAL: 이 타깃의 타입을 다른 모듈이 링크하지 않는다(게임 모듈). 실행 파일 타깃은 저절로 이렇게 본다.
# BELOW_ENGINE: Engine 아래 층 타깃(Foundation)이다. 생성 코드가 Engine 헤더 · 고정 배치 스키마를 쓰지 않는다. .cpp 입력만 줄 수 있다(헤더 산출물은 Engine 이 만든다).
# MODULE(필수): 타입이 오르는 런타임 모듈 이름 — 런타임이 이 이름으로 타입을 올리고 내린다. 경로 글자로 추측하지 않는다(타입 → 모듈 판정은 여기 하나).
# SOURCE_DIR: 자동 훑기의 폴더(기본 CMAKE_CURRENT_SOURCE_DIR — 모듈 라이브러리는 모듈 폴더를 준다).
# SCAN_DIRS: 자동 훑기에 더할 다른 소스 폴더다. 그 폴더의 헤더 산출물은 이 타깃이 컴파일한다(Engine 이 Foundation 의 반사 헤더를 맡는다).
# CONTENT_OWNER: 콘텐츠 모듈 검사(`sw_add_content_module_check`)에서 이 타입들의 주인 — 비우면 모든 호스트가 가진 것(엔진 · 실행 파일), 게임은 `game:<폴더>`.
# PCH_OWNER: 이 타깃이 컴파일 PCH 를 나눠 쓰는 소유자(`sw_use_shared_pch` 와 같은 이름). 주면 파서도 그 소유자의 PCH 하나를 읽는다.
# ------------------------------------------------------------------------------
function(sw_add_reflection_step TARGET_NAME)
	cmake_parse_arguments(ARG "MODULE_LOCAL;BELOW_ENGINE" "TYPE;SOURCE_DIR;EXCLUDE_REGEX;MODULE;CONTENT_OWNER;PCH_OWNER" "HEADERS;SCAN_DIRS" ${ARGN})

	sw_require_reflection_parser_internal(${TARGET_NAME})
	if(NOT ARG_MODULE)
		sw_log(Reflection FATAL_ERROR "sw_add_reflection_step(${TARGET_NAME}): MODULE <런타임 모듈 이름> 이 없다 — 타입의 모듈은 부르는 쪽이 정한다")
	endif()

	sw_get_reflection_dirs_internal(out_dir intermediate_dir ${TARGET_NAME} "${ARG_TYPE}")

	if(NOT ARG_SOURCE_DIR)
		set(ARG_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
	endif()
	if(NOT ARG_HEADERS)
		sw_scan_reflection_inputs_internal(ARG_HEADERS list_non_reflect_header ${TARGET_NAME} "${ARG_SOURCE_DIR}" "${ARG_EXCLUDE_REGEX}" ${ARG_SCAN_DIRS})

		if(NOT ARG_HEADERS)
			sw_log(Reflection VERBOSE "Auto-scan found no headers with REFLECT macros for target: ${TARGET_NAME}")
			return()
		endif()
	else()
		# 부르는 쪽이 준 목록의 헤더는 매크로가 없어도 넘긴다(파서가 빈 산출물을 쓴다). .cpp 는 매크로가 있는 것만 입력이다 — 모든 .cpp 에 inl 이 생기지 않게.
		# 매크로가 없는 .cpp 는 후보 검사가 지켜본다(매크로가 생기면 다시 구성하라고 멈춘다).
		set(list_non_reflect_header ${ARG_HEADERS})
		list(FILTER list_non_reflect_header INCLUDE REGEX "\\.cpp$")
		sw_filter_files_with_line(list_reflected_source REFLECTION_MACRO_LINE_PATTERN ${list_non_reflect_header})
		if(list_reflected_source)
			list(REMOVE_ITEM list_non_reflect_header ${list_reflected_source})
		endif()
		if(list_non_reflect_header)
			list(REMOVE_ITEM ARG_HEADERS ${list_non_reflect_header})
		endif()
		if(NOT ARG_HEADERS)
			sw_log(Reflection FATAL_ERROR "sw_add_reflection_step(${TARGET_NAME}): HEADERS has no header and no .cpp with REFLECT/ENUM")
		endif()
	endif()

	sw_make_reflection_parser_args_internal(parser_args ${TARGET_NAME} "${ARG_MODULE}" "${ARG_MODULE_LOCAL}" "${ARG_BELOW_ENGINE}" "${out_dir}" "${intermediate_dir}" ${ARG_HEADERS})

	set(shared_pch_file "")
	if(ARG_PCH_OWNER)
		sw_add_reflection_pch_internal(shared_pch_file ${ARG_PCH_OWNER})
	endif()
	if(shared_pch_file)
		list(APPEND parser_args "--shared-pch" "${shared_pch_file}")
	endif()

	# ENUM(Flags) 트레이트 우산(`FlagOps.gen.h`)은 그런 열거가 있을 수 있는 타깃에만 둔다. 훑기는 일부러 느슨하다(과하게 잡히면 빈 우산 하나가 남을 뿐이다).
	# 판정은 파서가 한다 — `--flag-ops` 없이 플래그 열거를 만나면 파서가 오류로 멈추므로 두 판정이 조용히 어긋나지 않는다. 그때는 다시 구성한다.
	sw_filter_files_with_line(has_flag_enum FLAG_ENUM_LINE_PATTERN ${ARG_HEADERS})

	file(MAKE_DIRECTORY "${out_dir}" "${intermediate_dir}")
	sw_plan_reflection_outputs_internal(generated_files generated_cpp_files generated_meta_files ${TARGET_NAME} "${out_dir}" "${intermediate_dir}" ${ARG_HEADERS})

	set(flag_ops_header "${out_dir}/${SW_FILE_REFLECTION_FLAG_OPS}")
	if(has_flag_enum)
		list(APPEND generated_files "${flag_ops_header}")
		list(APPEND parser_args "--flag-ops")
	else()
		file(REMOVE "${flag_ops_header}")
	endif()
	# 대상의 타입 목록(`<정규 이름>\t<모듈>`) — 콘텐츠 모듈 검사가 읽는다. 파서가 실행마다 스탬프에서 다시 모아 쓴다.
	set(reflected_types_list "${intermediate_dir}/${SW_FILE_REFLECTED_TYPES_LIST}")
	list(APPEND generated_files "${reflected_types_list}")
	set_property(GLOBAL APPEND PROPERTY SW_REFLECTED_TYPE_LISTS "${ARG_CONTENT_OWNER}|${TARGET_NAME}|${reflected_types_list}")
	# 대상의 경로 칸 목록(`<이름>\t<대상>`) — 참조 칸 생성 목록(`sw_add_asset_reference_field_list`)이 모은다.
	set(asset_fields_list "${intermediate_dir}/${SW_FILE_ASSET_REFERENCE_FIELD_LIST}")
	list(APPEND generated_files "${asset_fields_list}")
	set_property(GLOBAL APPEND PROPERTY SW_ASSET_REFERENCE_FIELD_LISTS "${ARG_CONTENT_OWNER}|${TARGET_NAME}|${asset_fields_list}")

	if(has_flag_enum AND NOT EXISTS "${flag_ops_header}")
		file(WRITE "${flag_ops_header}" "// AUTO-GENERATED placeholder\n#pragma once\n#if !defined(__REFLECT_PARSER__)\n// no ENUM(Flags) in this target\n#endif\n")
	endif()

	# 헤더를 옮기기만 하면(내용은 그대로) mtime 이 안 바뀌어 파서가 다시 돌지 않고,
	# 옛 경로를 #include 한 .gen.cpp 가 그대로 남아 빌드가 깨진다. 입력 경로 목록을
	# 스탬프로 남겨 의존에 넣는다 — 내용이 같으면 COPYONLY 가 파일을 건드리지 않는다.
	set(reflect_input_list "${intermediate_dir}/ReflectionInputs.list")
	sw_write_lines_if_changed("${reflect_input_list}" "${ARG_HEADERS}")

	# 반사된 헤더가 include 한 **반사되지 않은** 헤더(예: `using ScoreList = …`)가 바뀌어도 이 단계가 다시 돌게 한다. 파서가 실행마다
	# include 목록을 이 파일에 쓰고 ninja 가 읽는다. DEPENDS 가 반사된 헤더뿐이면 생성 코드가 낡은 타입 정보로 남는다.
	set(reflect_depfile "${intermediate_dir}/ReflectionParser.d")

	# 인자는 응답 파일(줄마다 하나)로 넘긴다 — 입력 헤더가 많고 경로가 길면 명령 줄이 Windows 한도(32767 자)를 넘는다.
	# 내용이 같으면 COPYONLY 가 파일을 건드리지 않아 불필요하게 다시 돌지 않는다.
	set(reflect_response_file "${intermediate_dir}/ReflectionParser.rsp")
	sw_write_lines_if_changed("${reflect_response_file}" "${parser_args}" "--depfile" "${reflect_depfile}")
	# 그 타깃의 컴파일 정의와 include 자리 전부(자기 것 + 링크한 타깃의 INTERFACE)를 파서도 컴파일러와 같은 값으로 받는다. .cpp 입력은 그 타깃의 TU 그대로라
	# 정의(`GlobalVariableManager.h` 가 쓰는 SW_GAME_AUTO_REGISTER_MODULE)나 include 자리(서드파티 헤더)가 빠지면 파싱되지 않는다. 하나씩 손으로 적지 않는다.
	# 둘 다 생성 때 정해지므로 생성기 식으로 둘째 응답 파일에 쓴다(내용이 같으면 file(GENERATE) 가 파일을 건드리지 않는다).
	set(reflect_target_file "${intermediate_dir}/ReflectionParser.target.rsp")
	sw_write_reflection_target_args(${TARGET_NAME} "${reflect_target_file}")

	# PCH 를 나눠 쓰는 작은 타깃(키트 · 개발 기능 · 에디터 확장)은 수가 많아 한꺼번에 준비되면 코어를 모두 차지하고, 전체의 끝을 정하는 큰 타깃(Engine)이 늦게 출발한다.
	# 그래서 작은 타깃만 작업 풀에 넣는다. 풀 크기는 구성이 정한다(cmake/Modules/Config/BuildOptions.cmake). Ninja 가 아니면 풀이 없다.
	set(job_pool_option "")
	if(ARG_PCH_OWNER AND SW_REFLECTION_JOB_POOL)
		set(job_pool_option JOB_POOL ${SW_REFLECTION_JOB_POOL})
	endif()

	# 폴더는 위에서 구성 때 만들었다. 단계마다 `cmake -E` 프로세스를 더 띄우지 않는다.
	add_custom_command(
		OUTPUT ${generated_files}
		COMMAND "$<TARGET_FILE:ReflectionParser>" "@${reflect_response_file}" "@${reflect_target_file}"
		DEPFILE "${reflect_depfile}"
		DEPENDS ${ARG_HEADERS} ${shared_pch_file} "${reflect_input_list}" "${reflect_response_file}" "${reflect_target_file}" ReflectionParser "$<TARGET_FILE:ReflectionParser>"
		# 파서가 런타임에 읽는 설정. 바뀌면 clang 인자가 달라지므로 다시 만든다.
		"${CMAKE_SOURCE_DIR}/${SW_DIR_CONFIG_ENV}/${SW_FILE_PARSER_CONFIG}"
		COMMENT "[Reflection] Running ReflectionParser for target: ${TARGET_NAME}"
		${job_pool_option}
		VERBATIM
	)

	# 입력이 .cpp 뿐이면 묶음이 없다.
	if(generated_cpp_files)
		target_sources(${TARGET_NAME} PRIVATE ${generated_cpp_files})
		sw_exclude_sources_from_unity(${TARGET_NAME} ${generated_cpp_files})
	endif()
	# 에디터 메타데이터(표시 · 편집 필드)는 개발 전용 단위다 — 배포 구성은 짓지 않아 런타임 메타데이터의 배치가 구성마다 같다(언리얼 WITH_METADATA 자리를 빌드 단위로).
	# 파서는 구성과 무관하게 같은 산출물을 쓰고, 고르는 것은 여기 한 곳이다(.cpp 입력의 inl 은 `SW_SHIPPING` 으로 가른다 — 따로 지을 단위가 없다).
	if(NOT SW_SHIPPING_BUILD AND generated_meta_files)
		target_sources(${TARGET_NAME} PRIVATE ${generated_meta_files})
		sw_exclude_sources_from_unity(${TARGET_NAME} ${generated_meta_files})
	endif()
	target_include_directories(${TARGET_NAME} PUBLIC "${out_dir}")

	if(has_flag_enum)
		if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
			target_compile_options(${TARGET_NAME} PUBLIC "/FI${flag_ops_header}")
		else()
			target_compile_options(${TARGET_NAME} PUBLIC "SHELL:-include ${flag_ops_header}")
		endif()
	endif()

	sw_add_reflection_candidate_check_internal(${TARGET_NAME} "${intermediate_dir}" ${list_non_reflect_header})
	add_custom_target(${TARGET_NAME}_ReflectionGen DEPENDS ${generated_files})
	if(shared_pch_file)
		add_dependencies(${TARGET_NAME}_ReflectionGen ${ARG_PCH_OWNER}_ReflectionPCH) # 소유자의 PCH 단계는 다른 디렉터리에 있을 수 있어 파일 의존만으로는 만드는 규칙이 안 이어진다
	endif()
	if(TARGET SwHostReflectionParser)
		add_dependencies(${TARGET_NAME}_ReflectionGen SwHostReflectionParser) # 교차 빌드 — 호스트 파서를 먼저 다시 짓는다(HostTools.cmake)
	endif()
	add_dependencies(${TARGET_NAME} ReflectionParser ${TARGET_NAME}_ReflectionGen)

	# 타깃마다 두 줄씩 configure 출력을 메우지 않는다 — `cmake --log-level=VERBOSE` 로 다시 본다.
	list(LENGTH ARG_HEADERS header_count)
	sw_log(Reflection VERBOSE "${TARGET_NAME}: ${header_count} headers -> ${out_dir}")
endfunction()

# ------------------------------------------------------------------------------
# 2) sw_add_reflect_builtins_step — Core/ReflectionSchema/ReflectBuiltins.xxx → TypeAutoRegister .gen.cpp
# Engine 전용. Unity 배치에서 제외
# ------------------------------------------------------------------------------
function(sw_add_reflect_builtins_step TARGET_NAME)
	sw_require_reflection_parser_internal(${TARGET_NAME})

	sw_get_reflection_dirs_internal(out_dir intermediate_dir ${TARGET_NAME} "")
	set(gen_file "${out_dir}/ReflectBuiltins${SW_EXT_REFLECTION_GEN_CPP}")
	file(MAKE_DIRECTORY "${out_dir}" "${intermediate_dir}")

	# 플레이스홀더는 target_sources 가 설정 시점에 붙일 파일이 있어야 해서 쓴다. 그런데 이걸
	# 그냥 쓰면 **출력이 이미 존재하고 의존물보다 새것**이 되어 ninja 가 커스텀 커맨드를 영영
	# 돌리지 않는다 — 생성 파일을 지우면 플레이스홀더가 최종 산출물로 굳어 링크가
	# `forceLinkBuiltinTypes` 미정의로 깨진다(리컨피그해도 같은 덫이 다시 놓인다).
	# 그래서 스탬프를 함께 출력물로 두고, 플레이스홀더를 새로 쓴 경우엔 스탬프를 지운다(sw_add_reflection_step 과 같은 규칙: 자리 표시자 = 스탬프 없음).
	set(builtin_stamp "${intermediate_dir}/ReflectBuiltins${SW_EXT_REFLECTION_GEN_CPP}${SW_EXT_REFLECTION_MANIFEST}")

	if(NOT EXISTS "${gen_file}")
		file(WRITE "${gen_file}" "// AUTO-GENERATED placeholder — regenerated by ReflectionParser\n")
		file(REMOVE "${builtin_stamp}")
	endif()

	add_custom_command(
		OUTPUT "${gen_file}" "${builtin_stamp}"
		COMMAND "$<TARGET_FILE:ReflectionParser>"
		"--module" "${TARGET_NAME}"
		"--emit-builtins-gen" "${gen_file}"
		COMMAND ${CMAKE_COMMAND} -E touch "${builtin_stamp}"
		DEPENDS ReflectionParser "$<TARGET_FILE:ReflectionParser>"
		COMMENT "[Reflection] Emitting ReflectBuiltins.gen.cpp for ${TARGET_NAME}"
		VERBATIM
	)

	target_sources(${TARGET_NAME} PRIVATE "${gen_file}")
	add_custom_target(${TARGET_NAME}_ReflectBuiltinsGen DEPENDS "${builtin_stamp}")
	if(TARGET SwHostReflectionParser)
		add_dependencies(${TARGET_NAME}_ReflectBuiltinsGen SwHostReflectionParser) # 교차 빌드 — 호스트 파서를 먼저 다시 짓는다
	endif()
	add_dependencies(${TARGET_NAME} ${TARGET_NAME}_ReflectBuiltinsGen)
	set_target_properties(${TARGET_NAME}_ReflectBuiltinsGen PROPERTIES FOLDER "Reflection")
	sw_exclude_sources_from_unity(${TARGET_NAME} "${gen_file}")
	target_include_directories(${TARGET_NAME} PRIVATE "${out_dir}")
	add_dependencies(${TARGET_NAME} ReflectionParser)
	sw_log(Reflection VERBOSE "Builtins TypeAutoRegister gen -> ${gen_file}")
endfunction()

# ------------------------------------------------------------------------------
# 3) sw_add_content_module_check — 콘텐츠(씬 · 프리팹)가 쓰는 타입의 모듈을 그 도메인이 가지는지 빌드 단계에서 본다
# 타입 → 모듈은 대상마다 파서가 쓴 `ReflectedTypes.list` 만 읽는다(예전에는 configure 가 헤더를 정규식으로 훑어 주석 · 템플릿의 REFLECT 도 셌다).
# 모든 리플렉션 단계가 선 뒤(루트 CMakeLists 끝)에 한 번 부른다. 입력 목록은 `<주인>|<타깃>|<목록 경로>` 를 줄마다 적은 파일이다.
# ------------------------------------------------------------------------------
function(sw_add_content_module_check)
	# 콘텐츠를 고친 뒤에는 목록이 바뀌거나 다시 구성할 때 본다(씬마다 의존을 걸면 저장할 때마다 검사가 돈다 - 예전 configure 검사와 같은 범위).
	sw_add_reflection_list_step_internal(
		PROPERTY SW_REFLECTED_TYPE_LISTS
		TARGET ContentModuleCheck
		INPUT_LIST "${SW_INTERMEDIATE_DIR}/Reflection/ContentModuleInputs.list"
		STAMP "${SW_INTERMEDIATE_DIR}/Reflection/ContentModules.stamp"
		COMMAND_NAME require-content-modules
		SCRIPT assets/pack_files.py
		COMMENT "[Reflection] Checking that content uses only modules its domain has"
	)
endfunction()

# 3)과 4)의 몸통 — 리플렉션 단계가 전역 속성 PROPERTY 에 `<주인>|<타깃>|<목록 경로>` 로 적은 목록을 입력 파일 INPUT_LIST(`<주인>\t<목록 경로>` 줄)로 쓰고,
# `py Scripts <COMMAND_NAME> --inputs … [EXTRA_ARG…] --stamp …` 를 도는 ALL 타깃 TARGET 을 세운다. 목록이 비었으면 아무것도 세우지 않는다.
# ALWAYS 는 스탬프 없이 빌드마다 돈다(산출물 BYPRODUCTS 를 다른 빌드 폴더도 쓸 때). 스크립트는 내용이 같으면 쓰지 않는다.
function(sw_add_reflection_list_step_internal)
	cmake_parse_arguments(ARG "ALWAYS" "PROPERTY;TARGET;INPUT_LIST;STAMP;COMMAND_NAME;SCRIPT;COMMENT" "EXTRA_ARG;BYPRODUCTS" ${ARGN})
	get_property(list_entry GLOBAL PROPERTY ${ARG_PROPERTY})
	if(NOT list_entry)
		return()
	endif()
	set(list_input_line "")
	set(list_input_file "")
	set(list_gen_target "")
	foreach(entry IN LISTS list_entry)
		string(REPLACE "|" ";" entry_parts "${entry}")
		list(GET entry_parts 0 owner)
		list(GET entry_parts 1 target)
		list(GET entry_parts 2 list_file)
		list(APPEND list_input_line "${owner}\t${list_file}")
		list(APPEND list_input_file "${list_file}")
		list(APPEND list_gen_target "${target}_ReflectionGen")
	endforeach()
	sw_write_lines_if_changed("${ARG_INPUT_LIST}" "${list_input_line}")
	set(run_command "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_SOURCE_DIR}/Scripts" ${ARG_COMMAND_NAME} --inputs "${ARG_INPUT_LIST}" ${ARG_EXTRA_ARG} --stamp "${ARG_STAMP}")
	if(ARG_ALWAYS)
		add_custom_target(${ARG_TARGET} ALL COMMAND ${run_command} BYPRODUCTS ${ARG_BYPRODUCTS} COMMENT "${ARG_COMMENT}" VERBATIM)
	else()
		add_custom_command(
			OUTPUT "${ARG_STAMP}"
			COMMAND ${run_command}
			DEPENDS ${list_input_file} "${ARG_INPUT_LIST}" "${CMAKE_SOURCE_DIR}/Scripts/${ARG_SCRIPT}"
			COMMENT "${ARG_COMMENT}"
			VERBATIM
		)
		add_custom_target(${ARG_TARGET} ALL DEPENDS "${ARG_STAMP}")
	endif()
	add_dependencies(${ARG_TARGET} ${list_gen_target})
	set_target_properties(${ARG_TARGET} PROPERTIES FOLDER "Reflection")
endfunction()

# ------------------------------------------------------------------------------
# 4) sw_add_asset_reference_field_list — 파서가 쓴 경로 칸 목록을 경로 칸 표(`SW_FILE_ASSET_REFERENCE_FIELD_TABLE`)로 모은다
# 표는 생성물이라 커밋하지 않는다. 구성들이 함께 쓰는 build/Cache 에 두고 빌드가 주인(이 구성이 짓는 대상)의 줄만 갈아 끼운다. 커밋 전 린트와 `move-asset` 은 마지막 빌드의 표를 읽는다.
# 낡음은 `App --check-asset-refs`(ToolCheckAssetRefs)가 리플렉션과 표를 대조해 잡는다.
# ------------------------------------------------------------------------------
function(sw_add_asset_reference_field_list)
	# 배포 구성은 개발 전용 소스(`Test/` 뿌리 · `SW_DEV_ONLY_SOURCE_PATTERNS` 의 `Dev/`)를 짓지 않아 그 형식의 칸을 모른다 — 표를 다시 쓰면 그 칸이 빠져 구성마다 표가 갈린다.
	if(SW_SHIPPING_BUILD)
		return()
	endif()
	# 모든 칸을 짓는 구성(Game 타깃 · 동적 모듈)만 주인의 줄을 갈아 끼운다. 서버 · Client · 정적 구성(웹 · Android 는 에디터가 없다)은 더하기만 해 다른 구성이 쓴 칸을 지우지 않는다.
	set(merge_option "")
	if(SW_STATIC_MODULES OR NOT SW_TARGET_TYPE STREQUAL "Game")
		set(merge_option --add-only)
	endif()
	set(table_file "${CMAKE_SOURCE_DIR}/${SW_FILE_ASSET_REFERENCE_FIELD_TABLE}")
	# 표는 빌드 폴더들이 함께 쓴다. 스탬프를 두면 다른 구성이 다시 만든 부분 표를 이 구성이 고치지 못해 빌드마다 돈다.
	sw_add_reflection_list_step_internal(
		ALWAYS
		PROPERTY SW_ASSET_REFERENCE_FIELD_LISTS
		TARGET AssetReferenceFieldList
		INPUT_LIST "${SW_INTERMEDIATE_DIR}/Reflection/AssetReferenceFieldInputs.list"
		STAMP "${SW_INTERMEDIATE_DIR}/Reflection/AssetReferenceFieldList.stamp"
		COMMAND_NAME asset-reference-field-list
		SCRIPT generators/build_steps.py
		COMMENT "[Reflection] Collecting asset reference fields"
		EXTRA_ARG --output "${table_file}" ${merge_option}
		BYPRODUCTS "${table_file}"
	)
	# 표를 읽는 실행 파일(에디터 · 쿠킹)만 지어도 표가 있게 한다.
	foreach(host IN ITEMS App Server OnlineLoadBot)
		if(TARGET ${host} AND TARGET AssetReferenceFieldList)
			add_dependencies(${host} AssetReferenceFieldList)
		endif()
	endforeach()
endfunction()
