# ==============================================================================
# @file cmake/Modules/Build/PlatformFolders.cmake
# @brief 플랫폼 폴더 규칙 하나 — 이 구성이 짓지 않는 `Windows/` · `Linux/` · `LinuxKernel/` · `Android/` · `Web/` · `Posix/` 폴더의 경로 정규식
# @details 구성이 짓지 않는 소스의 표(`SW_EXCLUDED_SOURCE_PATTERNS`, ExcludedSources.cmake)에 든다.
#          `cmake -P` 로도 부를 수 있게 함수만 둔다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 이 구성이 짓지 않는 플랫폼 폴더의 정규식을 OUT_VAR 에 담는다. 정규식은 저장소 기준 경로 앞에 `/` 를 붙인 꼴(`/Source/Core/File/Windows/…`)에 맞는다.
# 플랫폼마다 짓는 폴더를 이름으로 적는다. 모르는 플랫폼은 멈춘다(남은 플랫폼을 가정하지 않는다).
# `LinuxKernel/` 은 Linux 커널 · bionic 이 함께 가진 것(epoll · eventfd · inotify)이라 데스크톱 Linux 와 Android 가 짓는다(언리얼 Android 가 Unix · Linux 코드를 나눠 쓰는 것과 같다).
# `Linux/` 는 데스크톱(X11 · Wayland · ALSA)만이다.
function(sw_get_excluded_platform_patterns OUT_VAR)
	if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
		set(list_built_folder Windows)
	elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		set(list_built_folder Linux LinuxKernel Posix)
	elseif(CMAKE_SYSTEM_NAME STREQUAL "Android")
		set(list_built_folder Android LinuxKernel Posix)
	elseif(CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
		set(list_built_folder Web Posix)
	else()
		sw_log(Build FATAL_ERROR "PlatformFolders: unknown platform '${CMAKE_SYSTEM_NAME}' — name the platform folders it builds in cmake/Modules/Build/PlatformFolders.cmake")
	endif()
	set(list_pattern "")
	foreach(folder IN ITEMS Windows Linux LinuxKernel Android Web Posix)
		if(NOT folder IN_LIST list_built_folder)
			list(APPEND list_pattern "/${folder}/")
		endif()
	endforeach()
	set(${OUT_VAR} ${list_pattern} PARENT_SCOPE)
endfunction()
