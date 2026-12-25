# ==============================================================================
# @file cmake/Modules/Config/TargetPlatform.cmake
# @brief 대상 플랫폼 표 — 이름 · CMAKE_SYSTEM_NAME · vcpkg triplet 의 OS 낱말 · 모듈을 동적으로 올릴 수 있는가
# @details 대상 플랫폼 이름은 project() 앞에서 정한다 — configure 생성기 한 프로세스(run-generators)가 그 이름으로 모듈을 해석한다(BuildOptions.cmake).
#          그때는 CMAKE_SYSTEM_NAME 이 비어 있어 교차 프리셋이 준 vcpkg triplet, 없으면 호스트로 찾는다. project() 뒤에는 CMAKE_SYSTEM_NAME 으로 다시 찾아
#          같은 줄인지 본다(OutputLayout.cmake). `cmake -P` 로도 부를 수 있게 함수만 둔다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

# ------------------------------------------------------------------------------
# sw_get_target_platform — 대상 플랫폼의 이름(OUT_NAME)과 모듈을 동적으로 올릴 수 있는지(OUT_LOADS_MODULES, ON/OFF)를 표에서 찾는다.
#   SYSTEM_NAME(CMAKE_SYSTEM_NAME)이 있으면 그것으로, 비었으면 TRIPLET(vcpkg triplet `<arch>-<os>[-<변형>]`)의 OS 낱말로, 그것도 비었으면
#   HOST_SYSTEM_NAME(대상이 호스트와 같다)으로 찾는다. 표에 없으면 구성을 세운다(남은 플랫폼을 가정하지 않는다).
#
#   표의 줄 하나가 플랫폼 하나다: <이름>|<CMAKE_SYSTEM_NAME>|<triplet 의 OS 낱말>|<모듈 동적 적재>
#     이름은 모듈 매니페스트(`_listExcludedPlatform`) · 모듈 해석 · 쿠킹 표(`platform_rhi_backends`) · C++ `sw::build::kPlatformName` 이 함께 쓰는 낱말이다.
#     모듈 동적 적재 OFF: 웹(Emscripten 은 dlopen 이 없는 정적 wasm) · Android(앱은 NativeActivity 가 여는 .so 하나) — SW_STATIC_MODULES 구성만 선다.
#   플랫폼을 더하면 이 표의 한 줄과, 그 플랫폼만의 것(플래그 모듈 `cmake/Toolchain/Platform/<이름>.cmake` · 짓는 폴더 `PlatformFolders.cmake` ·
#   쿠킹 표의 백엔드 줄 `Config/Build/CookContract.json`)을 더한다.
# ------------------------------------------------------------------------------
function(sw_get_target_platform SYSTEM_NAME TRIPLET HOST_SYSTEM_NAME OUT_NAME OUT_LOADS_MODULES)
	set(list_row
		"Windows|Windows|windows|ON"
		"Linux|Linux|linux|ON"
		"Android|Android|android|OFF"
		"Web|Emscripten|emscripten|OFF"
	)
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
	sw_log(Config FATAL_ERROR "TargetPlatform: ${asked} 에 맞는 플랫폼이 표에 없다 — cmake/Modules/Config/TargetPlatform.cmake 의 표에 줄을 더한다(Windows · Linux · Android · Web)")
endfunction()
