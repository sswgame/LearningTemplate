# ==============================================================================
# @file cmake/ScriptMode/DeployModuleRuntimeDLLs.cmake
# @brief `cmake -P` 스크립트 — `Bin/Modules` 의 DLL 이 쓰는 서드파티 DLL 을 `Bin/ThirdParty` 에 한 벌 둔다(`sw_deploy_module_runtime_dlls_internal` 가 POST_BUILD 로 부른다)
#
# vcpkg 의 applocal(`z-applocal`)은 의존 DLL 을 대상 바이너리 **옆에** 복사한다. 이미지마다 옆에 두면 폴더마다 한 벌씩 생기고,
# 의존성 기준선을 올릴 때 사본끼리 버전이 어긋날 수 있다. 그래서 이미지마다 따로 둔 스테이지 폴더에 이미지를 하드 링크로 두고 applocal 을 돌린 뒤,
# 복사된 DLL 만 서드파티 폴더로 옮긴다. 스테이지가 이미지마다라 병렬 링크끼리 같은 폴더를 다투지 않는다.
#
# applocal 은 하나씩만 돈다(아래 잠금). 그래서 옮길 것이 없는 이미지는 줄을 서기 전에 끝낸다 — applocal 은 대상의 import 이름 가운데 설치 폴더에 있는 것과
# 그 DLL 이 다시 import 하는 것만 옮긴다. 설치 폴더의 DLL 을 import 하지 않는 이미지(Debug 빌드의 모듈 이미지 161 개 가운데 139 개, 2026-12-27 import 표 대조)와,
# import 하지만 그 DLL 들이 이미 서드파티 폴더에 같은 바이트로 있는 이미지(Engine 뒤에 링크되는 에디터 확장의 freetype, 다시 링크한 이미지)가 그렇다.
# 줄을 서면 이미지마다 약 1 초다(2026-12-28 메인 폴더 Ninja-Release 의 .ninja_log: 같은 때 링크를 시작한 에디터 확장 다섯이 0.6 · 1.6 · 2.6 · 3.7 · 4.6 초에 끝났다).
#
# 인자: MODULE_FILE(이미지) · STAGE_DIR(이 이미지의 스테이지 폴더) · BIN_DIR(옮길 폴더 `Bin/ThirdParty`) · VCPKG_EXECUTABLE · INSTALLED_BIN_DIR(vcpkg 설치 트리의 bin)
# ==============================================================================
cmake_minimum_required(VERSION 3.21)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Modules/Config/Log.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/ScriptArgs.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Build/PEImports.cmake")
sw_require_script_args(SCRIPT DeployModuleRuntimeDLLs NON_EMPTY MODULE_FILE STAGE_DIR BIN_DIR VCPKG_EXECUTABLE INSTALLED_BIN_DIR)

# 이 이미지가 (설치 폴더의 다른 DLL 을 거쳐서라도) import 하는 설치 폴더의 DLL 이 모두 서드파티 폴더에 같은 바이트로 있으면 옮길 것이 없다. 그런 DLL 이 없어도 같다.
# import 표를 읽지 못한 이미지가 하나라도 있으면 OFF 라 아래 길로 간다.
sw_check_image_imports_copied("${MODULE_FILE}" "${INSTALLED_BIN_DIR}" "${BIN_DIR}" is_copied)
if(is_copied)
	return()
endif()

get_filename_component(module_name "${MODULE_FILE}" NAME)
file(REMOVE_RECURSE "${STAGE_DIR}")
file(MAKE_DIRECTORY "${STAGE_DIR}")
# 모듈을 복사하지 않고 하드 링크로 둔다(Debug 모듈은 수십 MB). 다른 볼륨이면 복사로 넘어간다.
file(CREATE_LINK "${MODULE_FILE}" "${STAGE_DIR}/${module_name}" COPY_ON_ERROR)

# 병렬 링크가 같은 `vcpkg.exe` 를 동시에 띄우면 다른 링크가 잡은 순간에 실행이 "resource busy or locked" 로 실패한다(CI Windows STL 잡).
# 모듈 스테이지들의 부모 폴더 잠금으로 applocal · Bin 복사를 한 번에 하나씩 돌린다 — 앞 링크가 놓는 때를 기다린다(시한은 멈춘 빌드를 잡는 안전판).
get_filename_component(stage_root "${STAGE_DIR}" DIRECTORY)
file(LOCK "${stage_root}/deploy-runtime-dlls.lock" GUARD FILE TIMEOUT 600 RESULT_VARIABLE lock_result)
if(NOT lock_result EQUAL 0)
	sw_log(Build FATAL_ERROR "DeployModuleRuntimeDLLs: could not lock ${stage_root}/deploy-runtime-dlls.lock for ${module_name}: ${lock_result}")
endif()
# 백신 검사가 실행 파일을 잡는 것은 이 빌드 밖이라 기다릴 조건이 없다 — 그때만 잠깐 쉬고 다시 띄운다. 스테이지 폴더는 매번 비우고 시작하므로 반복해도 결과가 같다.
set(attempt 0)
while(TRUE)
	math(EXPR attempt "${attempt} + 1")
	execute_process(
		COMMAND "${VCPKG_EXECUTABLE}" z-applocal "--target-binary=${STAGE_DIR}/${module_name}" "--installed-bin-dir=${INSTALLED_BIN_DIR}"
		RESULT_VARIABLE result
		OUTPUT_VARIABLE output
		ERROR_VARIABLE output
	)
	if(result EQUAL 0 OR attempt GREATER_EQUAL 5)
		break()
	endif()
	sw_log(Build STATUS "DeployModuleRuntimeDLLs: z-applocal attempt ${attempt} failed for ${module_name} (${result}), retrying")
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 2)
	file(REMOVE_RECURSE "${STAGE_DIR}")
	file(MAKE_DIRECTORY "${STAGE_DIR}")
	file(CREATE_LINK "${MODULE_FILE}" "${STAGE_DIR}/${module_name}" COPY_ON_ERROR)
endwhile()
if(NOT result EQUAL 0)
	sw_log(Build FATAL_ERROR "DeployModuleRuntimeDLLs: vcpkg z-applocal failed for ${module_name} (${result}):\n${output}")
endif()

file(MAKE_DIRECTORY "${BIN_DIR}")
file(GLOB staged_files LIST_DIRECTORIES false "${STAGE_DIR}/*")
foreach(path IN LISTS staged_files)
	get_filename_component(file_name "${path}" NAME)
	if(file_name STREQUAL module_name)
		continue()
	endif()
	# 다른 모듈의 링크가 같은 DLL 을 같은 때 옮길 수 있다 — 복사가 실패해도 결과가 같은 바이트면 받아들인다.
	file(COPY_FILE "${path}" "${BIN_DIR}/${file_name}" ONLY_IF_DIFFERENT RESULT copy_result)
	if(NOT copy_result EQUAL 0)
		file(SHA256 "${path}" staged_hash)
		set(bin_hash "")
		if(EXISTS "${BIN_DIR}/${file_name}")
			file(SHA256 "${BIN_DIR}/${file_name}" bin_hash)
		endif()
		if(NOT staged_hash STREQUAL bin_hash)
			sw_log(Build FATAL_ERROR "DeployModuleRuntimeDLLs: Cannot copy ${file_name} into ${BIN_DIR} (in use by a running process?): ${copy_result}")
		endif()
	endif()
endforeach()
file(REMOVE_RECURSE "${STAGE_DIR}")
