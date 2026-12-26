# ==============================================================================
# @file cmake/Modules/Config/LinkJobPool.cmake
# @brief Ninja 링크 풀 크기 — ThinLTO 링크인지에 따라 가른다(BuildOptions.cmake 5 가 부른다)
# @details `cmake -P` 로도 부를 수 있게 함수만 둔다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ==============================================================================
include_guard(GLOBAL)

# CPU_COUNT(논리 코어) · LTO(이 구성이 ThinLTO 로 링크하는가)로 동시 링크 수를 OUT_VAR 에.
#   LTO   : 1 — 배포 구성은 정적 링크라 큰 링크가 실행 파일 하나(App 이나 Server)뿐이다. 그 링크의 코드 생성이 코어를 모두 쓴다(Lto.cmake 가 링크당 스레드를 코어 수 / 풀 크기로 나눈다).
#           예전 값(코어 수 / 4, 2 ~ 4)은 배포 DLL 여덟 개를 링크하던 때의 것이라, 링크 하나가 16 코어 가운데 4 만 쓰며 325 초를 혼자 돌았다(2026-12-27 `.ninja_log`).
#   그 밖 : 코어 수 / 2, 2 ~ 8 — 개발 구성은 LTO 가 없어 링크가 가볍다. 엔진 헤더를 고치면 모듈 80 여 개가 다시 링크되는데 넷씩만 돌았다.
#           shortcut: 상한 8 은 링크 하나의 메모리(Engine.dll 이 가장 크다)로 잡은 값이다, 링크 구간 겹침을 `.ninja_log` 로 잰 뒤 고친다.
function(sw_get_link_pool_size CPU_COUNT LTO OUT_VAR)
	if(LTO)
		set(link_jobs 1)
	else()
		math(EXPR link_jobs "${CPU_COUNT} / 2")
		if(link_jobs LESS 2)
			set(link_jobs 2)
		elseif(link_jobs GREATER 8)
			set(link_jobs 8)
		endif()
	endif()
	set(${OUT_VAR} ${link_jobs} PARENT_SCOPE)
endfunction()
