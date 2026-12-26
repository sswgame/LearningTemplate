# ==============================================================================
# @file cmake/Modules/Build/RuntimeDependencies.cmake
# @brief project() 이후: vcpkg include/bin 경로 조회 + 런타임 파일 복사 큐 · 런타임 DLL 복사 헬퍼 · 실행 파일 폴더 아래 배치(sw_deploy_runtime_dependencies)
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ------------------------------------------------------------------------------
# 1) sw_get_vcpkg_paths — vcpkg 설치 트리의 include · bin/lib 폴더 후보
# 트리플릿이 정해지기 전이면 둘 다 빈 목록이다.
# ------------------------------------------------------------------------------
function(sw_get_vcpkg_paths OUT_INC_DIRS OUT_BIN_DIRS)
	set(list_include_dir "")
	set(list_bin_dir "")
	if(VCPKG_TARGET_TRIPLET)
		foreach(installed_root "${VCPKG_INSTALLED_DIR}" "${SW_VCPKG_ROOT}/installed")
			if(installed_root AND NOT installed_root STREQUAL "/installed")
				list(APPEND list_include_dir "${installed_root}/${VCPKG_TARGET_TRIPLET}/include")
				list(APPEND list_bin_dir "${installed_root}/${VCPKG_TARGET_TRIPLET}/bin" "${installed_root}/${VCPKG_TARGET_TRIPLET}/lib")
			endif()
		endforeach()
	endif()
	set(${OUT_INC_DIRS} ${list_include_dir} PARENT_SCOPE)
	set(${OUT_BIN_DIRS} ${list_bin_dir} PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# 2) sw_link_vcpkg_header_only_target — vcpkg include를 SYSTEM INTERFACE로
# ------------------------------------------------------------------------------
function(sw_link_vcpkg_header_only_target TARGET_NAME)
	sw_get_vcpkg_paths(inc_dirs bin_dirs)

	foreach(dir IN LISTS inc_dirs)
		if(EXISTS "${dir}")
			target_include_directories(${TARGET_NAME} SYSTEM INTERFACE "${dir}")
		endif()
	endforeach()

	target_include_directories(${TARGET_NAME} SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
endfunction()

# ------------------------------------------------------------------------------
# 3) 런타임 복사 큐 — 실제 POST_BUILD는 sw_apply_runtime_copies
# sw_copy_vcpkg_file_internal: bin 디렉터리의 지정 파일
# sw_copy_vcpkg_shared_lib_internal: 플랫폼별 .dll / .so
# ------------------------------------------------------------------------------
# vcpkg bin의 지정 파일을 런타임 복사 큐에 넣습니다. 못 찾으면 구성 오류.
function(sw_copy_vcpkg_file_internal TARGET_NAME FILE_NAME SUBDIR)
	sw_get_vcpkg_paths(inc_dirs bin_dirs)
	set(found_file "")

	foreach(dir IN LISTS bin_dirs)
		if(EXISTS "${dir}/${FILE_NAME}")
			set(found_file "${dir}/${FILE_NAME}")
			break()
		endif()
	endforeach()

	if(found_file)
		sw_queue_runtime_copy(${TARGET_NAME} "${found_file}" "${SUBDIR}")
	else()
		sw_log(Build FATAL_ERROR "sw_copy_vcpkg_file_internal: ${FILE_NAME} for ${TARGET_NAME} not found in vcpkg bin folders (${bin_dirs}) - check vcpkg.json for ${VCPKG_TARGET_TRIPLET}")
	endif()
endfunction()

# 플랫폼 접두사/접미사를 붙여 sw_copy_vcpkg_file_internal에 위임합니다.
function(sw_copy_vcpkg_shared_lib_internal TARGET_NAME LIB_BASE_NAME SUBDIR)
	set(lib_name "${CMAKE_SHARED_LIBRARY_PREFIX}${LIB_BASE_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX}")

	sw_copy_vcpkg_file_internal(${TARGET_NAME} "${lib_name}" "${SUBDIR}")
endfunction()

# ------------------------------------------------------------------------------
# 4) sw_copy_vulkan_validation_runtime_internal — Khronos validation(mimalloc · SPIRV-Tools · 유틸은 레이어에 정적으로 들어 있다 — ThirdParty/mimalloc · ThirdParty/vulkan 의 vcpkg-port)
# 레이어는 vcpkg.json 이 Windows 에서만 받는다(Linux · Android · 웹은 시스템 · 없음) — 그 밖에서는 부르지 않는다.
# ------------------------------------------------------------------------------
# 매니페스트(.json)와 DLL 은 다른 서드파티 DLL 과 같은 `Bin/ThirdParty` 에 둔다 — 로더는 매니페스트를 `VK_LAYER_PATH` 폴더(`VulkanRHIDevice.cpp`)에서 찾고 그 안 `library_path` 가 매니페스트 옆 DLL 을 가리킨다.
function(sw_copy_vulkan_validation_runtime_internal TARGET_NAME)
	sw_copy_vcpkg_shared_lib_internal(${TARGET_NAME} "VkLayer_khronos_validation" ${SW_THIRD_PARTY_FOLDER_NAME})
	sw_copy_vcpkg_file_internal(${TARGET_NAME} "VkLayer_khronos_validation.json" ${SW_THIRD_PARTY_FOLDER_NAME})
endfunction()

# ------------------------------------------------------------------------------
# 5) sw_copy_tracy_runtime — TracyClient.dll(개발 도구 DevTools 가 `-gv_tracy` 때 `Bin/ThirdParty` 에서 연다 — TracyProfilerBackend.cpp)
# vcpkg 의 Debug DLL 은 debug/bin/Debug/ 에 있어 applocal 이 찾지 못한다. 임포트 타깃이 아는 구성별 위치를 그대로 옮긴다.
# Tracy 를 링크하지 않은 구성(Shipping · SW_ENABLE_TRACY=OFF · 리눅스 정적)은 아무것도 하지 않는다.
# ------------------------------------------------------------------------------
function(sw_copy_tracy_runtime TARGET_NAME)
	if(SW_SHIPPING_BUILD OR NOT SW_ENABLE_TRACY OR NOT WIN32 OR NOT TARGET Tracy::TracyClient)
		return()
	endif()

	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		get_target_property(tracy_dll Tracy::TracyClient IMPORTED_LOCATION_DEBUG)
	else()
		get_target_property(tracy_dll Tracy::TracyClient IMPORTED_LOCATION_RELEASE)
	endif()

	if(NOT tracy_dll)
		sw_log(Build FATAL_ERROR "sw_copy_tracy_runtime: Tracy::TracyClient has no IMPORTED_LOCATION for ${CMAKE_BUILD_TYPE}")
	endif()
	sw_queue_runtime_copy(${TARGET_NAME} "${tracy_dll}" "${SW_THIRD_PARTY_FOLDER_NAME}")
endfunction()

# ------------------------------------------------------------------------------
# 런타임 파일 복사 큐 — POST_BUILD는 sw_apply_runtime_copies 가 한 번에 붙인다
# ------------------------------------------------------------------------------
# 실행 파일 폴더 아래 SUBDIR 하위 폴더에 놓는다(서드파티 DLL 의 `ThirdParty`. 최상위면 ""). 항목은 `<하위 폴더>|<원본>` 글로 쌓는다.
function(sw_queue_runtime_copy TARGET_NAME SRC_FILE SUBDIR)
	if(NOT TARGET ${TARGET_NAME})
		sw_log(Build FATAL_ERROR "sw_queue_runtime_copy: target '${TARGET_NAME}' does not exist")
	endif()

	# 없는 파일은 구성 오류 — 조용히 넘기면 실행 때(검증 레이어 LAYER_NOT_PRESENT · DLL 없음)에야 드러난다. 선택 파일은 부르는 쪽이 거른다.
	if(NOT SRC_FILE OR NOT EXISTS "${SRC_FILE}")
		sw_log(Build FATAL_ERROR "sw_queue_runtime_copy: '${SRC_FILE}' for ${TARGET_NAME} does not exist")
	endif()

	set_property(TARGET ${TARGET_NAME} APPEND PROPERTY SW_RUNTIME_COPY_FILES "${SUBDIR}|${SRC_FILE}")
	set_property(TARGET ${TARGET_NAME} APPEND PROPERTY LINK_DEPENDS "${SRC_FILE}")   # 복사는 링크 뒤에 돈다 — 링크하지 않는 DLL(검증 레이어)만 바뀌어도 다시 링크해 옛 사본이 남지 않게
endfunction()

function(sw_apply_runtime_copies TARGET_NAME)
	if(NOT TARGET ${TARGET_NAME})
		sw_log(Build FATAL_ERROR "sw_apply_runtime_copies: target '${TARGET_NAME}' does not exist")
	endif()

	get_property(already TARGET ${TARGET_NAME} PROPERTY SW_RUNTIME_COPIES_EMITTED)

	if(already)
		return()
	endif()

	get_property(files TARGET ${TARGET_NAME} PROPERTY SW_RUNTIME_COPY_FILES)

	if(NOT files)
		return()
	endif()

	list(REMOVE_DUPLICATES files)
	set(names "")
	set(commands "")

	foreach(entry IN LISTS files)
		string(FIND "${entry}" "|" separator)
		string(SUBSTRING "${entry}" 0 ${separator} subdir)
		math(EXPR source_start "${separator} + 1")
		string(SUBSTRING "${entry}" ${source_start} -1 source)
		get_filename_component(name "${source}" NAME)
		set(destination_dir "$<TARGET_FILE_DIR:${TARGET_NAME}>")
		if(subdir)
			set(destination_dir "${destination_dir}/${subdir}")
			list(APPEND names "${subdir}/${name}")
			list(APPEND commands COMMAND ${CMAKE_COMMAND} -E make_directory "${destination_dir}")
		else()
			list(APPEND names "${name}")
		endif()
		list(APPEND commands
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${source}"
			"${destination_dir}/${name}"
		)
	endforeach()

	list(JOIN names ", " summary)
	add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
		${commands}
		COMMENT "[${TARGET_NAME}] Runtime deps: ${summary}"
		VERBATIM
	)
	set_property(TARGET ${TARGET_NAME} PROPERTY SW_RUNTIME_COPIES_EMITTED TRUE)
endfunction()

# ------------------------------------------------------------------------------
# 실행 파일 폴더 아래(`Bin/ThirdParty`)에 놓을 런타임 DLL — 구성마다 실제로 쓰는 것만. `Bin` 최상위에는 두지 않는다(ModuleOutputs.cmake 머리말).
#   DXC        : 개발 구성만 — 런타임 HLSL 컴파일 · DXIL 리플렉션 · 셰이더 쿠킹(배포 팩도 호스트 개발 빌드가 굽는다). 배포 구성은 컴파일러를 쓰지 않는다(언리얼도 셰이더 컴파일러는 쿠커 쪽에만 둔다).
#   검증 레이어 : SW_VULKAN_VALIDATION 인 Windows 구성만(OutputLayout.cmake 의 정의 하나를 VulkanRHIDevice 도 매크로로 읽는다)
#   Tracy      : 개발 빌드 · Windows · SW_ENABLE_TRACY (함수 안에서 거른다)
#   Tint       : WebGPU 셰이더 대상(SPIR-V → WGSL)의 쿠킹 도구 — DXC 와 같은 이유로 개발 구성에만 둔다(ThirdParty/dawn, 웹 · Android · 서버는 함수 안에서 거른다)
function(sw_deploy_runtime_dependencies TARGET_NAME)
	if(NOT SW_SHIPPING_BUILD)
		sw_copy_dxc_dlls(${TARGET_NAME})
		sw_copy_tint_tool(${TARGET_NAME})
	endif()
	if(SW_VULKAN_VALIDATION AND WIN32)   # 레이어를 vcpkg 가 주는 곳은 Windows 뿐(vcpkg.json) — Linux 는 시스템 레이어를 쓴다
		sw_copy_vulkan_validation_runtime_internal(${TARGET_NAME})
	endif()
	sw_copy_tracy_runtime(${TARGET_NAME})
	sw_apply_runtime_copies(${TARGET_NAME})
endfunction()
