# ==============================================================================
# @file cmake/Modules/Environment/WindowsToolPaths.cmake
# @brief Windows 아카이버(llvm-lib) · 매니페스트 도구 고르기와 clang-cl 아카이버 재바인딩(본 프로젝트)
# ==============================================================================
# 도구 경로는 여기서 찾지 않는다. `setup`(Scripts/environment_setup/setup.py)이 ToolchainConfig.json 에 적고 DetectToolchain 이 include 한
# ToolchainVars.cmake 의 `SW_TOOLCHAIN_*` 로 받는다. 언리얼 UBT 가 SDK 경로를 플랫폼 SDK 설정 한 곳에서 읽는 자리다.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ------------------------------------------------------------------------------
# 1) sw_find_windows_archive_and_mt — llvm-lib(아카이버) / 매니페스트 도구 경로. 없으면 빈 문자열(부르는 쪽이 멈춘다)
#   llvm-lib 은 지금 컴파일러 옆을 본다(`sw_pinned_archiver_path` — 비트코드를 읽으려면 같은 LLVM 이어야 한다). MSVC lib.exe 는 쓰지 않는다:
#   clang-cl 의 `-flto` 오브젝트를 못 읽고(LNK1107), setup 이 고르는 LLVM 키트는 llvm-lib 을 늘 갖는다(`is_minimal_llvm_root`).
#   매니페스트 도구는 setup 이 고른 `manifest_tool_path`(Windows SDK mt.exe, vcpkg 포트와 같은 값)다.
# ------------------------------------------------------------------------------
function(sw_find_windows_archive_and_mt OUT_AR OUT_MT)
	sw_pinned_archiver_path(ar "llvm-lib.exe")
	set(mt "")

	if(SW_TOOLCHAIN_MANIFEST_TOOL_PATH AND EXISTS "${SW_TOOLCHAIN_MANIFEST_TOOL_PATH}")
		set(mt "${SW_TOOLCHAIN_MANIFEST_TOOL_PATH}")
	endif()

	set(${OUT_AR} "${ar}" PARENT_SCOPE)
	set(${OUT_MT} "${mt}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# 2) sw_bind_clang_cl_windows_tools — project() 직후 clang-cl + Ninja 정적 아카이버 재바인딩
# ------------------------------------------------------------------------------
function(sw_bind_clang_cl_windows_tools)
	if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		# 이미 설정된 `CMAKE_AR` 을 보지 않는다. 그 값은 바로 위 `project()` 가 다시 채워 넣은 MSVC lib.exe 다(DetectToolchain 이 llvm-lib 으로
		# FORCE 해 두어도 덮인다). 그러면 LTO 가 꺼진다.
		sw_find_windows_archive_and_mt(ar_tool found_mt)

		if(NOT ar_tool)
			sw_log(Toolchain FATAL_ERROR "WindowsToolPaths: llvm-lib.exe not found next to ${CMAKE_CXX_COMPILER} or in ${SW_TOOLCHAIN_LLVM_PATH}/bin — static libraries cannot be archived")
		endif()

		if(NOT CMAKE_MT OR CMAKE_MT MATCHES "NOTFOUND")
			if(NOT found_mt)
				sw_log(Toolchain FATAL_ERROR "WindowsToolPaths: manifest tool missing — ToolchainConfig.json manifest_tool_path='${SW_TOOLCHAIN_MANIFEST_TOOL_PATH}' (py -3 -m Scripts setup)")
			endif()

			set(CMAKE_MT "${found_mt}" CACHE FILEPATH "매니페스트 도구" FORCE)
		endif()

		set(CMAKE_AR "${ar_tool}" CACHE FILEPATH "정적 라이브러리 아카이버" FORCE)
		set(CMAKE_C_COMPILER_AR "${ar_tool}" CACHE FILEPATH "" FORCE)
		set(CMAKE_CXX_COMPILER_AR "${ar_tool}" CACHE FILEPATH "" FORCE)

		# **캐시만 고치면 안 된다.** `project()` 의 컴파일러 탐지가 같은 이름의 **일반 변수**를
		# 최상위 스코프에 만들어 두고, 일반 변수는 캐시를 가린다. 그래서 캐시엔 llvm-lib 이
		# 적혀 있는데 정작 읽는 쪽은 MSVC lib.exe 를 보는 상태가 된다.
		# 부른 쪽(최상위) 스코프의 일반 변수를 PARENT_SCOPE 로 덮어야 그 그림자가 걷힌다.
		set(CMAKE_AR "${ar_tool}" PARENT_SCOPE)
		set(CMAKE_C_COMPILER_AR "${ar_tool}" PARENT_SCOPE)
		set(CMAKE_CXX_COMPILER_AR "${ar_tool}" PARENT_SCOPE)

		set(CMAKE_C_CREATE_STATIC_LIBRARY "<CMAKE_AR> /nologo <LINK_FLAGS> /out:<TARGET> <OBJECTS>" PARENT_SCOPE)
		set(CMAKE_CXX_CREATE_STATIC_LIBRARY "<CMAKE_AR> /nologo <LINK_FLAGS> /out:<TARGET> <OBJECTS>" PARENT_SCOPE)
		set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> /nologo <LINK_FLAGS> /out:<TARGET> <OBJECTS>" PARENT_SCOPE)
		set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> /nologo <LINK_FLAGS> /out:<TARGET> <OBJECTS>" PARENT_SCOPE)
		set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> /nologo <LINK_FLAGS> /out:<TARGET> <OBJECTS>" PARENT_SCOPE)
		set(CMAKE_CXX_ARCHIVE_APPEND "<CMAKE_AR> /nologo <LINK_FLAGS> /out:<TARGET> <OBJECTS>" PARENT_SCOPE)
		set(CMAKE_C_ARCHIVE_FINISH "" PARENT_SCOPE)
		set(CMAKE_CXX_ARCHIVE_FINISH "" PARENT_SCOPE)

		sw_log(Toolchain STATUS "WindowsToolPaths: archive tool=${ar_tool}")
	endif()
endfunction()
