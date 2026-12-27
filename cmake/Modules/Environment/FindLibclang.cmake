# ==============================================================================
# @file cmake/Modules/Environment/FindLibclang.cmake
# @brief ReflectionParser 가 링크하는 libclang 찾기 — setup 이 고른 LLVM(ToolchainConfig.json llvm_path) 안에서만 본다
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ------------------------------------------------------------------------------
# sw_find_libclang — libclang 라이브러리 · 헤더 폴더 · (Windows) libclang.dll · 내장 헤더 자리(resource dir)를 찾아
#   OUT_LIB · OUT_INCLUDE_DIR · OUT_DLL · OUT_RESOURCE_DIR 에 담는다.
#   못 찾으면 구성을 세운다. 리플렉션 없이 짓는 길은 없다(`sw_require_reflection_parser_internal`).
#   캐시 항목 이름(LIBCLANG_LIB · LIBCLANG_INCLUDE_DIR)은 그대로 둔다(옛 빌드 폴더의 캐시가 이어진다).
# ------------------------------------------------------------------------------
function(sw_find_libclang OUT_LIB OUT_INCLUDE_DIR OUT_DLL OUT_RESOURCE_DIR)
	set(${OUT_LIB} "" PARENT_SCOPE)
	set(${OUT_INCLUDE_DIR} "" PARENT_SCOPE)
	set(${OUT_DLL} "" PARENT_SCOPE)
	set(${OUT_RESOURCE_DIR} "" PARENT_SCOPE)

	# LLVM 폴더는 setup 이 고른 llvm_path 하나다(환경 변수 · 배포판 /usr/lib/llvm-N 도 setup 의 tool_install.py 가 본다). DetectToolchain 이 include 한
	# ToolchainVars.cmake 의 값을 쓰고, 비었으면 멈춘다.
	set(llvm_install_prefix "${SW_TOOLCHAIN_LLVM_PATH}")

	if(NOT llvm_install_prefix OR NOT IS_DIRECTORY "${llvm_install_prefix}")
		sw_log(Toolchain FATAL_ERROR "ReflectionParser: ${SW_DIR_BUILD_ENV}/${SW_FILE_TOOLCHAIN_CONFIG} 의 llvm_path('${llvm_install_prefix}')가 폴더가 아니다 — py -3 -m Scripts setup --install 로 LLVM 을 받거나 LLVM_DIR 을 정하고 다시 구성하세요.")
	endif()

	# 배포판 패키지에는 libclang-N.so 처럼 버전이 붙은 이름만 있을 수 있다. 여기도 목록 대신 glob 으로 모은다.
	file(GLOB libclang_versioned "${llvm_install_prefix}/lib/libclang-*.so")
	set(libclang_names libclang clang)

	foreach(libclang_path IN LISTS libclang_versioned)
		get_filename_component(libclang_name "${libclang_path}" NAME_WE)
		string(REGEX REPLACE "^lib" "" libclang_name "${libclang_name}")
		list(APPEND libclang_names "${libclang_name}")
	endforeach()

	# find_library · find_path 는 캐시에 값이 있으면 다시 찾지 않는다. 캐시 값을 찾은 LLVM 폴더에 묶어, setup 이 다른 LLVM 을 고르거나 그 파일이 사라지면
	# 옛 libclang(다른 판)을 그대로 링크하지 않고 새로 찾는다.
	if(NOT "${SW_LIBCLANG_SEARCH_PREFIX}" STREQUAL "${llvm_install_prefix}" OR (LIBCLANG_LIB AND NOT EXISTS "${LIBCLANG_LIB}")
	   OR (LIBCLANG_INCLUDE_DIR AND NOT EXISTS "${LIBCLANG_INCLUDE_DIR}/clang-c/Index.h"))
		unset(LIBCLANG_LIB CACHE)
		unset(LIBCLANG_INCLUDE_DIR CACHE)
		set(SW_LIBCLANG_SEARCH_PREFIX "${llvm_install_prefix}" CACHE INTERNAL "LIBCLANG_LIB · LIBCLANG_INCLUDE_DIR 를 찾은 LLVM 폴더")
	endif()

	find_library(LIBCLANG_LIB
		NAMES ${libclang_names}
		PATHS "${llvm_install_prefix}/lib" "${llvm_install_prefix}/bin" "${llvm_install_prefix}"
		NO_DEFAULT_PATH
	)

	find_path(LIBCLANG_INCLUDE_DIR
		NAMES clang-c/Index.h
		PATHS
		"${llvm_install_prefix}/include"
		NO_DEFAULT_PATH
	)

	if(NOT LIBCLANG_LIB OR NOT LIBCLANG_INCLUDE_DIR)
		sw_log(Toolchain FATAL_ERROR
			"ReflectionParser: '${llvm_install_prefix}' 경로에서 libclang을 찾을 수 없습니다.\n"
			"  py -3 -m Scripts setup --install 로 LLVM 키트를 받거나 libclang 이 든 LLVM 을 LLVM_DIR 로 정하고 다시 구성하세요."
		)
	endif()

	# libclang.dll — 파서 옆(BuildTools)으로 복사할 원본. setup 이 적은 libclang_dll_path 다(리눅스는 동적 링커가 찾아 복사하지 않는다).
	set(libclang_dll "")
	if(CMAKE_HOST_WIN32)
		set(libclang_dll "${SW_TOOLCHAIN_LIBCLANG_DLL_PATH}")
		if(NOT libclang_dll OR NOT EXISTS "${libclang_dll}")
			sw_log(Toolchain FATAL_ERROR "ReflectionParser: ${SW_DIR_BUILD_ENV}/${SW_FILE_TOOLCHAIN_CONFIG} 의 libclang_dll_path('${libclang_dll}')가 없다 — py -3 -m Scripts setup")
		endif()
	endif()

	# 내장 헤더 자리는 clang 드라이버가 정하는 꼴(<LLVM>/lib/clang/<메이저 판>)이다. libclang(LLVM 20)은 드라이버에 argv[0] 으로 "clang" 만 넘겨
	# 자기 위치를 이 자리에 쓰지 못하고(CIndex.cpp · CreateInvocationFromCommandLine.cpp), Windows 에서는 DLL 을 파서 옆으로 복사하기까지 한다.
	# 그래서 파서가 `-resource-dir` 로 넘길 값을 여기서 정해 실행 파일에 굽는다(ccls 의 CLANG_RESOURCE_DIRECTORY 와 같은 자리). MSVC · Windows SDK 헤더는 드라이버가 스스로 찾는다.
	file(GLOB list_resource_dir LIST_DIRECTORIES true "${llvm_install_prefix}/lib/clang/*")
	list(FILTER list_resource_dir INCLUDE REGEX "/[0-9]+$")
	list(LENGTH list_resource_dir resource_dir_count)
	if(NOT resource_dir_count EQUAL 1 OR NOT EXISTS "${list_resource_dir}/include/stddef.h")
		sw_log(Toolchain FATAL_ERROR "ReflectionParser: '${llvm_install_prefix}/lib/clang/' 아래에 clang 내장 헤더 폴더(<판>/include/stddef.h)가 정확히 하나여야 한다 (찾은 것: '${list_resource_dir}')")
	endif()

	set(${OUT_LIB} "${LIBCLANG_LIB}" PARENT_SCOPE)
	set(${OUT_INCLUDE_DIR} "${LIBCLANG_INCLUDE_DIR}" PARENT_SCOPE)
	set(${OUT_RESOURCE_DIR} "${list_resource_dir}" PARENT_SCOPE)
	set(${OUT_DLL} "${libclang_dll}" PARENT_SCOPE)
endfunction()
