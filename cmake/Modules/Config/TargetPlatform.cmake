# ==============================================================================
# @file cmake/Modules/Config/TargetPlatform.cmake
# @brief 대상 플랫폼 표 — 이름 · CMAKE_SYSTEM_NAME · vcpkg triplet 의 OS 낱말 · 모듈을 동적으로 올릴 수 있는가 · 짓는 플랫폼 폴더
# @details 대상 플랫폼 이름은 project() 앞에서 정한다 — configure 생성기 한 프로세스(run-generators)가 그 이름으로 모듈을 해석한다(BuildOptions.cmake).
#          그때는 CMAKE_SYSTEM_NAME 이 비어 있어 교차 프리셋이 준 vcpkg triplet, 없으면 호스트로 찾는다. project() 뒤에는 CMAKE_SYSTEM_NAME 으로 다시 찾아
#          같은 줄인지 본다(OutputLayout.cmake). `cmake -P` 로도 부를 수 있게 함수만 둔다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

# ------------------------------------------------------------------------------
# 표의 줄 하나가 플랫폼 하나다: <이름>|<CMAKE_SYSTEM_NAME>|<triplet 의 OS 낱말>|<모듈 동적 적재>|<짓는 플랫폼 폴더(쉼표)>
#   이름은 모듈 매니페스트(`_listExcludedPlatform`) · 모듈 해석 · 쿠킹 표(`platform_rhi_backends`) · C++ `sw::build::kPlatformName` 이 함께 쓰는 낱말이다.
#   모듈 동적 적재 OFF: 웹(Emscripten 은 dlopen 이 없는 정적 wasm) · Android(앱은 NativeActivity 가 여는 .so 하나) — SW_STATIC_MODULES 구성만 선다.
#   짓는 플랫폼 폴더: 그 플랫폼만 짓는 소스 폴더 이름이다. 모든 줄의 합이 플랫폼 폴더 전부이고, 줄에 없는 것이 그 플랫폼이 짓지 않는 폴더다(`sw_get_excluded_platform_patterns`).
#     `LinuxKernel/` 은 Linux 커널 · bionic 이 함께 가진 것(epoll · eventfd · inotify)이라 데스크톱 Linux 와 Android 가 짓는다(언리얼 Android 가 Unix · Linux 코드를 나눠 쓰는 것과 같다).
#     `Linux/` 는 데스크톱(X11 · Wayland · ALSA)만이다. 파이썬(`Scripts/common/host_platform.py` 의 `list_platform_folders`)도 이 줄들을 읽는다.
#   플랫폼을 더하면 이 표의 한 줄과, 그 플랫폼의 플래그 모듈(`cmake/Toolchain/Platform/<이름>.cmake`) · 쿠킹 표의 백엔드 줄(`Config/Build/CookContract.json`)을 더한다.
# ------------------------------------------------------------------------------
function(sw_get_target_platform_rows_internal OUT_VAR)
	set(${OUT_VAR}
		"Windows|Windows|windows|ON|Windows"
		"Linux|Linux|linux|ON|Linux,LinuxKernel,Posix"
		"Android|Android|android|OFF|Android,LinuxKernel,Posix"
		"Web|Emscripten|emscripten|OFF|Web,Posix"
		PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# sw_get_target_platform — 대상 플랫폼의 이름(OUT_NAME)과 모듈을 동적으로 올릴 수 있는지(OUT_LOADS_MODULES, ON/OFF)를 표에서 찾는다.
#   SYSTEM_NAME(CMAKE_SYSTEM_NAME)이 있으면 그것으로, 비었으면 TRIPLET(vcpkg triplet `<arch>-<os>[-<변형>]`)의 OS 낱말로, 그것도 비었으면
#   HOST_SYSTEM_NAME(대상이 호스트와 같다)으로 찾는다. 표에 없으면 구성을 세운다(남은 플랫폼을 가정하지 않는다).
# ------------------------------------------------------------------------------
function(sw_get_target_platform SYSTEM_NAME TRIPLET HOST_SYSTEM_NAME OUT_NAME OUT_LOADS_MODULES)
	sw_get_target_platform_rows_internal(list_row)
	if(NOT SYSTEM_NAME STREQUAL "")
		set(column 1)
		set(cell_value "${SYSTEM_NAME}")
		set(asked "CMAKE_SYSTEM_NAME '${SYSTEM_NAME}'")
	elseif(NOT TRIPLET STREQUAL "")
		# x64-windows-static-md · x64-linux-tsan · arm64-android · wasm32-emscripten-pthread — 둘째 마디가 OS 다
		if(NOT TRIPLET MATCHES "^[^-]+-([^-]+)")
			sw_log(Config FATAL_ERROR "TargetPlatform: vcpkg triplet '${TRIPLET}' 은 <arch>-<os> 꼴이 아니다")
		endif()
		set(column 2)
		set(cell_value "${CMAKE_MATCH_1}")
		set(asked "vcpkg triplet '${TRIPLET}'")
	else()
		set(column 1)
		set(cell_value "${HOST_SYSTEM_NAME}")
		set(asked "host '${HOST_SYSTEM_NAME}'")
	endif()
	foreach(row IN LISTS list_row)
		string(REPLACE "|" ";" list_cell "${row}")
		list(GET list_cell ${column} cell)
		if(cell STREQUAL cell_value)
			list(GET list_cell 0 name)
			list(GET list_cell 3 loads_modules)
			set(${OUT_NAME} "${name}" PARENT_SCOPE)
			set(${OUT_LOADS_MODULES} "${loads_modules}" PARENT_SCOPE)
			return()
		endif()
	endforeach()
	sw_log(Config FATAL_ERROR "TargetPlatform: ${asked} 에 맞는 플랫폼이 표에 없다 — cmake/Modules/Config/TargetPlatform.cmake 의 표에 줄을 더한다")
endfunction()

# ------------------------------------------------------------------------------
# sw_get_excluded_platform_patterns — 이 구성(CMAKE_SYSTEM_NAME)이 짓지 않는 플랫폼 폴더의 정규식을 OUT_VAR 에 담는다.
#   정규식은 저장소 기준 경로 앞에 `/` 를 붙인 꼴(`/Source/Core/File/Windows/…`)에 맞고, 구성이 짓지 않는 소스의 표(`SW_EXCLUDED_SOURCE_PATTERNS`, ExcludedSources.cmake)에 든다.
#   표에 없는 플랫폼은 멈춘다(남은 플랫폼을 가정하지 않는다).
# ------------------------------------------------------------------------------
function(sw_get_excluded_platform_patterns OUT_VAR)
	sw_get_target_platform_rows_internal(list_row)
	set(list_folder "")
	set(list_built_folder "")
	foreach(row IN LISTS list_row)
		string(REPLACE "|" ";" list_cell "${row}")
		list(GET list_cell 1 system_name)
		list(GET list_cell 4 folder_text)
		string(REPLACE "," ";" list_row_folder "${folder_text}")
		list(APPEND list_folder ${list_row_folder})
		if(system_name STREQUAL CMAKE_SYSTEM_NAME)
			set(list_built_folder ${list_row_folder})
		endif()
	endforeach()
	if(NOT list_built_folder)
		sw_log(Config FATAL_ERROR "TargetPlatform: CMAKE_SYSTEM_NAME '${CMAKE_SYSTEM_NAME}' 에 맞는 플랫폼이 표에 없다 — cmake/Modules/Config/TargetPlatform.cmake 의 표에 줄(짓는 플랫폼 폴더 포함)을 더한다")
	endif()
	list(REMOVE_DUPLICATES list_folder)
	list(REMOVE_ITEM list_folder ${list_built_folder})
	list(TRANSFORM list_folder REPLACE "^(.+)$" "/\\1/")
	set(${OUT_VAR} ${list_folder} PARENT_SCOPE)
endfunction()
