# ==============================================================================
# @file Source/Programs/ReflectionParser/CMakeLists.txt
# @brief C++ AST 파서 기반 자체 리플렉션 생성기(ReflectionParser) 빌드 스크립트
# ==============================================================================

# ------------------------------------------------------------------------------
# 0) 파서는 Engine.dll 을 링크하지 않는다(순환). 엔진 런타임과 함께 지키는 리플렉션 스키마 값은 Core(`Core/ReflectionSchema`)에서 읽는다.
# `Source/` 가 Core 의 include 루트라 경로로는 위 층 헤더를 막지 못한다. Foundation 과 그 위 헤더를 include 하면(전이도) 린트 `layers` 가 막는다
# (가드 `reflectionparser`, `Config/Build/Layers/TargetLayers.toml`).
# ------------------------------------------------------------------------------

# ------------------------------------------------------------------------------
# 1) libclang — 못 찾으면 구성이 선다. 찾는 순서는 cmake/Modules/Environment/FindLibclang.cmake.
# ------------------------------------------------------------------------------
include("${CMAKE_SOURCE_DIR}/cmake/Modules/Environment/FindLibclang.cmake")
sw_find_libclang(libclang_lib libclang_include_dir libclang_dll libclang_resource_dir)

# ------------------------------------------------------------------------------
# 2) ReflectionParser 실행 파일 — Engine.dll 과 순환하지 않게 Core 만 링크한다
# ------------------------------------------------------------------------------
sw_glob_source_tree(list_parser_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
sw_glob_source_tree(list_emit_source RECURSE "Emit/*.cpp" "Emit/*.h")
if(NOT list_emit_source)
	sw_log(Reflection FATAL_ERROR "ReflectionParser: Emit/ has no source for ReflectionParserEmit")
endif()
list(REMOVE_ITEM list_parser_source ${list_emit_source})

# ------------------------------------------------------------------------------
# 2a) ReflectionParserEmit — 생성기(Emit/)만 묶은 OBJECT 라이브러리. libclang include 경로를 주지 않아 Emit 이 `clang-c/` 를 include 하면(전이도) 컴파일이 멈춘다.
# Emit 은 파싱 결과 DTO(`ParsedHeader`)만 읽고 AST 를 모른다. 언리얼 UHT 도 파싱과 코드 출력을 나눠, 출력 쪽은 파서 형식을 보지 않는다.
# 목적 파일은 실행 파일에 들어간다(Engine 의 EngineJolt_objects 와 같은 틀). 컴파일 설정은 아래 실행 파일과 같고 libclang 만 뺐다.
# ------------------------------------------------------------------------------
add_library(ReflectionParserEmit OBJECT ${list_emit_source})
target_link_libraries(ReflectionParserEmit PRIVATE Core sw_global_options)
sw_add_pch_entry_folder(ReflectionParserEmit PRIVATE core "Core/pch.h")
target_include_directories(ReflectionParserEmit PRIVATE "${SW_GENERATED_DIR}")
target_compile_definitions(ReflectionParserEmit PRIVATE "SW_LOG_TAG=\"Tool\"" SW_TOOL_INTERNAL)
if(WIN32)
	target_compile_definitions(ReflectionParserEmit PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
sw_configure_pch(ReflectionParserEmit "${CMAKE_SOURCE_DIR}/Source/Core/pch.h")
set_property(TARGET ReflectionParserEmit PROPERTY INTERPROCEDURAL_OPTIMIZATION FALSE)
sw_set_unity_build(ReflectionParserEmit OFF)
set_target_properties(ReflectionParserEmit PROPERTIES FOLDER "Source/Programs")

sw_add_executable(ReflectionParser ${list_parser_source})
target_sources(ReflectionParser PRIVATE $<TARGET_OBJECTS:ReflectionParserEmit>)
add_dependencies(ReflectionParser ReflectionParserEmit)

# 헤더는 같은 폴더면 짧은 이름, 아니면 `Source/` 기준 전체 경로다 — 이 폴더를 include 경로에 두지 않는다(`sw_require_source_include_roots`).
sw_add_pch_entry_folder(ReflectionParser PRIVATE core "Core/pch.h")
# 외부 헤더는 SYSTEM 으로 — 우리 경고 규칙(-Werror=covered-switch-default 등)이 그 안에 걸리지 않는다.
target_include_directories(ReflectionParser SYSTEM PRIVATE "${libclang_include_dir}")
target_include_directories(ReflectionParser PRIVATE "${SW_GENERATED_DIR}")

# vcpkg 의 가져온 타깃은 `find_package` 를 부른 디렉터리에서만 보인다(ThirdParty 의 것은 여기서 안 보인다).
find_package(nlohmann_json CONFIG REQUIRED)
target_link_libraries(ReflectionParser
	PRIVATE
	Core
	nlohmann_json::nlohmann_json
	"${libclang_lib}"
	sw_global_options
)

target_compile_definitions(ReflectionParser PRIVATE "SW_LOG_TAG=\"Tool\"" SW_TOOL_INTERNAL)
# 링크한 libclang 의 내장 헤더 자리 — 파서가 `-resource-dir` 로 넘긴다(까닭은 FindLibclang.cmake). 설정 파일로 받지 않는다.
target_compile_definitions(ReflectionParser PRIVATE "SW_LIBCLANG_RESOURCE_DIR=\"${libclang_resource_dir}\"")
if(WIN32)
	target_compile_definitions(ReflectionParser PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
sw_configure_pch(ReflectionParser "${CMAKE_SOURCE_DIR}/Source/Core/pch.h")

set_property(TARGET ReflectionParser PROPERTY INTERPROCEDURAL_OPTIMIZATION FALSE)
sw_set_unity_build(ReflectionParser OFF)

# 빌드 타임 전용 도구다. 런타임 산출물(Bin)과 섞이면 배포물에 파서 실행 파일과
# libclang.dll(수십 MB)이 그대로 따라 들어가므로 별도 디렉터리로 내보낸다(`$<0:>` 는 구성 이름 하위 폴더를 막는다 — OutputLayout 과 같다).
# 호출부는 모두 $<TARGET_FILE:ReflectionParser> 제너레이터 식이라 경로를 따라온다.
set_target_properties(ReflectionParser PROPERTIES
	FOLDER "Source/Programs"
	RUNTIME_OUTPUT_DIRECTORY "${SW_BUILD_TOOL_DIR}$<0:>"
)
# 파서는 Core 를 링크하고 그 로거가 `ProcessRoots::get` 을 부른다. 파서는 `Bin` 밖에서 뜨고 배포 구성의 빌드도 돌리므로 소스 트리를 제 `main` 에서 알린다(`declareToolSourceRoot`).
target_compile_definitions(ReflectionParser PRIVATE "SW_TOOL_SOURCE_ROOT=\"${CMAKE_SOURCE_DIR}\"")

# ------------------------------------------------------------------------------
# 3) libclang.dll — ReflectionParser 옆(Intermediate/BuildTools)으로 복사
# ------------------------------------------------------------------------------
if(libclang_dll)
	add_custom_command(
		TARGET ReflectionParser POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
		"${libclang_dll}"
		"$<TARGET_FILE_DIR:ReflectionParser>"
		COMMENT "[ReflectionParser] Copying libclang.dll..."
		VERBATIM
	)
endif()
