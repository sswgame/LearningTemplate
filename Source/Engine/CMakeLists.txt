# ==============================================================================
# @file Source/Engine/CMakeLists.txt
# @brief Engine 라이브러리 — 소스 목록 · 타깃(ABI 다이제스트 · PCH · 내보내기) · 서드파티 링크 · RHI · 시스템 라이브러리 · 유니티 · 리플렉션 코드젠 · Jolt 오브젝트
# @details
# 폴더(Common/Reflection/...)는 소스를 나눠 두기 위한 것이고, 모듈 사이의
# 순환 참조(Reflection <-> Graphics 등) 때문에 하나의 라이브러리로 링크한다
# (Dev 는 SHARED, Shipping 은 STATIC).
# 절의 순서가 링크 · 소스 순서다. Jolt 오브젝트 · 층 부분은 Engine 설정을 이 파일이 끝날 때 받는다(DEFER).
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) 라이브러리 종류 · 소스 목록
# 동적 모듈 구성(데스크톱 Dev): SHARED / 정적 모듈 구성(SW_STATIC_MODULES — Shipping · 웹 · Android 개발): STATIC
# RHI MODULE 엔트리(백엔드 폴더의 Module/)와 백엔드 장치 .cpp 는 항상 Engine GLOB 에서 뺀다(장치 소스는 cmake/Modules/Build/RHIBackends.cmake 가 백엔드 폴더로 안다).
# Dev 는 RHI_* MODULE 이, Shipping 은 아래 5) 가 고른 백엔드 하나를 같은 함수로 가져다 짓는다.
# ------------------------------------------------------------------------------
sw_glob_source_tree(list_engine_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
# Jolt 백엔드 소스(`World/Physics/Jolt/` 바로 아래 .cpp)는 EngineJolt_objects 가 짓는다(아래 9) — 같은 목록 하나로 빼고 넣는다.
sw_glob_source_tree(jolt_backend_sources "${CMAKE_CURRENT_SOURCE_DIR}/World/Physics/Jolt/*.cpp")
list(REMOVE_ITEM list_engine_source ${jolt_backend_sources})

# 플랫폼 폴더(`Windows/` · `Linux/` · `Android/` · `Web/`)는 그 플랫폼에서만 짓는다(Core · DevTools 와 같은 규칙) — 파일 안 플랫폼 `#if` 로 빈 TU 를
# 모든 플랫폼에서 컴파일하지 않는다(언리얼 UBT 가 `Windows/` · `Linux/` 폴더를 플랫폼마다 고르는 것과 같다). 전용 서버의 차이도 폴더가 맡는다 —
# 서버가 짓지 않는 폴더(`SW_EXCLUDED_ENGINE_FOLDERS` — 창 · 입력의 `Linux/` 포함)와 서버만 짓는 `Headless/`(아래).
# 같은 표(`sw_filter_configuration_sources`)가 대상 전용 폴더와 배포의 개발 전용 소스도 뺀다. 서버 전용 소스(`Server` — 운영 HTTP 끝점 · 관리 채널 ·
# 서버 서비스 레지스트리, `Config/Server` — 서버 비밀)는 클라이언트 구성이, 클라이언트 전용 소스(`Client/`)는 전용 서버가 짓지 않는다(헤더는 가드 `clientbuild` · `serverbuild`).
# 렌더러에 기대는 감시 값 · 조건은 `Client/` 가 아니라 렌더러 폴더 안 주인 곁에 둔다(서버는 `Renderer` 를 통째로 짓지 않는다).
sw_filter_configuration_sources(list_engine_source)

# RHI 백엔드 장치 소스와 진입 파일(`Module/ModuleEntry.cpp`)은 Engine 이 짓지 않는다 — Dev 는 RHI_* 모듈이, Shipping 은 아래 5) 가 고른 하나를 가져간다(백엔드 표 RHIBackends.cmake).
sw_get_all_rhi_backend_sources(list_rhi_backend_source)
list(REMOVE_ITEM list_engine_source ${list_rhi_backend_source})
# 백엔드 한 벌의 단위 테스트(`Test/Unit/Engine/Rendering/Graphics/RHI/<백엔드 폴더>/`)는 그 백엔드 API 헤더(vulkan.h …)를 포함한다 — 백엔드 모듈이 꺼진 구성(웹의 Vulkan · 전용 서버)은 짓지 않는다.
# 테스트는 nogpu 단위 실행(Engine)에 들어야 돌므로 백엔드 모듈이 아니라 Engine 이 짓고, 켜짐만 백엔드 모듈을 따른다.
foreach(rhi_backend_name IN LISTS SW_RHI_BACKEND_NAMES)
	get_property(rhi_backend_active GLOBAL PROPERTY SW_MODULE_${SW_RHI_BACKEND_${rhi_backend_name}_MODULE}_ACTIVE)
	if(NOT rhi_backend_active)
		sw_remove_excluded_sources(list_engine_source "/Test/Unit/Engine/Rendering/Graphics/RHI/${SW_RHI_BACKEND_${rhi_backend_name}_SOURCE_FOLDER}/")
	endif()
endforeach()

# 글자의 양방향 수준 · 기본 셰이퍼 몸통은 구성이 한쪽만 짓는다 — 켜면 `Text/Backend` 의 HarfBuzz · SheenBidi 파일, 끄면 `SimpleTextBidi.cpp`(패키지 링크는 아래 4).
if(SW_ENABLE_COMPLEX_TEXT)
	sw_remove_excluded_sources(list_engine_source "/Source/Engine/Text/SimpleTextBidi\\.cpp$")
else()
	sw_remove_excluded_sources(list_engine_source "/Source/Engine/Text/Backend/(HarfBuzzTextShaper|SheenBidiTextBidi)\\.cpp$")
endif()

# 자동화 실행기(실행기 · 세션 · 판정 · 보고 · 시나리오 녹화)는 엔진에 없다 — 개발 도구 `Dev/Tools/Client/Automation` 이 짓는다(배포 · 전용 서버는 짓지 않는다).
# 엔진에 남는 것은 배포 런타임이 쓰는 것이다: `AutomationReadiness`(렌더러가 낸다).
# 감시 값 형식(`AutomationWatchValue.h`)과 감시 값 등록 · 읽기(질의 · 대상 고르기), 단계 · 차단 조건 등록 표, 시나리오 형식 · 단계 문맥 · 단계 인자 · 임시 폴더 · 시한 · 자동 플레이 등록과 실행기만 쓰는 것은 `Dev/Engine/` 에 있다.
# 게임은 `Dev/` · 테스트 소스만 EngineDev 를 본다(TargetLayers `[devAllow]`). 다른 런타임 파일이 그 헤더에 닿으면 린트 `layers` 가 막는다.

# 전용 서버가 짓지 않는 엔진 폴더(`Renderer/` 등 — `SW_EXCLUDED_ENGINE_FOLDERS`)도 위 구성의 표가 소스와 리플렉션 입력에서 뺀다(ExcludedSources.cmake 의 `SW_SERVER_EXCLUDED_SOURCE_PATTERNS`).
# 그 폴더의 헤더는 타깃 가드 `serverbuild` 가 막는다(서버는 `IEngineRenderer` 만 본다).
foreach(excluded_folder IN LISTS SW_EXCLUDED_ENGINE_FOLDERS)
	sw_log(Module STATUS "Engine: ${SW_TARGET_TYPE} target: Engine/${excluded_folder} is not built")
endforeach()

# 오디오를 짓는 구성(클라이언트 · 에디터)은 플랫폼 장치 백엔드(`Audio/<플랫폼>/*AudioBackend.cpp`)를 정확히 하나 담는다 — 없으면 기동에서 `AudioSubsystem::create` 가
# 치명 오류로 섰다(감사 P0-11). 구성에서 멈춰 빌드 오류로 옮긴다. 언리얼 AudioMixer 는 플랫폼마다 백엔드 모듈이 있고 없는 플랫폼은 패키징 대상이 아니다.
if(NOT "Audio" IN_LIST SW_EXCLUDED_ENGINE_FOLDERS)
	set(list_audio_backend_source ${list_engine_source})
	list(FILTER list_audio_backend_source INCLUDE REGEX "/Source/Engine/Audio/[^/]+/[^/]+AudioBackend\\.cpp$")
	list(LENGTH list_audio_backend_source audio_backend_count)
	if(NOT audio_backend_count EQUAL 1)
		sw_log(Module FATAL_ERROR "Engine: ${CMAKE_SYSTEM_NAME} ${SW_TARGET_TYPE} target builds ${audio_backend_count} audio device backends (need exactly one): ${list_audio_backend_source}\n"
			"Add Source/Engine/Audio/<Platform>/<Name>AudioBackend.cpp for this platform (Windows XAudio2, Linux ALSA, Android AAudio, Web AudioWorklet exist).")
	endif()
endif()

# 창 없는 서버의 창 · 입력 · 클립보드(`Window/Headless` · `Input/Headless`)는 전용 서버 구성만 짓는다 — 자리는 TargetFolders.json 의 `_dedicatedServerOnlyFolders` 이고
# 위 구성의 표가 거른다. 구성으로 파일 안을 가르지 않고(그런 매크로는 없다 — `BuildConfig.h`) 폴더째 고른다(언리얼 `UE_SERVER` 대신 모듈 · 폴더를 빼는 쪽과 같다).

# 개발 · 배포 차이가 값뿐인 곳은 `build::kShipping`(Core/Base/BuildConfig.h)을 읽는다 — 규칙은 docs/agents/CppStyle.md "Build configuration switches".

# ------------------------------------------------------------------------------
# 2) 층 — 파일마다 층(Config/Build/Layers/EngineLayers.toml → configure 가 EngineLayers.cmake 로)을 정하고, 층의 .cpp 는 아래 10) 의
#    층 부분(`EngineLayer<N>`)이 짓는다. Engine 타깃 자신은 헤더 · 리플렉션 산출물 · Core/Jolt 오브젝트만 든다.
# ------------------------------------------------------------------------------
sw_split_layer_sources(Engine list_engine_source)

# ------------------------------------------------------------------------------
# 3) Engine 타겟 — ABI 다이제스트 · include 전파 · 정의 · PCH · Core OBJECT 재사용 · 내보내기
# Core 소스는 한 번만 컴파일. 동일 .obj를 Engine에 넣어
# Dev에서 App/Editor가 Engine.dll로부터 FileUtil/Logger를 dllimport
# ReflectionParser는 Core STATIC만 링크해 Engine.dll 순환을 피함
# ------------------------------------------------------------------------------
sw_add_engine_library(Engine
	EXPORTS ENGINE
	FOLDER "Source/Engine"
	SOURCES ${list_engine_source}
	LINK_PUBLIC sw_public_source_includes
	DEFINITIONS SW_ENGINE_INTERNAL
)
sw_enable_undefined_template_error(Engine) # `.inl` 누락을 링크가 아니라 컴파일에서 — 층 부분 · Jolt 오브젝트도 이 옵션을 복사한다

# 핫 리로드 ABI 다이제스트 — Engine 이 자기 헤더 지문을 박는다(`Engine/Base/Module/EngineABIUtil.cpp`). 모듈도 같은 값을 박는다.
sw_define_engine_abi_digest()
add_dependencies(Engine SwEngineABIDigest)
target_include_directories(Engine PRIVATE "${SW_GENERATED_DIR}/engineabi")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Base/Module/EngineABIUtil.cpp" PROPERTIES
	OBJECT_DEPENDS "${SW_ENGINE_ABI_DIGEST_HEADER}"
)

# 쿠커 코드 지문 — 쿠킹 재사용 판단의 입력을 소스 내용에서 산출한다(`Engine/Data/Content/CookCodeDigest.h`). 엔진 소스 어디가 바뀌어도 돌지만 결과가 같으면 파일을 다시 쓰지 않는다.
sw_glob_source_tree(cook_code_inputs RECURSE
	"${CMAKE_SOURCE_DIR}/Source/Engine/*.h"
	"${CMAKE_SOURCE_DIR}/Source/Engine/*.hpp"
	"${CMAKE_SOURCE_DIR}/Source/Engine/*.cpp"
	"${CMAKE_SOURCE_DIR}/Source/Engine/*.inl"
	"${CMAKE_SOURCE_DIR}/Source/Engine/*.xxx"
	"${CMAKE_SOURCE_DIR}/Source/Foundation/*.h" # 반사 몸통 · 압축이 Foundation 에 있다
	"${CMAKE_SOURCE_DIR}/Source/Foundation/*.cpp"
	"${CMAKE_SOURCE_DIR}/Source/Foundation/*.xxx"
	"${CMAKE_SOURCE_DIR}/Source/Dev/Engine/*.h" # 쿠킹 변환 표 · 수면 굽기는 EngineDev 에 있다
	"${CMAKE_SOURCE_DIR}/Source/Dev/Engine/*.cpp"
	"${CMAKE_SOURCE_DIR}/Source/Dev/Tools/Cook/*.h" # 쿠커는 DevTools 에 있다 — 지문은 소스 글만 읽는다
	"${CMAKE_SOURCE_DIR}/Source/Dev/Tools/Cook/*.cpp"
)
file(GLOB_RECURSE cook_build_inputs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/cmake/Toolchain/*.cmake") # 컴파일 플래그(소스 트리 색인 밖) — 생성기가 모든 쿠커 지문에 섞는다
set(cook_code_header "${SW_GENERATED_DIR}/engineabi/CookCodeDigest.gen.h")
# 쿠커 도구 판은 쿠킹하는 쪽의 vcpkg 기록이다 — 교차 빌드는 호스트 빌드의 것(HostTools.cmake), 아니면 이 빌드의 것.
if(CMAKE_CROSSCOMPILING)
	set(cook_vcpkg_status "${SW_HOST_VCPKG_STATUS}")
	set(cook_vcpkg_triplet "${SW_HOST_VCPKG_TRIPLET}")
else()
	set(cook_vcpkg_status "${VCPKG_INSTALLED_DIR}/vcpkg/status")
	set(cook_vcpkg_triplet "${VCPKG_TARGET_TRIPLET}")
endif()
add_custom_command(
	OUTPUT "${cook_code_header}"
	COMMAND "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_SOURCE_DIR}/Scripts" cook-code-digest
		--root "${CMAKE_SOURCE_DIR}" --inputs "${CMAKE_SOURCE_DIR}/Config/Build/CookCodeInputs.json"
		--vcpkg-status "${cook_vcpkg_status}" --vcpkg-triplet "${cook_vcpkg_triplet}" --out "${cook_code_header}"
		--cache "${SW_INTERMEDIATE_DIR}/EngineABI/CookCodeDigest.cache.json" # 파일 지문 캐시 — 바뀐 소스만 다시 읽는다
	DEPENDS ${cook_code_inputs} ${cook_build_inputs} "${CMAKE_SOURCE_DIR}/vcpkg.json" "${CMAKE_SOURCE_DIR}/Config/Build/CookCodeInputs.json" "${cook_vcpkg_status}"
		"${CMAKE_SOURCE_DIR}/Scripts/generators/build_steps.py" "${CMAKE_SOURCE_DIR}/Scripts/generators/third_party_notices.py" "${CMAKE_SOURCE_DIR}/vcpkg.json"
	COMMENT "Hashing cooker code"
	VERBATIM
)
add_custom_target(SwCookCodeDigest DEPENDS "${cook_code_header}")
set_target_properties(SwCookCodeDigest PROPERTIES FOLDER "CMakePredefinedTargets")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Data/Content/CookCodeDigest.cpp" PROPERTIES OBJECT_DEPENDS "${cook_code_header}")

# 클라이언트 전용 형식 이름 표(`ClientOnlyTypeTable`) — 전용 서버로 선 프로세스만 쓴다(서버 구성은 클라이언트 코드를 짓지 않고, 개발 구성의 Server 는 클라이언트 모듈을 올리지 않아 그 형식을 모른다).
# 클라이언트 전용 소스의 헤더에서 빌드가 C++ 헤더로 만들어 Engine 이미지에 굽는다(실행 파일 옆 날 파일이 아니라 이미지와 표가 어긋나지 않는다 — 쿠커 코드 지문과 같은 길).
# 헤더 고르기는 전용 서버 구성이 소스를 거르는 목록 그대로다(`SW_SERVER_EXCLUDED_SOURCE_PATTERNS` — ExcludedSources.cmake, 테스트 폴더는 뺀다). 언리얼이 쿠킹 때 서버에서 뺄 클래스 목록을 내는 자리와 같다.
# .cpp 안의 리플렉션 형식(`<이름>.cpp.gen.inl` 로 등록한다)도 든다. .cpp 는 매크로가 있는 것만 넘긴다. 클라이언트 .cpp 를 고칠 때마다 표를 다시 쓰지 않게 하려는 것이고,
# 매크로가 새로 생긴 .cpp 는 리플렉션 후보 검사(`sw_add_reflection_candidate_check_internal`)가 다시 구성하게 한다. 클라이언트 타깃은 표를 쓰지 않아 빈 표를 굽는다.
set(list_client_only_header "")
if(NOT SW_TARGET_TYPE STREQUAL "Client")
	sw_get_reflection_input_globs(list_reflection_input_glob "${CMAKE_SOURCE_DIR}/Source")
	sw_glob_source_tree(list_source_header RECURSE ${list_reflection_input_glob})
	# 패턴마다 목록을 한 번에 거른다 — 파일 × 패턴의 if 는 수만 번이 돈다.
	list(FILTER list_source_header EXCLUDE REGEX "${SW_TEST_SOURCE_REGEX}")
	sw_escape_regex(source_dir_regex "${CMAKE_SOURCE_DIR}")
	list(TRANSFORM list_source_header REPLACE "^${source_dir_regex}/" "/") # 목록의 정규식은 저장소 기준 경로(`/Source/…`)에 맞는다
	set(list_client_only_path "")
	foreach(pattern IN LISTS SW_SERVER_EXCLUDED_SOURCE_PATTERNS)
		set(list_match ${list_source_header})
		list(FILTER list_match INCLUDE REGEX "^${pattern}")
		list(APPEND list_client_only_path ${list_match})
	endforeach()
	list(REMOVE_DUPLICATES list_client_only_path)
	list(SORT list_client_only_path)
	list(TRANSFORM list_client_only_path PREPEND "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE list_client_only_header)
	# 헤더는 매크로가 없어도 넘긴다 — 구성 뒤에 매크로가 생긴 헤더도 표에 든다(헤더를 다 넘기는 리플렉션 단계가 있어 후보 검사가 지켜보지 않는 헤더가 있다).
	set(list_plain_source ${list_client_only_header})
	list(FILTER list_plain_source INCLUDE REGEX "\\.cpp$")
	sw_filter_files_with_line(list_reflected_source REFLECTION_MACRO_LINE_PATTERN ${list_plain_source})
	if(list_reflected_source)
		list(REMOVE_ITEM list_plain_source ${list_reflected_source})
	endif()
	if(list_plain_source)
		list(REMOVE_ITEM list_client_only_header ${list_plain_source})
	endif()
endif()
set(client_only_header_list "${SW_INTERMEDIATE_DIR}/Reflection/ClientOnlyTypeHeaders.list")
sw_write_lines_if_changed("${client_only_header_list}" "${list_client_only_header}")
set(client_only_names_header "${SW_GENERATED_DIR}/engineabi/ClientOnlyTypeNames.gen.h")
add_custom_command(
	OUTPUT "${client_only_names_header}"
	COMMAND "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_SOURCE_DIR}/Scripts" client-only-types --headers "${client_only_header_list}" --output "${client_only_names_header}"
	DEPENDS ${list_client_only_header} "${client_only_header_list}" "${CMAKE_SOURCE_DIR}/Scripts/generators/build_steps.py"
	COMMENT "Collecting client-only type names"
	VERBATIM
)
add_custom_target(SwClientOnlyTypeNames DEPENDS "${client_only_names_header}")
set_target_properties(SwClientOnlyTypeNames PROPERTIES FOLDER "CMakePredefinedTargets")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/World/Object/GameObject/Serialization/ObjectStateSerializer.cpp" PROPERTIES OBJECT_DEPENDS "${client_only_names_header}")

# 카탈로그 키 표(`DataCatalogReferenceRules::load`) — `CatalogKey<Tag>` 칸이 가리키는 카탈로그 원소를 C++ 선언과 카탈로그 읽기 코드에서 만들어 Engine 이미지에 굽는다. 쿠킹은 게임 모듈을 올리기 전에 돌아
# 리플렉션을 볼 수 없다. 표가 구성마다 달라지지 않게 짓지 않는 모듈의 소스도 모두 넘긴다. 표에 닿지 않는 편집은 생성기가 지문으로 건너뛴다.
sw_glob_source_tree(list_catalog_key_source RECURSE "${CMAKE_SOURCE_DIR}/Source/*.h" "${CMAKE_SOURCE_DIR}/Source/*.cpp")
list(FILTER list_catalog_key_source EXCLUDE REGEX "${SW_TEST_SOURCE_REGEX}")
sw_escape_regex(source_dir_regex "${CMAKE_SOURCE_DIR}")
list(TRANSFORM list_catalog_key_source REPLACE "^${source_dir_regex}/" "" OUTPUT_VARIABLE list_catalog_key_path)
set(catalog_key_source_list "${SW_INTERMEDIATE_DIR}/EngineABI/CatalogKeySources.list")
sw_write_lines_if_changed("${catalog_key_source_list}" "${list_catalog_key_path}")
set(catalog_key_header "${SW_GENERATED_DIR}/engineabi/CatalogKeyTable.gen.h")
add_custom_command(
	OUTPUT "${catalog_key_header}"
	COMMAND "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_SOURCE_DIR}/Scripts" catalog-key-table --sources "${catalog_key_source_list}" --output "${catalog_key_header}"
		--cache "${SW_INTERMEDIATE_DIR}/EngineABI/CatalogKeyTable.cache.json" # 파일 지문 캐시 — 바뀐 소스만 다시 읽는다
	DEPENDS ${list_catalog_key_source} "${catalog_key_source_list}" "${CMAKE_SOURCE_DIR}/Scripts/generators/catalog_key_table.py"
		"${CMAKE_SOURCE_DIR}/Scripts/generators/generator_output.py" "${CMAKE_SOURCE_DIR}/Scripts/common/reflection_schema.py" "${CMAKE_SOURCE_DIR}/Scripts/common/cpp_text.py"
	COMMENT "Collecting catalog key rows"
	VERBATIM
)
add_custom_target(SwCatalogKeyTable DEPENDS "${catalog_key_header}")
set_target_properties(SwCatalogKeyTable PROPERTIES FOLDER "CMakePredefinedTargets")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Data/Serialization/Inherit/DataCatalogReferenceRules.cpp" PROPERTIES OBJECT_DEPENDS "${catalog_key_header}")

# 상속 합치기 규칙 표(`DataInheritanceSchema::findDeclared`) — 리플렉션 형식마다의 규칙을 선언에서 만들어 Engine 이미지에 굽는다. 위 표와 같은 까닭으로 같은 소스 목록을 넘긴다.
set(inheritance_rule_header "${SW_GENERATED_DIR}/engineabi/InheritanceRuleTable.gen.h")
add_custom_command(
	OUTPUT "${inheritance_rule_header}"
	COMMAND "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_SOURCE_DIR}/Scripts" inheritance-rule-table --sources "${catalog_key_source_list}" --output "${inheritance_rule_header}"
		--cache "${SW_INTERMEDIATE_DIR}/EngineABI/InheritanceRuleTable.cache.json"
	DEPENDS ${list_catalog_key_source} "${catalog_key_source_list}" "${CMAKE_SOURCE_DIR}/Scripts/generators/inheritance_rule_table.py"
		"${CMAKE_SOURCE_DIR}/Scripts/generators/generator_output.py" "${CMAKE_SOURCE_DIR}/Scripts/common/reflection_schema.py" "${CMAKE_SOURCE_DIR}/Scripts/common/cpp_text.py"
	COMMENT "Collecting inheritance merge rules"
	VERBATIM
)
add_custom_target(SwInheritanceRuleTable DEPENDS "${inheritance_rule_header}")
set_target_properties(SwInheritanceRuleTable PROPERTIES FOLDER "CMakePredefinedTargets")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Data/Serialization/Inherit/DataInheritance.cpp" PROPERTIES OBJECT_DEPENDS "${inheritance_rule_header}")
set(list_engine_header_step SwCookCodeDigest SwClientOnlyTypeNames SwCatalogKeyTable SwInheritanceRuleTable) # 리플렉션 파서(8)도 기다린다
add_dependencies(Engine ${list_engine_header_step}) # 네 헤더를 읽는 층 부분이 이 의존을 그대로 받는다(sw_copy_owner_compile_settings)

# `Source/Engine` 자체는 include 경로가 아니다 — `#include "pch.h"` 만 진입 헤더로 푼다(소비하는 타깃 모두가 받는다).
sw_add_pch_entry_folder(Engine PUBLIC engine "Engine/pch.h")
# 셰이더 바인딩 계약(binding_slots.hlsli)은 HLSL 과 C++ 가 같은 파일을 읽는다. ShaderBindingSlots.h 가 include 한다.
target_include_directories(Engine PUBLIC "${CMAKE_SOURCE_DIR}/Content/engine/resource/shaders")

target_sources(Engine PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/../sw.natvis"
)

# Core 의 OBJECT 들(층 부분 `Core_layer<N>_objects`) — 목록은 Core 의 `SW_CORE_OBJECTS` 속성이다(Source/Core/CMakeLists.txt).
get_target_property(list_core_objects Core SW_CORE_OBJECTS)
if(NOT list_core_objects)
	sw_log(Module FATAL_ERROR "Engine: Core 의 SW_CORE_OBJECTS 속성이 비었다 — Source/Core 를 먼저 add_subdirectory 해야 한다")
endif()
foreach(core_objects IN LISTS list_core_objects)
	target_sources(Engine PRIVATE $<TARGET_OBJECTS:${core_objects}>)
	add_dependencies(Engine ${core_objects})
endforeach()
# Foundation 의 OBJECT(Source/Foundation/CMakeLists.txt)도 같은 방식으로 Engine 이미지에 든다. 파서는 Core 만 링크하므로 Foundation 은 Engine 만 가져간다.
if(NOT TARGET Foundation_objects)
	sw_log(Module FATAL_ERROR "Engine: Foundation_objects 가 없다 — Source/Foundation 을 Engine 보다 먼저 add_subdirectory 해야 한다")
endif()
target_sources(Engine PRIVATE $<TARGET_OBJECTS:Foundation_objects>)
add_dependencies(Engine Foundation_objects)
# 오브젝트만 가져오면 링크 의존이 따라오지 않는다. 그 오브젝트가 부르는 라이브러리(압축 · 음성 코덱 · Winsock)는 Foundation 이 모아 둔 타깃으로 링크한다.
target_link_libraries(Engine PRIVATE sw_foundation_link_libraries)
# 그 오브젝트가 부르는 라이브러리(Windows 시스템 라이브러리 · 고른 힙 백엔드) — 오브젝트만으로는 링크 의존이 따라오지 않는다.
get_target_property(list_core_link_library Core SW_CORE_LINK_LIBRARIES)
if(list_core_link_library)
	target_link_libraries(Engine PRIVATE ${list_core_link_library})
endif()

# ------------------------------------------------------------------------------
# 4) 서드파티 링크 — 서드파티 물리 · 애니메이션 · 프로파일러 · 내비 · 글꼴 라이브러리를 링크하는 곳은 이 파일 하나다.
# 헤더는 각 백엔드 폴더에서만 include 한다 — 다른 코드와 다른 타깃은 엔진 인터페이스만 본다.
# ThirdParty include/link 는 PRIVATE 로 둔다. Engine 밖으로 헤더가 노출되지 않게 해 C-ABI 격리를 유지한다.
# ------------------------------------------------------------------------------
# 애니메이션 압축(ACL · RTM, 헤더만). 헤더는 `Animation/Codec/ACL/` 에서만 include 한다 — 코덱 인터페이스(`IAnimationCodec.h`) 뒤에 감춘다.
target_link_libraries(Engine PRIVATE acl)
# OGG Vorbis 디코드(stb_vorbis, 헤더만). `Audio/Asset/AudioVorbisDecoder.cpp` 한 곳에서만 include 한다.
# 그 파일은 유니티 묶음에서 뺀다 — stb_vorbis 의 짧은 매크로(`L` · `C` · `R` · `CHECK` …)와 전역 정적 함수가 뒤에 묶인 TU 로 샌다.
target_link_libraries(Engine PRIVATE stb)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Audio/Asset/AudioVorbisDecoder.cpp" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
# 메시 단순화 · 메시렛 경계(meshoptimizer). include 는 조립 캐릭터 LOD(`World/Character/Fit/CharacterLODSettings.cpp`)와 메시렛 경계
# (`Rendering/Graphics/Mesh/MeshletSet.cpp`) 두 곳뿐이다(에디터 임포터도 같은 라이브러리).
target_link_libraries(Engine PRIVATE meshoptimizer)

if(TARGET sw_third_party_includes)
	target_link_libraries(Engine PRIVATE sw_third_party_includes)
endif()

# 물리 백엔드 — Jolt(3D) · Box2D(2D). 헤더는 World/Physics/Jolt · World/Physics/Box2D 에서만 include 한다.
# Jolt 임포트 타깃은 사용 요건으로 AVX2 같은 대상 기능(-mavx2 ...)과 JPH_* 정의를 싣는다. 그대로 링크하면 **Engine 의 모든 TU**
# 가 AVX2 로 컴파일된다. 링크만 받고($<LINK_ONLY:>), 정의 · 옵션은 Jolt 백엔드 소스에만 붙인다 — 그 소스는 Engine 이 아니라
# 자기 PCH 를 가진 OBJECT 라이브러리 `EngineJolt_objects` 가 짓는다(아래 9)).
# Box2D 는 BOX2D_DLL 정의 하나뿐이라 그대로 PRIVATE 로 링크한다. 개발(x64-windows)은 둘 다 DLL 로 `Bin/ThirdParty` 에 모이고 배포(static-md)는 정적 링크다.
target_link_libraries(Engine PRIVATE $<LINK_ONLY:joltphysics> box2d)

# Tracy 는 개발 도구(DevTools.dll)가 링크한다 — 엔진은 출력 인터페이스(`IProfilerBackend`)만 안다(Source/Dev/Tools/CMakeLists.txt).

# 내비메시 백엔드 — Recast & Detour(정적 라이브러리, 굽기 · 질의 · 군중). 헤더는 World/Navigation/Recast 에서만 include 한다(INavMesh · INavCrowd 뒤).
target_link_libraries(Engine PRIVATE recastnavigation)
# 글자 래스터화 — FreeType(x64-windows 는 freetype.dll, 리눅스는 정적). 헤더는 Text/Backend 에서만 include 한다(Engine/Text/IFontRasterizer.h 뒤).
target_link_libraries(Engine PRIVATE freetype)
# 복합 문자 셰이핑 — HarfBuzz(ITextShaper 뒤) + SheenBidi(TextBidi 의 수준 뒤). 헤더는 Text/Backend 에서만 include 한다.
# 구현 소스는 위 1) 이 고른다. 켜면 두 패키지가 필수다(ThirdParty/harfbuzz · sheenbidi).
if(SW_ENABLE_COMPLEX_TEXT)
	target_link_libraries(Engine PRIVATE harfbuzz sheenbidi)
	# PUBLIC — 테스트만 읽는다. 이 빌드의 셰이퍼를 알고 기대값을 고른다(TestTextShaper · TestComplexShaping).
	target_compile_definitions(Engine PUBLIC SW_TEXT_COMPLEX_SHAPING)
	sw_log(Module STATUS "Engine: Complex text shaping enabled (HarfBuzz + SheenBidi)")
endif()

# ------------------------------------------------------------------------------
# 5) RHI 링크 — Shipping 은 백엔드 하나를 Engine 에 정적 링크, Dev 는 RHI_* MODULE 을 런타임에 로드
# 전용 서버 배포본은 RHI 백엔드를 하나도 링크하지 않는다(기동 표의 RHI 단계가 서버에서 돌지 않는다) — 백엔드 소스는 모두 "이 구성이 짓지 않는다".
# Dev 서버는 RHI_* 모듈을 매니페스트(`_listTarget: ["Client"]`)가 끈다.
# ------------------------------------------------------------------------------
if(SW_STATIC_MODULES AND SW_TARGET_TYPE STREQUAL "Server")
	sw_log(Module STATUS "Engine: Dedicated server: no RHI backend linked")
	sw_declare_excluded_sources(${list_rhi_backend_source})
elseif(SW_STATIC_MODULES) # 정적 모듈 구성(배포 · 웹 · Android 개발) — 백엔드 하나(SW_SHIPPING_RHI_BACKEND)를 Engine 에 링크한다
	# 이름 · 별칭은 쿠킹 표(`Config/Build/CookContract.json` `rhi_backends`)가 풀고, 이 플랫폼에 없는 백엔드면 구성을 세운다(sw_resolve_shipping_rhi_backend).
	# 주의: 여기서 백엔드를 못 고른 채 지나가면 Engine 은 백엔드 없이 링크되고 실행에서야 "백엔드 없음" 으로 진다(실행하면 등록표가 "백엔드 없음 · 있는 것" 을 알린다).
	sw_resolve_shipping_rhi_backend("${SW_SHIPPING_RHI_BACKEND}" shipping_backend)
	# EngineConfig 가 다른 백엔드를 고르면 알린다 — 배포본은 링크한 하나만 띄운다.
	# `_defaultRHI` 는 선택 키다 — 기본값과 다를 때만 적는다(정본은 쿠킹 표).
	sw_read_optional_json_value(engine_config_rhi "${CMAKE_SOURCE_DIR}/${SW_FILE_RUNTIME_ENGINE_CONFIG}" _window _defaultRHI)
	if(DEFINED engine_config_rhi AND NOT engine_config_rhi STREQUAL shipping_backend)
		sw_log(Module WARNING "${SW_FILE_RUNTIME_ENGINE_CONFIG} picks _defaultRHI='${engine_config_rhi}' but Shipping links only '${shipping_backend}'")
	endif()

	sw_log(Module STATUS "Engine: Shipping monolithic RHI backend: ${shipping_backend}")
	sw_get_rhi_backend_sources(${shipping_backend} list_shipping_rhi_source)
	sw_get_rhi_backend_entry_source(${shipping_backend} shipping_rhi_entry)
	target_sources(Engine PRIVATE ${list_shipping_rhi_source} ${shipping_rhi_entry}) # 진입 파일이 백엔드를 등록표에 올린다(정적 등록자)
	target_link_libraries(Engine PUBLIC ${SW_RHI_BACKEND_${shipping_backend}_GRAPHICS_LIBS})
	target_compile_definitions(Engine PUBLIC ${SW_RHI_BACKEND_${shipping_backend}_SHIPPING_DEFINE})

	# 고르지 않은 백엔드는 이 구성에서 아무도 짓지 않는다 — 소스 검사 게이트가 알도록 적는다.
	set(list_excluded_rhi_source ${list_rhi_backend_source})
	list(REMOVE_ITEM list_excluded_rhi_source ${list_shipping_rhi_source} "${shipping_rhi_entry}")
	sw_declare_excluded_sources(${list_excluded_rhi_source})
endif()

# ------------------------------------------------------------------------------
# 6) Windows 시스템 라이브러리 — Engine 자신이 쓰는 것(셰이더 컴파일러 · Media Foundation GUID · OLE 자동화 · UI Automation). Core 가 쓰는 것은 3) 의 `SW_CORE_LINK_LIBRARIES` 로 온다.
#    지연 로드(/DELAYLOAD)는 쓰지 않는다:
#    없을 수 있는 DLL(Media Foundation — Windows N · XAudio2)은 쓰는 쪽이 LoadLibrary + 함수 표로 올리므로 import 라이브러리를 링크하지 않는다
#    (`XAudio2AudioBackend.cpp`). d3dcompiler_47 은 Windows 8.1 부터 System32 에 늘 있어 일반 import 다(DX 백엔드 모듈도 그렇다).
# ------------------------------------------------------------------------------
if(WIN32)
	target_link_libraries(Engine PRIVATE
		d3dcompiler.lib
		mfuuid.lib
		oleaut32.lib
		uiautomationcore.lib
	)
endif()

# ------------------------------------------------------------------------------
# 7) Unity — 제외 목록이 **없다.** 그게 정상이고, 다시 만들지 말 것
#
# **유니티 제외 목록을 다시 만들지 말 것** — 목록은 TU 를 나눌 때마다 같이 고쳐야 하는 자리가 되고, 빠뜨려도 Ninja-* 프리셋은
# 유니티가 꺼져 있어 CI 에서만 터진다.
#
# "익명 네임스페이스가 합쳐져 이름이 부딪친다" 는 **이름 규칙으로 막혀 있다**. 익명 네임스페이스의 도우미는
# 클래스가 아니라 **TU 이름**을 딴다(`ShaderCompilerInternal` 등, docs/agents/CppStyle.md "Helpers"). 이름 규칙이 그것을 정한다.
#
# 다시 넣고 싶어지면 먼저 `SW_ENABLE_UNITY_BUILD` 를 켠 빌드로 **무엇이 실제로 부딪치는지** 보고, 목록이 아니라 그 이름을 고칠 것.
#
# 매크로는 이름 규칙으로 못 막는다. X11 을 include 하는 .cpp(`Convex` · `None` … 매크로)는 리눅스에서 `sw_set_unity_build` 가
# include 줄을 보고 저절로 묶음에서 뺀다 — 이것도 목록이 아니다(`cmake/Modules/Build/UnityBuild.cmake`).
# ------------------------------------------------------------------------------
sw_set_unity_build(Engine)

# ------------------------------------------------------------------------------
# 8) 리플렉션 코드젠 — ReflectionParser 필요 (루트가 Tools 이후 이 파일을 호출)
# ------------------------------------------------------------------------------
# 짓지 않는 폴더의 리플렉션 타입(렌더 패스 · 파이프라인 에셋)은 코드젠도 하지 않는다 — 그 구현이 빠졌다(자동 훑기가 구성의 표로 거른다).
# Foundation 의 반사 헤더도 여기서 생성하고 Engine 이 컴파일한다(고정 배치 스키마처럼 Engine 이 있어야 만드는 것이 붙는다). Foundation 의 .cpp 형식은
# 그 .cpp 를 짓는 `Foundation_objects` 의 단계가 만든다(`BELOW_ENGINE`, Source/Foundation/CMakeLists.txt).
sw_add_reflection_step(Engine
	MODULE Engine
	SCAN_DIRS "${CMAKE_SOURCE_DIR}/Source/Foundation"
)
# 파서는 .cpp 도 읽으므로 그 .cpp 가 include 하는 생성 헤더가 먼저 있어야 한다(빈 빌드 폴더에서 `CatalogKeyTable.gen.h` 가 없어 졌다). 표가 바뀐 것은 파서의 DEPFILE 이 본다.
add_dependencies(Engine_ReflectionGen ${list_engine_header_step})
sw_add_reflect_builtins_step(Engine)

# ------------------------------------------------------------------------------
# 9) Jolt 백엔드 소스 — 자기 PCH 를 가진 OBJECT 라이브러리(목적 파일은 Core 층 부분처럼 Engine 에 들어간다)
#
# Jolt 백엔드 소스는 Jolt 의 대상 기능(-mavx2 ...)으로 컴파일되므로 Engine PCH 를 쓸 수 없다(대상 기능이 다른 PCH 는 clang 이 거부한다).
# PCH 없이 지으면 TU 마다 엔진 `pch.h` 를 다시 파싱한다 — 그 파싱이 TU 시간의 절반이다. 그래서 이 소스만 따로 묶어 `pch.h` + Jolt
# 래퍼 헤더로 PCH 를 하나 만든다. 컴파일 설정은 Engine 의 것을 그대로 옮기고 Jolt 의 정의 ·
# 옵션만 더한다. 옮기기는 이 파일이 끝날 때라(DEFER) 이 블록 뒤에 Engine 에 더한 설정도 Jolt 소스에 간다.
# 유니티 묶음에는 넣지 않는다. 코드젠 산출물(`FlagOps.gen.h` 등)을 읽으므로 Engine 이 기다리는 대상을 같이 기다린다.
# ------------------------------------------------------------------------------
add_library(EngineJolt_objects OBJECT ${jolt_backend_sources}) # 목록은 1) 에서 Engine 소스에서 뺀 그것이다
set_target_properties(EngineJolt_objects PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	FOLDER "Source/Engine"
)
# Engine 에 직접 적은 값과 링크 목록을 이 파일이 끝날 때 그대로 옮긴다(DEFER — 모듈 부분과 같은 sw_copy_owner_compile_settings) — 링크 목록이
# 인터페이스 라이브러리의 include(SYSTEM 표시 포함) · 정의 · 옵션을 다시 실어 온다. 층 부분은 빼고 받는다.
# ($<TARGET_PROPERTY:Engine,INCLUDE_DIRECTORIES> 로 한 번에 읽으면 서드파티 경로의 SYSTEM 표시가 빠져 그 헤더의 경고가 나온다.)
# Jolt 의 정의 · 옵션은 Engine 값 뒤에 와야 한다(대상 기능 깃발이 나중 것을 따른다) — DEFER 는 건 차례대로 돈다.
cmake_language(DEFER CALL sw_copy_owner_compile_settings EngineJolt_objects Engine ON)
cmake_language(DEFER CALL target_compile_definitions EngineJolt_objects PRIVATE "$<TARGET_PROPERTY:joltphysics,INTERFACE_COMPILE_DEFINITIONS>")
cmake_language(DEFER CALL target_compile_options EngineJolt_objects PRIVATE "$<TARGET_PROPERTY:joltphysics,INTERFACE_COMPILE_OPTIONS>")
# PCH 의 래퍼 헤더는 `World/Physics/Jolt/` 바로 아래 헤더 전부다 — 이름을 적으면 래퍼를 옮기거나 더할 때 PCH 가 낡거나 구성이 멈춘다.
if(SW_ENABLE_PCH)
	sw_glob_source_tree(list_jolt_wrapper_header "${CMAKE_CURRENT_SOURCE_DIR}/World/Physics/Jolt/*.h")
	if(NOT list_jolt_wrapper_header)
		sw_log(Module FATAL_ERROR "Engine: World/Physics/Jolt/ has no wrapper header for the EngineJolt_objects PCH")
	endif()
	target_precompile_headers(EngineJolt_objects PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pch.h" ${list_jolt_wrapper_header})
endif()
target_sources(Engine PRIVATE $<TARGET_OBJECTS:EngineJolt_objects>)
add_dependencies(Engine EngineJolt_objects)

# ------------------------------------------------------------------------------
# 10) 층 부분 — 층마다 OBJECT 라이브러리 `EngineLayer<N>`(오브젝트는 Engine 이미지 안, ModuleLibrary.cmake).
# ------------------------------------------------------------------------------
sw_add_layer_parts(Engine)

# ------------------------------------------------------------------------------
# 11) RHI 백엔드 MODULE 플러그인 (DX는 Windows 전용, GL/Vulkan은 전 플랫폼) — Dev 만 짓는다. 런타임 로드라 링크하지 않는다.
# 백엔드 폴더 하나가 장치 소스와 모듈 엔트리(`<백엔드>/Module/` — ModuleEntry · 매니페스트)를 함께 든다.
# Shipping 은 모듈 엔트리를 짓지 않는다 — 소스 검사 게이트에 적는다.
# ------------------------------------------------------------------------------
foreach(backend_name IN LISTS SW_RHI_BACKEND_NAMES)
	if(SW_STATIC_MODULES)
		# 고른 백엔드의 진입 파일은 정적 링크가 짓는다(`SW_IMPLEMENT_RHI_MODULE` 가 정적 등록자 — RHIBackends.cmake) — 나머지 백엔드의 모듈 폴더만 짓지 않는 것으로 적는다.
		if(NOT backend_name STREQUAL SW_SHIPPING_RHI_BACKEND)
			sw_declare_excluded_folder("${CMAKE_CURRENT_SOURCE_DIR}/Rendering/Graphics/RHI/${SW_RHI_BACKEND_${backend_name}_SOURCE_FOLDER}/Module")
		endif()
	else()
		sw_add_rhi_backend_module(${backend_name})
	endif()
endforeach()
