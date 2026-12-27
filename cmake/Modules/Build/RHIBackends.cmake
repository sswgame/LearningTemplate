# ==============================================================================
# @file cmake/Modules/Build/RHIBackends.cmake
# @brief RHI 백엔드 표의 CMake 쪽 — 원본은 Config/Build/CookContract.json 의 rhi_backends(configure 가 Intermediate/Config/CookContract.cmake 로 옮긴다)
# @note 백엔드의 장치 소스는 `Source/Engine/Rendering/Graphics/RHI/<source_folder>/` 아래 .cpp 전부다(모듈 엔트리 `Module/` 는 뺀다) — 목록을 따로 적지 않는다.
#       RHI_* MODULE(Dev)과 Engine 정적 링크(Shipping)가 같은 함수로 묻는다.
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 주의: `cmake -P` 스크립트(테스트)도 이 파일을 include 한다. 스크립트 모드는 cmake_minimum_required 가 없으면 정책이 전부 OLD 라
# `IN_LIST`(CMP0057)가 "Unknown arguments" 가 된다 — 조용히 다르게 돌지 않게 여기서 세운다.
if(NOT CMAKE_MINIMUM_REQUIRED_VERSION)
	sw_log(Build FATAL_ERROR "RHI: include RHIBackends.cmake after cmake_minimum_required() — script mode (cmake -P) otherwise runs it under OLD policies")
endif()

# 백엔드 NAME(RHIBackend 열거자 — DirectX12 …)의 장치 소스.
function(sw_get_rhi_backend_sources NAME OUT_VAR)
	sw_glob_source_tree(list_source RECURSE
		"${CMAKE_SOURCE_DIR}/Source/Engine/Rendering/Graphics/RHI/${SW_RHI_BACKEND_${NAME}_SOURCE_FOLDER}/*.cpp")
	list(FILTER list_source EXCLUDE REGEX "/Module/") # 모듈 엔트리는 RHI_* MODULE 이 짓는다 — 배포 정적 링크는 `sw_get_rhi_backend_entry_source` 로 따로 넣는다
	list(FILTER list_source EXCLUDE REGEX "${SW_TEST_SOURCE_REGEX}") # 백엔드 단위 테스트는 nogpu 실행에 들도록 Engine 이 짓는다(Source/Engine/CMakeLists.txt)
	set(${OUT_VAR} ${list_source} PARENT_SCOPE)
endfunction()

# 백엔드의 진입 파일(`Module/ModuleEntry.cpp`) — 배포 정적 링크에서는 같은 매크로가 정적 등록자가 된다(`SW_IMPLEMENT_RHI_MODULE`).
function(sw_get_rhi_backend_entry_source NAME OUT_VAR)
	set(${OUT_VAR} "${CMAKE_SOURCE_DIR}/Source/Engine/Rendering/Graphics/RHI/${SW_RHI_BACKEND_${NAME}_SOURCE_FOLDER}/Module/ModuleEntry.cpp" PARENT_SCOPE)
endfunction()

# 모든 백엔드의 장치 소스와 진입 파일(Engine GLOB 에서 뺀다 — 백엔드 소스는 모듈 · Shipping 갈래가 가져간다).
function(sw_get_all_rhi_backend_sources OUT_VAR)
	set(list_all "")
	foreach(name IN LISTS SW_RHI_BACKEND_NAMES)
		sw_get_rhi_backend_sources(${name} list_source)
		sw_get_rhi_backend_entry_source(${name} entry_source)
		list(APPEND list_all ${list_source} "${entry_source}")
	endforeach()
	set(${OUT_VAR} ${list_all} PARENT_SCOPE)
endfunction()

# 쿠킹 표의 백엔드 이름(대소문자까지 그대로 — DirectX11 · DirectX12 · Vulkan · OpenGL)만 받는다. 명령줄 이름(dx12 · vk …)은 받지 않는다 — 모르는 값이면 구성을 세운다.
function(sw_require_rhi_backend_name TEXT)
	if(NOT TEXT IN_LIST SW_RHI_BACKEND_NAMES)
		string(REPLACE ";" ", " list_name "${SW_RHI_BACKEND_NAMES}")
		sw_log(Build FATAL_ERROR "RHI: unknown backend '${TEXT}' for SW_SHIPPING_RHI_BACKEND — valid names: ${list_name} "
			"(Config/Build/CookContract.json rhi_backends) - use auto or one of them (-DSW_SHIPPING_RHI_BACKEND=<name>)")
	endif()
endfunction()

# 정적 모듈 구성이 Engine 에 넣을 백엔드 — 이름을 확인하고, 그 백엔드 모듈이 켜졌는지 본다(매니페스트 해석이 정적 구성에서 고른 백엔드 하나만 켜고,
# 플랫폼 · 대상이 맞지 않으면 그 까닭과 함께 끈다 — `Scripts/generators/resolve_modules.py` 의 _decide_activation). 꺼졌으면 구성을 세운다 — 이 확인이 없으면 Engine 이 백엔드 없이 링크된다.
function(sw_resolve_shipping_rhi_backend TEXT OUT_VAR)
	sw_require_rhi_backend_name("${TEXT}")
	set(backend_name ${TEXT})
	set(module_name ${SW_RHI_BACKEND_${backend_name}_MODULE})
	get_property(module_active GLOBAL PROPERTY SW_MODULE_${module_name}_ACTIVE)
	if(NOT module_active)
		get_property(module_reason GLOBAL PROPERTY SW_MODULE_${module_name}_REASON)
		sw_log(Build FATAL_ERROR "RHI: SW_SHIPPING_RHI_BACKEND=${TEXT}: ${module_name} is ${module_reason} (${SW_PLATFORM_NAME} ${SW_CONFIGURATION_NAME} ${SW_TARGET_TYPE})")
	endif()
	set(${OUT_VAR} ${backend_name} PARENT_SCOPE)
endfunction()

# RHI 그래픽스 백엔드 MODULE — 표(CookContract.json rhi_backends)의 이름 하나를 받는다. Dev 만 짓는다(배포는 Source/Engine/CMakeLists.txt 가
# 백엔드 하나를 Engine 에 넣는다).
function(sw_add_rhi_backend_module BACKEND_NAME)
	set(module_name ${SW_RHI_BACKEND_${BACKEND_NAME}_MODULE})
	sw_get_rhi_backend_sources(${BACKEND_NAME} list_device_source)
	sw_get_rhi_backend_entry_source(${BACKEND_NAME} entry_source)
	sw_skip_inactive_module(${module_name} skip)
	if(skip)
		# 장치 소스는 모듈 폴더 밖(Graphics/RHI/<폴더>)에 있다 — 그것도 이 구성이 짓지 않는다.
		sw_declare_excluded_sources(${list_device_source})
		return()
	endif()
	sw_add_module_library(${module_name}
		DEV_TYPE MODULE
		EXPORTS MODULE
		LOG_TAG "RHI"
		FOLDER "Source/Engine/Rendering/Graphics/RHI"
		SOURCES "${entry_source}" ${list_device_source}
		LINK_PRIVATE Engine ${SW_RHI_BACKEND_${BACKEND_NAME}_GRAPHICS_LIBS} sw_third_party_includes
		DEFINITIONS SW_ENGINE_INTERNAL
		NO_REFLECTION
	)
endfunction()
