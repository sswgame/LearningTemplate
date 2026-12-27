# ==============================================================================
# @file ThirdParty/vulkan/CMakeLists.txt
# @brief Vulkan API 헤더/로더 연동
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) 헤더 INTERFACE — 로더는 sw_graphics_vulkan_libs로 분리
#    (헤더만 쓰는 타겟이 vulkan-1.lib를 끌지 않게)
# ------------------------------------------------------------------------------
add_library(vulkanheaders INTERFACE)

find_package(Vulkan QUIET)
if(Vulkan_FOUND)
	if(TARGET Vulkan::Headers)
		target_link_libraries(vulkanheaders INTERFACE Vulkan::Headers)
	elseif(TARGET Vulkan::Vulkan)
		target_include_directories(vulkanheaders INTERFACE ${Vulkan_INCLUDE_DIRS})
	endif()
else()
	sw_link_vcpkg_header_only_target(vulkanheaders)
endif()

if(TARGET sw_third_party_includes)
	target_link_libraries(sw_third_party_includes INTERFACE vulkanheaders)
endif()

# ------------------------------------------------------------------------------
# 2) 로더 — RHI 표(CookContract.json)의 graphics_libs 이름. 플랫폼마다 여기 한 곳이 정한다.
#    Windows · Linux 는 vcpkg vulkan-loader, Android 는 NDK 의 libvulkan.so(장치가 준다), 서버 · 웹은 Vulkan 을 링크하지 않아 못 찾아도 된다.
# ------------------------------------------------------------------------------
add_library(sw_graphics_vulkan_libs INTERFACE)
if(ANDROID)
	target_link_libraries(sw_graphics_vulkan_libs INTERFACE vulkan)
elseif(TARGET Vulkan::Vulkan)
	target_link_libraries(sw_graphics_vulkan_libs INTERFACE Vulkan::Vulkan)
elseif(Vulkan_LIBRARIES)
	target_link_libraries(sw_graphics_vulkan_libs INTERFACE ${Vulkan_LIBRARIES})
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT SW_TARGET_TYPE STREQUAL "Server")
	# FindVulkan 은 헤더까지 찾아야 답한다 — 헤더는 vcpkg 가 주고 로더만 시스템에 있는 경우 라이브러리를 직접 찾는다. 없으면 구성을 세운다.
	find_library(SW_SYSTEM_VULKAN_LIBRARY NAMES vulkan REQUIRED)
	target_link_libraries(sw_graphics_vulkan_libs INTERFACE ${SW_SYSTEM_VULKAN_LIBRARY})
	sw_log(ThirdParty STATUS "vulkan: system loader ${SW_SYSTEM_VULKAN_LIBRARY}")
endif()
