# ==============================================================================
# @file cmake/Modules/Config/AutoOption.cmake
# @brief 구성에서 유도하는 값의 함수 — 유도 옵션의 틀(캐시에는 `auto` 나 사람이 고른 값만 두고, 푼 값은 같은 이름의 보통 변수로 가린다) · 힙 백엔드 · Ninja 링크 풀 크기
# @details 유도한 값을 캐시 기본값으로 적으면 첫 구성의 값이 빌드 폴더에 굳어, 유도에 쓰인 것(대상 · 다른 옵션 · 표의 기본값)이 바뀌어도 옛 값을 쓴다.
#          프리셋(base-vcpkg · base-shipping)도 `auto` 를 적는다 — `cmake --preset` 이 옛 방식이 남긴 값과 지난번 `-D` 를 되돌린다.
#          `cmake -P` 로도 부를 수 있게 함수만 둔다(Scripts/environment_setup/tests/test_cmake_build_rules.py).
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

# 옵션 NAME 을 캐시에 선언하고 푼다: 캐시 값이 auto(빈 값도)면 DERIVED, 아니면 캐시 값을 부른 쪽의 보통 변수 NAME 에.
#   나머지 인자는 받는 값 목록이다(없으면 부른 쪽이 검사한다).
function(sw_resolve_auto_option NAME DERIVED DOC)
	set(${NAME} "auto" CACHE STRING "${DOC}")
	set(resolved "$CACHE{${NAME}}")
	if(resolved STREQUAL "" OR resolved STREQUAL "auto")
		set(resolved "${DERIVED}")
	elseif(ARGN)
		list(FIND ARGN "${resolved}" value_index)
		if(value_index EQUAL -1)
			list(JOIN ARGN ", " value_text)
			sw_log(Config FATAL_ERROR "${NAME}='${resolved}' - use auto, ${value_text}")
		endif()
	endif()
	set_property(CACHE ${NAME} PROPERTY STRINGS auto ${ARGN})
	set(${NAME} "${resolved}" PARENT_SCOPE)
endfunction()

# 힙 백엔드(`SW_MEMORY_BACKEND`)를 푼다 — 대상 OS 를 알아야 해 project() 뒤에 부른다(DerivedOptions.cmake).
# SYSTEM_NAME: CMAKE_SYSTEM_NAME. SANITIZER: SW_ENABLE_SANITIZER. 고른 백엔드를 부른 쪽의 SW_MEMORY_BACKEND 에.
#   mimalloc(MIT)이 모든 구성(Windows · Linux · Android, 개발 · Shipping · 서버)의 기본이고, 아래 둘만 crt(C 런타임 힙)다. 명시한 mimalloc 이 그 둘에 걸리면 구성을 세운다.
#   새니타이저 : 힙을 가로채야 선다 — mimalloc 은 할당을 제 힙으로 돌려 ASan · TSan 이 블록을 보지 못한다(언리얼 -EnableASan 도 시스템 할당기로 바꾼다).
#   웹        : 브라우저 wasm 힙 위에서 얻을 것이 없고 포트도 깔지 않는다(vcpkg.json).
#   언리얼은 할당기를 플랫폼마다 갈라(Windows 에디터 mimalloc, 게임 Binned2/3) 시스템 malloc 을 쓰지 않고, Godot 은 시스템 malloc 이다 — 크기 등급 · 스레드 캐시가
#   있는 언리얼 쪽을 고르되, 자체 Binned 를 유지하는 대신 개발 · 배포가 같은 할당기 하나를 쓴다.
function(sw_resolve_memory_backend SYSTEM_NAME SANITIZER)
	set(crt_reason "")
	if(SANITIZER)
		set(crt_reason "SW_ENABLE_SANITIZER is on and the sanitizer must see the heap")
	elseif(SYSTEM_NAME STREQUAL "Emscripten")
		set(crt_reason "the web (Emscripten) has no mimalloc port")
	endif()
	set(derived "mimalloc")
	if(crt_reason)
		set(derived "crt")
	endif()

	sw_resolve_auto_option(SW_MEMORY_BACKEND "${derived}" "힙 백엔드: auto(mimalloc, 새니타이저 · 웹은 crt) | mimalloc | crt" mimalloc crt)
	if(crt_reason AND SW_MEMORY_BACKEND STREQUAL "mimalloc")
		sw_log(Config FATAL_ERROR "SW_MEMORY_BACKEND=mimalloc is not available: ${crt_reason} - use auto or crt")
	endif()
	set(SW_MEMORY_BACKEND "${SW_MEMORY_BACKEND}" PARENT_SCOPE)
endfunction()

# Ninja 링크 풀 크기 — ThinLTO 링크인지에 따라 가른다(BuildOptions.cmake 5 가 부른다).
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
