# ==============================================================================
# @file cmake/Modules/Build/ExcludedSources.cmake
# @brief 이 구성이 일부러 짓지 않는 소스 — 구성의 표(SW_EXCLUDED_SOURCE_PATTERNS)와 빼는 자리(sw_declare* · sw_remove_excluded_sources)가 전역 속성에 적는다
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ------------------------------------------------------------------------------
# 이 구성이 일부러 짓지 않는 소스 — 빼는 자리가 적는 목록(`SW_EXCLUDED_SOURCES`)
#
# 배포 구성은 에디터 · 핫 리로드 · 고르지 않은 RHI 백엔드를 **일부러** 짓지 않는다. 빼는 자리가 직접 적고(`sw_declare_excluded_sources` ·
# `sw_remove_excluded_sources`), 리플렉션 훑기와 `sw_require_built_sources` 가 이 목록을 읽는다.
# **다른 타겟으로 옮겨 짓는 것(키트 폴더 · RHI 모듈)은 적지 않는다** — 지어지지 않으면 게이트가 잡아야 한다.
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/PlatformFolders.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SourceFolderTable.cmake")

set(SW_DEV_FOLDER_TABLE "${CMAKE_SOURCE_DIR}/Config/Rules/Build/DevFolders.json")
set(SW_TARGET_FOLDER_TABLE "${CMAKE_SOURCE_DIR}/Config/Rules/Build/TargetFolders.json")
set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SW_DEV_FOLDER_TABLE}" "${SW_TARGET_FOLDER_TABLE}")

# 배포 구성이 짓지 않는 개발 전용 단위 폴더(`Dev/` — 호스트의 개발 계층 · 서버 개발 조종 · 에디터 모듈 개발 경로). 테스트는 여기 없다 — 배포 구성은 `Test/` 뿌리를 훑지 않는다(SourceTree.cmake).
# 파일 이름 꼬리로 빼지 않는다: 개발 명령 · 캐시 리로드 · 온라인 개발 대체물은 기능 파일에 두고 등록 매크로가 배포에서 등록하지 않는다(`docs/agents/CppStyle.md "Build configuration switches"`).
#
# `Dev/` 는 아무 폴더에나 붙는 패턴이 아니라 표(`Config/Rules/Build/DevFolders.json`)에 적은 자리만이다 — 예전 `/Dev/` 한 줄은 어디든 `Dev/` 를 만들면 배포에서 빠지는
# 편의라 개발 기능이 DevTools 대신 엔진 곳곳에 쌓였다. 표 밖 `Source/` 의 `Dev/` 폴더는 린트 `folder-layout` 이 멈춘다. 언리얼이 개발 코드를 Developer 모듈 단위로만 빼는 자리다.
sw_read_source_folder_table("${SW_DEV_FOLDER_TABLE}" _devFolderAllowed Dev "/" dev_folder_patterns)
set(SW_DEV_ONLY_SOURCE_PATTERNS ${dev_folder_patterns})

# 전용 서버가 짓지 않는 클라이언트 전용 소스와 클라이언트 구성이 짓지 않는 서버 전용 소스 — 자리는 표(`SW_TARGET_FOLDER_TABLE`)에 적는다.
# 공유 코드는 그 헤더를 include 하지 않는다 — 린트 `layers` 의 서버 구성 가드 `serverbuild` 는 `Client/`, 클라이언트 구성 가드 `clientbuild` 는 `Server/` 폴더의 헤더를 막는다
# (`TargetLayers.toml` 의 `[guardFolder]`. 표 밖 같은 이름 폴더가 없으니 이름으로 막아도 표와 같다). 서버가 클라이언트 전용 컴포넌트를 씬에서 만나면 MissingComponent 가 아니라
# 조용히 건너뛴다(Engine 빌드가 이미지에 굽는 `ClientOnlyTypeNames.gen.h` — Source/Engine/CMakeLists.txt). 세션이 서버를 띄우는 일은 창구(`IOnlineLocalServerFactory`)로 부른다.
# 언리얼 `WITH_SERVER_CODE` 와 ClientOnly · ServerOnly 모듈 자리다.
sw_read_source_folder_table("${SW_TARGET_FOLDER_TABLE}" _clientOnlyFolders Client "/" SW_CLIENT_ONLY_SOURCE_PATTERNS)
sw_read_source_folder_table("${SW_TARGET_FOLDER_TABLE}" _serverOnlyFolders Server "/" SW_SERVER_ONLY_SOURCE_PATTERNS)

# 전용 서버가 통째로 짓지 않는 엔진 폴더(`Source/Engine/` 기준) — 같은 표의 `_serverExcludedEngineFolders`. 타깃 경계(`Scripts/common/target_rules.py`)도 이 칸으로 헤더를 막는다.
# 칸이 없거나 비었으면 멈춘다(빈 목록이면 서버가 렌더러를 조용히 짓는다). 줄이 가리키는 폴더가 있는지는 린트 `folder-layout` 이 본다.
sw_require_json_value(engine_folder_count "${SW_TARGET_FOLDER_TABLE}" LENGTH _serverExcludedEngineFolders)
if(engine_folder_count EQUAL 0)
	sw_log(Build FATAL_ERROR "${SW_TARGET_FOLDER_TABLE}: _serverExcludedEngineFolders 가 비었다")
endif()
set(SW_SERVER_EXCLUDED_ENGINE_FOLDERS "")
math(EXPR engine_folder_last "${engine_folder_count} - 1")
foreach(engine_folder_index RANGE ${engine_folder_last})
	sw_require_json_value(engine_folder_prefix "${SW_TARGET_FOLDER_TABLE}" MEMBER _serverExcludedEngineFolders ${engine_folder_index})
	if(NOT engine_folder_prefix MATCHES "^Source/Engine/([A-Za-z0-9_/]+)/$")
		sw_log(Build FATAL_ERROR "${SW_TARGET_FOLDER_TABLE}: _serverExcludedEngineFolders 의 '${engine_folder_prefix}' 는 `Source/Engine/` 아래 폴더(끝에 /)가 아니다")
	endif()
	list(APPEND SW_SERVER_EXCLUDED_ENGINE_FOLDERS "${CMAKE_MATCH_1}")
endforeach()

# 이 타깃이 짓지 않는 Engine 폴더. Engine 은 그 폴더의 소스 · 리플렉션 헤더를 빼고(Source/Engine/CMakeLists.txt), 헤더는 타깃 가드 `serverbuild`(린트 `layers`)가 막는다.
# 전용 서버는 그리지도 화면을 띄우지도 소리를 내지도 않는다 — 렌더러는 `IEngineRenderer`, 런타임 UI 는 `IEngineUI`, 오디오는 `IEngineAudio` ·
# `ISoundPlayer` · `IVoiceDecoder` 와 게임 코드의 창구(주인 폴더의 `Interface/`)로만 이어진다. 언리얼 데디케이티드 서버는 오디오 모듈을 싣고
# 장치만 만들지 않는다 — 여기는 코드를 싣지 않는다. Windows 서버는 Win32 창 · 입력을 그대로 짓는다(user32 는 모든 Windows Server 에 있다).
set(SW_EXCLUDED_ENGINE_FOLDERS "")
if(SW_TARGET_TYPE STREQUAL "Server")
	set(SW_EXCLUDED_ENGINE_FOLDERS ${SW_SERVER_EXCLUDED_ENGINE_FOLDERS})
endif()

# 전용 서버 구성이 짓지 않는 소스 — 클라이언트 전용 폴더와 서버가 짓지 않는 엔진 폴더.
# 전용 서버 구성의 표(아래)와 클라이언트 전용 형식 표(Source/Host/Server/CMakeLists.txt — Game 구성의 Server 도 만든다)가 이 목록 하나를 읽는다.
set(SW_SERVER_EXCLUDED_SOURCE_PATTERNS ${SW_CLIENT_ONLY_SOURCE_PATTERNS})
# 그 폴더의 `Interface/`(서버가 보는 창구, FolderLayout 4 절)는 서버도 짓는다. CMake 정규식에는 부정 전방 탐색이 없어 "바로 아래 파일이거나 이름이
# `Interface` 가 아닌 하위 폴더" 를 글자마다 갈라 적는다. 판정 짝은 `Scripts/common/target_rules.py` 의 `is_blocked_by` 다.
set(not_interface_path "([^/]+$|[^I/][^/]*/|I[^n/][^/]*/|In[^t/][^/]*/|Int[^e/][^/]*/|Inte[^r/][^/]*/|Inter[^f/][^/]*/|Interf[^a/][^/]*/|Interfa[^c/][^/]*/|Interfac[^e/][^/]*/|Interface[^/]+/)")
foreach(engine_folder IN LISTS SW_SERVER_EXCLUDED_ENGINE_FOLDERS)
	list(APPEND SW_SERVER_EXCLUDED_SOURCE_PATTERNS "/Source/Engine/${engine_folder}/${not_interface_path}")
endforeach()
# 창 없는 서버의 창 · 입력(`Headless/`)은 전용 서버 구성(Server 대상)만 짓는다 — Game 대상도 짓지 않는다(플랫폼 폴더가 같은 함수를 정의한다).
sw_read_source_folder_table("${SW_TARGET_FOLDER_TABLE}" _dedicatedServerOnlyFolders Headless "/" SW_DEDICATED_SERVER_ONLY_SOURCE_PATTERNS)

# ------------------------------------------------------------------------------
# 이 구성이 짓지 않는 소스의 표 하나(SW_EXCLUDED_SOURCE_PATTERNS). 플랫폼 폴더, 배포 구성의 개발 전용 폴더, 전용 서버의 `Client/`, 클라이언트 구성의 `Server/` 가 든다.
#   타깃 소스 거르기(sw_filter_configuration_sources), 리플렉션 자동 훑기(sw_scan_reflection_inputs_internal), 구성 끝 훑기(sw_require_built_sources)가 이 표만 읽는다.
#   타깃마다 규칙을 골라 부르면 새 타깃이 하나를 빠뜨린다. 언리얼 UBT 가 플랫폼 · 대상 · 구성 판정을 모듈 규칙 한 곳에서 내리는 자리다.
#   정규식은 저장소 뿌리에 묶은 절대 경로 꼴이라 저장소를 담은 상위 폴더 이름(`D:/Windows/…`)에 걸리지 않는다.
# ------------------------------------------------------------------------------
sw_get_excluded_platform_patterns(list_excluded_pattern)
if(SW_SHIPPING_BUILD)
	list(APPEND list_excluded_pattern ${SW_DEV_ONLY_SOURCE_PATTERNS})
endif()
if(SW_TARGET_TYPE STREQUAL "Server")
	list(APPEND list_excluded_pattern ${SW_SERVER_EXCLUDED_SOURCE_PATTERNS})
elseif(SW_TARGET_TYPE STREQUAL "Client")
	list(APPEND list_excluded_pattern ${SW_SERVER_ONLY_SOURCE_PATTERNS})
endif()
if(NOT SW_TARGET_TYPE STREQUAL "Server")
	list(APPEND list_excluded_pattern ${SW_DEDICATED_SERVER_ONLY_SOURCE_PATTERNS})
endif()
sw_escape_regex(source_root_regex "${CMAKE_SOURCE_DIR}")
set(SW_EXCLUDED_SOURCE_PATTERNS "")
foreach(pattern IN LISTS list_excluded_pattern)
	# `Source/` 에 묶인 자리는 그 단위 테스트를 비춘 `Test/Unit/` 짝에도 맞는다(개발 구성의 모듈 글롭이 짝을 함께 고른다, SourceTree.cmake).
	string(REGEX REPLACE "^/Source/" "/(Source|Test/Unit)/" pattern "${pattern}")
	list(APPEND SW_EXCLUDED_SOURCE_PATTERNS "^${source_root_regex}(/.*)?${pattern}")
endforeach()

# 이 구성이 짓지 않는 소스를 적는다(절대 경로). 헤더도 받아 두지만 목록에는 `.c` · `.cpp` 만 쓴다.
function(sw_declare_excluded_sources)
	set_property(GLOBAL APPEND PROPERTY SW_EXCLUDED_SOURCES ${ARGN})
endfunction()

# 폴더(ARGN, 절대 경로) 아래의 .c · .cpp 를 전부 "이 구성이 짓지 않는 소스" 로 적는다 — 통째로 빼는 폴더(끈 GameFramework)에 쓴다.
function(sw_declare_excluded_folder)
	foreach(directory IN LISTS ARGN)
		sw_glob_source_tree(list_source RECURSE "${directory}/*.c" "${directory}/*.cpp")
		sw_declare_excluded_sources(${list_source})
	endforeach()
endfunction()

# 목록 변수 LIST_VAR 에서 정규식(ARGN)에 맞는 소스를 빼고, 뺀 것을 "이 구성이 짓지 않는 소스" 로 적는다.
# 빼기와 적기가 한 호출이라 한쪽만 하는 일이 없다. 다른 타겟으로 옮겨 짓는 것에는 쓰지 않는다(그때는 `list(FILTER)`).
function(sw_remove_excluded_sources LIST_VAR)
	set(list_kept ${${LIST_VAR}})
	foreach(pattern IN LISTS ARGN)
		list(FILTER list_kept EXCLUDE REGEX "${pattern}")
	endforeach()

	set(list_removed ${${LIST_VAR}})
	if(list_kept)
		list(REMOVE_ITEM list_removed ${list_kept})
	endif()
	sw_declare_excluded_sources(${list_removed})

	set(${LIST_VAR} "${list_kept}" PARENT_SCOPE)
endfunction()

# 목록 변수 LIST_VAR(절대 경로)에서 이 구성이 짓지 않는 소스(표 SW_EXCLUDED_SOURCE_PATTERNS)를 빼고 "이 구성이 짓지 않는 소스" 로 적는다.
# 소스를 트리째 모으는 타깃(Core · Engine · DevTools · ModuleManager · App · Server · GameFramework · 모듈 라이브러리)이 모두 이 함수 하나를 지난다.
function(sw_filter_configuration_sources LIST_VAR)
	sw_remove_excluded_sources(${LIST_VAR} ${SW_EXCLUDED_SOURCE_PATTERNS})
	set(${LIST_VAR} "${${LIST_VAR}}" PARENT_SCOPE)
endfunction()

# 타깃 TARGET_NAME 의 SOURCES 가운데 .c · .cpp 를 절대 경로(정규화)로 OUT_VAR 에 담는다. 생성기 식(`$<…>`)은 뺀다.
function(sw_get_target_compiled_sources_internal OUT_VAR TARGET_NAME)
	set(list_source_path "")
	get_target_property(list_source ${TARGET_NAME} SOURCES)
	if(list_source)
		get_target_property(target_source_dir ${TARGET_NAME} SOURCE_DIR)
		list(FILTER list_source INCLUDE REGEX "\\.(c|cpp)$")
		list(FILTER list_source EXCLUDE REGEX "^\\$<")
		foreach(source IN LISTS list_source)
			cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${target_source_dir}" NORMALIZE OUTPUT_VARIABLE source_path)
			list(APPEND list_source_path "${source_path}")
		endforeach()
	endif()
	set(${OUT_VAR} ${list_source_path} PARENT_SCOPE)
endfunction()

# 걸린 파일(ARGN)마다 "<타깃>: <경로> (REASON)" 줄을 부른 쪽의 list_violation 에 더한다. 타깃의 소스는 부른 쪽의 list_target · list_source_of_<타깃> 을 본다.
function(sw_append_violations_internal REASON)
	foreach(source_path IN LISTS ARGN)
		file(RELATIVE_PATH relative_path "${CMAKE_SOURCE_DIR}" "${source_path}")
		foreach(target IN LISTS list_target)
			if(source_path IN_LIST list_source_of_${target})
				list(APPEND list_violation "${target}: ${relative_path} (${REASON})")
			endif()
		endforeach()
	endforeach()
	set(list_violation "${list_violation}" PARENT_SCOPE)
	list(REMOVE_ITEM list_all ${ARGN} "") # 첫 까닭만 적는다
	set(list_all "${list_all}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# sw_require_built_sources — 구성 끝(모든 타깃이 선 뒤) 한 번: 어느 타깃이든 이 구성이 짓지 않을 소스를 SOURCES 에 들고 있으면 멈춘다.
#   팩토리를 거치지 않는 타깃(App · Server · Core · DevTools)이 거르기를 빠뜨리면 조용히 지어지므로 모든 타깃을 훑는다. 판정은 `Source/` · `Test/` 아래 .c · .cpp 만:
#     - 배포 구성의 `Test/` 아래 전부
#     - 적어 둔 "짓지 않는 소스"(SW_EXCLUDED_SOURCES)
#     - 이 구성이 짓지 않는 소스의 표(SW_EXCLUDED_SOURCE_PATTERNS)
# ------------------------------------------------------------------------------
function(sw_require_built_sources)
	# 모든 타깃의 소스를 한 목록으로 모아 규칙마다 한 번 거른다 — 파일 × 패턴의 if 는 수만 번이 돈다. 타깃 이름은 걸렸을 때만 찾는다.
	sw_get_all_targets(list_target)
	set(list_all "")
	foreach(target IN LISTS list_target)
		sw_get_target_compiled_sources_internal(list_source_of_${target} ${target})
		list(APPEND list_all ${list_source_of_${target}})
	endforeach()
	list(REMOVE_DUPLICATES list_all)
	sw_escape_regex(root_regex "${CMAKE_SOURCE_DIR}")
	list(FILTER list_all INCLUDE REGEX "^${root_regex}/(Source|Test)/")

	set(list_violation "")
	if(SW_SHIPPING_BUILD)
		set(list_match ${list_all})
		list(FILTER list_match INCLUDE REGEX "^${root_regex}/Test/")
		sw_append_violations_internal("the shipping configuration builds nothing under Test/" ${list_match})
	endif()
	# 적어 둔 것과의 교집합 = 전체 - (전체 - 적어 둔 것)
	get_property(list_excluded GLOBAL PROPERTY SW_EXCLUDED_SOURCES)
	set(list_other ${list_all})
	list(REMOVE_ITEM list_other ${list_excluded} "")
	set(list_match ${list_all})
	list(REMOVE_ITEM list_match ${list_other} "")
	sw_append_violations_internal("declared as not built" ${list_match})
	foreach(pattern IN LISTS SW_EXCLUDED_SOURCE_PATTERNS)
		set(list_match ${list_all})
		list(FILTER list_match INCLUDE REGEX "${pattern}")
		sw_append_violations_internal("matches ${pattern}" ${list_match})
	endforeach()
	if(list_violation)
		list(JOIN list_violation "\n  " violation_text)
		sw_log(Build FATAL_ERROR "A target builds sources this configuration does not build "
			"(${SW_TARGET_TYPE}, shipping=${SW_SHIPPING_BUILD}, ${CMAKE_SYSTEM_NAME}) — filter them with sw_filter_configuration_sources · sw_remove_excluded_sources:\n  ${violation_text}")
	endif()
endfunction()
