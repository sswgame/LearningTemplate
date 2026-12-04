# ==============================================================================
# @file Source/Foundation/CMakeLists.txt
# @brief Core 바로 위 공용 기반(압축 · 네트워크 · 비동기 파일 읽기 · 반사 몸통)을 짓는 OBJECT 묶음
# @details
# 언리얼 Core → CoreUObject → Engine 의 CoreUObject 자리다. Core 층 부분처럼 한 번만 컴파일해 Engine 이 오브젝트를 가져가 Engine.dll(SW_API)로 내보낸다.
# ReflectionParser 는 링크하지 않는다(파서는 Core STATIC 만 링크한다). 그래서 반사 몸통이 Core 대신 여기에 선다.
# include 방향: Foundation 은 Core 만 본다(타깃 가드 `foundation`). Core 는 Foundation 을 보지 않는다(가드 `core`, Config/Rules/Layers/TargetLayers.toml).
# ==============================================================================

# 소스 — 폴더의 .cpp 전부와 단위 테스트 짝(`Test/Unit/Foundation/`). 플랫폼 폴더는 구성의 표가 거른다(Core 와 같다).
sw_glob_source_tree(list_foundation_source RECURSE "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
sw_filter_configuration_sources(list_foundation_source)
if(NOT list_foundation_source)
	message(FATAL_ERROR "[Foundation] Source/Foundation 에 짓는 .cpp 가 없다")
endif()

# shortcut: 층 부분 하나로 짓는다(Core 처럼 층마다 나누지 않는다). Network 가 Compression 을 쓰는 방향은 아직 가드가 없다. 거꾸로 include 가 생기면 층 표를 두고 Core 처럼 가른다.
add_library(Foundation_objects OBJECT ${list_foundation_source})
set_target_properties(Foundation_objects PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	FOLDER "Source/Foundation"
)
sw_add_pch_entry_folder(Foundation_objects PRIVATE foundation "Foundation/pch.h")
sw_apply_target_layer_guard(Foundation_objects foundation) # 타깃 경계 — Foundation 은 Engine 과 그 위를 보지 못한다
target_link_libraries(Foundation_objects PUBLIC sw_public_source_includes)
target_link_libraries(Foundation_objects PUBLIC sw_third_party_includes)
if(NOT SW_STATIC_MODULES) # Engine 이 공유 라이브러리일 때만 내보낸다
	target_compile_definitions(Foundation_objects PRIVATE SW_EXPORTS)
endif()
# 오브젝트가 들어가는 이미지가 Engine 이라 로그 꼬리표 · 등록자 모듈 이름도 Engine 이다(Core 층 부분과 같다).
target_compile_definitions(Foundation_objects PRIVATE "SW_LOG_TAG=\"Engine\"" "SW_REGISTRAR_MODULE=\"Engine\"")
sw_configure_pch(Foundation_objects "${CMAKE_CURRENT_SOURCE_DIR}/pch.h")
sw_set_unity_build(Foundation_objects)
# 반사 헤더의 생성 코드는 Engine 의 반사 단계가 만들고 Engine 이 컴파일한다(`SCAN_DIRS`, Source/Engine/CMakeLists.txt 8) 의 까닭).
target_link_libraries(Foundation_objects PRIVATE sw_global_options)

message(STATUS "[Foundation] OBJECT - Engine shares the objects; ReflectionParser does not link Foundation")
