# ==============================================================================
# @file cmake/Modules/Build/ModuleManifest.cmake
# @brief 모듈 매니페스트(`<모듈>.module.json`) 해석 결과 받기 · 조회. 실행이 읽는 모듈 표도 그 해석이 쓴다
# ==============================================================================
#
# 해석(켜짐 · 꺼진 까닭 · 의존 확인 · 적재 순서 · 쓰지 않는 키트)은 생성기 한 벌(`Scripts/generators/resolve_modules.py`)이 하고, 여기는 그 결과
# `<빌드>/intermediate/config/ModuleResolution.cmake`(전역 속성 `SW_MODULE_<이름>_*`)를 include 한다. 언리얼 UBT 가 `.Build.cs` · `.uplugin` 을
# 한 번 해석해 빌드에 넘기는 자리다. 켜짐을 묻는 쪽은 `ModuleActivation.cmake`, `Bin` 의 낡은 산출물 지우기는 `ModuleOutputs.cmake` 다.
#
# 실행은 다시 해석하지 않고 같은 생성기가 실행 파일에 넣은 모듈 표(`generated/sw/config/ModuleTable.gen.h`)를 읽는다.

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../Config/JsonValue.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Environment/PythonScript.cmake")

# 저장소의 매니페스트를 이 구성(플랫폼 · 구성 · 빌드 타깃 · 정적 RHI · SW_BUILD_UNUSED_KITS)으로 해석한다.
# 결과: 전역 속성 `SW_MODULE_NAMES`, `SW_MODULE_<이름>_ACTIVE`(ON/OFF) · `_REASON` · `_KIND` · `_DIR` · `_FILE` · `_TARGETS` · `_DEPENDENCIES`,
# `SW_MODULE_LOAD_ORDER`, `SW_MODULE_ORDER_<종류>`. 틀리면 생성기가 멈추고 구성이 선다.
function(sw_resolve_module_manifests)
	set(table "${CMAKE_BINARY_DIR}/intermediate/config/ModuleResolution.cmake")
	set(list_argument --output "${table}" --header "${CMAKE_BINARY_DIR}/generated/sw/config/ModuleTable.gen.h" --platform ${SW_PLATFORM_NAME} --configuration ${SW_CONFIGURATION_NAME} --target-type ${SW_TARGET_TYPE} --game-name ${SW_GAME_NAME})

	# 정적 모듈 구성(배포 · 웹 · Android 개발)은 RHI 백엔드 하나(SW_SHIPPING_RHI_BACKEND)를 Engine 에 링크한다. 그 백엔드만 켜진다.
	if(SW_STATIC_MODULES)
		set(static_rhi_module "${SW_RHI_BACKEND_${SW_SHIPPING_RHI_BACKEND}_MODULE}")
		if(static_rhi_module STREQUAL "")
			sw_log(Build FATAL_ERROR "SW_SHIPPING_RHI_BACKEND='${SW_SHIPPING_RHI_BACKEND}' is not an RHI backend of Config/Engine/CookContract.json (${SW_RHI_BACKEND_NAMES})")
		endif()
		list(APPEND list_argument --static-rhi-backend ${SW_SHIPPING_RHI_BACKEND} --static-rhi-module ${static_rhi_module})
	endif()
	# 활성 게임이 쓰지 않는 키트는 짓지 않는다. 모듈 표에도 두지 않으므로 런타임은 그 키트를 모른다.
	if(DEFINED SW_BUILD_UNUSED_KITS AND NOT SW_BUILD_UNUSED_KITS)
		list(APPEND list_argument --prune-unused-kits)
	endif()

	sw_run_scripts_command(resolve-modules ARGS ${list_argument} REQUIRED)
	include("${table}")
	# 생성기가 읽은 파일(매니페스트 · 생성기 .py)이 바뀌면 configure 를 다시 돈다.
	file(STRINGS "${CMAKE_BINARY_DIR}/intermediate/config/ModuleResolution.deps" list_configure_input)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list_configure_input}) # 뿌리 CMakeLists 가 부른다

	get_property(order GLOBAL PROPERTY SW_MODULE_LOAD_ORDER)
	# 정적 구성도 지운다 — 배포 구성의 `Bin` 최상위에도 옛 배치의 서드파티 DLL 이 남아 `Bin/ThirdParty` 보다 먼저 찾힌다(응용 프로그램 폴더가 사용자 폴더보다 앞).
	sw_remove_stale_binary_outputs("${order}")

	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	list(LENGTH names manifest_count)
	list(LENGTH order active_count)
	sw_log(Build STATUS "${active_count} of ${manifest_count} modules active (${SW_PLATFORM_NAME} ${SW_CONFIGURATION_NAME} ${SW_TARGET_TYPE})")
endfunction()

# 지금 보는 CMakeLists 의 폴더(`CMAKE_CURRENT_SOURCE_DIR`)에 매니페스트를 둔 모듈의 이름을 OUT_VAR 에. 모듈 이름의 원본은 매니페스트의 `_name` 하나다 —
# 모듈을 만드는 함수(`sw_add_game_framework_kit` · `sw_add_dev_feature` · `sw_add_editor_extension`)가 이름을 인자로 다시 받지 않는다.
# 폴더에 매니페스트가 없거나 둘 이상이면 구성을 세운다(Windows 경로는 대소문자를 가리지 않아 소문자로 견준다).
function(sw_get_module_name_of_folder OUT_VAR)
	# 폴더 → 모듈 표는 처음 물을 때 한 번 만든다(부를 때마다 모든 모듈을 돌지 않는다).
	get_property(mapped GLOBAL PROPERTY SW_MODULE_FOLDER_MAPPED)
	if(NOT mapped)
		set_property(GLOBAL PROPERTY SW_MODULE_FOLDER_MAPPED ON)
		get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
		foreach(name IN LISTS names)
			get_property(directory GLOBAL PROPERTY SW_MODULE_${name}_DIR)
			string(TOLOWER "${directory}" directory_lower)
			set_property(GLOBAL APPEND PROPERTY "SW_MODULE_AT_FOLDER:${directory_lower}" ${name})
		endforeach()
	endif()
	string(TOLOWER "${CMAKE_CURRENT_SOURCE_DIR}" current_directory)
	get_property(list_found GLOBAL PROPERTY "SW_MODULE_AT_FOLDER:${current_directory}")

	list(LENGTH list_found found_count)
	if(NOT found_count EQUAL 1)
		sw_log(Build FATAL_ERROR "${CMAKE_CURRENT_SOURCE_DIR} must hold exactly one <module>.module.json next to its CMakeLists.txt (found ${found_count}: ${list_found})")
	endif()

	set(${OUT_VAR} ${list_found} PARENT_SCOPE)
endfunction()

# 종류가 KIND 인 모듈의 폴더를 의존 순서로(동점은 이름 순) OUT_VAR 에. 꺼진 것도 든다(그 폴더의 팩토리가 "짓지 않는다" 로 적고 건너뛴다).
# 의존 순서인 이유: 키트가 매니페스트의 키트 의존 타깃을 링크한다(`sw_add_game_framework_kit` — 그 타깃이 먼저 있어야 한다).
function(sw_get_module_folders_of_kind KIND OUT_VAR)
	get_property(of_kind GLOBAL PROPERTY SW_MODULE_ORDER_${KIND})
	set(directories "")

	foreach(name IN LISTS of_kind)
		get_property(directory GLOBAL PROPERTY SW_MODULE_${name}_DIR)
		list(APPEND directories "${directory}")
	endforeach()

	set(${OUT_VAR} ${directories} PARENT_SCOPE)
endfunction()

# 모듈 NAME 의 매니페스트 의존 가운데 종류가 KIND(목록 — `Kit` 하나 또는 `"Kit;GameFramework"`)에 드는 것을 OUT_VAR 에(선언 순서 그대로).
function(sw_get_module_dependencies_of_kind NAME KIND OUT_VAR)
	get_property(list_dependency GLOBAL PROPERTY SW_MODULE_${NAME}_DEPENDENCIES)
	set(list_of_kind "")

	foreach(dependency IN LISTS list_dependency)
		get_property(dependency_kind GLOBAL PROPERTY SW_MODULE_${dependency}_KIND)

		if(dependency_kind IN_LIST KIND)
			list(APPEND list_of_kind ${dependency})
		endif()
	endforeach()

	set(${OUT_VAR} ${list_of_kind} PARENT_SCOPE)
endfunction()
