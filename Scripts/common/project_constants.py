"""
Scripts/common/project_constants.py

프로젝트 전체에서 공유하는 고정 경로, 파일명, JSON 스키마 키 및 스크립트 진입점 상수 (SSOT).
"""

from __future__ import annotations

from common.host_platform import is_windows_host

# =============================================================================
# --- 1. Config Directories & Files (설정 디렉터리 및 JSON/XML 파일 경로) -------
# =============================================================================

DIR_CONFIG = "Config"
DIR_CONFIG_EDITOR = "Config/Editor"
DIR_CONFIG_ENV = "Config/Environment"
# setup 이 적는 도구 경로 캐시. 생성물이라 Config 가 아니라 `DIR_BUILD_ENV` 에 둔다.
FILE_TOOLCHAIN_CONFIG = "ToolchainConfig.json"
FILE_PARSER_CONFIG = "ParserConfig.json"
# 뒤의 것은 커밋한 기본값, 앞의 것은 손으로 적는 선택 덮어쓰기(git 밖)다.
FILE_SEARCH_PATHS = "SearchPaths.json"
FILE_SEARCH_PATHS_DEFAULTS = "SearchPaths.defaults.json"

FILE_RUNTIME_ENGINE_CONFIG = "Config/Engine/EngineConfig.json"
# 렌더 품질 단계 표 — 단계 이름마다 `EngineConfig._render` 의 덮어쓰기(바탕 → 플랫폼 → 단계 순으로 합친다, `RenderQualityOverride`). 정적 구성은 configure 가 굽는다.
FILE_RUNTIME_RENDER_QUALITY = "Config/Engine/RenderQuality.json"
# 빌드 구성(Debug · Release)이 함께 쓰는 폴더 둘 — 엔진 `ProcessRoots::_cache` · `_state`. 소스 트리에서는 빌드 폴더(`DIR_BUILD`, 프리셋 `binaryDir`
# 의 뿌리) 아래라 `.gitignore` 의 빌드 폴더 줄이 함께 가린다. 배포본은 사용자 데이터 폴더 아래 같은 폴더 이름(`*_NAME`)이다.
# 그래서 빌드를 새로 지을 때는 `build/` 를 통째로 지우지 말고 프리셋 폴더(`build/<프리셋>`)만 지운다 — `build/State` 는 지우면 잃는다.
# 실행 산출물(`ProcessRoots::_output` — 개발은 `<Bin>`, 배포본은 사용자 데이터 폴더)은 종류별 폴더(Logs · Crashes · Screenshots · BugReports · Automation …)에 둔다. 그 이름은 언리얼 `Saved/` 아래 이름을 따르고
# 엔진만 쓰는 것은 `Core/Base/Constants.h` 가, 스크립트도 쓰는 것은 여기가 정본이다.
# 파생물: 지워도 다시 만들어진다(DDC · 쿠킹 기록 · 스캔 캐시 · 파이프라인 캐시 · 개발 인증서 · 린트 · tidy · 셰이더 구문 · 바이트코드 캐시 · 패키지 산출). 정리는 `clean-dev-caches`.
DIR_AUTOMATION = "Automation"                                    # 자동화 실행 산출물(`<Bin>/Automation`)
DIR_BUILD = "build"
DIR_BUILD_ENV = DIR_BUILD + "/Environment"                     # configure 가 만드는 기계별 환경 파일
PINNED_TREE_FOLDER_NAME = "sw-pinned-tree"                     # 사용자 임시 폴더 아래 검증이 고정한 트리(`verify/pinned_tree.py`). `clean-workspace` 는 지우지 않는다
DIR_CACHE_NAME = "Cache"                                       # 폴더 이름
DIR_CACHE = DIR_BUILD + "/" + DIR_CACHE_NAME                   # 소스 트리(프로젝트 루트 기준)
# 프로젝트 상태: 지우면 잃는다(에디터 상태 · 파일 세션 복구 기록 · 받은 원본 저장소 · 검증 이력). 에디터 상태는 도킹 · 레이아웃 · 캔버스 · 테마 · gv 프리셋이고 사람이 쓰는 설정(Config/)과 나눈다.
DIR_STATE_NAME = "State"
DIR_STATE = DIR_BUILD + "/" + DIR_STATE_NAME
# 에디터가 쓰는 상태 폴더(프로젝트 루트 기준). 에디터는 소스 트리에서만 돈다.
DIR_EDITOR_STATE = "Editor"
DIR_STATE_EDITOR = DIR_STATE + "/" + DIR_EDITOR_STATE
# 게임 프리셋 폴더: 게임마다 `<게임>.json` 하나(팩 루트, 시작 씬은 팩의 gamesettings). 실행은 구운 게임 이름(`config::kGameName`)의 것을 쓴다.
DIR_RUNTIME_GAME_PRESET = "Config/Game"
# 빌드가 고른 게임의 이름(Source/Game/Samples · Config/Game · Config/Server 의 파일 이름). CMake 는 `SW_GAME_NAME` 으로 읽고, 두 번째 게임은 configure 가 막는다(GenerateConfigConstants.cmake).
# 게임을 인자 · 캐시 옵션으로 받는 명령은 없다. 모두 이 값을 쓴다. 게임 목록은 따로 적지 않고 프리셋 폴더에서 읽는다(`common.content_layout.list_game_names`).
GAME_NAME = "Hub"
# 스크립트가 부르는 CMakePresets.json 프리셋 이름은 모두 여기 둔다. `ALL_PRESETS` 의 이름마다 구성 · 빌드 프리셋이 둘 다 있는지 단위 테스트가 본다(test_script_command).
DEBUG_PRESET = "Ninja-Debug"
RELEASE_PRESET = "Ninja-Release"
SANITIZER_PRESET = "Ninja-Release-ASan"
# 배포 Client 와 전용 서버 프리셋은 호스트 OS 마다 다르다. Windows 것은 clang-cl · 유니티 빌드를 물려받아(`base-windows`) CMakePresets.json 이 Windows 호스트로 한정하고,
# Linux 것은 장비의 것이다(서버 쌍은 x64 · ARM64 공용, ARM64 Linux 는 서버 타깃만 짓는다). 이 호스트의 것은 `HOST_*` 를 읽고 OS 를 다시 가르지 않는다.
WINDOWS_SHIPPING_CLIENT_PRESET = "Ninja-Shipping"
LINUX_SHIPPING_CLIENT_PRESET = "Linux-Shipping"
HOST_SHIPPING_CLIENT_PRESET = WINDOWS_SHIPPING_CLIENT_PRESET if is_windows_host() else LINUX_SHIPPING_CLIENT_PRESET
WINDOWS_RELEASE_SERVER_PRESET = "Ninja-Release-Server"
WINDOWS_SHIPPING_SERVER_PRESET = "Ninja-Shipping-Server"
LINUX_RELEASE_SERVER_PRESET = "Linux-Release-Server"
LINUX_SHIPPING_SERVER_PRESET = "Linux-Shipping-Server"
HOST_RELEASE_SERVER_PRESET = WINDOWS_RELEASE_SERVER_PRESET if is_windows_host() else LINUX_RELEASE_SERVER_PRESET
HOST_SHIPPING_SERVER_PRESET = WINDOWS_SHIPPING_SERVER_PRESET if is_windows_host() else LINUX_SHIPPING_SERVER_PRESET
#: 이 호스트의 배포 프리셋 둘(Client, 전용 서버).
SHIPPING_PRESETS: tuple[str, ...] = (HOST_SHIPPING_CLIENT_PRESET, HOST_SHIPPING_SERVER_PRESET)
WEB_SHIPPING_PRESET = "Web-Shipping"
WEB_RELEASE_PRESET = "Web-Release"   # 웹 개발 구성(실행기 · 시나리오 팩이 든다)
ANDROID_SHIPPING_PRESET = "Android-Shipping"
ANDROID_RELEASE_PRESET = "Android-Release"
ALL_PRESETS: tuple[str, ...] = (DEBUG_PRESET, RELEASE_PRESET, SANITIZER_PRESET, WINDOWS_SHIPPING_CLIENT_PRESET, LINUX_SHIPPING_CLIENT_PRESET, WINDOWS_RELEASE_SERVER_PRESET,
                                WINDOWS_SHIPPING_SERVER_PRESET, LINUX_RELEASE_SERVER_PRESET, LINUX_SHIPPING_SERVER_PRESET, WEB_SHIPPING_PRESET, WEB_RELEASE_PRESET, ANDROID_SHIPPING_PRESET, ANDROID_RELEASE_PRESET)
# 호스트 설정의 플랫폼 덮어쓰기 폴더 — `<플랫폼>/EngineConfig.json`(플랫폼 이름은 SW_PLATFORM_NAME: Windows · Linux · Android · Web). 없으면 덮어쓰기가 없다.
# 언리얼의 플랫폼 ini 층(`Config/<Platform>/<Platform>Engine.ini` 가 DefaultEngine.ini 를 덮는다)과 같은 자리. 정적 구성은 configure 가 굽는다.
DIR_RUNTIME_PLATFORM_CONFIG = "Config/Platform"
# 전용 서버 운영 설정 폴더 — `<게임>.json`(ServerConfig). Shipping 도 굽지 않고 디스크에서 읽는다.
DIR_RUNTIME_SERVER_PRESET = "Config/Server"
# 모듈 빌드 성공 스탬프(Dev, `Bin/Modules/<이 이름>`) — 빌드가 동적 모듈을 모두 링크한 뒤에만 다시 쓴다(`sw_add_module_build_stamp`).
# 바깥 빌드(터미널 · IDE)의 모듈 변경은 `ModuleHotReloadManager` 가 이 파일이 바뀔 때만 올린다(반쯤 링크된 집합을 올리지 않는다).
FILE_MODULE_BUILD_MARKER = "ModuleBuild.stamp"
# 사람이 쓰는 에디터 도구 값 — 기본값과 다른 값이 있을 때만 만든다(없으면 기본값).
FILE_RUNTIME_EDITOR_TOOL_DEFAULTS = "Config/Editor/EditorToolDefaults.json"
# 개발 전용 소스 자리(Dev · Editor 종류)와 뿌리 · 폴더 이름(`_folderNames`) 표. CMake(SourceFolderTable.cmake) · 파이썬(project_paths) · 생성기 · 린트 · 층 표가 이 한 파일을 읽는다.
DEV_FOLDERS_FILE = "Config/Build/DevFolders.json"
# 콘텐츠 배치(`_typeFolders` · `_domains`)와 id 도메인 역할(`_domainRoles`) 표 — `common.content_layout` 가 읽는다.
CONTENT_FOLDERS_FILE = "Config/Build/ContentFolders.json"
# 개발 도구 설정(캐시 크기 · 셰이더 구문 검사 등).
DEV_CONFIG_FILE = "Config/Dev/DevConfig.json"
CMAKE_PRESETS_FILE = "CMakePresets.json"
# 할 일 문서 하나(CLAUDE.md). `check-next-done` 과 린트 `docs-shape` 가 본다.
NEXT_DOCUMENT = "docs/NEXT.md"
# 검증해 push 한 기준. push 는 검증한 커밋만 하므로 "바뀐 것" 은 여기서부터 센다.
PUSHED_BASE = "origin/main"
# 온라인 키트 폴더 — cpp-style(서버 키트 규칙)과 folder-layout 이 함께 본다.
ONLINE_KIT_ROOT = "Source/Game/Framework/Kits/Feature/Online/"

# =============================================================================
# --- 2. Project Source & Reflection Architecture (소스 레이아웃 & 리플렉션 SSOT) -
# =============================================================================

DIR_SOURCE_EDITOR = "Source/Editor"
# 게임 폴더(`<게임>/SWGame.module.json`)를 담는 폴더. 경로는 조각(`"Source" / "Games"`)으로 잇지 않고 여기 한 줄로 둔다(move-source 가 이 글을 고친다).
DIR_SOURCE_GAMES = "Source/Game/Samples"

#: 데이터 카탈로그 참조 표 — 쿠커 · 카탈로그 읽기 · 린트 · 이름 바꾸기가 읽는다
FILE_CATALOG_REFERENCE_TABLE = "Content/engine/resource/settings/data_catalog_references.xml"
FILE_REFLECT_BUILTINS = "Source/Core/ReflectionSchema/ReflectBuiltins.xxx"
# 리플렉션 대상마다 파서가 쓰는 타입 목록(`<정규 이름>\t<모듈>` 줄) — 콘텐츠 모듈 검사가 읽는다
FILE_REFLECTED_TYPES_LIST = "ReflectedTypes.list"
# 리플렉션 대상마다 파서가 쓰는 경로 칸 목록(`<이름>\t<대상>` 줄) — Scripts/generators/build_steps.py 가 모은다
FILE_ASSET_REFERENCE_FIELD_LIST = "AssetReferenceFields.list"
# 그 목록을 주인별로 모은 경로 칸 표. 빌드가 만드는 생성물이라 커밋하지 않고, 구성들이 함께 쓰는 파생물 폴더에 둔다(워크트리는 메인 폴더 빌드의 것을 읽는다).
FILE_ASSET_REFERENCE_FIELD_TABLE = DIR_CACHE + "/AssetReferenceFields.generated.json"
# 리플렉션 생성 계약: 파서(`sw::config`) · CMake(`SW_*`)가 이 표 하나를 쓴다(JSON `emit` · 파서 기본값 · CMake 글자에 나눠 두지 않는다).
# 자리 표시자는 "스탬프 없음" 하나로 알아본다 — CMake 가 자리 표시자를 심을 때 스탬프(`<.gen.cpp><kExtReflectionManifest>`)를 지운다.
EXT_REFLECTION_GEN_CPP = ".gen.cpp"
# 헤더마다의 개발 전용 단위 — 에디터 메타데이터(표시 · 편집 필드)를 채워 올린다. 배포 구성은 짓지 않는다(`sw_add_reflection_step`, 언리얼 WITH_METADATA 자리)
EXT_REFLECTION_GEN_META_CPP = ".gen.meta.cpp"
# .cpp 입력의 산출물(`<이름>.cpp.gen.inl`). 그 .cpp 가 끝에서 include 한다. 다른 TU 는 그 형식을 못 보므로 등록 코드와 에디터 메타데이터가 이 파일 하나에 든다
EXT_REFLECTION_GEN_INLINE = ".gen.inl"
EXT_REFLECTION_MANIFEST = ".stamp"
FILE_REFLECTION_FLAG_OPS = "FlagOps.gen.h"
TEXT_REFLECTION_BANNER = "// AUTO-GENERATED -- DO NOT EDIT"
# 리플렉션 입력의 판정 — 이 확장자이고 줄 머리에 이 매크로가 있는 파일이다. CMake 훑기(`sw_filter_files_with_line`)와 파이썬 도구(`common.cpp_text.is_reflection_input`)가
# 이 둘을 함께 쓴다. 도구마다 확장자 목록을 따로 두면 .cpp 입력을 더할 때처럼 한 곳이 헤더만 본 채로 남는다.
REFLECTION_INPUT_EXTENSIONS: tuple[str, ...] = (".h", ".hpp", ".cpp")
# CMake 정규식과 파이썬 `re` 가 같은 뜻으로 읽는 꼴만 쓴다. `\t` 는 일반 문자열이라 탭 글자로 들어간다(CMake 정규식은 `\t` 를 모른다).
REFLECTION_MACRO_LINE_PATTERN = "^[ \t]*(REFLECT\\(|ENUM\\()"
# 플래그 열거를 선언한 헤더 — 걸리면 그 타깃에 FlagOps.gen.h 를 만든다(느슨하게 본다).
FLAG_ENUM_LINE_PATTERN = "ENUM[ \t]*\\([^)\n]*Flags"
# X11 헤더를 끌어오는 소스 — Linux 유니티 묶음에서 뺀다(X11 매크로가 묶인 다른 파일을 깨뜨린다).
X11_INCLUDE_LINE_PATTERN = "^[ \t]*#[ \t]*include[ \t]*[<\"](X11/|GL/glx|vulkan/vulkan_xlib|Core/Base/X11Headers\\.h)"
# `XMLCatalog` 프레임의 루트 선언(`static constexpr const utf8* kXMLRootName = "…";`) — configure 가 이 줄의 루트 이름을 팩 쿠커의 이진 쿠킹 루트 표
# (sw/config/XMLCatalogRoots.gen.h, `generators/cmake_tables.py`)로 굽는다. 카탈로그를 더할 때 표에 줄을 적지 않는다. 이름은 `common.cpp_text.read_xml_catalog_roots` 가 읽는다.
XML_CATALOG_ROOT_LINE_PATTERN = "^[ \t]*static constexpr const utf8[*][ \t]+kXMLRootName[ \t]*="

TARGET_GAME_MODULE = "SWGame"
TARGET_EDITOR_MODULE = "EditorModule"
# 동적 모듈을 모두 지은 뒤 `FILE_MODULE_BUILD_MARKER` 를 쓰는 빌드 대상(`sw_add_module_build_stamp`). 에디터 안 빌드(`ModuleCompiler`)도 이 대상을 함께 짓는다.
TARGET_MODULE_BUILD_MARKER = "ModuleBuildStamp"

# C++ 파일 확장자 집합 (소스 / 전체)
CPP_SOURCE_EXTENSIONS: set[str] = {".c", ".cpp", ".cc", ".cxx"}
CPP_ALL_EXTENSIONS: set[str] = {".h", ".hpp", ".inl", ".c", ".cpp", ".cc", ".cxx"}
#: C++ 파일 고르기의 정본. 규칙 · 생성기 · 검증이 확장자 튜플을 저마다 적으면 `.xxx` · `.hpp` 하나가 빠진 채 갈라진다.
CPP_HEADER_SUFFIXES: tuple[str, ...] = (".h", ".hpp", ".inl", ".xxx")        # include 되는 파일(`.xxx` 는 X-macro 표)
CPP_LAYERED_SUFFIXES: tuple[str, ...] = (*CPP_HEADER_SUFFIXES, ".cpp", ".c")   # 층 가드 · 층 린트가 층을 매기는 파일
CPP_TEXT_SUFFIXES: tuple[str, ...] = (".h", ".hpp", ".inl", ".cpp")           # 손으로 고치는 C++ 글(바뀐 파일 고르기 · 개명 · include 한도)
ENGINE_CPP_SUFFIXES: tuple[str, ...] = (".h", ".cpp", ".inl")                # 엔진 코드의 꼴(서드파티 `.hpp` · 표 `.xxx` 는 뺀다) — 모양 · 이름 린트가 본다
CPP_PAIR_SUFFIXES: tuple[str, ...] = (".h", ".cpp")                           # 주 형식 한 쌍(파일 = 형식)
ENGINE_CPP_TABLE_SUFFIXES: tuple[str, ...] = (*ENGINE_CPP_SUFFIXES, ".xxx")   # 엔진 코드와 X-macro 표 — 코드가 이름을 적는 곳을 읽는다
#: 셰이더 소스 확장자 — 셰이더를 고르는 스크립트는 모두 이것을 쓴다(파일마다 튜플을 따로 두면 갈라진다).
#: clang-format 은 C++ 와 함께 이것도 건다(설정은 루트 `.clang-format` 하나, 셰이더 구문은 그 안의 매크로 이름).
SHADER_SOURCE_EXTENSIONS: set[str] = {".hlsl", ".hlsli"}
#: C++ 도 여는 셰이더 선언 헤더(`.h`)의 폴더(C++ `ShaderIncludeAsset::isSharedHeader` 와 같은 규칙).
SHARED_SHADER_FOLDER = "/shaders/shared/"


def is_shader_source(path: str) -> bool:
    """셰이더 소스 파일인가 — 셰이더를 고르는 스크립트는 모두 이 판정을 쓴다. 선언 헤더는 확장자가 C++ 헤더와 같아 폴더로 가린다."""
    return path.endswith(tuple(SHADER_SOURCE_EXTENSIONS)) or (path.endswith(".h") and SHARED_SHADER_FOLDER in path.replace("\\", "/"))

# =============================================================================
# --- 3. Tool Directories & Defaults (내부 도구 디렉터리 및 캐시 경로) ----------
# =============================================================================

#: 이 저장소의 파이썬 스크립트가 돌아야 하는 가장 낮은 버전입니다. 정본은 여기 한 곳입니다.
#: `compression.zstd` · `InterpreterPoolExecutor`(3.14)를 조건 없이 쓰려고 이 값이고, 검증 기계 가운데 가장 낮은 WSL 우분투 26.04 의 `python3` 가 3.14 입니다. `common` 을 import 하는 순간 검사해 낮으면 멈추고,
#: 이 값보다 새 구문 · 표준 라이브러리 API(예: 3.15 에서 생긴 것)는 쓰지 않는다. 우분투 24.04 · Debian 13 의 기본 `python3`(3.12 · 3.13)로는 돌지 않는다.
MINIMUM_PYTHON_VERSION: tuple[int, int] = (3, 14)

DIR_TOOLS_CACHE = "Tools/_cache"
DIR_PYTHON_PACKAGES = "Tools/Python"   # `setup --install` 이 고정 휠을 인터프리터 판마다 푸는 자리(common/tool_download.py)

# =============================================================================
# --- 4. JSON Schema Keys & Environment Variables (JSON 필드명 및 환경변수 심볼) -
# =============================================================================

# Toolchain Paths (ToolchainConfig.json)
KEY_LLVM_PATH = "llvm_path"
KEY_LIBCLANG_DLL_PATH = "libclang_dll_path"
KEY_WINDOWS_SDK_DIR = "windows_sdk_dir"
KEY_WINDOWS_SDK_VERSION = "windows_sdk_version"
KEY_MANIFEST_TOOL_PATH = "manifest_tool_path"
KEY_VCPKG_ROOT = "vcpkg_root"
KEY_NINJA_PATH = "ninja_path"
KEY_NINJA_VERSION = "ninja_version"

# Search Roots & Downloads (SearchPaths.json)
KEY_NINJA_TOOLS_SUBDIR = "ninja_tools_subdir"
KEY_NINJA_SEARCH_ROOTS = "ninja_search_roots"
KEY_NINJA_DOWNLOAD_URLS = "ninja_download_urls"
# 내려받은 압축본의 고정 SHA-256(플랫폼별) — 다르면 `ensure_cached_download` 가 멈춘다.
KEY_NINJA_SHA256 = "ninja_sha256"


KEY_LLVM_TOOLS_SUBDIR = "llvm_tools_subdir"
KEY_LLVM_SEARCH_ROOTS = "llvm_search_roots"
KEY_LLVM_DOWNLOAD_URLS = "llvm_download_urls"
KEY_LLVM_SHA256 = "llvm_sha256"
KEY_LLVM_VERSION = "llvm_version"
KEY_CLANG_FORMAT_VERSION = "clang_format_version"
KEY_CLANG_FORMAT_WHEEL_SHA256 = "clang_format_wheel_sha256"
KEY_NUMPY_WHEEL_SHA256 = "numpy_wheel_sha256"
KEY_LLVM_AUTO_BOOTSTRAP = "llvm_auto_bootstrap"
# Windows lldb 의 liblldb.dll 이 import 하는 python3XX.dll 과 같은 판(임베드 패키지)이어야 한다 — `environment_setup/tool_install.py` 의 `_ensure_debugger`.
KEY_LLDB_ARCHIVE_URL = "lldb_archive_url"
KEY_LLDB_ARCHIVE_SHA256 = "lldb_archive_sha256"
KEY_LLDB_PYTHON_VERSION = "lldb_python_version"
KEY_LLDB_PYTHON_EMBED_URL = "lldb_python_embed_url"
KEY_LLDB_PYTHON_EMBED_SHA256 = "lldb_python_embed_sha256"

KEY_VCPKG_TOOLS_SUBDIR = "vcpkg_tools_subdir"
KEY_VCPKG_SEARCH_ROOTS = "vcpkg_search_roots"
KEY_VCPKG_GIT_URL = "vcpkg_git_url"
KEY_VCPKG_AUTO_BOOTSTRAP = "vcpkg_auto_bootstrap"

# Environment Variables
ENV_SW_LLVM_AUTO_BOOTSTRAP = "SW_LLVM_AUTO_BOOTSTRAP"
ENV_SW_VCPKG_AUTO_BOOTSTRAP = "SW_VCPKG_AUTO_BOOTSTRAP"
# Core/File/UserDataPath.h 의 kUserDataRootVariable — 띄운 App · Server 의 사용자 데이터 폴더를 옮긴다(세션 스크립트 · 서버 이미지 유닛).
ENV_SW_USER_DATA_ROOT = "SW_USER_DATA_ROOT"

# =============================================================================
# --- 6. Formatting Targets (포맷이 건너뛰는 폴더) ------------------------------
# =============================================================================

#: 저장소 안에 있어도 우리 코드가 아닌 폴더 이름입니다(빌드 산출물 · 받아 온 외부 도구). 포맷이 이 폴더 아래의 셰이더를 고치지 않습니다.
NOT_OUR_DIR_NAMES: frozenset[str] = frozenset({
    "build",
    "generated",
    ".git",
    "__pycache__",
    ".venv",
    "vcpkg",
    "LLVM",
    "Ninja",
    "_cache",
    "_deps",
    "worktrees",  # 에이전트 격리 워크트리(`.claude/worktrees/<이름>/`) — 저장소 전체의 사본이라 훑으면 같은 파일이 여러 번 잡힌다
})
