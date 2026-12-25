# ==============================================================================
# @file cmake/Modules/Build/OutputLayout.cmake
# @brief 산출물이 어디에 놓이나 — 출력 경로, 전역 옵션 타겟, IPO, 런타임 복사 큐. 모듈 산출물의 자리와 낡은 산출물 지우기는 ModuleOutputs.cmake
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 이 파일은 함수만 정의하지 않는다. include 되는 순간 출력 경로와 sw_global_options 가 정해진다.
# 그래서 타깃 규칙(ExcludedSources · TargetCompileRules · ModuleTargets …)보다 먼저 include 해야 한다.

# ------------------------------------------------------------------------------
# 플랫폼 · 구성 이름 — 매니페스트(_listExcludedPlatform · _listConfiguration) · 모듈 해석 · 배포 백엔드 확인이 같은 낱말을 쓴다(런타임 ModuleCatalog 와 같은 표).
# ------------------------------------------------------------------------------
if(WIN32)
	set(SW_PLATFORM_NAME "Windows")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set(SW_PLATFORM_NAME "Linux")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Android")
	set(SW_PLATFORM_NAME "Android")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
	set(SW_PLATFORM_NAME "Web")
else()
	sw_log(Build FATAL_ERROR "Platform: unknown CMAKE_SYSTEM_NAME '${CMAKE_SYSTEM_NAME}' (one of Windows, Linux, Android, Emscripten)")
endif()
if(SW_SHIPPING_BUILD)
	set(SW_CONFIGURATION_NAME "Shipping")
else()
	set(SW_CONFIGURATION_NAME "Dev")
endif()

# 정적 모듈 구성(`SW_STATIC_MODULES`, cmake/Modules/Config/BuildOptions.cmake)의 앞선 조건 — 어긋나면 구성에서 멈춘다(빌드 중간이나 실행에서 나지 않게).
#   - 웹 · Android 는 모듈을 동적으로 올리지 못한다(Emscripten 은 dlopen 이 없는 정적 wasm, Android 앱은 NativeActivity 가 여는 .so 하나).
if(SW_PLATFORM_NAME MATCHES "^(Web|Android)$" AND NOT SW_STATIC_MODULES)
	sw_log(Build FATAL_ERROR "BuildConfig: ${SW_PLATFORM_NAME} cannot load modules dynamically - configure with SW_STATIC_MODULES=ON (presets ${SW_PLATFORM_NAME}-Release or ${SW_PLATFORM_NAME}-Shipping)")
endif()


# ------------------------------------------------------------------------------
# 출력 경로 — 산출물은 구성과 무관하게 `Bin/` · `Intermediate/Lib/` 에 놓인다(HotReload · 테스트의 작업 폴더가 이 경로를 안다).
# ------------------------------------------------------------------------------
# `$<0:>`(빈 생성기 식)는 다중 구성 생성기가 구성 하위 폴더를 붙이지 않게 한다 — 구성마다 `*_DEBUG` · `*_RELEASE` 를 따로 적지 않는다.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin$<0:>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${SW_LINK_LIBRARY_DIR}$<0:>")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${SW_LINK_LIBRARY_DIR}$<0:>")
# 이 빌드의 소스 트리 — 개발 구성의 실행 파일은 소스 트리와 제 `Bin` 을 굽고, 그 폴더에서 뜬 실행만 소스 트리를 읽는다(`ProcessRoots::findSourceTreeRoot`).
# 배포본과 교차 빌드(Android · 웹)는 패키지라 둘 다 빈 글이다. 위쪽 폴더의 빌드 파일 이름으로 짐작하지 않는다(언리얼 에디터도 프로젝트 루트를 `.uproject` 경로로 받는다).
set(SW_BUILD_SOURCE_ROOT "")
set(SW_BUILD_BINARY_FOLDER "")
if(NOT SW_SHIPPING_BUILD AND NOT CMAKE_CROSSCOMPILING)
	set(SW_BUILD_SOURCE_ROOT "${CMAKE_SOURCE_DIR}")
	file(REAL_PATH "${CMAKE_BINARY_DIR}" sw_real_binary_dir) # 실행 파일 경로는 링크를 푼 글이다(`/proc/self/exe`)
	set(SW_BUILD_BINARY_FOLDER "${sw_real_binary_dir}/Bin")
	unset(sw_real_binary_dir)
endif()
file(CONFIGURE OUTPUT "${SW_GENERATED_DIR}/sw/config/BuildTree.gen.h" CONTENT [[#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw::config
{
    inline constexpr const utf8* kBuildSourceRoot   = "@SW_BUILD_SOURCE_ROOT@";
    inline constexpr const utf8* kBuildBinaryFolder = "@SW_BUILD_BINARY_FOLDER@";
} // namespace sw::config
]] @ONLY)

# 링크 PDB 는 실행 파일 · DLL 옆에 두지 않고 `Bin/Symbols/` 에 둔다(패키징은 `Symbols/` 를 담지 않는다 — Scripts/packaging/build_package.py. 언리얼도 PDB 는 `Binaries` 다). 모듈의 PDB 는 그 아래 성격 폴더다(`sw_set_module_bin_output`) — 디버거는 이미지에 박힌 PDB 절대 경로로 찾고, 핫 리로드는 `ModuleShadowCopy::findBuiltDebugSymbolPath` 로
# 찾아 섀도 복사본 옆에 복사한다.
# `Bin` 최상위에는 실행 파일만 둔다. 이 트리의 DLL(모듈 · 프로그램 모듈 · Engine 계열 · 호스트 코드 이미지)은 `Bin/Modules/<성격>/`(`sw_get_module_output_dir`),
# 서드파티 DLL 은 `Bin/ThirdParty/`(`sw_deploy_module_runtime_dlls_internal` · `sw_deploy_runtime_dependencies`)다 — 배치 규칙은 ModuleOutputs.cmake 머리말.
# 검증 레이어(DLL + JSON)는 `Bin/ThirdParty/VulkanLayers/` 다. `Bin` 최상위에 JSON 을 두지 않는다.
if(WIN32)
	set(CMAKE_PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin/Symbols")
	set(CMAKE_PDB_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/Bin/Symbols")
	set(CMAKE_PDB_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/Bin/Symbols")
endif()

# 배포 폴더(`resource`)만 설치한다 — 임포트 원본(`raw`)과 개발 전용(`dev`)은 같은 `Content/` 아래에 있어 폴더째 담으면 섞인다.
sw_list_content_folders(authored list_authored_domain list_authored_folder)
foreach(authored_folder IN LISTS list_authored_folder)
	file(RELATIVE_PATH install_folder "${CMAKE_SOURCE_DIR}" "${authored_folder}")
	install(DIRECTORY "${authored_folder}/" DESTINATION "${install_folder}")
endforeach()

# ------------------------------------------------------------------------------
# Dev / Shipping 레이아웃 및 글로벌 옵션 (Modern CMake INTERFACE)
# ------------------------------------------------------------------------------
add_library(sw_global_options INTERFACE)

# 컴파일 플래그 모듈(Architecture/Platform/Compiler/BuildType/Options)이 만든 INTERFACE 타겟을
# 여기서 한 번 흡수한다. SW_FLAG_LIBRARIES 는 비어 있을 수 있는 **리스트 변수**라 소비자마다 가드와 함께
# 다시 걸어야 하지만, 타겟 하나로 묶으면 sw_global_options 만 걸면 되고 새 플래그 모듈이 늘어도 소비자는 고칠 게 없다.
if(SW_FLAG_LIBRARIES)
	target_link_libraries(sw_global_options INTERFACE ${SW_FLAG_LIBRARIES})
endif()

# 빌드 구성 이름(sw::build::kConfigName, Core/Base/BuildConfig.h) — Shipping 이면 "Shipping", 아니면 실제 구성 이름.
# 생성기 식이라 다중 구성 생성기에서도 그 구성의 이름이 된다.
target_compile_definitions(sw_global_options INTERFACE "SW_BUILD_CONFIG_NAME=\"$<IF:$<BOOL:${SW_SHIPPING_BUILD}>,Shipping,$<CONFIG>>\"")

# 빌드 타깃 종류(SW_TARGET_TYPE) — 코드는 이름 글(`SW_TARGET_NAME`)에서 만든 상수 `sw::build::kTargetName` · `kWithClientCode` · `kWithServerCode` 만 읽는다
# (`Core/Base/BuildConfig.h`). 전처리 갈래용 매크로(예전 `SW_WITH_CLIENT_CODE` · `SW_WITH_SERVER_CODE`)는 두지 않는다 — `#if` 구역은 서버가 짓지 않는
# 헤더를 서버 가드(`serverbuild`) 밖에 숨겨, 클라이언트 일은 폴더(`Client/` · `SW_EXCLUDED_ENGINE_FOLDERS`)와 모듈(`_listTarget`)로 가른다. 상수 갈래(`if constexpr`)는
# 두 갈래가 모든 구성에서 컴파일되므로 가드를 비켜 가지 못한다. 옛 이름은 GCC · Clang 이 독으로 막는다(`TargetMacroCheck.h`).
target_compile_definitions(sw_global_options INTERFACE "SW_TARGET_NAME=\"${SW_TARGET_TYPE}\"")
sw_log(Build STATUS "BuildConfig: Target type: ${SW_TARGET_TYPE}")

# 리눅스도 Windows 처럼 표시한 것(`SW_API` 등)만 공개한다. 켜 두지 않아 공개 매크로가 아무 일도 하지 않고 모든 모듈이 전부를 공개했다 - 확장 모듈의 링커가 자기 ImGui 사본 대신
# 에디터 모듈의 심볼을 잡아, 확장의 결속기가 에디터의 할당자를 덮어쓰고 확장이 내려간 뒤 없는 코드로 뛰었다. 정적 라이브러리(vcpkg)는 숨김으로 짓지 않아 링크에서 따로 가린다.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	target_compile_options(sw_global_options INTERFACE -fvisibility=hidden "$<$<COMPILE_LANGUAGE:CXX>:-fvisibility-inlines-hidden>")
	# 퍼저 실행 파일(`SW_FUZZ_TARGET`, FuzzTargets.cmake)만 뺀다 — 정적 libFuzzer 의 커버리지 콜백을 내보내야 엔진 .so 의 계측이 거기에 묶인다.
	target_link_options(sw_global_options INTERFACE "$<$<NOT:$<BOOL:$<TARGET_PROPERTY:SW_FUZZ_TARGET>>>:LINKER:--exclude-libs,ALL>")
endif()

# 정적 모듈 구성 — C++ 는 `SW_WITH_DYNAMIC_MODULES` · `build::kStaticModules`(Core/Base/BuildConfig.h)로 읽는다.
if(SW_STATIC_MODULES)
	target_compile_definitions(sw_global_options INTERFACE SW_STATIC_MODULES)
	if(NOT SW_SHIPPING_BUILD)
		sw_log(Build STATUS "BuildConfig: Dev with static modules: Engine/ModuleManager/GameFramework/kits/active game/DevTools STATIC, one RHI backend linked into Engine, no editor and no live reload (SW_STATIC_MODULES=ON)")
	endif()
endif()

if(SW_SHIPPING_BUILD)
	target_compile_definitions(sw_global_options INTERFACE SW_SHIPPING)
	# 배포 클라이언트는 Info 로그를 컴파일하지 않는다(Core/Log/Logger.h). 전용 서버는 남긴다 — 준비 · 상태 · 종료 줄과 콘솔 명령의 답이 Info 이고,
	# 운영(journald · docker logs · 테스트 ServerBootTest)이 그 줄을 읽는다. 모든 타깃에 같게 걸어야 한다(헤더의 로그 매크로).
	if(SW_TARGET_TYPE STREQUAL "Server")
		target_compile_definitions(sw_global_options INTERFACE SW_LOG_COMPILED_VERBOSITY=SW_LOG_VERBOSITY_INFO)
	endif()
	sw_log(Build STATUS "BuildConfig: Shipping: Engine/SWGame STATIC, RHI backend linked into Engine, Editor off (SW_SHIPPING_BUILD=ON)")
else()
	sw_log(Build STATUS "BuildConfig: Dev: Engine SHARED, Editor/SWGame MODULE (type=${CMAKE_BUILD_TYPE})")
endif()

# Vulkan 검증 레이어를 켜는 구성의 정의는 여기 하나뿐이다. 세 곳이 이 정의만 읽는다.
#   레이어 복사(sw_deploy_runtime_dependencies) : 변수 SW_VULKAN_VALIDATION
#   켤 수 있는지(VulkanRHIDevice — 켤지는 EngineConfig `_rhi._validationLayer` · `-rhi-validation`) : 매크로 SW_VULKAN_VALIDATION
# 세 곳이 조건을 따로 적으면 한쪽만 바뀐다. 그러면 레이어가 없는 구성에서 테스트가 돌아 꺼진 레이어를 실패로 본다.
# 출시 빌드는 빌드 형식이 Debug 여도 레이어를 싣지 않는다(배포물에 개발용 DLL 이 들어가지 않게).
# Release 에도 싣는다 — 게임은 Release 에서만 지어지므로 그 결함을 `-rhi-validation` 으로 본다(켜는지는 실행 때 정한다, 언리얼 Development 의 `-vulkandebug`).
if(NOT SW_SHIPPING_BUILD)
	set(SW_VULKAN_VALIDATION ON)
	target_compile_definitions(sw_global_options INTERFACE SW_VULKAN_VALIDATION)
else()
	set(SW_VULKAN_VALIDATION OFF)
endif()

# 교착 탐지는 빌드 옵션이 아니다 — 배포가 아닌 구성에 늘 컴파일하고 시작 인자 `-deadlock-detection` 으로 켠다(Core/Concurrency/mutex.h).
# 이 매크로는 헤더(컨테이너 저장 · 할당자)에 영향을 주므로 모든 타겟에 동일하게 적용해야 한다.
if(SW_ENABLE_STL_CONTAINER)
	target_compile_definitions(sw_global_options INTERFACE SW_ENABLE_STL_CONTAINER)
	sw_log(Build STATUS "BuildConfig: SW_ENABLE_STL_CONTAINER=ON -> Container storage and allocator are the std ones")
endif()
# 검사 끄기도 헤더(해시 표의 이터레이터 세대 칸 · 레이스 칸)의 배치를 바꾸므로 모든 타겟에 같이 건다(Core/Base/Macros.h).
if(SW_DISABLE_CHECKS)
	target_compile_definitions(sw_global_options INTERFACE SW_NO_CHECKS)
	sw_log(Build STATUS "BuildConfig: SW_DISABLE_CHECKS=ON -> SW_DO_CHECKS off outside Shipping (bench configuration)")
endif()


# ------------------------------------------------------------------------------
# IPO — 전역 CMAKE_INTERPROCEDURAL_OPTIMIZATION (Shipping 만)
# ------------------------------------------------------------------------------
set(sw_ipo_supported FALSE)
include("${CMAKE_CURRENT_LIST_DIR}/../Config/JsonValue.cmake")

# `SW_ENABLE_LTO` 가 여기도 걸린다 — 이 전역 IPO 와 Shipping LTO 는 한 스위치다(빼면 OFF 를 줘도 LTO 로 간다).
# 배포 빌드(`SW_SHIPPING_BUILD`)만이다 — 개발 Release 에 걸면 엔진 .cpp 하나를 고쳐도 Engine.dll 링크가 코드 생성을 다시 해 75 초였다(Debug 4.7 초).
# 언리얼도 LTO 는 Shipping 만 한다(Development 는 끈다). 개발 Release 의 성능은 LTO 없는 값이다 — 배포 성능은 Ninja-Shipping 으로 잰다.
if(SW_ENABLE_LTO AND SW_SHIPPING_BUILD AND CMAKE_BUILD_TYPE STREQUAL "Release")   # 구성은 Debug · Release 둘이다(BuildOptions.cmake 가 막는다)
	sw_check_ipo_support(sw_ipo_supported sw_ipo_error)

	if(sw_ipo_supported)
		set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
		sw_log(Build STATUS "BuildConfig: IPO enabled globally (opt-out for Tools/Tests/Editor)")

		# ThinLTO 링크 캐시 — 링크마다 최적화·코드 생성을 처음부터 다시 돌지 않고, 입력 비트코드와 옵션이 같은 모듈의 결과를 재사용한다(lld 가 모듈별 해시로 찾는다).
		# 실행 파일 · DLL 여덟 개가 같은 엔진 정적 라이브러리를 링크하므로 한 폴더를 같이 쓴다(lld 의 캐시 쓰기는 원자적이라 동시 링크가 안전하다).
		# 폴더는 빌드 폴더 아래라 `.gitignore`(/build/)가 가린다. 빌드 폴더를 지우면 같이 사라지지만 `ninja clean` 은 지우지 않는다.
		# 크기 상한 · 만료는 아래 정책이 정한다(lld 기본은 남은 디스크의 75 % · 만료 1 주일 · 정리 간격 1 시간 — 크기만 8 GB 로 조인다).
		# clang 은 LLD 가 필수라(`Clang.cmake`) 이 옵션을 알아듣는다. 다른 컴파일러(IPO 가 되더라도)에는 주지 않는다.
		if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
			set(sw_lto_cache_dir "${SW_INTERMEDIATE_DIR}/LTOCache")
			set(sw_lto_cache_policy "cache_size_bytes=8g:prune_after=168h")

			# 링크 풀(`BuildOptions.cmake` 5 — 코어 수 / 4, 2 ~ 4 개)이 동시에 여는 링크 수를 정한다. ThinLTO 백엔드는 링크마다 코어 수만큼 스레드를 띄우므로
			# 풀이 가득 차면 코어 수 × 풀 크기 스레드가 동시에 코드 생성을 해 풀이 막으려던 메모리 압박이 그대로 온다. 링크 하나의 스레드를 코어 수 / 풀 크기로 나눠
			# 합이 코어 수에 맞게 한다. 풀이 없는 생성기(Ninja 가 아님)는 상한을 두지 않는다(lld 기본).
			set(sw_lto_jobs_option "")

			if(DEFINED cpu_count AND DEFINED link_jobs)
				math(EXPR sw_lto_jobs "${cpu_count} / ${link_jobs}")

				if(sw_lto_jobs LESS 2)
					set(sw_lto_jobs 2)
				endif()

				set(sw_lto_jobs_option "${sw_lto_jobs}")
			endif()

			if(MSVC)
				target_link_options(sw_global_options INTERFACE "/lldltocache:${sw_lto_cache_dir}" "/lldltocachepolicy:${sw_lto_cache_policy}")

				if(sw_lto_jobs_option)
					target_link_options(sw_global_options INTERFACE "/opt:lldltojobs=${sw_lto_jobs_option}")
				endif()
			else()
				target_link_options(sw_global_options INTERFACE "LINKER:--thinlto-cache-dir=${sw_lto_cache_dir}" "LINKER:--thinlto-cache-policy=${sw_lto_cache_policy}")

				if(sw_lto_jobs_option)
					target_link_options(sw_global_options INTERFACE "LINKER:--thinlto-jobs=${sw_lto_jobs_option}")
				endif()
			endif()

			sw_log(Build STATUS "BuildConfig: ThinLTO link cache: ${sw_lto_cache_dir} (${sw_lto_cache_policy}, backend jobs per link: ${sw_lto_jobs_option})")
		endif()
	else()
		# 배포 LTO 를 켰는데 툴체인이 못 하면 멈춘다 — 조용히 끄면 배포본이 LTO 없이 나가고 아무도 모른다(아카이버 짝이 어긋난 때, ToolchainBinaries.cmake 머리말).
		sw_log(Build FATAL_ERROR "BuildConfig: SW_ENABLE_LTO=ON for this shipping build but the toolchain cannot do IPO: '${sw_ipo_error}' (CMAKE_AR=${CMAKE_AR}) - "
			"put llvm-ar/llvm-lib next to the compiler (py -3 -m Scripts setup --install) or configure with -DSW_ENABLE_LTO=OFF")
	endif()
endif()


# ------------------------------------------------------------------------------
# 런타임 파일 복사 큐 — POST_BUILD는 sw_apply_runtime_copies 가 한 번에 붙인다
# ------------------------------------------------------------------------------
# 실행 파일 폴더 아래 SUBDIR 하위 폴더에 놓는다(검증 레이어의 `VulkanLayers/` — 로더가 매니페스트를 폴더째 찾는다. 최상위면 ""). 항목은 `<하위 폴더>|<원본>` 글로 쌓는다.
function(sw_queue_runtime_copy TARGET_NAME SRC_FILE SUBDIR)
	if(NOT TARGET ${TARGET_NAME})
		sw_log(Build FATAL_ERROR "sw_queue_runtime_copy: target '${TARGET_NAME}' does not exist")
	endif()

	# 없는 파일은 구성 오류 — 조용히 넘기면 실행 때(검증 레이어 LAYER_NOT_PRESENT · DLL 없음)에야 드러난다. 선택 파일은 부르는 쪽이 거른다.
	if(NOT SRC_FILE OR NOT EXISTS "${SRC_FILE}")
		sw_log(Build FATAL_ERROR "sw_queue_runtime_copy: '${SRC_FILE}' for ${TARGET_NAME} does not exist")
	endif()

	set_property(TARGET ${TARGET_NAME} APPEND PROPERTY SW_RUNTIME_COPY_FILES "${SUBDIR}|${SRC_FILE}")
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
# sw_keep_import_library_if_unchanged — SHARED 타깃의 임포트 라이브러리(`Lib/<성격>/<타깃>.lib`)를 내용이 바뀔 때만 갱신한다(Windows).
#   내보내기가 같아도 링크는 `.lib` 를 다시 써서 수정 시각이 바뀌고, 그것을 링크하는 DLL · 실행 파일이 전부 다시 링크된다
#   (`Engine.cpp` 하나를 고쳐도 킷 · 게임 · 에디터 DLL 84 개). 링크가 타깃의 중간 폴더(`CMakeFiles/<타깃>.dir/ImportLibraryStage/`)로 내보내게 하고 POST_BUILD 의
#   `copy_if_different` 가 옮긴다. 링크 규칙의 `RESTAT` 이 안 바뀐 출력을 보고 아래쪽 링크를 건너뛴다.
#   `/IMPLIB` 는 CMake 가 `/implib:` 를 쓴 뒤의 링크 옵션이라 뒤쪽 값이 이긴다. 내보내기가 없는 MODULE 은 `.lib` 가 없으므로 SHARED 만 부른다.
# ------------------------------------------------------------------------------
function(sw_keep_import_library_if_unchanged TARGET_NAME)
	if(NOT WIN32 OR NOT MSVC)
		return()
	endif()
	get_target_property(target_type ${TARGET_NAME} TYPE)
	if(NOT target_type STREQUAL "SHARED_LIBRARY")
		return()
	endif()
	get_target_property(target_binary_dir ${TARGET_NAME} BINARY_DIR)
	set(stage_directory "${target_binary_dir}/CMakeFiles/${TARGET_NAME}.dir/ImportLibraryStage")
	set(stage_library "${stage_directory}/${TARGET_NAME}.lib")
	file(MAKE_DIRECTORY "${stage_directory}")
	target_link_options(${TARGET_NAME} PRIVATE "/IMPLIB:${stage_library}")
	add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
		COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${stage_library}" "$<TARGET_LINKER_FILE:${TARGET_NAME}>"
		VERBATIM
	)
endfunction()

include("${CMAKE_CURRENT_LIST_DIR}/ModuleOutputs.cmake") # 모듈 산출물의 자리 · 낡은 산출물 지우기
# 서드파티 폴더는 그 DLL 이 없는 구성(정적 서드파티 리눅스 배포)에도 둔다 — Windows 부트스트랩이 사용자 폴더로 등록하고(cmake/Templates/WindowsHostBootstrap.cpp.in) 쿠킹 지문(`--binaries`)이 늘 같은 폴더를 본다.
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/Bin/${SW_THIRD_PARTY_FOLDER_NAME}")
foreach(group IN LISTS SW_MODULE_GROUPS)
	file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/Bin/${SW_MODULE_FOLDER_NAME}/${group}")
endforeach()
