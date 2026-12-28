# ==============================================================================
# @file cmake/Modules/Build/ModuleManifest.cmake
# @brief 모듈 매니페스트(`<모듈>.module.json`) 해석 결과 조회. 실행이 읽는 모듈 표도 그 해석이 쓴다
# ==============================================================================
#
# 해석(켜짐 · 꺼진 까닭 · 의존 확인 · 적재 순서 · 쓰지 않는 키트)은 생성기 한 벌(`Scripts/generators/resolve_modules.py`)이 한다. project() 앞에 configure 생성기와
# 같은 파이썬 프로세스에서 돌고, 그 결과 `<빌드>/Intermediate/Config/ModuleResolution.cmake`(전역 속성 `SW_MODULE_<이름>_*`)는 GenerateConfigConstants.cmake 가 include 한다.
# 틀리면 생성기가 멈추고 구성이 선다. 언리얼 UBT 가 `.Build.cs` · `.uplugin` 을 한 번 해석해 빌드에 넘기는 자리다. `Bin` 의 낡은 산출물 지우기는 `ModuleOutputs.cmake` 다.
#
# 실행은 다시 해석하지 않고 같은 생성기가 실행 파일에 넣은 모듈 표(`Intermediate/Generated/sw/config/ModuleTable.gen.h`)를 읽는다.

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 모듈 NAME 이 이 구성에서 켜져 있으면 OUT_VAR 를 ON 으로 둔다. 매니페스트가 없는 모듈은 구성을 세운다(모든 동적 모듈은 매니페스트를 갖는다).
function(sw_is_module_active NAME OUT_VAR)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)

	if(NOT NAME IN_LIST names)
		sw_log(Build FATAL_ERROR "'${NAME}' has no manifest — add ${NAME}.module.json in its module folder")
	endif()

	get_property(active GLOBAL PROPERTY SW_MODULE_${NAME}_ACTIVE)
	set(${OUT_VAR} ${active} PARENT_SCOPE)
endfunction()

# 꺼진 모듈 NAME 의 폴더를 "이 구성이 짓지 않는다" 로 적고 OUT_VAR 를 ON 으로 둔다(켜져 있으면 OFF). 모듈 타깃을 만드는 함수의 첫 줄에서 부른다.
function(sw_skip_inactive_module NAME OUT_VAR)
	sw_is_module_active(${NAME} active)

	if(active)
		set(${OUT_VAR} OFF PARENT_SCOPE)
		return()
	endif()

	get_property(reason GLOBAL PROPERTY SW_MODULE_${NAME}_REASON)
	sw_log(Build STATUS "${NAME} is not built — ${reason}")
	get_property(module_dir GLOBAL PROPERTY SW_MODULE_${NAME}_DIR)
	sw_declare_excluded_folder("${module_dir}")
	set(${OUT_VAR} ON PARENT_SCOPE)
endfunction()

# 모듈 NAME 의 매니페스트 의존 가운데 종류가 TYPE(목록 — `Kit` 하나 또는 `"Kit;GameFramework"`)에 드는 것을 OUT_VAR 에(선언 순서 그대로).
function(sw_get_module_dependencies_of_type NAME TYPE OUT_VAR)
	get_property(list_dependency GLOBAL PROPERTY SW_MODULE_${NAME}_DEPENDENCIES)
	set(list_of_type "")

	foreach(dependency IN LISTS list_dependency)
		get_property(dependency_type GLOBAL PROPERTY SW_MODULE_${dependency}_TYPE)

		if(dependency_type IN_LIST TYPE)
			list(APPEND list_of_type ${dependency})
		endif()
	endforeach()

	set(${OUT_VAR} ${list_of_type} PARENT_SCOPE)
endfunction()
