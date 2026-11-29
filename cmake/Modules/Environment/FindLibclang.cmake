# ==============================================================================
# @file cmake/Modules/Environment/FindLibclang.cmake
# @brief ReflectionParser 가 링크하는 libclang 찾기 — 환경 변수 → toolchain_config.json → 배포판 LLVM(/usr/lib/llvm-N)
# ==============================================================================

# ------------------------------------------------------------------------------
# sw_find_libclang — libclang 라이브러리 · 헤더 폴더 · (Windows) libclang.dll · 내장 헤더 자리(resource dir)를 찾아
#   OUT_LIB · OUT_INCLUDE_DIR · OUT_DLL · OUT_RESOURCE_DIR 에 담는다.
#   못 찾으면 구성을 세운다. 리플렉션 없이 짓는 길은 없다(`sw_require_reflection_parser`).
#   캐시 항목 이름(LIBCLANG_LIB · LIBCLANG_INCLUDE_DIR · DETECTED_LIBCLANG_DLL)은 그대로 둔다(옛 빌드 폴더의 캐시가 이어진다).
# ------------------------------------------------------------------------------
function(sw_find_libclang OUT_LIB OUT_INCLUDE_DIR OUT_DLL OUT_RESOURCE_DIR)
	set(${OUT_LIB} "" PARENT_SCOPE)
	set(${OUT_INCLUDE_DIR} "" PARENT_SCOPE)
	set(${OUT_DLL} "" PARENT_SCOPE)
	set(${OUT_RESOURCE_DIR} "" PARENT_SCOPE)

	set(DETECTED_LLVM_DIR "$ENV{LLVM_DIR}")

	if(NOT DETECTED_LLVM_DIR)
		set(DETECTED_LLVM_DIR "$ENV{LLVM_HOME}")
	endif()

	# toolchain_config.json 은 `DetectToolchain` 이 include 한 생성 파일(ToolchainVars.cmake)이
	# 이미 변수로 풀어 두었다. 여기서 다시 파싱하지 않는다.
	if(NOT DETECTED_LLVM_DIR)
		set(DETECTED_LLVM_DIR "${SW_TOOLCHAIN_LLVM_PATH}")
		set(DETECTED_LIBCLANG_DLL "${SW_TOOLCHAIN_LIBCLANG_DLL_PATH}")
	endif()

	# 환경 변수 · toolchain 에 없으면 배포판 패키지 경로를 찾는다(Ubuntu 의 /usr/lib/llvm-N). 버전 목록을 손으로 들고
	# 있으면 목록보다 새 LLVM 이 깔린 호스트에서 조용히 빠지므로, 설치된 것 중 가장 높은 메이저 버전을 고른다.
	if(NOT DETECTED_LLVM_DIR)
		file(GLOB llvm_candidates LIST_DIRECTORIES true "/usr/lib/llvm-*")
		list(SORT llvm_candidates COMPARE NATURAL ORDER DESCENDING)

		foreach(llvm_candidate IN LISTS llvm_candidates)
			if(EXISTS "${llvm_candidate}/include/clang-c/Index.h")
				set(DETECTED_LLVM_DIR "${llvm_candidate}")
				message(STATUS "[ReflectionParser] Using distro LLVM: ${DETECTED_LLVM_DIR}")
				break()
			endif()
		endforeach()
	endif()

	if(NOT DETECTED_LLVM_DIR)
		message(FATAL_ERROR "[ReflectionParser] LLVM 폴더를 찾지 못했다 — LLVM 을 설치하거나 Config/Environment/toolchain_config.json 의 llvm_path 를 설정하세요.")
	endif()

	set(llvm_install_prefix "${DETECTED_LLVM_DIR}")

	# 배포판 패키지에는 libclang-N.so 처럼 버전이 붙은 이름만 있을 수 있다. 여기도 목록 대신 glob 으로 모은다.
	file(GLOB libclang_versioned "${llvm_install_prefix}/lib/libclang-*.so")
	set(libclang_names libclang clang)

	foreach(libclang_path IN LISTS libclang_versioned)
		get_filename_component(libclang_name "${libclang_path}" NAME_WE)
		string(REGEX REPLACE "^lib" "" libclang_name "${libclang_name}")
		list(APPEND libclang_names "${libclang_name}")
	endforeach()

	find_library(LIBCLANG_LIB
		NAMES ${libclang_names}
		PATHS "${llvm_install_prefix}/lib" "${llvm_install_prefix}/bin" "${llvm_install_prefix}"
		NO_DEFAULT_PATH
	)

	find_path(LIBCLANG_INCLUDE_DIR
		NAMES clang-c/Index.h
		PATHS
		"${llvm_install_prefix}/include"
		/usr/include
		NO_DEFAULT_PATH
	)

	if(NOT LIBCLANG_LIB OR NOT LIBCLANG_INCLUDE_DIR)
		message(FATAL_ERROR
			"[ReflectionParser] '${llvm_install_prefix}' 경로에서 libclang을 찾을 수 없습니다.\n"
			"  LLVM을 설치하거나 Config/Environment/toolchain_config.json 의 llvm_path 를 설정하세요."
		)
	endif()

	# libclang.dll — 파서 옆(BuildTools)으로 복사할 원본. toolchain 이 알려 주지 않았으면 LLVM 폴더에서 찾는다.
	if(NOT DETECTED_LIBCLANG_DLL)
		find_file(
			DETECTED_LIBCLANG_DLL
			NAMES libclang.dll
			HINTS "${llvm_install_prefix}/bin" "${llvm_install_prefix}/lib"
		)
	endif()

	# 내장 헤더 자리는 clang 드라이버가 정하는 꼴(<LLVM>/lib/clang/<메이저 판>)이다. libclang(LLVM 20)은 드라이버에 argv[0] 으로 "clang" 만 넘겨
	# 자기 위치를 이 자리에 쓰지 못하고(CIndex.cpp · CreateInvocationFromCommandLine.cpp), Windows 에서는 DLL 을 파서 옆으로 복사하기까지 한다.
	# 그래서 파서가 `-resource-dir` 로 넘길 값을 여기서 정해 실행 파일에 굽는다(ccls 의 CLANG_RESOURCE_DIRECTORY 와 같은 자리). MSVC · Windows SDK 헤더는 드라이버가 스스로 찾는다.
	file(GLOB list_resource_dir LIST_DIRECTORIES true "${llvm_install_prefix}/lib/clang/*")
	list(FILTER list_resource_dir INCLUDE REGEX "/[0-9]+$")
	list(LENGTH list_resource_dir resource_dir_count)
	if(NOT resource_dir_count EQUAL 1 OR NOT EXISTS "${list_resource_dir}/include/stddef.h")
		message(FATAL_ERROR "[ReflectionParser] '${llvm_install_prefix}/lib/clang/' 아래에 clang 내장 헤더 폴더(<판>/include/stddef.h)가 정확히 하나여야 한다 (찾은 것: '${list_resource_dir}')")
	endif()

	set(${OUT_LIB} "${LIBCLANG_LIB}" PARENT_SCOPE)
	set(${OUT_INCLUDE_DIR} "${LIBCLANG_INCLUDE_DIR}" PARENT_SCOPE)
	set(${OUT_RESOURCE_DIR} "${list_resource_dir}" PARENT_SCOPE)
	if(DETECTED_LIBCLANG_DLL AND EXISTS "${DETECTED_LIBCLANG_DLL}")
		set(${OUT_DLL} "${DETECTED_LIBCLANG_DLL}" PARENT_SCOPE)
	endif()
endfunction()
