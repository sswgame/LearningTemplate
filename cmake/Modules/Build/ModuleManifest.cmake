# ==============================================================================
# @file cmake/Modules/Build/ModuleManifest.cmake
# @brief 모듈 매니페스트(`<모듈>.module.json`) 해석 결과 받기 · 조회, Dev 는 매니페스트를 `Bin/Modules/` 에 복사한다
# ==============================================================================
#
# 해석(켜짐 · 꺼진 까닭 · 의존 확인 · 적재 순서 · 쓰지 않는 키트)은 생성기 한 벌(`Scripts/generators/resolve_modules.py`)이 하고, 여기는 그 결과
# `<빌드>/generated/sw/config/ModuleResolution.cmake`(전역 속성 `SW_MODULE_<이름>_*`)를 include 한다. 언리얼 UBT 가 `.Build.cs` · `.uplugin` 을
# 한 번 해석해 빌드에 넘기는 자리다. 켜짐을 묻는 쪽은 `ModuleActivation.cmake`, `Bin` 의 낡은 산출물 지우기는 `ModuleOutputs.cmake` 다.
#
# 런타임(`Engine/Module/ModuleCatalog.cpp`)도 같은 규칙으로 다시 해석한다. 결과(켜진 모듈 · 적재 순서)를 `Bin/Modules/ResolvedModules.txt` 로 남겨
# 테스트(`ModuleCatalogTest.BuildAndRuntimeAgree`)가 C++ 해석과 견준다.

include("${CMAKE_CURRENT_LIST_DIR}/../Config/JsonValue.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Environment/PythonScript.cmake")

# Dev 는 매니페스트를 실행 파일 옆 `Modules/` 에 둔다. App 이 같은 규칙으로 다시 해석해 적재 순서를 정한다. 꺼진 모듈의 것도 둬서 무엇이 왜 꺼졌는지 App 도 안다.
# 둘 목록(CATALOG)은 해석이 정했다(쓰지 않아 뺀 키트와 그것에 기대는 매니페스트는 빠진다).
# 그래서 App 이 `Source/` 원본을 직접 읽지 않고 이 사본을 둔다: 원본에는 짓지 않은 키트가 섞이고, 원본만 고친 뒤(모듈 창) 다시 짓기 전에는 `Bin` 의 모듈과 어긋난다
# (언리얼도 빌드가 실행 파일 옆에 `.modules` 를 쓴다).
function(sw_write_runtime_module_catalog LOAD_ORDER CATALOG)
	set(catalog_directory "${CMAKE_BINARY_DIR}/Bin/Modules")
	file(MAKE_DIRECTORY "${catalog_directory}")

	# 옛 매니페스트는 **복사 전에** 지운다. Windows 에서 대소문자만 바뀐 이름은 같은 파일이라 복사가 옛 철자 파일 이름을 그대로 두고,
	# 복사 뒤에 글자 그대로 비교해 지우면 방금 복사한 매니페스트를 지운다.
	file(GLOB existing_list "${catalog_directory}/*.module.json")
	foreach(existing IN LISTS existing_list)
		get_filename_component(existing_file "${existing}" NAME)
		string(REGEX REPLACE "\\.module\\.json$" "" existing_name "${existing_file}")
		if(NOT existing_name IN_LIST CATALOG)
			file(REMOVE "${existing}")
		endif()
	endforeach()

	foreach(name IN LISTS CATALOG)
		get_property(file GLOBAL PROPERTY SW_MODULE_${name}_FILE)
		configure_file("${file}" "${catalog_directory}/${name}.module.json" COPYONLY)
	endforeach()

	list(JOIN LOAD_ORDER "\n" order_text)
	file(CONFIGURE OUTPUT "${catalog_directory}/ResolvedModules.txt" CONTENT "${order_text}\n")
	# `Modules/SWGame` 이 어느 게임인가 — `GameSelection` 이 읽는다(이름을 엔진 TU 에 굽지 않아 활성 게임을 바꿔도 엔진이 다시 컴파일되지 않는다).
	file(CONFIGURE OUTPUT "${catalog_directory}/${SW_FILE_ACTIVE_GAME}" CONTENT "${SW_GAME_NAME}\n")
endfunction()

# 저장소의 매니페스트를 이 구성(플랫폼 · 구성 · 빌드 타깃 · 정적 RHI · SW_BUILD_UNUSED_KITS)으로 해석한다.
# 결과: 전역 속성 `SW_MODULE_NAMES`, `SW_MODULE_<이름>_ACTIVE`(ON/OFF) · `_REASON` · `_KIND` · `_DIR` · `_FILE` · `_TARGETS` · `_DEPENDENCIES`,
# `SW_MODULE_LOAD_ORDER`, `SW_MODULE_CATALOG`, `SW_MODULE_ORDER_<종류>`. 틀리면 생성기가 멈추고 구성이 선다.
function(sw_resolve_module_manifests)
	set(table "${CMAKE_BINARY_DIR}/generated/sw/config/ModuleResolution.cmake")
	set(list_argument --output "${table}" --platform ${SW_PLATFORM_NAME} --configuration ${SW_CONFIGURATION_NAME} --target-type ${SW_TARGET_TYPE} --game-name ${SW_GAME_NAME})

	# 정적 모듈 구성(배포 · 웹 · Android 개발)은 RHI 백엔드 하나(SW_SHIPPING_RHI_BACKEND)를 Engine 에 링크한다. 그 백엔드만 켜진다.
	if(SW_STATIC_MODULES)
		set(static_rhi_module "${SW_RHI_BACKEND_${SW_SHIPPING_RHI_BACKEND}_MODULE}")
		if(static_rhi_module STREQUAL "")
			message(FATAL_ERROR "[Module] SW_SHIPPING_RHI_BACKEND='${SW_SHIPPING_RHI_BACKEND}' is not an RHI backend of Config/Engine/CookContract.json (${SW_RHI_BACKEND_NAMES})")
		endif()
		list(APPEND list_argument --static-rhi-backend ${SW_SHIPPING_RHI_BACKEND} --static-rhi-module ${static_rhi_module})
	endif()
	# 활성 게임이 쓰지 않는 키트는 짓지 않는다. 그 매니페스트는 `Bin/Modules/` 에도 두지 않으므로 런타임 카탈로그도 그 키트를 모른다.
	if(DEFINED SW_BUILD_UNUSED_KITS AND NOT SW_BUILD_UNUSED_KITS)
		list(APPEND list_argument --prune-unused-kits)
	endif()

	sw_run_scripts_command(resolve-modules ARGS ${list_argument} REQUIRED)
	include("${table}")
	# 생성기가 읽은 파일(매니페스트 · 생성기 .py)이 바뀌면 configure 를 다시 돈다.
	file(STRINGS "${CMAKE_BINARY_DIR}/generated/sw/config/ModuleResolution.deps" list_configure_input)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list_configure_input}) # 뿌리 CMakeLists 가 부른다

	get_property(order GLOBAL PROPERTY SW_MODULE_LOAD_ORDER)
	if(NOT SW_STATIC_MODULES) # 실행이 매니페스트를 읽어 모듈을 올리는 구성만(정적 구성은 링크가 정했다)
		get_property(catalog GLOBAL PROPERTY SW_MODULE_CATALOG)
		sw_write_runtime_module_catalog("${order}" "${catalog}")
	endif()
	# 정적 구성도 지운다 — 배포 구성의 `Bin` 최상위에도 옛 배치의 서드파티 DLL 이 남아 `Bin/ThirdParty` 보다 먼저 찾힌다(응용 프로그램 폴더가 사용자 폴더보다 앞).
	sw_remove_stale_binary_outputs("${order}")

	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	list(LENGTH names manifest_count)
	list(LENGTH order active_count)
	message(STATUS "[Module] ${active_count} of ${manifest_count} modules active (${SW_PLATFORM_NAME} ${SW_CONFIGURATION_NAME} ${SW_TARGET_TYPE})")
endfunction()

# 지금 보는 CMakeLists 의 폴더(`CMAKE_CURRENT_SOURCE_DIR`)에 매니페스트를 둔 모듈의 이름을 OUT_VAR 에. 모듈 이름의 원본은 매니페스트의 `_name` 하나다 —
# 모듈을 만드는 함수(`sw_add_game_framework_kit` · `sw_add_dev_feature` · `sw_add_editor_extension`)가 이름을 인자로 다시 받지 않는다.
# 폴더에 매니페스트가 없거나 둘 이상이면 구성을 세운다(Windows 경로는 대소문자를 가리지 않아 소문자로 견준다).
function(sw_get_module_name_of_folder OUT_VAR)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	string(TOLOWER "${CMAKE_CURRENT_SOURCE_DIR}" current_directory)
	set(list_found "")

	foreach(name IN LISTS names)
		get_property(directory GLOBAL PROPERTY SW_MODULE_${name}_DIR)
		string(TOLOWER "${directory}" directory_lower)
		if(directory_lower STREQUAL current_directory)
			list(APPEND list_found ${name})
		endif()
	endforeach()

	list(LENGTH list_found found_count)
	if(NOT found_count EQUAL 1)
		message(FATAL_ERROR "[Module] ${CMAKE_CURRENT_SOURCE_DIR} must hold exactly one <module>.module.json next to its CMakeLists.txt (found ${found_count}: ${list_found})")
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
