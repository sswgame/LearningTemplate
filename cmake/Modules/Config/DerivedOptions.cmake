# ==============================================================================
# @file cmake/Modules/Config/DerivedOptions.cmake
# @brief 대상 OS 에서 유도하는 옵션 — 캐시는 auto, 푼 값은 보통 변수(AutoOption.cmake). 대상 OS 를 알아야 해 project() 뒤다
# @note project() 앞에 정해지는 것(상수 기본값 옵션 · 빌드 타깃 종류 SW_TARGET_TYPE · 플랫폼 이름 · 정적 RHI 백엔드 옵션)은 BuildOptions.cmake 에 둔다.
#       SW_HOST_BUILD_DIR 은 쓰는 자리(HostTools.cmake)가 같은 함수로 푼다.
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/AutoOption.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/MemoryBackend.cmake")

# Tracy 프로파일러 클라이언트(엔진 프로파일러의 두 번째 출력, Source/Engine/Diagnostics/Profiling). Shipping 은 언제나 뺀다.
# Windows 는 TracyClient.dll 을 링크하지 않고 `-gv_tracy` 로 켤 때 `Bin/ThirdParty` 에서 올린다 — 그전에는 DLL 도, 수집 스레드도 없다.
# 리눅스(vcpkg 정적 라이브러리)는 나중에 올릴 수 없어 링크하면 기동부터 수집 스레드 · 리슨 소켓이 선다 — 그래서 기본 꺼짐이다.
# 정적 모듈 구성(웹 · Android 개발)은 Tracy 를 잇지 않는다 — DevTools 의 Tracy 링크 방식이 Windows · 리눅스만 정해져 있다.
set(derived_option OFF)
if(WIN32 AND NOT SW_STATIC_MODULES)
	set(derived_option ON)
endif()
sw_resolve_auto_option(SW_ENABLE_TRACY "${derived_option}" "Tracy 프로파일러 클라이언트 링크(개발 빌드, Shipping 은 무시): auto(Windows 동적 모듈 구성만 ON) | ON | OFF" ON OFF)

# 힙 백엔드 — `Memory` 아래의 `MemoryBackend`(Source/Core/Memory/MemoryBackend.h) 구현을 고른다. 고른 구현 파일 하나만 링크된다(가상 호출 없음).
# 백엔드를 견줄 때만 `-DSW_MEMORY_BACKEND=crt` 를 준다(언리얼 -ansimalloc 자리 — 전용 프리셋은 두지 않는다).
sw_resolve_memory_backend("${CMAKE_SYSTEM_NAME}" "${SW_ENABLE_SANITIZER}")

unset(derived_option)
sw_log(Config STATUS "DerivedOptions: target=${SW_TARGET_TYPE} shipping_rhi=${SW_SHIPPING_RHI_BACKEND} tracy=${SW_ENABLE_TRACY} heap=${SW_MEMORY_BACKEND}")
