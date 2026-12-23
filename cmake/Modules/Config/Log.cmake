# ==============================================================================
# @file cmake/Modules/Config/Log.cmake
# @brief 우리 CMake 의 로그 창구 — `sw_log(<모드> <글>…)` 은 `[SW-<단계>] <글>` 을 찍는다
# @details 구성 출력에는 CMake · vcpkg · 외부 패키지의 줄이 섞여 접두어로 가른다. 단계는 지금 구성 중인 파일의 자리가 정한다(부르는 쪽이 적지 않는다).
#          `FATAL_ERROR` · `WARNING` 의 자리는 CMake 가 Call Stack 으로 함께 찍는다. `message()` 를 직접 부르는 곳은 린트 `cmake-log-prefix` 가 막는다
#          (`CHECK_PASS` · `CHECK_FAIL` 은 `CHECK_START` 줄에 이어 붙어 예외).
# ==============================================================================
include_guard(GLOBAL)

function(sw_log mode)
	# 인자를 하나씩 잇는다 — ARGN 을 목록으로 돌면 글 안의 `;` 에서 끊긴다.
	set(text "")
	set(index 1)
	while(index LESS ARGC)
		string(APPEND text "${ARGV${index}}")
		math(EXPR index "${index} + 1")
	endwhile()
	sw_get_log_stage_internal(stage "${CMAKE_CURRENT_LIST_FILE}")
	message(${mode} "[SW-${stage}] ${text}")
endfunction()

function(sw_get_log_stage_internal OUT_VAR LIST_FILE)
	file(RELATIVE_PATH path "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../.." "${LIST_FILE}")
	if(path MATCHES "^ThirdParty/|^cmake/Toolchain/Vcpkg/|/ThirdPartyLibs\\.cmake$")
		set(stage "ThirdParty")
	elseif(path MATCHES "^cmake/Toolchain/|^cmake/Modules/Environment/")
		set(stage "Toolchain")
	elseif(path MATCHES "^Test/")
		set(stage "Test")
	elseif(path MATCHES "Reflection[^/]*$|ReflectionParser")
		set(stage "Reflection")
	elseif(path MATCHES "/CookTargets\\.cmake$")
		set(stage "Cook")
	elseif(path MATCHES "^cmake/Modules/Config/|^CMakeLists\\.txt$")
		set(stage "Config")
	elseif(path MATCHES "^Source/")
		set(stage "Module")
	else()
		set(stage "Build")
	endif()
	set(${OUT_VAR} "${stage}" PARENT_SCOPE)
endfunction()
