# ==============================================================================
# @file Source/Foundation/CMakeLists.txt
# @brief Core 바로 위 공용 기반(압축 · 네트워크 · 비동기 파일 읽기 · 반사 몸통)을 짓는 OBJECT 묶음
# @details
# 언리얼 Core → CoreUObject → Engine 의 CoreUObject 자리다. Core 층 부분처럼 한 번만 컴파일해 Engine 이 오브젝트를 가져가 Engine.dll(SW_API)로 내보낸다.
# ReflectionParser 는 링크하지 않는다(파서는 Core STATIC 만 링크한다). 그래서 반사 몸통이 Core 대신 여기에 선다.
# include 방향: Foundation 은 Core 만 본다(타깃 가드 `foundation`). 안쪽 폴더의 방향은 층 표(Config/Build/Layers/FoundationLayers.toml)를 린트 `layers` 가 본다. Core 는 Foundation 을 보지 않는다(가드 `core`, Config/Build/Layers/TargetLayers.toml).
# ==============================================================================

# 소스 — 폴더의 .cpp 전부와 단위 테스트 짝(`Test/Unit/Foundation/`). 플랫폼 폴더는 구성의 표가 거른다(Core 와 같다).
sw_glob_source_tree(list_foundation_source RECURSE "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
sw_filter_configuration_sources(list_foundation_source)
if(NOT list_foundation_source)
	sw_log(Module FATAL_ERROR "Foundation: Source/Foundation 에 짓는 .cpp 가 없다")
endif()

# 부분 하나로 짓는다(Core 처럼 층마다 나누지 않는다). 폴더 사이 include 방향은 층 표로 린트가 막으므로 부분을 나눌 까닭이 없다.
add_library(Foundation_objects OBJECT ${list_foundation_source})
set_target_properties(Foundation_objects PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	FOLDER "Source/Foundation"
)
sw_add_pch_entry_folder(Foundation_objects PRIVATE foundation "Foundation/pch.h")
target_link_libraries(Foundation_objects PUBLIC sw_public_source_includes)
target_link_libraries(Foundation_objects PUBLIC sw_third_party_includes)
if(NOT SW_STATIC_MODULES) # Engine 이 공유 라이브러리일 때만 내보낸다
	target_compile_definitions(Foundation_objects PRIVATE SW_EXPORTS)
endif()
# 오브젝트가 들어가는 이미지가 Engine 이라 로그 꼬리표 · 등록자 모듈 이름도 Engine 이다(Core 층 부분과 같다).
sw_set_target_identity(Foundation_objects MODULE Engine)
sw_configure_pch(Foundation_objects "${CMAKE_CURRENT_SOURCE_DIR}/pch.h")
sw_set_unity_build(Foundation_objects)
target_link_libraries(Foundation_objects PRIVATE sw_global_options)

# 반사 헤더의 생성 코드는 Engine 의 반사 단계가 만들고 Engine 이 컴파일한다(`SCAN_DIRS`, Source/Engine/CMakeLists.txt 8) 의 까닭).
# .cpp 의 생성 코드는 그 .cpp 를 짓는 이 타깃이 include 하므로 여기서 만든다(Engine 헤더를 쓰지 않는 `BELOW_ENGINE`). 반사 매크로가 있는 .cpp 가 없으면 아무것도 하지 않는다.
sw_add_reflection_step(Foundation_objects
	MODULE Engine
	BELOW_ENGINE
	EXCLUDE_REGEX "\\.h$"
)

# 오브젝트가 부르는 바깥 라이브러리 — 압축 코덱(zlib · LZ4 · Zstd, 헤더는 Compression/CompressionCodecInfo.cpp 만 include 한다) · 음성 대화 코덱(libopus,
# BSD. 헤더는 Compression/VoiceChatFormat.cpp 만 include 한다. 고지는 vcpkg copyright 를 third-party-notices 가 모은다) · 소켓(Winsock, Network).
# 오브젝트만 가져가는 Engine 에는 링크 의존이 따라가지 않으므로 타깃 하나(`sw_foundation_link_libraries`)에 모은다: Foundation_objects 는 include · 정의를 받고
# Engine 은 링크한다(Source/Engine/CMakeLists.txt 3)). 이름 목록(Core 의 `SW_CORE_LINK_LIBRARIES`)으로 넘기지 않는 까닭: find_package 의 임포트 타깃은
# 찾은 디렉터리에서만 보인다. INTERFACE 타깃의 링크 항목은 타깃을 만든 이 디렉터리에서 풀린다(ThirdParty 래퍼 `sw_add_vcpkg_package` 와 같은 방식).
# Core 는 압축 라이브러리에 기대지 않고(ICompressionCodec) ReflectionParser 는 Foundation 을 링크하지 않으므로 파서가 끌고 가지 않는다.
sw_find_compression_libraries(list_compression_library)
find_package(Opus CONFIG REQUIRED)
add_library(sw_foundation_link_libraries INTERFACE)
target_link_libraries(sw_foundation_link_libraries INTERFACE ${list_compression_library} Opus::opus)
if(WIN32)
	target_link_libraries(sw_foundation_link_libraries INTERFACE ws2_32)
endif()
target_link_libraries(Foundation_objects PRIVATE sw_foundation_link_libraries)

sw_log(Module STATUS "Foundation: OBJECT - Engine shares the objects; ReflectionParser does not link Foundation")
