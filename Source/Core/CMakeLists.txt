# ==============================================================================
# @file Source/Core/CMakeLists.txt
# @brief 호스트 · 런타임의 기반(Common, Log, FileUtil, String 등)을 담는 STATIC 타깃
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) 소스 — 폴더의 .cpp 전부. 플랫폼 폴더(Windows/ · Linux/ · Posix/) · 배포의 단위 테스트(`Tests/`)는 구성의 표가 거른다(`sw_filter_configuration_sources` — 고르지 않은 것은
#    소스 검사 게이트에 "이 구성이 짓지 않는다" 로 적힌다). 목록을 손으로 들지 않는다 — 빠지면 ReflectionParser(Core 를 링크한다) 링크에서야 깨지던 자리다.
# ------------------------------------------------------------------------------
sw_glob_source_tree(list_core_source RECURSE "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
sw_filter_configuration_sources(list_core_source)
# 힙 백엔드 — 구현은 `Memory/MemoryBackend<이름>.cpp` 꼴이고 `<이름>` 을 소문자로 쓴 것이 `SW_MEMORY_BACKEND`(DerivedOptions.cmake 가 푼 값 — crt · mimalloc)다.
# 고른 하나만 짓고 나머지는 "이 구성이 짓지 않는다" 로 적는다. 값과 파일을 손 표로 잇지 않는다(구현을 더하면 파일 하나로 끝난다). 맞는 파일이 하나가 아니면 멈춘다.
# 링크 시점 선택이라 할당마다 가상 호출이 없다(언리얼은 `FMalloc*` 가상 호출 — 실행 중에 바꿀 일이 없어 링크로 고정한다).
set(list_memory_backend_source ${list_core_source})
list(FILTER list_memory_backend_source INCLUDE REGEX "/Source/Core/Memory/MemoryBackend[A-Za-z0-9]+\\.cpp$")
set(memory_backend_source "")
foreach(backend_source IN LISTS list_memory_backend_source)
	get_filename_component(backend_name "${backend_source}" NAME_WE)
	string(REGEX REPLACE "^MemoryBackend" "" backend_name "${backend_name}")
	string(TOLOWER "${backend_name}" backend_name)
	if(backend_name STREQUAL SW_MEMORY_BACKEND)
		if(memory_backend_source)
			message(FATAL_ERROR "[Core] two heap backend files match '${SW_MEMORY_BACKEND}': ${memory_backend_source} · ${backend_source}")
		endif()
		set(memory_backend_source "${backend_source}")
	endif()
endforeach()
if(NOT memory_backend_source)
	message(FATAL_ERROR "[Core] no Memory/MemoryBackend<Name>.cpp implements the heap backend '${SW_MEMORY_BACKEND}' (found: ${list_memory_backend_source})")
endif()
list(REMOVE_ITEM list_memory_backend_source "${memory_backend_source}")
if(list_memory_backend_source)
	list(REMOVE_ITEM list_core_source ${list_memory_backend_source})
	sw_declare_excluded_sources(${list_memory_backend_source})
endif()
file(RELATIVE_PATH memory_backend_relative "${CMAKE_CURRENT_SOURCE_DIR}" "${memory_backend_source}")
# 단위 테스트 틀(`TestFramework/`)도 배포 구성이 짓지 않는다(기능 폴더의 `Tests/` 는 위 표가 뺐다). 배포본의 테스트 코드는 0 이다.
# 틀을 `Test/Framework/` 로 옮기면 개발 구성의 Core 가 그 자리를 짓는다. 배포 구성은 `Test/` 뿌리가 없어 글롭하지 않는다(SourceTree.cmake).
if(SW_SHIPPING_BUILD)
	sw_remove_excluded_sources(list_core_source "/Source/Core/TestFramework/")
else()
	sw_glob_source_tree(list_test_framework_source RECURSE "${SW_TEST_ROOT}/Framework/*.cpp")
	list(APPEND list_core_source ${list_test_framework_source})
endif()

# ------------------------------------------------------------------------------
# 2) 층 — 파일마다 층을 CMake 에서 다시 정하지 않는다. configure 생성기(`Scripts/generate/module_layer_guards.py`)가 `Config/Rules/Layers/CoreLayers.toml` 의
#    `[layer]` · `[sublayer]` 와 `Source/Core` 의 파일로 `CoreLayers.cmake` 를 쓰고, 판정은 린트(`layers`)와 같은 함수(`Scripts/common/layer_table.py` 의
#    `find_core_layer`)다 — 가장 긴 키가 이기고, 단위 테스트(`<폴더>/Tests/`)와 `Source/Core` 바로 아래 .cpp 는 테스트 틀을 쓰므로 맨 위 층이다.
#    표에 없는 폴더의 파일은 생성기가 configure 를 멈춘다(Engine · GameFramework 층과 같은 틀, 언리얼 UBT 가 한 모델로 검사와 생성을 내는 자리).
# ------------------------------------------------------------------------------
include("${CMAKE_BINARY_DIR}/generated/sw/config/CoreLayers.cmake")
if(NOT DEFINED SW_CORE_FOLDER_LAYER_Network OR NOT DEFINED SW_CORE_FOLDER_LAYER_Log)
	message(FATAL_ERROR "[Core] CoreLayers.cmake 에 Network · Log 의 층이 없다 — 소켓 링크(ws2_32)와 로그 정의를 걸 부분을 가를 수 없다(Config/Rules/Layers/CoreLayers.toml 의 [layer])")
endif()

# ------------------------------------------------------------------------------
# 3) 소스를 층으로 가른다 — 층마다 OBJECT 부분 `Core_layer<N>_objects` 하나(Engine 층 부분 `EngineLayer<N>` 과 같은 틀).
#    생성 목록은 모든 플랫폼 · 구성의 파일이라 위 1) 이 고른 소스(`list_core_source`)만 남긴다. 고른 소스가 생성 목록에 없으면 구성이 선다.
# ------------------------------------------------------------------------------
set(list_core_assigned "")
foreach(layer IN LISTS SW_CORE_LAYER_LIST)
	foreach(relative_source IN LISTS SW_CORE_LAYER_${layer}_SOURCES)
		set(core_source_layer_${relative_source} ${layer})
		list(APPEND list_core_assigned "${CMAKE_CURRENT_SOURCE_DIR}/${relative_source}")
	endforeach()
endforeach()
set(list_core_unassigned ${list_core_source})
# `Test/` 아래(옮긴 단위 테스트 · 테스트 틀)는 생성 목록 밖이고 테스트 틀을 쓰므로 맨 위 층이다(생성기가 `Tests/` 를 맨 위 층에 두는 것과 같다).
sw_escape_regex(test_root_regex "${SW_TEST_ROOT}")
list(FILTER list_core_unassigned EXCLUDE REGEX "^${test_root_regex}/")
set(list_core_layer_sorted ${SW_CORE_LAYER_LIST})
list(SORT list_core_layer_sorted COMPARE NATURAL)
list(GET list_core_layer_sorted -1 core_top_layer)
if(list_core_assigned)
	list(REMOVE_ITEM list_core_unassigned ${list_core_assigned})
endif()
if(list_core_unassigned)
	message(FATAL_ERROR "[Core] 생성된 층 목록(CoreLayers.cmake)에 없는 소스: ${list_core_unassigned} — configure 를 다시 돌린다")
endif()

# sw_get_core_layer: `Source/Core` 기준 .cpp 경로의 층(생성 목록). 없으면 빈 값이다.
function(sw_get_core_layer RELATIVE_PATH OUT_VAR)
	set(${OUT_VAR} "${core_source_layer_${RELATIVE_PATH}}" PARENT_SCOPE)
endfunction()

set(list_core_layer "")
foreach(source IN LISTS list_core_source)
	if(source MATCHES "^${test_root_regex}/")
		set(source_layer ${core_top_layer})
	else()
		file(RELATIVE_PATH relative_source "${CMAKE_CURRENT_SOURCE_DIR}" "${source}")
		set(source_layer ${core_source_layer_${relative_source}})
	endif()
	list(APPEND core_layer_source_${source_layer} "${source}")
	list(APPEND list_core_layer ${source_layer})
endforeach()
list(REMOVE_DUPLICATES list_core_layer)
list(SORT list_core_layer COMPARE NATURAL)

# 헤더마다 층 — 가드(아래 4)와 층별 pch(아래 5)가 읽는다. 바로 아래 헤더(pch · CoreMinimal 진입 헤더)는 층이 없다(생성 목록에 들지 않는다).
set(list_core_layer_header "")
foreach(layer IN LISTS SW_CORE_LAYER_LIST)
	foreach(header IN LISTS SW_CORE_LAYER_${layer}_HEADERS)
		string(REGEX REPLACE "^Core/" "" header "${header}")
		set(core_header_layer_${header} ${layer})
		list(APPEND list_core_layer_header "${header}")
	endforeach()
endforeach()

# ------------------------------------------------------------------------------
# 4) 위 층 가드 — 부분 N 은 N 보다 위 층의 헤더마다 같은 경로의 `#error` 파일을 include 자리 맨 앞에 둔다. 층 N 의 .cpp 가 위 층 헤더를
#    include 하면(헤더를 거친 전이 include 도) 컴파일이 멈춘다. 가드 파일은 configure 생성기(`Scripts/generate/module_layer_guards.py`)가 쓰고 여기서는 폴더만 둔다(`sw_add_layer_guards`).
#    헤더는 그 헤더를 include 하는 같은 · 아래 층 .cpp 와 부분의 pch 를 컴파일할 때 걸린다(Engine 층 부분과 같은 틈 — 아무도 include 하지 않는 헤더는 보지 않는다).
# ------------------------------------------------------------------------------

# ------------------------------------------------------------------------------
# 5) 층 부분 — 한 번만 컴파일한다. ReflectionParser 는 Core STATIC 을 링크하고, Engine 은 같은 OBJECT 들을 넣어 Dev 에서 Engine.dll 로 export 한다
#    (`Core` 의 `SW_CORE_OBJECTS` 속성이 목록이다). SW_EXPORTS: App · Editor(SW_IMPORTS)가 dllimport 할 수 있게 한다.
#    pch: 부분마다 `CoreMinimal.h` 의 include 가운데 그 층 이하만 담은 생성 헤더를 쓴다 — 소스의 `#include "pch.h"` 는 그대로 두고 생성 폴더만 다르다.
#    위 층 선언(층 3 코드의 `formatString`, Log 아래의 `SW_LOG_*` …)을 pch 가 몰래 넣어 주지 않는다. Engine 층 부분처럼 pch 는 부분 수만큼 짓는다.
# ------------------------------------------------------------------------------
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/CoreMinimal.h" list_core_minimal_line ENCODING UTF-8 REGEX "^#include \"Core/[^\"]+\"")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/CoreMinimal.h")
set(list_core_objects "")
foreach(layer IN LISTS list_core_layer)
	set(part_name Core_layer${layer}_objects)
	set(pch_entry_dir "${CMAKE_BINARY_DIR}/generated/sw/pchentry/corelayer${layer}")
	set(pch_content "// generated by Source/Core/CMakeLists.txt — CoreMinimal.h 의 include 가운데 층 ${layer} 이하\n#pragma once\n")
	foreach(include_line IN LISTS list_core_minimal_line)
		string(REGEX MATCH "^#include \"Core/([^\"]+)\"" ignored "${include_line}")
		set(included_layer ${core_header_layer_${CMAKE_MATCH_1}})
		if(included_layer STREQUAL "")
			message(FATAL_ERROR "[Core] CoreMinimal.h 의 ${CMAKE_MATCH_1} 층을 모른다 — 층 표를 고친다")
		endif()
		if(NOT included_layer GREATER layer)
			string(APPEND pch_content "#include \"Core/${CMAKE_MATCH_1}\"\n")
		endif()
	endforeach()
	file(CONFIGURE OUTPUT "${pch_entry_dir}/pch.h" CONTENT "${pch_content}" @ONLY)

	add_library(${part_name} OBJECT ${core_layer_source_${layer}})
	set_target_properties(${part_name} PROPERTIES
		POSITION_INDEPENDENT_CODE ON
		FOLDER "Source/Core"
	)
	target_include_directories(${part_name} PRIVATE "${pch_entry_dir}") # `Source/Core` 자체는 include 경로가 아니다 — `#include "pch.h"` 만 이 생성 헤더로 푼다
	sw_apply_target_layer_guard(${part_name} core) # 타깃 경계 — Core 는 Engine 과 그 위를 보지 못한다
	sw_add_layer_guards(${part_name} ${layer} Core)
	target_link_libraries(${part_name} PUBLIC sw_public_source_includes)
	target_link_libraries(${part_name} PUBLIC sw_third_party_includes)
	if(NOT SW_STATIC_MODULES) # Engine 이 공유 라이브러리일 때만 내보낸다
		target_compile_definitions(${part_name} PRIVATE SW_EXPORTS)
	endif()
	if(WIN32)
		target_link_libraries(${part_name} PUBLIC bcrypt comdlg32 ole32 shell32 dbghelp synchronization)
		# 소켓은 맨 위 층 Network 만 쓴다 — 다른 부분이 Winsock 을 물려받지 않는다(Core STATIC · Engine 은 아래에서 그대로 링크한다).
		if(layer EQUAL SW_CORE_FOLDER_LAYER_Network)
			target_link_libraries(${part_name} PUBLIC ws2_32)
		endif()
	endif()
	# `SW_LOG_TAG` · 등록자의 모듈 이름(`SW_REGISTRAR_MODULE` — Core 오브젝트가 들어가는 이미지 이름, Engine 과 같다)은 로그가 있는 층만 정의한다.
	# 부분마다 pch 를 따로 지으므로(clang 은 pch 와 `-D` 가 다르면 거부) 정의가 달라도 된다.
	if(NOT layer LESS SW_CORE_FOLDER_LAYER_Log)
		target_compile_definitions(${part_name} PRIVATE "SW_LOG_TAG=\"Engine\"" "SW_REGISTRAR_MODULE=\"Engine\"")
	endif()
	sw_configure_pch(${part_name} "${pch_entry_dir}/pch.h")
	sw_set_unity_build(${part_name})
	target_link_libraries(${part_name} PRIVATE sw_global_options)
	list(APPEND list_core_objects ${part_name})
endforeach()

# 결정성 표시(Math 폴더 · 파쇄 다각형 삼각 분할)는 표 `Config/Build/DeterministicSources.json` 이 정하고, 루트 CMakeLists 끝에서 그 소스를 짓는 층 부분에 걸린다.
# 축약만 끈다: `MatrixMath` 의 slerp · 오일러 변환은 여전히 libm 이다. 같은 플랫폼 안에서는 CRT 가 같아 구성 간 비트가 같고(결정 D7-8),
# 롤백 시뮬레이션은 삼각함수를 `DeterministicMathUtil` 로 부른다. 표시 비용(FMA 합치기 없음 · 유니티 묶음에서 빠짐)은 재지 않았다.

# ------------------------------------------------------------------------------
# 6) Core STATIC — 파서가 링크하는 정적 라이브러리(층 부분의 오브젝트를 모은다). Engine 은 OBJECT 들을 직접 가져간다
# ------------------------------------------------------------------------------
set(list_core_object_file "")
foreach(core_objects IN LISTS list_core_objects)
	list(APPEND list_core_object_file $<TARGET_OBJECTS:${core_objects}>)
endforeach()
add_library(Core STATIC ${list_core_object_file})
set_target_properties(Core PROPERTIES
	FOLDER "Source"
)
target_link_libraries(Core PUBLIC sw_public_source_includes)
target_link_libraries(Core PUBLIC sw_third_party_includes)

if(WIN32)
	target_link_libraries(Core PUBLIC bcrypt comdlg32 ole32 shell32 dbghelp synchronization ws2_32)
endif()

# Engine 이 $<TARGET_OBJECTS:...> 를 가져갈 수 있도록 의존성을 드러낸다
add_dependencies(Core ${list_core_objects})
set_property(TARGET Core PROPERTY SW_CORE_OBJECTS ${list_core_objects})

# 힙 백엔드 라이브러리 — 백엔드 구현 파일이 든 층 부분만 헤더를 보고, Core 오브젝트를 담는 쪽(Core STATIC · Engine)이 링크한다.
# Engine 은 오브젝트를 `$<TARGET_OBJECTS>` 로 가져가 부분의 링크 의존을 물려받지 못하므로 `SW_CORE_LINK_LIBRARIES` 속성으로 넘긴다(Source/Engine/CMakeLists.txt).
set(list_core_link_library "")
if(SW_MEMORY_BACKEND STREQUAL "mimalloc")
	list(APPEND list_core_link_library sw_mimalloc)
endif()
if(list_core_link_library)
	sw_get_core_layer("${memory_backend_relative}" memory_backend_layer)
	target_link_libraries(Core_layer${memory_backend_layer}_objects PRIVATE ${list_core_link_library})
	target_link_libraries(Core PRIVATE ${list_core_link_library})
endif()
set_property(TARGET Core PROPERTY SW_CORE_LINK_LIBRARIES ${list_core_link_library})

list(LENGTH list_core_objects core_object_count)
message(STATUS "[Core] STATIC - foundation, ${core_object_count} layer parts (ReflectionParser links Core; Engine shares the parts' objects)")
