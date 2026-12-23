# ==============================================================================
# @file cmake/Modules/Config/Log.cmake
# @brief 우리 CMake 의 로그 창구 — `sw_log(<단계> <모드> <글>…)` 은 `[SW-<단계>] <글>` 을 찍는다
# @details 구성 출력에는 CMake · vcpkg · 외부 패키지의 줄이 섞여 접두어로 가른다. 단계는 적는 파일의 자리가 정하고 린트 `cmake-log-prefix` 가 맞는지 본다
#          (함수 안에서는 부른 쪽 파일만 알 수 있어 여기서 구하지 못한다). `FATAL_ERROR` · `WARNING` 의 자리는 CMake 가 Call Stack 으로 함께 찍는다.
#          `message()` 를 직접 부르는 곳도 그 린트가 막는다(`CHECK_PASS` · `CHECK_FAIL` 은 `CHECK_START` 줄에 이어 붙어 예외).
# ==============================================================================
include_guard(GLOBAL)

function(sw_log stage mode)
	# 인자를 하나씩 잇는다 — ARGN 을 목록으로 돌면 글 안의 `;` 에서 끊긴다.
	set(text "")
	set(index 2)
	while(index LESS ARGC)
		string(APPEND text "${ARGV${index}}")
		math(EXPR index "${index} + 1")
	endwhile()
	message(${mode} "[SW-${stage}] ${text}")
endfunction()
