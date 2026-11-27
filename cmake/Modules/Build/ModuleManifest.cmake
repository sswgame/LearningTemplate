# ==============================================================================
# @file cmake/Modules/Build/ModuleManifest.cmake
# @brief 모듈 매니페스트(`<모듈>.module.json`) 읽기 · 해석 — 켜짐 · 의존 확인 · 적재 순서, Dev 는 매니페스트를 `Bin/Modules/` 에 복사한다
# ==============================================================================
#
# 해석 결과를 묻는 쪽(꺼진 모듈 건너뛰기)은 `ModuleActivation.cmake`, `Bin` 의 옛 산출물 지우기는 `OutputLayout.cmake` 다.
#
# 규칙은 런타임(`Engine/Module/ModuleCatalog.cpp`)과 같다 — 한쪽만 고치면 빌드한 것과 App 이 올리는 것이 갈린다.
# 그래서 해석 결과(켜진 모듈 · 적재 순서)를 `Bin/Modules/ResolvedModules.txt` 로 남기고, 테스트(`ModuleCatalogTest.BuildAndRuntimeAgree`)이
# 같은 매니페스트를 C++ 로 해석해 견준다.
#
# 켜짐 = (프로젝트 `SWGame.module.json` 의 `_listModuleOverride` 에 있으면 그 값, 없으면 `_bEnabledByDefault`)
# 그리고 이 플랫폼(`_listExcludedPlatform` 에 없음) · 구성(`_listConfiguration` — Dev | Shipping)에 있음
# 그리고 이 빌드 타깃(`SW_TARGET_TYPE` — Game 은 Client · Server 둘 다)이 `_listTarget`(Client | Server)과 겹침. 프로젝트는 늘 켜져 있다.
# 그리고 (`SW_BUILD_UNUSED_KITS=OFF` 이면) 키트는 켜진 비키트 모듈이나 함께 짓는 게임 팩(`SW_GAMES`)에서 의존으로 닿음 — 이 조건만 빌드 쪽에 있고, 뺀 키트는 매니페스트도 복사하지 않는다.
# 켜진 모듈의 의존은 있어야 하고 · 켜져 있어야 하고 · `_minVersion` 이상이어야 하며 · 순환이 없어야 한다 — 아니면 구성이 선다.
# 적재 순서 = 의존이 먼저, 동점은 이름 순(`DependencyGraph::sortByName` 와 같다).
#
# 주의: `cmake -P` 스크립트(테스트)도 이 파일을 include 한다. 스크립트 모드는 cmake_minimum_required 가 없으면 정책이 전부 OLD 라
# `IN_LIST`(CMP0057)가 "Unknown arguments" 가 된다 — 조용히 다르게 돌지 않게 여기서 세운다.
if(NOT CMAKE_MINIMUM_REQUIRED_VERSION)
	message(FATAL_ERROR "[Module] include ModuleManifest.cmake after cmake_minimum_required() — script mode (cmake -P) otherwise runs it under OLD policies")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/../Config/JsonValue.cmake")

# 매니페스트 읽기 · 검사(키 · 버전 · 낱말 · 기본값 · 에디터 확장 규칙 · 겹친 이름)는 configure 생성기(`Scripts/generate/module_manifests.py`)가 모듈 해석보다 먼저 해서
# `<빌드>/generated/sw/config/ModuleManifests.cmake` 로 쓴다 — 여기서는 JSON 을 다시 읽지 않고 그 결과로 켜짐 · 대상 · 구성을 정한다(층 표의 `CoreLayers.cmake` 와 같은 틀,
# 언리얼 UBT 가 `.Build.cs` 를 한 번 읽은 모델을 나눠 쓰는 자리). 낱말 표(`SW_MODULE_KINDS` · `_PLATFORMS` · `_CONFIGURATIONS` · `_TARGETS`)도 그 파일이 런타임 열거형에서 읽어 낸다.
set(SW_MODULE_MANIFEST_TABLE "${CMAKE_BINARY_DIR}/generated/sw/config/ModuleManifests.cmake")

# 활성 게임과 함께 지을 게임 팩(`SW_GAMES`, Dev 전용)을 전역 속성 `SW_GAME_PACKS` 에 둔다 — 활성 게임은 늘 지으므로 뺀다. 없는 이름이면 구성을 세운다.
function(sw_select_game_packs)
	set(packs "")

	if(NOT SW_STATIC_MODULES AND SW_GAMES) # 정적 구성은 활성 게임 하나만 링크한다
		set(games_directory "${CMAKE_SOURCE_DIR}/Source/Games")
		file(GLOB list_candidate RELATIVE "${games_directory}" "${games_directory}/*")
		set(available "")

		foreach(candidate IN LISTS list_candidate)
			if(EXISTS "${games_directory}/${candidate}/CMakeLists.txt")
				list(APPEND available ${candidate})
			endif()
		endforeach()

		if(SW_GAMES STREQUAL "ALL")
			set(requested ${available})
		else()
			set(requested ${SW_GAMES})
		endif()

		foreach(game IN LISTS requested)
			if(NOT game IN_LIST available)
				message(FATAL_ERROR "[Games] SW_GAMES names '${game}', which has no CMakeLists.txt under Source/Games/ (available: ${available})")
			endif()

			if(NOT game STREQUAL SW_ACTIVE_GAME)
				list(APPEND packs ${game})
			endif()
		endforeach()

		list(REMOVE_DUPLICATES packs)
		list(SORT packs)
	endif()

	set_property(GLOBAL PROPERTY SW_GAME_PACKS ${packs})
endfunction()

# 저장소의 매니페스트(생성기가 읽고 검사한 표 `SW_MODULE_MANIFEST_TABLE`)를 전역 속성 `SW_MODULE_<이름>_*` 에 담는다. 고르지 않은 게임의 매니페스트는 건너뛰고,
# 함께 짓는 게임 팩(`SW_GAMES`)은 의존 이름과 켠 모듈만 `SW_GAME_PACK_<게임>_DEPENDENCIES` · `_ENABLED_OVERRIDES` 에 둔다 — 게임 모듈 이름은 모두 SWGame 이고 이 빌드의 켜기/끄기 표는
# 활성 게임의 것이다. 켠 모듈은 의존과 따로 둔다 — 의존은 게임이 링크하지만, 켠 모듈(서버 전용 저장 드라이버)은 짓고 올리기만 한다(언리얼 `.uproject` 의 Plugins 항목. 런타임 `appendGameSeeds` 와 같은 규칙).
function(sw_read_all_module_manifests)
	if(NOT EXISTS "${SW_MODULE_MANIFEST_TABLE}")
		message(FATAL_ERROR "[Module] ${SW_MODULE_MANIFEST_TABLE} is missing - Scripts/generate/run_generators.py writes it before the modules are resolved")
	endif()
	include("${SW_MODULE_MANIFEST_TABLE}")

	sw_select_game_packs()
	get_property(game_packs GLOBAL PROPERTY SW_GAME_PACKS)

	math(EXPR manifest_last "${SW_MANIFEST_COUNT} - 1")
	foreach(index RANGE ${manifest_last})
		set(manifest "${SW_MANIFEST_${index}_FILE}")
		set(name "${SW_MANIFEST_${index}_NAME}")
		if(manifest MATCHES "/Source/Games/([^/]+)/" AND NOT CMAKE_MATCH_1 STREQUAL SW_ACTIVE_GAME)
			set(game "${CMAKE_MATCH_1}")
			get_filename_component(manifest_file "${manifest}" NAME)
			if(game IN_LIST game_packs AND manifest_file STREQUAL "SWGame.module.json")
				if(NOT SW_MANIFEST_${index}_KIND STREQUAL "Game")
					message(FATAL_ERROR "[Module] ${manifest}: a game pack manifest must have _kind Game")
				endif()
				set_property(GLOBAL PROPERTY SW_GAME_PACK_${game}_DEPENDENCIES ${SW_MANIFEST_${index}_DEPENDENCIES})
				set(enabled_names "")
				set(override_index 0)
				foreach(override_name IN LISTS SW_MANIFEST_${index}_OVERRIDE_NAMES)
					list(GET SW_MANIFEST_${index}_OVERRIDE_VALUES ${override_index} override_value)
					if(override_value)
						list(APPEND enabled_names ${override_name})
					endif()
					math(EXPR override_index "${override_index} + 1")
				endforeach()
				set_property(GLOBAL PROPERTY SW_GAME_PACK_${game}_ENABLED_OVERRIDES ${enabled_names})
			endif()
			continue()
		endif()

		get_filename_component(directory "${manifest}" DIRECTORY)
		set_property(GLOBAL APPEND PROPERTY SW_MODULE_NAMES ${name})
		set_property(GLOBAL PROPERTY SW_MODULE_${name}_FILE "${manifest}")
		set_property(GLOBAL PROPERTY SW_MODULE_${name}_DIR "${directory}")
		foreach(field KIND VERSION PLATFORMS CONFIGURATIONS TARGETS ENABLED_BY_DEFAULT DEPENDENCIES DEPENDENCY_MIN_VERSIONS OVERRIDE_NAMES OVERRIDE_VALUES)
			set_property(GLOBAL PROPERTY SW_MODULE_${name}_${field} ${SW_MANIFEST_${index}_${field}})
		endforeach()
	endforeach()
endfunction()

# 모듈 NAME 을 끄고 까닭을 남긴다.
function(sw_deactivate_module NAME REASON)
	set_property(GLOBAL PROPERTY SW_MODULE_${NAME}_ACTIVE OFF)
	set_property(GLOBAL PROPERTY SW_MODULE_${NAME}_REASON "${REASON}")
endfunction()

# 모듈마다 켜짐을 정해 전역 속성에 남기고, 켜진 이름을 OUT_ACTIVE 에 담는다. 프로젝트의 켜기/끄기 표에 모르는 이름이 있으면 오류다.
function(sw_decide_module_activation OUT_ACTIVE)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	get_property(override_names GLOBAL PROPERTY SW_MODULE_SWGame_OVERRIDE_NAMES)
	get_property(override_values GLOBAL PROPERTY SW_MODULE_SWGame_OVERRIDE_VALUES)
	set(override_index 0)

	foreach(override_name IN LISTS override_names)
		if(NOT override_name IN_LIST names)
			message(FATAL_ERROR "[Module] SWGame.module.json: module override names an unknown module '${override_name}'")
		endif()

		list(GET override_values ${override_index} override_value)
		set(override_${override_name} ${override_value})
		math(EXPR override_index "${override_index} + 1")
	endforeach()

	# 플랫폼 · 구성 이름은 SW_PLATFORM_NAME · SW_CONFIGURATION_NAME(cmake/Modules/Build/OutputLayout.cmake) — 배포 백엔드 확인과 같은 낱말이다.
	# 빌드 타깃이 담는 모듈 대상 — Game 은 둘 다.
	if(SW_TARGET_TYPE STREQUAL "Game")
		set(build_targets Client Server)
	else()
		set(build_targets ${SW_TARGET_TYPE})
	endif()

	# 정적 모듈 구성(배포 · 웹 · Android 개발)은 RHI 백엔드 하나(SW_SHIPPING_RHI_BACKEND)를 Engine 에 링크한다 — 그 백엔드만 켜진다.
	# 예전에는 RHI 매니페스트가 Dev 전용이라 정적 개발 구성에서 다섯이 모두 "켜짐" 인데 타깃이 없고, 배포에서는 고른 것도 "꺼짐" 이었다.
	set(static_rhi_module "")
	if(SW_STATIC_MODULES)
		set(static_rhi_module "${SW_RHI_BACKEND_${SW_SHIPPING_RHI_BACKEND}_MODULE}")
		if(static_rhi_module STREQUAL "")
			message(FATAL_ERROR "[Module] SW_SHIPPING_RHI_BACKEND='${SW_SHIPPING_RHI_BACKEND}' is not an RHI backend of Config/Engine/CookContract.json (${SW_RHI_BACKEND_NAMES})")
		endif()
	endif()

	set(active "")

	foreach(name IN LISTS names)
		get_property(kind GLOBAL PROPERTY SW_MODULE_${name}_KIND)
		get_property(default GLOBAL PROPERTY SW_MODULE_${name}_ENABLED_BY_DEFAULT)
		get_property(platforms GLOBAL PROPERTY SW_MODULE_${name}_PLATFORMS)
		get_property(configurations GLOBAL PROPERTY SW_MODULE_${name}_CONFIGURATIONS)
		get_property(module_targets GLOBAL PROPERTY SW_MODULE_${name}_TARGETS)
		set(target_hit OFF)

		foreach(target IN LISTS module_targets)
			if(target IN_LIST build_targets)
				set(target_hit ON)
			endif()
		endforeach()

		set(enabled ${default})
		set(reason "disabled by default")

		if(DEFINED override_${name})
			set(enabled ${override_${name}})
			set(reason "disabled by the project")
		endif()

		if(name STREQUAL "SWGame")
			set(enabled ON)
		endif()

		if(NOT enabled)
			sw_deactivate_module(${name} "${reason}")
		elseif(NOT SW_PLATFORM_NAME IN_LIST platforms)
			sw_deactivate_module(${name} "not available on ${SW_PLATFORM_NAME}")
		elseif(NOT SW_CONFIGURATION_NAME IN_LIST configurations)
			sw_deactivate_module(${name} "not built for ${SW_CONFIGURATION_NAME}")
		elseif(NOT target_hit)
			sw_deactivate_module(${name} "not built for the ${SW_TARGET_TYPE} target")
		elseif(static_rhi_module AND kind STREQUAL "RHI" AND NOT name STREQUAL static_rhi_module)
			sw_deactivate_module(${name} "not the linked RHI backend (SW_SHIPPING_RHI_BACKEND=${SW_SHIPPING_RHI_BACKEND})")
		else()
			set_property(GLOBAL PROPERTY SW_MODULE_${name}_ACTIVE ON)
			list(APPEND active ${name})
		endif()
	endforeach()

	set(${OUT_ACTIVE} ${active} PARENT_SCOPE)
endfunction()

# 에디터 확장은 의존(EditorModule · 키트)이 하나라도 꺼져 있으면 함께 꺼진다 — 오류가 아니다(그 확장만 없다). 런타임 `ModuleCatalog::resolve` 와 같다.
# 의존이 쓰지 않아 뺀 키트면 확장도 그 목록(INOUT_UNUSED)에 넣는다 — 그 매니페스트도 `Bin/Modules` 에 두지 않는다.
function(sw_deactivate_extensions_of_inactive_dependencies INOUT_ACTIVE INOUT_UNUSED)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	set(active ${${INOUT_ACTIVE}})
	set(unused ${${INOUT_UNUSED}})

	# 확장이 확장에 의존할 수 있고 목록은 이름 순이다 — 뒤의 확장이 꺼지면 앞의 확장도 꺼져야 하므로 바뀌는 것이 없을 때까지 돈다.
	set(changed ON)
	while(changed)
		set(changed OFF)
		foreach(name IN LISTS active)
			get_property(kind GLOBAL PROPERTY SW_MODULE_${name}_KIND)
			if(NOT kind STREQUAL "EditorExtension")
				continue()
			endif()
			get_property(dependencies GLOBAL PROPERTY SW_MODULE_${name}_DEPENDENCIES)
			foreach(dependency IN LISTS dependencies)
				if(NOT dependency IN_LIST names)
					break()
				endif()
				get_property(dependency_active GLOBAL PROPERTY SW_MODULE_${dependency}_ACTIVE)
				if(NOT dependency_active)
					get_property(dependency_reason GLOBAL PROPERTY SW_MODULE_${dependency}_REASON)
					sw_deactivate_module(${name} "needs ${dependency}, which is ${dependency_reason}")
					list(REMOVE_ITEM active ${name})
					if(dependency IN_LIST unused)
						list(APPEND unused ${name})
					endif()
					set(changed ON)
					break()
				endif()
			endforeach()
		endforeach()
	endwhile()

	set(${INOUT_ACTIVE} ${active} PARENT_SCOPE)
	set(${INOUT_UNUSED} ${unused} PARENT_SCOPE)
endfunction()

# 켜진 모듈(ACTIVE)의 의존은 있고 · 켜져 있고 · 버전이 맞아야 한다 — 아니면 구성을 세운다.
function(sw_require_active_dependencies ACTIVE)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)

	foreach(name IN LISTS ACTIVE)
		get_property(dependencies GLOBAL PROPERTY SW_MODULE_${name}_DEPENDENCIES)
		get_property(min_versions GLOBAL PROPERTY SW_MODULE_${name}_DEPENDENCY_MIN_VERSIONS)
		set(dependency_index 0)

		foreach(dependency IN LISTS dependencies)
			if(NOT dependency IN_LIST names)
				message(FATAL_ERROR "[Module] Module '${name}' depends on '${dependency}', which has no manifest (missing module)")
			endif()

			get_property(dependency_active GLOBAL PROPERTY SW_MODULE_${dependency}_ACTIVE)

			if(NOT dependency_active)
				get_property(dependency_reason GLOBAL PROPERTY SW_MODULE_${dependency}_REASON)
				message(FATAL_ERROR "[Module] Module '${name}' depends on '${dependency}', which is ${dependency_reason}")
			endif()

			list(GET min_versions ${dependency_index} min_version)
			get_property(dependency_version GLOBAL PROPERTY SW_MODULE_${dependency}_VERSION)

			if(dependency_version VERSION_LESS min_version)
				message(FATAL_ERROR "[Module] Module '${name}' needs '${dependency}' ${min_version} or later, but ${dependency_version} is present")
			endif()

			math(EXPR dependency_index "${dependency_index} + 1")
		endforeach()
	endforeach()
endfunction()

# Dev 는 매니페스트를 실행 파일 옆 `Modules/` 에 둔다 — App 이 같은 규칙으로 다시 해석해 적재 순서를 정한다. 꺼진 모듈의 것도 둔다(무엇이 왜 꺼졌는지 App 도 안다).
# 쓰지 않아 뺀 키트(UNUSED)는 두지 않는다 — 런타임에는 그 규칙이 없다.
function(sw_write_runtime_module_catalog LOAD_ORDER UNUSED)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	set(catalog_directory "${CMAKE_BINARY_DIR}/Bin/Modules")
	file(MAKE_DIRECTORY "${catalog_directory}")
	set(kept_manifests "")
	foreach(name IN LISTS names)
		if(NOT name IN_LIST UNUSED)
			list(APPEND kept_manifests "${name}")
		endif()
	endforeach()
	# 카탈로그는 스스로 닫혀 있어야 한다 — 남긴 매니페스트의 의존이 빠졌으면(쓰지 않아 뺀 키트) 그것도 뺀다. 이 구성의 대상이 아니라 꺼진 모듈
	# (서버 빌드의 GF_Client_* — 런타임이 대상으로 거른다)은 위 목록에 남는데, 그 의존 키트는 빠져 런타임 해석이 "의존 매니페스트 없음" 으로 졌다
	# (ModuleCatalogLoaderTest.LoadsManifestsBesideTheExecutable, GF_Client_ServerDirectory -> GF_ServerDirectory). 뺀 것이 또 빼게 하므로 바뀌지 않을 때까지 돈다.
	set(changed ON)
	while(changed)
		set(changed OFF)
		foreach(name IN LISTS kept_manifests)
			get_property(dependencies GLOBAL PROPERTY SW_MODULE_${name}_DEPENDENCIES)
			foreach(dependency IN LISTS dependencies)
				if(dependency IN_LIST names AND NOT dependency IN_LIST kept_manifests)
					list(REMOVE_ITEM kept_manifests "${name}")
					set(changed ON)
					break()
				endif()
			endforeach()
		endforeach()
	endwhile()

	# 옛 매니페스트는 **복사 전에** 지운다. Windows 에서 대소문자만 바뀐 이름(`GF_ClassicJRPG` → `GF_ClassicJRPG`)은 같은 파일이라
	# 복사가 옛 철자 파일 이름을 그대로 두고, 복사 뒤에 글자 그대로 비교해 지우면 방금 복사한 매니페스트를 지운다.
	file(GLOB existing_list "${catalog_directory}/*.module.json")
	foreach(existing IN LISTS existing_list)
		get_filename_component(existing_file "${existing}" NAME)
		string(REGEX REPLACE "\\.module\\.json$" "" existing_name "${existing_file}")
		if(NOT existing_name IN_LIST kept_manifests)
			file(REMOVE "${existing}")
		endif()
	endforeach()

	foreach(name IN LISTS kept_manifests)
		get_property(file GLOBAL PROPERTY SW_MODULE_${name}_FILE)
		configure_file("${file}" "${catalog_directory}/${name}.module.json" COPYONLY)
	endforeach()

	list(JOIN LOAD_ORDER "\n" order_text)
	file(CONFIGURE OUTPUT "${catalog_directory}/ResolvedModules.txt" CONTENT "${order_text}\n")
	# `Modules/SWGame` 이 어느 게임인가 — `-game=` 이 없을 때 `GameSelection` 이 읽는다(이름을 엔진 TU 에 굽지 않는다).
	file(CONFIGURE OUTPUT "${catalog_directory}/${SW_FILE_ACTIVE_GAME}" CONTENT "${SW_ACTIVE_GAME}\n")

	sw_remove_stale_binary_outputs("${LOAD_ORDER}")
endfunction()

# 저장소의 매니페스트를 모두 읽고 해석한다.
# 결과: 전역 속성 `SW_MODULE_<이름>_ACTIVE`(ON/OFF) · `_REASON`, `SW_MODULE_LOAD_ORDER`. 틀리면 구성을 세운다.
function(sw_resolve_module_manifests)
	sw_read_all_module_manifests()
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)

	if(NOT "SWGame" IN_LIST names)
		message(FATAL_ERROR "[Module] Source/Games/${SW_ACTIVE_GAME}/SWGame.module.json is missing — the project manifest decides which modules are on")
	endif()

	sw_decide_module_activation(active)

	# 활성 게임이 쓰지 않는 키트(`SW_BUILD_UNUSED_KITS=OFF`)는 짓지 않는다. 아래 카탈로그가 그 매니페스트를 `Bin/Modules/` 에 두지 않으므로
	# 런타임 카탈로그도 그 키트를 모른다 — 고르지 않은 게임의 매니페스트와 같다(`ModuleCatalogTest.BuildAndRuntimeAgree`).
	set(unused_kits "")

	if(DEFINED SW_BUILD_UNUSED_KITS AND NOT SW_BUILD_UNUSED_KITS)
		sw_collect_unused_kits(active unused_kits)

		foreach(name IN LISTS unused_kits)
			sw_deactivate_module(${name} "not used by ${SW_ACTIVE_GAME} or SW_GAMES (SW_BUILD_UNUSED_KITS=OFF)")
			list(REMOVE_ITEM active ${name})
		endforeach()
	endif()

	sw_deactivate_extensions_of_inactive_dependencies(active unused_kits)
	sw_require_active_dependencies("${active}")

	# 적재 순서 — 의존이 먼저, 동점은 이름 순(켜진 모듈의 의존은 모두 켜져 있음을 위에서 확인했다).
	set(order ${active})
	sw_sort_modules_by_dependency(order)
	set_property(GLOBAL PROPERTY SW_MODULE_LOAD_ORDER ${order})

	if(NOT SW_STATIC_MODULES) # 실행이 매니페스트를 읽어 모듈을 올리는 구성만(정적 구성은 링크가 정했다)
		sw_write_runtime_module_catalog("${order}" "${unused_kits}")
	endif()

	list(LENGTH names manifest_count)
	list(LENGTH active active_count)
	message(STATUS "[Module] ${active_count} of ${manifest_count} modules active (${SW_PLATFORM_NAME} ${SW_CONFIGURATION_NAME} ${SW_TARGET_TYPE})")
endfunction()

# 모듈 이름 목록(LIST_VAR)을 의존이 먼저 · 동점은 이름 순으로 줄 세운다(Kahn — 런타임 `DependencyGraph::sortByName` 와 같다).
# 목록 밖의 의존은 보지 않는다(키트 목록에서 GameFramework 같은 것). 아무도 못 고르면 순환이다 — 구성을 세운다.
function(sw_sort_modules_by_dependency LIST_VAR)
	set(remaining ${${LIST_VAR}})
	set(order "")

	while(remaining)
		set(ready "")

		foreach(name IN LISTS remaining)
			get_property(dependencies GLOBAL PROPERTY SW_MODULE_${name}_DEPENDENCIES)
			set(is_ready ON)

			foreach(dependency IN LISTS dependencies)
				if(dependency IN_LIST remaining)
					set(is_ready OFF)
				endif()
			endforeach()

			if(is_ready)
				list(APPEND ready ${name})
			endif()
		endforeach()

		if(NOT ready)
			message(FATAL_ERROR "[Module] Module dependency cycle among: ${remaining}")
		endif()

		list(SORT ready)
		list(GET ready 0 picked)
		list(APPEND order ${picked})
		list(REMOVE_ITEM remaining ${picked})
	endwhile()

	set(${LIST_VAR} ${order} PARENT_SCOPE)
endfunction()

# 종류가 KIND 인 모듈의 폴더를 의존 순서로(동점은 이름 순) OUT_VAR 에 — 꺼진 것도 든다(그 폴더의 팩토리가 "짓지 않는다" 로 적고 건너뛴다).
# 의존 순서인 이유: 키트가 매니페스트의 키트 의존 타깃을 링크한다(`sw_add_game_framework_kit` — 그 타깃이 먼저 있어야 한다).
function(sw_get_module_directories_of_kind KIND OUT_VAR)
	get_property(names GLOBAL PROPERTY SW_MODULE_NAMES)
	set(of_kind "")

	foreach(name IN LISTS names)
		get_property(kind GLOBAL PROPERTY SW_MODULE_${name}_KIND)

		if(kind STREQUAL KIND)
			list(APPEND of_kind ${name})
		endif()
	endforeach()

	sw_sort_modules_by_dependency(of_kind)
	set(directories "")

	foreach(name IN LISTS of_kind)
		get_property(directory GLOBAL PROPERTY SW_MODULE_${name}_DIR)
		list(APPEND directories "${directory}")
	endforeach()

	set(${OUT_VAR} ${directories} PARENT_SCOPE)
endfunction()

# 모듈 NAME 의 매니페스트 의존 가운데 종류가 KIND(Kit · GameFramework · …)인 것을 OUT_VAR 에(선언 순서 그대로).
function(sw_get_module_dependencies_of_kind NAME KIND OUT_VAR)
	get_property(list_dependency GLOBAL PROPERTY SW_MODULE_${NAME}_DEPENDENCIES)
	set(list_of_kind "")

	foreach(dependency IN LISTS list_dependency)
		get_property(dependency_kind GLOBAL PROPERTY SW_MODULE_${dependency}_KIND)

		if(dependency_kind STREQUAL KIND)
			list(APPEND list_of_kind ${dependency})
		endif()
	endforeach()

	set(${OUT_VAR} ${list_of_kind} PARENT_SCOPE)
endfunction()

# 켜진 모듈 목록(ACTIVE_LIST_VAR) 가운데 아무도 쓰지 않는 키트를 OUT_VAR 에(이름 순). 쓰는 것 = 키트가 아닌 켜진 모듈(게임 · 에디터 · RHI · GameFramework)과
# 프로젝트가 `_listModuleOverride` 로 켠 키트에서 의존을 따라 닿는 키트다. `SW_BUILD_UNUSED_KITS=OFF` 일 때 `sw_resolve_module_manifests` 가 이 키트들을 끈다.
function(sw_collect_unused_kits ACTIVE_LIST_VAR OUT_VAR)
	get_property(override_names GLOBAL PROPERTY SW_MODULE_SWGame_OVERRIDE_NAMES)
	get_property(override_values GLOBAL PROPERTY SW_MODULE_SWGame_OVERRIDE_VALUES)
	set(pending "")

	foreach(name IN LISTS ${ACTIVE_LIST_VAR})
		get_property(kind GLOBAL PROPERTY SW_MODULE_${name}_KIND)
		set(seed OFF)

		# 에디터 확장은 자기 키트를 쓰는 쪽이 아니다 — 키트가 쓰이지 않으면 확장이 따라 꺼진다(`sw_deactivate_extensions_of_inactive_dependencies`).
		if(kind STREQUAL "EditorExtension")
		elseif(NOT kind STREQUAL "Kit")
			set(seed ON)
		else()
			list(FIND override_names ${name} override_index)

			if(NOT override_index EQUAL -1)
				list(GET override_values ${override_index} override_value)

				if(override_value)
					set(seed ON)
				endif()
			endif()
		endif()

		if(seed)
			list(APPEND pending ${name})
		endif()
	endforeach()

	# 함께 짓는 게임 팩(`SW_GAMES`)의 의존도 쓰는 쪽이다 — 키트는 고른 게임들의 합집합이 된다.
	get_property(game_packs GLOBAL PROPERTY SW_GAME_PACKS)

	foreach(game IN LISTS game_packs)
		get_property(pack_dependencies GLOBAL PROPERTY SW_GAME_PACK_${game}_DEPENDENCIES)
		get_property(pack_overrides GLOBAL PROPERTY SW_GAME_PACK_${game}_ENABLED_OVERRIDES)
		list(APPEND pending ${pack_dependencies} ${pack_overrides})
	endforeach()

	set(reached "")

	while(pending)
		list(POP_FRONT pending name)

		if(name IN_LIST reached)
			continue()
		endif()

		list(APPEND reached ${name})
		get_property(dependencies GLOBAL PROPERTY SW_MODULE_${name}_DEPENDENCIES)
		list(APPEND pending ${dependencies})
		# 키트 하나는 최대 세 모듈이다(공유 · 서버 전용 · 클라이언트 전용, `ModuleCatalog.h`) — 게임은 공유 모듈에만 의존할 수 있으므로(서버 전용은 클라이언트 구성에 없다) 공유 모듈을 쓰면 짝도 쓰인다.
		# 언리얼 플러그인을 켜면 그 플러그인의 Runtime · ServerOnly 모듈이 함께 켜지는 것과 같다(기억에 의존). 대상이 맞지 않는 짝은 앞의 대상 검사가 이미 껐다.
		# 짝 이름은 MATCHES 한 번으로 잡는다 — 같은 조건의 두 번째 MATCHES 가 CMAKE_MATCH_1 을 비워 짝이 `GF_Client_` 로 사라졌다(Shipping 이 클라이언트 키트를 빼던 결함).
		if(NOT name MATCHES "^GF_(Server|Client|EditorPlugin)_" AND name MATCHES "^GF_(.+)$")
			list(APPEND pending GF_Server_${CMAKE_MATCH_1} GF_Client_${CMAKE_MATCH_1})
		endif()
	endwhile()

	set(unused "")

	foreach(name IN LISTS ${ACTIVE_LIST_VAR})
		get_property(kind GLOBAL PROPERTY SW_MODULE_${name}_KIND)

		if(kind STREQUAL "Kit" AND NOT name IN_LIST reached)
			list(APPEND unused ${name})
		endif()
	endforeach()

	list(SORT unused)
	set(${OUT_VAR} ${unused} PARENT_SCOPE)
endfunction()
