"""
Scripts/generators/config_headers.py

configure 생성기 — `Config/` 의 표를 C++ 헤더(`sw/config/*.gen.h`)로 옮긴다: 콘텐츠 뿌리, 쿠킹 계약, 개발 전용 소스 자리, 프로세스 종료 코드, 자동화 보고 키, 스크립트가 읽는 칸 이름, Shipping 호스트 기본값, 시한.
에디터 데이터(아이콘 표 · 테마 벌)에 적힌 이름의 C++ 목록과 입력 맵(`*.input.xml`)에 적힌 액션 · 레이어 이름의 C++ 상수도 여기서 쓴다.
"""

from __future__ import annotations

import json
import re
import xml.etree.ElementTree as ElementTree
from pathlib import Path, PurePosixPath
from typing import NamedTuple

from common.config_file import CONFIG_BASE_KEY, ConfigError, describe_path, require_config, require_table, require_value
from common.content_layout import ContentLayout, load_content_layout, load_domain_roles
from common.host_platform import list_platform_names
from common.key_tables import (COOK_CONTRACT_CONFIG_RELATIVE, CookContractConfig, LIST_BUILD_TARGET, MemberHeader, REPORT_KEYS_PATH, SCRIPT_KEYS_PATH, ScriptMember,
                               TIME_LIMITS_PATH, get_chain_kill_seconds, read_exit_codes, read_report_keys, read_script_read_keys, read_time_limit_sections)
from common.project_constants import (CONTENT_FOLDERS_FILE, DEV_FOLDERS_FILE, DIR_RUNTIME_GAME_PRESET, DIR_RUNTIME_PLATFORM_CONFIG, FILE_RUNTIME_ENGINE_CONFIG,
                                      FILE_RUNTIME_RENDER_QUALITY, GAME_NAME)
from common.project_paths import (DEV_FOLDER, EDITOR_FOLDER, SOURCE_FOLDER, SOURCE_ROOT, TEST_FOLDER, TEST_SUBFOLDERS, UNIT_TEST_FOLDER,
                                  get_project_root)
from generators.generator_output import (CodeGenerator, GeneratorError, make_generated_cmake_banner, make_generated_header, to_constant_name,
                                         to_constant_name as make_constant_name, write_generated_file)


# ------------------------------------------------------------------------------
# 콘텐츠 배치 표 · 도메인 역할 표(`common/content_layout.py` 가 읽는 `_contentFolder` · `_typeFolders` · `_domains` · `_domainRoles`)로 C++ 헤더(sw/config/ContentRoots.gen.h)를 생성합니다.
# C++ `AssetPaths`(`ContentRootType` · `AssetDomainRole`)가 이 헤더를 읽는다.
# ------------------------------------------------------------------------------
CONTENT_ROOTS_TAG = "ContentRoots"


def make_content_roots_header(layout: ContentLayout, domain_roles: dict[str, str]) -> str:
    type_rows = " \\\n".join(f'    X( {category.category.capitalize()}, "{category.folder}", "{category.domain}" )' for category in layout.categories)
    domain_rows = " \\\n".join(f'    X( "{domain.name}", "{domain.folder}" )' for domain in layout.domains)
    role_rows = " \\\n".join(f'    X( {role}, "{name}" )' for role, name in domain_roles.items())
    return make_generated_header(__file__, f"{CONTENT_FOLDERS_FILE} 의 _contentFolder · _typeFolders · _domains · _domainRoles", f"""
/** @brief 프로젝트 루트 아래 콘텐츠 뿌리 폴더 이름입니다(Core 의 `constant::path::kContentFolder` 와 같아야 한다). */
#define SW_CONTENT_FOLDER "{layout.root_folder}"
/**
 * @brief 도메인 폴더 아래 종류 폴더입니다. X( Type, Folder, Domain ) — Type = `ContentRootType` 열거자(줄 순서가 열거 값), Folder = 도메인 폴더 아래 폴더 한 마디,
 *        Domain = 그 종류의 id 앞에 붙는 마디(사람이 적는 종류는 빈 글 — 맨 id).
 */
#define SW_CONTENT_TYPE_TABLE( X ) \\
{type_rows}

/** @brief 콘텐츠 도메인입니다. X( Name, Folder ) — Name = id 의 도메인 마디, Folder = 콘텐츠 뿌리 아래 폴더(게임 도메인은 고른 게임의 폴더). */
#define SW_CONTENT_DOMAIN_TABLE( X ) \\
{domain_rows}

/** @brief DLC id 의 첫 마디입니다(`{layout.dlc_folder}/<이름>/…`). */
#define SW_CONTENT_DLC_DOMAIN "{layout.dlc_folder}"

/** @brief DLC 폴더들의 부모입니다(콘텐츠 뿌리 기준). 그 아래 폴더 이름이 DLC 이름이다. */
#define SW_CONTENT_DLC_FOLDER "{layout.dlc_parent}"

/** @brief 역할로 묻는 id 도메인 이름입니다. X( Role, Name ) — Role = `AssetDomainRole` 열거자(줄 순서가 열거 값), Name = 도메인 이름(`/` 로 이은 마디). */
#define SW_ASSET_DOMAIN_ROLE_TABLE( X ) \\
{role_rows}
""")


def _generate_content_roots(header_path: Path) -> None:
    root = get_project_root()
    write_generated_file(header_path, make_content_roots_header(load_content_layout(root), load_domain_roles(root)), tag=CONTENT_ROOTS_TAG)


class ContentRootsGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_content_roots(header_dir / "ContentRoots.gen.h")


# ------------------------------------------------------------------------------
# Config/Build/CookContract.json(쿠킹 표의 단일 출처)을 읽어 C++ 헤더(sw/config/CookContract.gen.h)를 생성합니다.
#
# 생성물은 X-macro 들이다 — `SW_RHI_BACKEND_TABLE( X )` · `SW_RHI_BACKEND_ORDER_<플랫폼>( X )` · `SW_RHI_SCENARIO_BACKENDS_<플랫폼>( X )` · `SW_TARGET_EXCLUDED_GROUP_TABLE( X )`, 상수 `SW_RHI_PLATFORM_DEFAULT_BACKEND_<플랫폼>`. 쓰는 쪽(ArgumentList.xxx ·
# RHIBackendInfo.h 의 기술자 표)이 X 를 정의해 펼치므로, 줄이 늘면 그 자리들이 같이 늘어난다. 백엔드 열을 읽는 C++ 는
# `RHIBackendInfoTable::kArrInfo` 를 돈다. Python 쿠커
# (Pack 등)는 같은 파일을 `CookContractConfig` 으로 읽는다. 빌드 타깃은 따로 sw/config/BuildTarget.gen.h 에 열거형 `BuildTarget` 과 이름 함수로 낸다.
#
# Usage:
# ------------------------------------------------------------------------------
COOK_CONTRACT_TAG = "CookContract"


def _emit_macro(macro_name: str, list_row: list[str]) -> str:
    """`#define NAME( X ) \\` 와 줄마다 `X( ... )` 를 이어 붙인 X-macro 정의를 만듭니다."""
    lines = [f"#define {macro_name}( X ) \\"]
    for row_index, row in enumerate(list_row):
        continuation = " \\" if row_index + 1 < len(list_row) else ""
        lines.append(f"    X( {row} ){continuation}")
    return "\n".join(lines)


def _make_header_text(spec: CookContractConfig) -> str:
    """생성 헤더의 전체 글입니다."""
    list_backend_row = [
        ", ".join(
            [backend.name, f'"{backend.shader_folder}"', backend.command_line_argument, f'"{backend.command_line_name}"',
             f'"{backend.module_name}"']
        )
        for backend in spec.list_backend
    ]
    backend_order_text = "\n\n".join(_emit_macro(f"SW_RHI_BACKEND_ORDER_{platform}", list(list_name)) for platform, list_name in spec.map_backend_order_by_platform.items())
    backend_order_text += "\n\n" + "\n\n".join(_emit_macro(f"SW_RHI_SCENARIO_BACKENDS_{platform}", list(list_name)) for platform, list_name in spec.map_scenario_backends_by_platform.items())
    platform_default_text = "\n".join(f"#define SW_RHI_PLATFORM_DEFAULT_BACKEND_{platform} {name}" for platform, name in spec.map_default_backend_by_platform.items())
    list_exclusion_row = [f"{target}, {group}" for target, list_group in spec.map_excluded_type_by_target.items() for group in list_group]
    list_unit_limit_row = [f"{backend.name}, {backend.stage_texture_unit_limit}" for backend in spec.list_backend if backend.stage_texture_unit_limit is not None]
    unit_limit_define_text = "\n".join(f"#define SW_STAGE_TEXTURE_UNIT_LIMIT_{backend.name} {backend.stage_texture_unit_limit}"
                                    for backend in spec.list_backend if backend.stage_texture_unit_limit is not None)
    list_storage_limit_row = [f"{backend.name}, {backend.stage_storage_buffer_limit}" for backend in spec.list_backend if backend.stage_storage_buffer_limit is not None]
    storage_limit_define_text = "\n".join(f"#define SW_STAGE_STORAGE_BUFFER_LIMIT_{backend.name} {backend.stage_storage_buffer_limit}"
                                       for backend in spec.list_backend if backend.stage_storage_buffer_limit is not None)
    return make_generated_header(__file__, COOK_CONTRACT_CONFIG_RELATIVE, f"""//
// 쿠킹 표 둘의 C++ 쪽 표현이다. 엔진의 쿠커(PackCooker · ShaderCooker)가 이것을 읽는다.

/**
 * @brief RHI 백엔드 표입니다. 줄 순서 = RHIBackend 열거값입니다.
 * @details X( Backend, ShaderFolder, CommandLineArgument, CommandLineName, Module )
 *          Backend = RHIBackend 열거자(셰이더 컴파일 대상도 이 값이다), ShaderFolder = 셰이더 바이너리 폴더 이름,
 *          CommandLineArgument = CommandLineArgument 열거자, CommandLineName = 명령줄 플래그 · 쿠커가 받는 백엔드마다 하나뿐인 이름(소문자 문자열),
 *          Module = 장치 모듈 이름(문자열). 뒤에 열이 늘 수 있으니 쓰는 쪽은 쓰는 열 뒤를 `...` 로 받는다.
 */
{_emit_macro("SW_RHI_BACKEND_TABLE", list_backend_row)}

/** @brief 명령줄 · 설정이 백엔드를 고르지 않았을 때 쓰는 RHIBackend 열거자입니다. */
#define SW_RHI_BACKEND_DEFAULT {spec.default_backend.name}

// 플랫폼마다 이 빌드가 만들 수 있는 백엔드와 건너갈 순서입니다. X( Backend ) 입니다.
{backend_order_text}

// 플랫폼마다의 기본 백엔드(`default` 칸) — RHIBackend 열거자입니다.
{platform_default_text}

/**
 * @brief 셰이더 단계 하나가 쓸 수 있는 텍스처 단위 수입니다(`stage_texture_unit_limit`). X( Backend, Limit ) — 한도가 null 인 백엔드(텍스처가 고정 칸이 아니다)는 줄이 없습니다.
 * @details 쿠킹의 계약 검사(`ShaderBindingValidator`)가 넘는 바이너리를 오류로 세고, GL 장치 초기화가 이보다 작은 드라이버를 거절합니다.
 */
{_emit_macro("SW_STAGE_TEXTURE_UNIT_LIMIT_TABLE", list_unit_limit_row)}

// 같은 값의 대상별 상수입니다(`SW_STAGE_TEXTURE_UNIT_LIMIT_<Backend>`) — 장치 검사(shaderslot::gl::kFragmentTextureUnitBudget)가 constexpr 로 읽습니다.
{unit_limit_define_text}

/**
 * @brief 셰이더 단계 하나가 선언해도 되는 저장 버퍼 수입니다(`stage_storage_buffer_limit`). X( Backend, Limit ) — 한도가 null 인 백엔드는 줄이 없습니다.
 * @details 컴파일러가 그 형식에 `SW_STAGE_STORAGE_BUFFER_LIMIT` 로 넣고(셰이더가 이 값으로 칸을 뺀다), WebGPU 장치가 어댑터 한도와 대조합니다.
 */
{_emit_macro("SW_STAGE_STORAGE_BUFFER_LIMIT_TABLE", list_storage_limit_row)}

// 같은 값의 대상별 상수입니다(`SW_STAGE_STORAGE_BUFFER_LIMIT_<Backend>`) — 장치 검사(shaderslot::wgpu::kStageStorageBufferBudget)가 constexpr 로 읽습니다.
{storage_limit_define_text}

/**
 * @brief 빌드 타깃이 패키지에서 빼고 런타임이 읽지 않는 에셋 묶음입니다(`target_excluded_asset_types`).
 * @details X( Target, Group ) — Target = 빌드 타깃 이름(`Server`), Group = 엔진 에셋 종류의 제외 묶음 이름(`AssetTypeDesc::_excludeGroup`).
 *          어느 파일이 그 묶음인지는 종류 표(`AssetTypeRegistry::findExcludeGroup`)가 접미사로 정한다.
 */
{_emit_macro("SW_TARGET_EXCLUDED_GROUP_TABLE", list_exclusion_row)}
""")


def _make_build_target_header() -> str:
    """빌드 타깃(`LIST_BUILD_TARGET`)의 열거형과 이름 함수를 담은 헤더 글. 위 표의 헤더는 열거 본문 안에서도 include 되어(`ArgumentList.xxx`) 선언을 담지 못한다."""
    enumerators = "\n".join(f"        {target}," for target in LIST_BUILD_TARGET)
    cases = "\n".join(f'                case BuildTarget::{target}:\n                    return "{target}";' for target in LIST_BUILD_TARGET)
    return make_generated_header(__file__, "Scripts/common/key_tables.py 의 LIST_BUILD_TARGET", f"""#include "Core/Base/TypeAliases.h"

namespace sw
{{
    /**
     * @brief 빌드 타깃(실행 파일 · 팩 한 벌의 종류, CMake `SW_TARGET_TYPE`)입니다. Game 은 클라이언트 · 서버 코드를 함께 담고 에셋 묶음을 빼지 않는다. 타깃이 빼는 묶음은 쿠킹 표 `target_excluded_asset_types` 에 있다.
     * @details 모듈 매니페스트의 대상 비트(`ModuleTarget`)는 모듈이 어느 실행 파일에 드는지의 비트 집합이고, 이 열거형은 실행 파일 하나의 종류다(언리얼 `EBuildTargetType` 자리).
     *          이 빌드의 타깃 이름(`build::kTargetName`)은 CMake 경계라 `BuildConfig.h` 에 글로 남는다.
     */
    enum class BuildTarget : uint8
    {{
{enumerators}
        Count,
    }};

    /** @brief 빌드 타깃의 정적 사실 표입니다. */
    struct BuildTargetInfo
    {{
        /** @brief @p target 의 이름입니다. 쿠킹 키 · 스테이징 폴더 이름에 들어가 철자를 바꾸면 모든 팩을 다시 굽는다. 범위 밖 값이면 `"Unknown"` 입니다. */
        [[nodiscard]] static constexpr const utf8* getName( BuildTarget target )
        {{
            switch ( target )
            {{
{cases}
                case BuildTarget::Count:
                {{
                    break;
                }}
            }}
            return "Unknown";
        }}
    }};
}} // namespace sw
""")


def _make_cmake_text(spec: CookContractConfig) -> str:
    """CMake 가 include 하는 백엔드 표 — `SW_RHI_BACKEND_NAMES` 와 이름마다 `SW_RHI_BACKEND_<이름>_<칸>`(cmake/Modules/Build/RhiBackends.cmake 가 쓴다)."""
    list_line = [make_generated_cmake_banner(__file__, COOK_CONTRACT_CONFIG_RELATIVE),
                f"set(SW_RHI_BACKEND_NAMES {' '.join(backend.name for backend in spec.list_backend)})"]
    for backend in spec.list_backend:
        prefix = f"SW_RHI_BACKEND_{backend.name}"
        list_line += [f"set({prefix}_MODULE {backend.module_name})",
                     f"set({prefix}_SOURCE_FOLDER {backend.source_folder})",
                     f"set({prefix}_GRAPHICS_LIBS {backend.graphics_libs})",
                     f"set({prefix}_SHIPPING_DEFINE {backend.shipping_define})",
                     f"set({prefix}_COMMAND_LINE_NAME {backend.command_line_name})"]
    # 검증 체인(`-scenario-backends=all`)이 플랫폼마다 띄우는 백엔드 — 체인의 ctest 슬롯 수는 이 길이다(표 전체로 세면 WebGPU 몫 슬롯을 비워 둔다).
    for platform, list_name in spec.map_scenario_backends_by_platform.items():
        list_line.append(f"set(SW_RHI_SCENARIO_BACKENDS_{platform} {' '.join(list_name)})")
    return "\n".join(list_line) + "\n"


def generate_cook_contract(header_path: Path, cmake_path: Path) -> None:
    try:
        spec = CookContractConfig.load(get_project_root())
    except (FileNotFoundError, KeyError, ValueError) as exception:
        raise GeneratorError(COOK_CONTRACT_CONFIG_RELATIVE, str(exception)) from exception
    write_generated_file(header_path, _make_header_text(spec), tag=COOK_CONTRACT_TAG)
    write_generated_file(cmake_path, _make_cmake_text(spec), tag=COOK_CONTRACT_TAG)


class CookContractGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        generate_cook_contract(header_dir / "CookContract.gen.h", table_dir / "CookContract.cmake")
        write_generated_file(header_dir / "BuildTarget.gen.h", _make_build_target_header(), tag=COOK_CONTRACT_TAG)


# ------------------------------------------------------------------------------
# Config/Build/DevFolders.json(개발 전용 소스 자리의 단일 출처)을 읽어 C++ 헤더(sw/config/DevSourceFolders.gen.h)를 생성합니다.
# 개발 등록 매크로 · 테스트 전역 변수의 경로 검사(`Core/Base/SourcePathUtil.h`)가 이 표의 자리와 뿌리 · 폴더 이름(`_folderNames`)을 읽는다. CMake
# (`SourceFolderTable.cmake`)와 파이썬(`common.project_paths`)은 같은 JSON 을 읽는다 — 자리 · 이름을 두 곳에 적지 않는다.
# ------------------------------------------------------------------------------
DEV_SOURCE_FOLDERS_TAG = "DevSourceFolders"
SECTIONS = ("_devFolderAllowed", "_devModuleRoots", "_editorFolderAllowed")


def load_tables(root: Path) -> dict[str, list[str]]:
    """표마다 `Source/` 를 뗀 접두어 목록(정렬)입니다. 없는 폴더 · `Source/` 밖 · `/` 로 끝나지 않는 줄은 오류로 멈춘다."""
    data = require_table(root / DEV_FOLDERS_FILE)
    tables: dict[str, list[str]] = {}
    for section in SECTIONS:
        rows = data.get(section)
        if not isinstance(rows, dict) or not rows:
            raise GeneratorError(DEV_FOLDERS_FILE, f"{section} 는 비지 않은 객체여야 한다")
        prefixes = []
        for prefix in rows:
            if not prefix.startswith(SOURCE_ROOT) or not prefix.endswith("/") or "\\" in prefix or '"' in prefix:
                raise GeneratorError(DEV_FOLDERS_FILE, f"{section} 의 '{prefix}' 는 '/' 로 끝나는 Source/ 폴더여야 한다")
            if not (root / prefix).is_dir():
                raise GeneratorError(DEV_FOLDERS_FILE, f"{section} 의 '{prefix}' 폴더가 없다 — 옮겼으면 줄을 지운다")
            prefixes.append(prefix[len(SOURCE_ROOT):])
        tables[section] = sorted(prefixes)
    return tables


def require_test_folders(root: Path) -> None:
    """테스트 뿌리 바로 아래 폴더가 표의 `_folderNames` 와 같아야 한다. C++ 판정은 저장소 뿌리를 몰라 `Test/<아래 폴더>/` 로 뿌리를 찾으므로
    (`SourcePathUtil::findSourceRoot`), 표에 없는 폴더를 두면 CMake · 파이썬(`Test/` 아래 전부)과 어긋난다."""
    found = sorted(path.name for path in (root / TEST_FOLDER).iterdir() if path.is_dir() and not path.name.startswith("."))
    if found != sorted(TEST_SUBFOLDERS):
        raise GeneratorError(DEV_FOLDERS_FILE, f"_folderNames 의 테스트 폴더 {sorted(TEST_SUBFOLDERS)} 가 `{TEST_FOLDER}/` 의 폴더 {found} 와 다르다")


def is_dev_type_path(path: str, tables: dict[str, list[str]]) -> bool:
    """저장소 기준 @p path 가 Dev · Editor 종류(배포가 짓지 않는 자리)인가. @p tables 는 `load_tables` 의 표다.
    린트 `dev-macros` 와 배포 확인(`shipping_check.py`)이 이 판정 하나를 쓴다."""
    if not path.startswith(SOURCE_ROOT):
        return False
    relative = path[len(SOURCE_ROOT):]
    if relative.startswith(tuple(tables["_devModuleRoots"])):
        return True

    def has_folder_below(section: str, folder: str) -> bool:
        # 값이 `<폴더>/` 로 끝나면 그 폴더 하나, 아니면 그 아래 어느 `<폴더>/` 든이다(SourceFolderTable.cmake 의 표 읽기와 같은 뜻).
        return any(relative.startswith(prefix) and (prefix.endswith(f"/{folder}/") or f"/{folder}/" in "/" + relative[len(prefix):])
                   for prefix in tables[section])

    return has_folder_below("_devFolderAllowed", DEV_FOLDER) or has_folder_below("_editorFolderAllowed", EDITOR_FOLDER)


def make_dev_source_folders_header(tables: dict[str, list[str]]) -> str:
    def array(name: str, section: str) -> str:
        items = ", ".join(f'"{prefix}"' for prefix in tables[section])
        return f"    inline constexpr const char* {name}[] = {{ {items} }};"

    names = {"kSourceFolderName": SOURCE_FOLDER, "kTestFolderName": TEST_FOLDER, "kUnitTestFolderName": UNIT_TEST_FOLDER,
             "kDevFolderName": DEV_FOLDER, "kEditorFolderName": EDITOR_FOLDER}
    name_lines = "\n".join(f'    inline constexpr const char* {name} = "{value}";' for name, value in names.items())
    test_folders = ", ".join(f'"{folder}"' for folder in TEST_SUBFOLDERS)
    return make_generated_header(__file__, f"{DEV_FOLDERS_FILE} (접두어는 `Source/` 기준, 구분자는 `/`)", f"""
namespace sw
{{
    /** @brief 소스 · 테스트 뿌리와 `Dev/` · `Editor/` 폴더 이름입니다(`_folderNames`). */
{name_lines}
    /** @brief 테스트 뿌리 바로 아래 폴더 전부입니다(`_folderNames`). */
    inline constexpr const char* kArrTestFolderName[] = {{ {test_folders} }};
    /** @brief `Dev/` 단위 폴더를 둘 수 있는 자리입니다. `Dev/` 로 끝나면 그 폴더 하나, 아니면 그 아래 어느 `Dev/` 든이다(`_devFolderAllowed`). */
{array("kArrDevFolderPrefix", "_devFolderAllowed")}
    /** @brief 통째로 개발 전용인 모듈 폴더입니다(`_devModuleRoots`). */
{array("kArrDevModuleRoot", "_devModuleRoots")}
    /** @brief 그 아래 `Editor/` 폴더가 에디터 확장 모듈인 자리입니다(`_editorFolderAllowed`). */
{array("kArrEditorFolderPrefix", "_editorFolderAllowed")}
}} // namespace sw
""")


def _generate_dev_source_folders(header_path: Path) -> None:
    require_test_folders(get_project_root())
    write_generated_file(header_path, make_dev_source_folders_header(load_tables(get_project_root())), tag=DEV_SOURCE_FOLDERS_TAG)


class DevSourceFoldersGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_dev_source_folders(header_dir / "DevSourceFolders.gen.h")


# ------------------------------------------------------------------------------
# Config/Build/ProcessExitCodes.json(프로세스 종료 코드 표의 단일 출처)을 읽어 C++ 헤더(sw/config/ProcessExitCodes.gen.h)와
# CMake 표(ProcessExitCodes.cmake — `SW_EXIT_CODE_<name>`)를 생성합니다. 숫자는 JSON 에만 있다.
#
# Usage:
# ------------------------------------------------------------------------------
EXIT_CODES_TAG = "ProcessExitCodes"
CONFIG_RELATIVE = "Config/Build/ProcessExitCodes.json"


#: 쓸 수 있는 코드 — POSIX 종료 상태(8 비트)에서 셸(126 · 127)과 시그널(128 이상)의 몫을 뺀 것이다.
CODE_RANGE = range(0, 126)


def _validate_code(code: int) -> int:
    if code not in CODE_RANGE:
        raise GeneratorError(CONFIG_RELATIVE, f"code {code} 가 {CODE_RANGE.start}..{CODE_RANGE.stop - 1} 밖이다(그 위는 셸 · 시그널 코드다)")
    return code


def load_rows(path: Path) -> list[tuple[str, int, str]]:
    """(name, code, label) 줄 목록입니다. 겹침 · 범위 밖 · 예약된 코드 · 0 이 Passed 가 아닌 표는 오류로 멈춘다. 줄 읽기는 스크립트가 쓰는 `read_exit_codes` 하나다."""
    try:
        list_row = [(name, _validate_code(code), label) for name, code, label in read_exit_codes(path=path)]
        reserved = {_validate_code(row["code"]): str(row["reason"]) for row in require_config(path)["reserved_codes"]}
    except (ConfigError, OSError, KeyError, TypeError, ValueError) as exception:
        raise GeneratorError(CONFIG_RELATIVE, f"칸이 없거나 꼴이 틀렸다({exception!r})") from exception
    for column, category in ((0, "name"), (1, "code"), (2, "label")):
        list_value = [row[column] for row in list_row]
        if len(set(list_value)) != len(list_value):
            raise GeneratorError(CONFIG_RELATIVE, f"exit_codes 에 {category} 가 겹친다")
    if any(not name.isidentifier() for name, _, _ in list_row):
        raise GeneratorError(CONFIG_RELATIVE, "name 은 모두 C++ 식별자여야 한다")
    for name, code, _ in list_row:
        if code in reserved:
            raise GeneratorError(CONFIG_RELATIVE, f"{name} 이 예약 코드 {code}({reserved[code]})를 쓴다")
        if (code == 0) != (name == "Passed"):
            raise GeneratorError(CONFIG_RELATIVE, f"code 0 은 Passed 만 쓴다({name} = {code})")
    if not any(code == 0 for _, code, _ in list_row):
        raise GeneratorError(CONFIG_RELATIVE, "Passed = 0 이 없다")
    return list_row


def make_exit_codes_header(list_row: list[tuple[str, int, str]]) -> str:
    list_enumerator = "\n".join(f"        {name} = {code}," for name, code, _ in list_row)
    list_case = "\n".join(f'            case {code}:\n                return "{label}";' for _, code, label in list_row)
    return make_generated_header(__file__, CONFIG_RELATIVE, f"""
namespace sw
{{
    /** @brief App 이 밖으로 내는 프로세스 종료 코드입니다. 값은 {CONFIG_RELATIVE} 에만 쓴다. */
    enum class ProcessExitCode : int
    {{
{list_enumerator}
    }};

    /** @brief 종료 코드의 이름(요약 줄 · 보고)입니다. 표에 없는 코드면 nullptr 입니다. */
    constexpr const char* findProcessExitCodeLabel( int exitCode )
    {{
        switch ( exitCode )
        {{
{list_case}
            default:
                return nullptr;
        }}
    }}
}} // namespace sw
""")


def make_exit_codes_cmake_text(list_row: list[tuple[str, int, str]]) -> str:
    list_line = [make_generated_cmake_banner(__file__, CONFIG_RELATIVE)]
    list_line += [f"set(SW_EXIT_CODE_{name} {code})" for name, code, _ in list_row]
    return "\n".join(list_line) + "\n"


def _generate_process_exit_codes(header_path: Path, cmake_path: Path) -> None:
    list_row = load_rows(get_project_root() / CONFIG_RELATIVE)
    write_generated_file(header_path, make_exit_codes_header(list_row), tag=EXIT_CODES_TAG)
    write_generated_file(cmake_path, make_exit_codes_cmake_text(list_row), tag=EXIT_CODES_TAG)


class ProcessExitCodesGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_process_exit_codes(header_dir / "ProcessExitCodes.gen.h", table_dir / "ProcessExitCodes.cmake")


# ------------------------------------------------------------------------------
# Config/Dev/AutomationReportKeys.json(자동화 시나리오 보고 JSON 키의 정본)을 C++ 상수 헤더(sw/config/AutomationReportKeys.gen.h)로 옮긴다.
# 보고를 쓰는 C++(AutomationReportParams · 행 감시 보고)과 읽는 C++(AutomationPerBackend)이 이 상수를 쓰고, 파이썬(`common/key_tables.py`)도
# 같은 파일을 읽는다. 키 이름을 두 언어에 따로 적지 않는다.
# ------------------------------------------------------------------------------
REPORT_KEYS_TAG = "AutomationReportKeys"


def make_report_keys_header(list_key: list[str]) -> str:
    body = "\n".join(f'    inline constexpr const char* {to_constant_name(key)} = "{key}";' for key in list_key)
    return make_generated_header(__file__, REPORT_KEYS_PATH.as_posix(), f"""
namespace sw::AutomationReportKey
{{
{body}
}} // namespace sw::AutomationReportKey
""")


def _generate_automation_report_keys(header_path: Path) -> None:
    write_generated_file(header_path, make_report_keys_header(read_report_keys()), tag=REPORT_KEYS_TAG)


class AutomationReportKeysGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_automation_report_keys(header_dir / "AutomationReportKeys.gen.h")


# ------------------------------------------------------------------------------
# Config/Dev/ScriptReadKeys.json(C++ 와 파이썬이 JSON · XML 로 주고받는 칸 이름의 정본)을 C++ 헤더로 옮긴다.
# - sw/config/ScriptReadKeys.gen.h: `_keys` 묶음마다 상수(C++ 가 손으로 쓰는 키).
# - sw/config/ScriptReadMembers/<C++ 헤더 줄기>.gen.h: `_members` 멤버마다 명시적 인스턴스화(C++ 에서 이름을 바꾸면 컴파일이 멈춘다)와 이름 배열(직렬화 결과 테스트용).
#   표의 `source` 가 include 한다. 헤더마다 나누는 까닭은 층이다 — Engine 의 .cpp 하나가 GameFramework · 키트 · Dev 헤더를 볼 수 없다.
#   멤버는 대부분 비공개라 `decltype( &형식::멤버 )` 를 바로 쓰지 못한다. 접근 검사를 하지 않는 명시적 인스턴스화의 인자([temp.explicit])로 이름을 적는다.
# 파이썬(`common/key_tables.py`)도 같은 표를 읽는다.
# ------------------------------------------------------------------------------
SCRIPT_READ_KEYS_TAG = "ScriptReadKeys"
MEMBER_HEADER_FOLDER = "ScriptReadMembers"
MEMBER_PREFIX = "_"   # 데이터 칸 이름의 앞 글자. 상수 이름에는 넣지 않는다(`_derivedData` → `kDerivedData`)


def make_keys_header_text(map_key: dict[str, list[str]]) -> str:
    list_block = []
    for group, names in map_key.items():
        body = "\n".join(f'    inline constexpr const char* {to_constant_name(name.lstrip(MEMBER_PREFIX))} = "{name}";' for name in names)
        list_block.append(f"namespace sw::{group}\n{{\n{body}\n}} // namespace sw::{group}\n")
    return make_generated_header(__file__, SCRIPT_KEYS_PATH.as_posix(), "\n" + "\n".join(list_block))


def get_member_header_name(header: str) -> str:
    """C++ 헤더 @p header 의 멤버 이름을 검사하는 생성 헤더의 파일 이름입니다."""
    return f"{PurePosixPath(header).stem}.gen.h"


def make_members_header_text(header: str, row: MemberHeader) -> str:
    check_name = f"{PurePosixPath(header).stem}Check"
    check = "\n".join(f"template struct sw::ScriptReadMember::{check_name}<&sw::{type_name}::{name}>;" for type_name, names in row.types.items() for name in names)
    array = "\n".join(f"    inline constexpr const char* {to_constant_name(type_name)}[] = {{ " + ", ".join(f'"{name}"' for name in names) + " };"
                      for type_name, names in row.types.items())
    return make_generated_header(__file__, SCRIPT_KEYS_PATH.as_posix(), f"""
#include <type_traits>

#include "{header}"

namespace sw::ScriptReadMember
{{
    template <auto kMember>
    struct {check_name}
    {{
        static_assert( std::is_member_object_pointer_v<decltype( kMember )>, "{SCRIPT_KEYS_PATH.as_posix()} 의 이름은 데이터 멤버여야 한다" );
    }};

{array}
}} // namespace sw::ScriptReadMember

// 여기서 컴파일이 멈추면 C++ 멤버 이름을 바꾼 것이다. {SCRIPT_KEYS_PATH.as_posix()} 와 그 이름을 쓰는 스크립트 · 데이터를 함께 고친다.
{check}
""")


class ScriptReadKeysGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        map_key, map_header = read_script_read_keys()
        write_generated_file(header_dir / "ScriptReadKeys.gen.h", make_keys_header_text(map_key), tag=SCRIPT_READ_KEYS_TAG)
        for header, row in map_header.items():
            write_generated_file(header_dir / MEMBER_HEADER_FOLDER / get_member_header_name(header), make_members_header_text(header, row), tag=SCRIPT_READ_KEYS_TAG)


# ------------------------------------------------------------------------------
# 커밋된 엔진 설정과 게임(`GAME_NAME`)의 프리셋(Config/Game/<게임>.json)을 읽어 Shipping 빌드용 C++ 헤더 둘로 생성합니다.
# 엔진 설정은 ShippingHostDefaults.h, 게임 프리셋(팩 루트 하나)은 ShippingGameDefaults.h. 엔진 설정 헤더는 플랫폼 덮어쓰기
# (Config/Platform/<플랫폼>/EngineConfig.json)도 함께 굽고, 빌드 플랫폼(SW_PLATFORM_NAME)의 것을 컴파일 때 고른다(생성물 하나를 플랫폼마다 다시 굽지 않는다).
# 렌더 품질 단계 표(Config/Engine/RenderQuality.json)는 통째로 굽는다 — 단계는 실행할 때 고른다(`gv_renderQuality`, `RenderQualityOverride`).
# 합치기는 런타임 한 곳(`PlatformConfigOverride::apply`)이 한다 — 게임 헤더는 Shipping 만 include 하므로 Dev 에서 활성 게임을 바꿔도
# 엔진 TU 가 다시 컴파일되지 않습니다(Dev 는 실행할 때 게임을 고른다, `GameSelection`).
# ------------------------------------------------------------------------------
SHIPPING_HOST_DEFAULTS_TAG = "ShippingHostDefaults"


def _escape_raw_string(text: str) -> str:
    """JSON 문자열을 C++ raw string literal로 이스케이프합니다."""
    delimiter = "swcfg"
    while f"){delimiter}\"" in text:
        delimiter += "x"
    return f'R"{delimiter}({text}){delimiter}"'


def collect_platform_overrides(project_root: Path) -> dict[str, str]:
    """플랫폼 이름 → 그 플랫폼의 엔진 설정 덮어쓰기 JSON 글. 폴더 이름이 플랫폼이 아니거나 글이 JSON 객체가 아니면 오류입니다."""
    override_root = project_root / DIR_RUNTIME_PLATFORM_CONFIG
    if not override_root.is_dir():
        return {}
    file_name = Path(FILE_RUNTIME_ENGINE_CONFIG).name
    overrides: dict[str, str] = {}
    for folder in sorted(override_root.iterdir()):
        if not folder.is_dir():
            raise GeneratorError(folder, f"플랫폼 폴더가 아니다 — {DIR_RUNTIME_PLATFORM_CONFIG}/ 에는 <플랫폼>/{file_name} 만 둔다")
        if folder.name not in list_platform_names(get_project_root()):   # 철자 틀린 폴더가 조용히 무시되지 않게
            raise GeneratorError(folder, f"플랫폼 이름({sorted(list_platform_names(get_project_root()))} 중 하나)이 아니다 — 어느 빌드도 읽지 않는다")
        override_path = folder / file_name
        if not override_path.is_file():
            raise GeneratorError(folder, f"{file_name} 가 없다 — 빈 플랫폼 폴더를 지운다")
        require_config(override_path)   # 글을 그대로 싣는다 — 읽기는 꼴 확인이다
        overrides[folder.name] = override_path.read_text(encoding="utf-8").strip()
    return overrides


def load_render_quality(project_root: Path) -> str:
    """렌더 품질 단계 표 글. 없거나, 단계 이름 → 객체의 JSON 객체가 아니면 오류입니다(필수 — 기동이 고른 단계를 이 표에서 찾는다)."""
    path = project_root / FILE_RUNTIME_RENDER_QUALITY
    data = require_config(path)
    if not data or not all(isinstance(tier, dict) for tier in data.values()):
        raise GeneratorError(path, f"단계 이름 → `{ScriptMember.EngineConfig._render}` 덮어쓰기 객체의 JSON 객체여야 한다")
    return path.read_text(encoding="utf-8").strip()


def platform_override_lines(overrides: dict[str, str]) -> str:
    """빌드 플랫폼의 덮어쓰기 글(없으면 nullptr)을 컴파일 때 고르는 C++ 줄."""
    choice = "nullptr"
    for platform in sorted(overrides, reverse=True):
        choice = f"detail::isSamePlatformName( SW_PLATFORM_NAME, \"{platform}\" ) ? {_escape_raw_string(overrides[platform])}\n\t\t: {choice}"
    return f"""	namespace detail
	{{
		constexpr bool isSamePlatformName( const char* pLeft, const char* pRight )
		{{
			while ( *pLeft != '\\0' && *pLeft == *pRight )
			{{
				++pLeft;
				++pRight;
			}}
			return *pLeft == *pRight;
		}}
	}} // namespace detail

	/** 빌드 플랫폼의 엔진 설정 덮어쓰기(Config/Platform/<플랫폼>/EngineConfig.json)입니다. 없으면 nullptr 입니다. */
	inline constexpr const char* kEngineConfigPlatformOverrideJSON = {choice};
"""


def _generate_shipping_host_defaults(output_path: Path, game_output_path: Path, game_preset_path: str) -> None:
    """
    엔진 설정과 게임 프리셋을 읽어 C++ 헤더 둘(ShippingHostDefaults.h · ShippingGameDefaults.h)을 생성합니다.
    """
    project_root = get_project_root()
    engine_path = project_root / FILE_RUNTIME_ENGINE_CONFIG
    game_path = project_root / game_preset_path

    if not engine_path.is_file():
        raise GeneratorError(engine_path, "엔진 설정 파일이 없다")
    if not game_path.is_file():
        raise GeneratorError(game_path, "게임 프리셋이 없다")

    require_config(engine_path)   # 글을 그대로 싣는다 — 읽기는 꼴 확인이다
    engine_json = engine_path.read_text(encoding="utf-8").strip()
    # 프리셋의 꼴은 C++ `GameConfig` 의 엄격 읽기 하나가 정한다(`TestConfigFileSchema` 가 `Config/Game/` 을 `loadStrict`). 여기서는 굽는 칸 둘만 읽는다(`_cookRules` 는 쿠킹만 읽는다).
    game_config = require_config(game_path)
    baked_config = {key: require_value(game_config, key, str, game_path) for key in (ScriptMember.GameConfig._packRoot, ScriptMember.GameConfig._gameName)}

    platform_lines = platform_override_lines(collect_platform_overrides(project_root))
    render_quality_json = load_render_quality(project_root)
    content = f"""#pragma once
// AUTO-GENERATED by config_headers.py — do not edit.
// SSOT: committed {FILE_RUNTIME_ENGINE_CONFIG} · {DIR_RUNTIME_PLATFORM_CONFIG}/<platform>/ · {FILE_RUNTIME_RENDER_QUALITY}

namespace sw::shipping_host
{{
	inline constexpr const char* kEngineConfigJSON = {_escape_raw_string(engine_json)};

	/** 렌더 품질 단계 표({FILE_RUNTIME_RENDER_QUALITY})입니다. 단계는 실행할 때 고른다. */
	inline constexpr const char* kRenderQualityJSON = {_escape_raw_string(render_quality_json)};

{platform_lines}}}
"""
    game_content = f"""#pragma once
// AUTO-GENERATED by config_headers.py — do not edit.
// SSOT: committed {game_preset_path}

namespace sw::shipping_host
{{
	inline constexpr const char* kGameConfigJSON = {_escape_raw_string(json.dumps(baked_config))};
}}
"""

    write_generated_file(output_path, content, tag=SHIPPING_HOST_DEFAULTS_TAG, report_unchanged=False)
    write_generated_file(game_output_path, game_content, tag=SHIPPING_HOST_DEFAULTS_TAG, report_unchanged=False)


class ShippingHostDefaultsGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        game_preset = f"{DIR_RUNTIME_GAME_PRESET}/{GAME_NAME}.json"
        if (get_project_root() / game_preset).is_file():   # 없으면 CMake 가 그 자리에서 멈춘다
            _generate_shipping_host_defaults(header_dir / "ShippingHostDefaults.h", header_dir / "ShippingGameDefaults.h", game_preset)


# ------------------------------------------------------------------------------
# Config/Dev/TimeLimits.json 의 `_scenario` · `_devTools` 를 C++ 상수 헤더(sw/config/TimeLimits.gen.h)로 옮긴다. 실행기 시한(`AutomationTimeLimits`)과 개발 도구 시한이
# 이 값을 쓰고, 파이썬(`common/key_tables.py`)도 같은 파일을 읽는다 — 시한을 두 곳에 적지 않는다. 상수로 굳히는 까닭은 대소 관계를 static_assert 로 지키기 위해서다.
# 스크립트 시한이 C++ 시한보다 길어야 하는 관계(`_scripts` → 체인 프로세스 시한)는 여기서 본다.
# ------------------------------------------------------------------------------
TIME_LIMITS_TAG = "TimeLimits"
KEY_SHAPE = re.compile(r"_([a-z][A-Za-z0-9]*)")
HEADER_SECTIONS = ("_scenario", "_devTools")


def to_time_limit_constant_name(key: str) -> str:
    match = KEY_SHAPE.fullmatch(key)
    if match is None:
        raise GeneratorError(TIME_LIMITS_PATH, f"칸 이름 '{key}' 는 `_` 접두 camelCase 여야 한다")
    return make_constant_name(match.group(1))


def require_script_limits(sections: dict, project_root: Path) -> None:
    """ctest 시한이 그 안에서 도는 App 의 체인 프로세스 시한보다 길어야 한다 — 짧으면 ctest 가 먼저 죽여 App 의 보고가 남지 않는다."""
    single_kill = get_chain_kill_seconds(1, project_root)
    scripts = sections["_scripts"]
    if scripts.get("_singleScenarioCtestSeconds", 0) <= single_kill:
        raise GeneratorError(TIME_LIMITS_PATH, f"_scripts._singleScenarioCtestSeconds 는 단일 시나리오 프로세스 시한({single_kill:g} 초)보다 길어야 한다")
    if scripts.get("_sequenceCtestSeconds", 0) <= 2 * single_kill:
        raise GeneratorError(TIME_LIMITS_PATH, f"_scripts._sequenceCtestSeconds 는 두 단계 묶음 시한({2 * single_kill:g} 초)보다 길어야 한다")


def make_time_limits_header(sections: dict) -> str:
    list_line: list[str] = []
    for section in HEADER_SECTIONS:
        list_line.append(f"    // {section}")
        for key, value in sections[section].items():
            if isinstance(value, int):
                list_line.append(f"    inline constexpr uint32 {to_time_limit_constant_name(key)} = {value}u;")
            else:
                list_line.append(f"    inline constexpr float64 {to_time_limit_constant_name(key)} = {value!r};")
    body = "\n".join(list_line)
    return make_generated_header(__file__, f"{TIME_LIMITS_PATH.as_posix()} (`_scenario` · `_devTools`)", f"""#include "Core/Base/TypeAliases.h"

namespace sw::TimeLimitConfig
{{
{body}
}} // namespace sw::TimeLimitConfig
""")


def _generate_time_limits(header_path: Path) -> None:
    project_root = get_project_root()
    sections = read_time_limit_sections(project_root)
    require_script_limits(sections, project_root)
    write_generated_file(header_path, make_time_limits_header(sections), tag=TIME_LIMITS_TAG)


class TimeLimitsGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_time_limits(header_dir / "TimeLimits.gen.h")


# ------------------------------------------------------------------------------
# 에디터 데이터에 적힌 이름을 C++ 이름 목록(`EditorCheckedName` 의 `TList::kArrName`)으로 옮긴다. 이름을 데이터와 C++ 에 따로 적지 않는다.
# - sw/config/EditorIconNames.gen.h: 아이콘 글리프 표(`editor/fonts/sw_editor_icons.glyphs.xml`)의 `_name` → `EditorIconNameList`.
# - sw/config/EditorThemeKeys.gen.h: 바탕 테마 벌(`editor/theme/*.tokens.json` 가운데 `_base` 가 없는 파일)의 `_color` · `_metric` 키 →
#   `EditorThemeColorKeyList` · `EditorThemeMetricKeyList`. 다른 벌은 바탕을 물려받아 같은 키를 가진다(C++ `EditorThemeTokens::loadTheme` 이 벌마다 대조한다).
# Godot 가 아이콘 SVG 폴더에서 빌드 때 `editor_icons.gen.h` 를 만드는 것과 같은 자리다.
# ------------------------------------------------------------------------------
EDITOR_CHECKED_NAMES_TAG = "EditorCheckedNames"
ICON_TABLE_ID = "editor/fonts/sw_editor_icons.glyphs.xml"   # C++ 는 `EditorDefaultAssets::_iconGlyphTable` 로 읽는다
THEME_FOLDER_ID = "editor/theme"                            # C++ `EditorThemeTokens::kFolderName`
THEME_SUFFIX = ".tokens.json"                               # C++ `EditorThemeTokens::kExtension`
ICON_HEADER_NAME = "EditorIconNames.gen.h"
THEME_HEADER_NAME = "EditorThemeKeys.gen.h"
NAME_SHAPE = re.compile(r"[A-Za-z0-9_.]+")   # C++ 문자열 리터럴에 그대로 넣는 글자


def _require_names(source: Path, list_name: list[str]) -> list[str]:
    """이름 목록을 그대로 돌려준다. 비었거나, 겹치거나, 리터럴에 그대로 못 넣는 글자가 있으면 멈춘다."""
    if not list_name:
        raise GeneratorError(source, "이름이 하나도 없다")
    list_bad = [name for name in list_name if NAME_SHAPE.fullmatch(name) is None]
    if list_bad:
        raise GeneratorError(source, f"이름 {', '.join(map(repr, list_bad))} 에 영문자 · 숫자 · `_` · `.` 밖의 글자가 있다")
    list_duplicate = sorted({name for name in list_name if list_name.count(name) > 1})
    if list_duplicate:
        raise GeneratorError(source, f"이름이 겹친다: {', '.join(list_duplicate)}")
    return list_name


def read_icon_names(path: Path) -> list[str]:
    """아이콘 글리프 표 @p path 의 `_name`(줄 차례)."""
    try:
        root = ElementTree.parse(path).getroot()
    except (OSError, ElementTree.ParseError) as error:
        raise GeneratorError(path, f"읽지 못했다({error})") from error
    return _require_names(path, [element.get("_name", "") for element in root.iterfind("_listIcon/EditorIconGlyph")])


def read_theme_keys(folder: Path) -> tuple[Path, list[str], list[str]]:
    """
    테마 폴더 @p folder 의 바탕 벌(`_base` 가 없는 토큰 파일)과 그 `_color` · `_metric` 키(파일 차례).

    바탕 벌은 하나여야 한다. 둘이면 키 하나를 더할 때 두 파일을 고쳐야 하고, 한쪽만 고친 키가 코드 목록에 들어간다.
    """
    list_root = [(path, theme) for path in sorted(folder.glob(f"*{THEME_SUFFIX}")) if CONFIG_BASE_KEY not in (theme := require_config(path))]
    if len(list_root) != 1:
        raise GeneratorError(folder, f"바탕 벌(`{CONFIG_BASE_KEY}` 가 없는 `*{THEME_SUFFIX}`)이 {len(list_root)} 개다 — 하나만 두고 다른 벌은 `{CONFIG_BASE_KEY}` 로 물려받는다")
    path, theme = list_root[0]
    return path, _require_names(path, list(require_value(theme, "_color", dict, path))), _require_names(path, list(require_value(theme, "_metric", dict, path)))


def _make_list_struct(struct_name: str, list_name: list[str]) -> str:
    rows = "\n".join(f'            "{name}",' for name in list_name)
    return f"    struct {struct_name}\n    {{\n        static constexpr const char* kArrName[] = {{\n{rows}\n        }};\n    }};\n"


def make_checked_names_header(source: Path, maps: dict[str, list[str]]) -> str:
    """이름 목록 구조체(`<구조체 이름>::kArrName`)들을 담은 헤더 글. @p source 는 이름을 읽은 파일이다."""
    body = "\n".join(_make_list_struct(struct_name, list_name) for struct_name, list_name in maps.items())
    return make_generated_header(__file__, describe_path(source), f"\nnamespace sw::editor\n{{\n{body}}} // namespace sw::editor\n")


def make_editor_checked_names_headers(root: Path) -> dict[str, str]:
    """저장소 @p root 의 에디터 콘텐츠에서 지은 생성 헤더(파일 이름 → 글)."""
    layout = load_content_layout(root)
    icon_path = root / layout.make_content_path(ICON_TABLE_ID)
    theme_path, list_color, list_metric = read_theme_keys(root / layout.make_content_path(THEME_FOLDER_ID))
    return {ICON_HEADER_NAME: make_checked_names_header(icon_path, {"EditorIconNameList": read_icon_names(icon_path)}),
            THEME_HEADER_NAME: make_checked_names_header(theme_path, {"EditorThemeColorKeyList": list_color, "EditorThemeMetricKeyList": list_metric})}


class EditorCheckedNamesGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        for file_name, text in make_editor_checked_names_headers(get_project_root()).items():
            write_generated_file(header_dir / file_name, text, tag=EDITOR_CHECKED_NAMES_TAG)


# ------------------------------------------------------------------------------
# 입력 맵(`*.input.xml`)에 적힌 액션 · 레이어 이름을 C++ 상수로 옮긴다. 이름을 맵 파일과 C++ 에 따로 적지 않는다 — 액션을 더하는 곳은 맵 파일 하나이고,
# 맵에 없는 이름을 쓴 코드는 컴파일되지 않는다.
# - sw/config/<구조체>.gen.h: `INPUT_ACTION_TABLES` 의 맵마다 `struct <구조체>`(액션 상수)와 그 안의 `struct Layer`(레이어 상수).
# - sw/config/EditorInputActions.gen.h: 에디터 맵의 액션 가운데 명령의 액션(`*.commands.xml` 의 `_inputAction`)이 아닌 것, 곧 코드가 열거자로 읽는 액션의
#   목록 매크로 `SW_EDITOR_INPUT_ACTION_LIST( X )` 와 이름 배열 `editorinput::kArrActionName`. 열거형은 쓰는 쪽(`EditorInputAction.h`)이 펼친다(리플렉션 파서가 그 헤더의 `ENUM()` 을 읽는다).
# 유니티 Input System 이 `.inputactions` 에서 C# 래퍼를 만드는 것과 같은 자리다. 언리얼은 Native Gameplay Tag 를 C++ 에 선언해 코드가 원본인데,
# 여기는 키 재배치 · 미니게임 차이 파일이 맵 데이터 위에 얹혀 데이터가 원본이다.
# ------------------------------------------------------------------------------
INPUT_ACTION_NAMES_TAG = "InputActionNames"
NAME_PART_SHAPE = re.compile(r"[A-Za-z][A-Za-z0-9]*")   # `.` · `_` 사이 마디 — C++ 식별자에 그대로 붙인다


class InputActionTable(NamedTuple):
    map_id: str        # 입력 맵의 에셋 id
    struct_name: str   # 생성 구조체 이름. 헤더는 `<이름>.gen.h`
    prefix: str        # 그 맵의 액션 이름이 모두 갖는 앞부분. 상수 이름에서는 뗀다(`UI.Accept` → `kAccept`)


#: 코드가 액션 · 레이어 이름을 적는 입력 맵. C++ 는 `EngineDefaultAssets` 의 맵 칸(`_uiInputMap` · `_debugKeyInputMap` …)과 게임의 입력 맵 묶음(`InputMapSourceList`)으로 읽는다.
#: 미니게임 차이 맵(`game/input/<미니게임>/`)은 키트 코드가 폰 버튼 이름을 적는 것만 든다(게임은 Hub 하나고 키트는 그 미니게임으로 돈다). 그 밖의 미니게임 액션은
#: 뷰 · 폰의 PROPERTY 칸이 데이터로 받아 코드에 이름이 없다.
INPUT_ACTION_TABLES = (
    InputActionTable("engine/input/actions/ui.input.xml", "UIActionName", "UI."),
    InputActionTable("engine/input/actions/default.input.xml", "DefaultInputActions", ""),
    InputActionTable("engine/input/actions/photo_mode.input.xml", "PhotoModeInputActions", "Photo."),
    InputActionTable("engine/input/actions/cutscene.input.xml", "CutsceneInputActions", "Cutscene."),
    InputActionTable("common/input/common.input.xml", "CommonInputActions", ""),
    InputActionTable("game/input/harvest_valley/farm.input.xml", "FarmInputActions", ""),
    InputActionTable("game/input/ability_arena/arena.input.xml", "ArenaInputActions", ""),
)
EDITOR_INPUT_MAP_ID = "editor/input/editor.input.xml"   # C++ 는 `EditorToolDefaults::_editorInputMap` 으로 읽는다
EDITOR_COMMAND_FOLDER_ID = "editor/commands"            # 명령의 표시 파일(`EditorCommandInfoTable`) 폴더
EDITOR_COMMAND_SUFFIX = ".commands.xml"
EDITOR_INPUT_ACTIONS_HEADER_NAME = "EditorInputActions.gen.h"


def _parse_xml(path: Path) -> ElementTree.Element:
    try:
        return ElementTree.parse(path).getroot()
    except (OSError, ElementTree.ParseError) as error:
        raise GeneratorError(path, f"읽지 못했다({error})") from error


def read_input_map_names(path: Path) -> tuple[list[str], list[str]]:
    """입력 맵 @p path 의 액션 이름(적힌 차례)과 레이어 이름(처음 나온 차례, 한 번씩). 레이어는 `<layer name>` 과 액션 · 바인딩의 `layer` 속성이 적는다."""
    root = _parse_xml(path)
    list_action = _require_names(path, [element.get("name", "") for element in root.iter("action")])
    list_layer = [element.get("name", "") if element.tag == "layer" else element.get("layer") for element in root.iter()]
    return list_action, _require_names(path, list(dict.fromkeys(layer for layer in list_layer if layer is not None)))


def _to_pascal_name(source: Path, name: str) -> str:
    """`.` · `_` 로 나뉜 데이터 이름을 마디 첫 글자만 올려 붙인다(`viewport.flyBack` → `ViewportFlyBack`, `content_browser` → `ContentBrowser`)."""
    list_part = re.split(r"[._]", name)
    if any(NAME_PART_SHAPE.fullmatch(part) is None for part in list_part):
        raise GeneratorError(source, f"이름 '{name}' 의 마디(`.` · `_` 사이)가 영문자로 시작하는 영문자 · 숫자가 아니라 C++ 이름으로 옮기지 못한다")
    return "".join(part[0].upper() + part[1:] for part in list_part)


def _make_name_rows(source: Path, list_name: list[str], prefix: str = "") -> list[tuple[str, str]]:
    """(C++ 이름, 데이터 이름) 줄. @p prefix 가 없는 이름과 C++ 이름이 겹치는 이름(`Camera.Look` · `CameraLook`, 대소문자만 다른 이름)은 멈춘다."""
    list_bad = [name for name in list_name if not name.startswith(prefix) or name == prefix]
    if list_bad:
        raise GeneratorError(source, f"이름 {', '.join(map(repr, list_bad))} 이 `{prefix}` 로 시작하지 않는다 — 이 맵의 액션은 그 접두어를 갖는다")
    list_row = [(_to_pascal_name(source, name[len(prefix):]), name) for name in list_name]
    list_clash = sorted(name for identifier, name in list_row if sum(identifier == other for other, _ in list_row) > 1)
    if list_clash:
        raise GeneratorError(source, f"C++ 이름이 겹친다: {', '.join(list_clash)}")
    return list_row


def make_input_action_names_header(source: Path, table: InputActionTable, list_action: list[str], list_layer: list[str]) -> str:
    """입력 맵 하나의 액션 · 레이어 상수 구조체를 담은 헤더 글. @p source 는 그 맵 파일이다."""
    def lines(indent: str, list_row: list[tuple[str, str]]) -> str:
        return "\n".join(f'{indent}static constexpr utf8 k{identifier}[] = "{name}";' for identifier, name in list_row)

    return make_generated_header(__file__, describe_path(source), f"""#include "Core/Base/TypeAliases.h"

namespace sw
{{
    /** @brief 입력 맵 `{table.map_id}` 의 액션 이름입니다. 액션을 더하거나 이름을 바꾸는 곳은 그 맵 파일 하나입니다. */
    struct {table.struct_name}
    {{
{lines("        ", _make_name_rows(source, list_action, table.prefix))}

        /** @brief 그 맵의 레이어 이름입니다. */
        struct Layer
        {{
{lines("            ", _make_name_rows(source, list_layer))}
        }};
    }};
}} // namespace sw
""")


def read_command_input_actions(folder: Path) -> set[str]:
    """명령 표시 파일 폴더 @p folder 의 명령들이 적은 입력 액션 이름(`_inputAction`, 빈 글은 "없음")."""
    list_path = sorted(folder.glob(f"*{EDITOR_COMMAND_SUFFIX}"))
    if not list_path:
        raise GeneratorError(folder, f"명령 표시 파일(`*{EDITOR_COMMAND_SUFFIX}`)이 없다")
    return {action for path in list_path for element in _parse_xml(path).iter("EditorCommandInfo") if (action := element.get("_inputAction", ""))}


def make_editor_input_actions_header(source: Path, list_code_action: list[str]) -> str:
    """에디터 코드 액션의 목록 매크로와 이름 배열을 담은 헤더 글. 줄은 이름 차례다 — 번호가 붙은 액션(`viewport.bookmark1` … `9`)이 이어져야 열거자 덧셈으로 칸을 고른다."""
    if not list_code_action:
        raise GeneratorError(source, "명령의 액션이 아닌 액션이 하나도 없다")
    list_row = _make_name_rows(source, sorted(list_code_action))
    name_lines = "\n".join(f'        "{name}",' for _, name in list_row)
    return make_generated_header(__file__, f"{describe_path(source)} (명령의 액션은 `{EDITOR_COMMAND_FOLDER_ID}` 의 `*{EDITOR_COMMAND_SUFFIX}`)", f"""#include "Core/Base/TypeAliases.h"

/** @brief 코드가 열거자로 읽는 에디터 입력 액션입니다. X( Enumerator ) — 에디터 입력 맵에 액션을 더하면 줄이 생깁니다. */
{_emit_macro("SW_EDITOR_INPUT_ACTION_LIST", [identifier for identifier, _ in list_row])}

namespace sw::editor::editorinput
{{
    /** @brief 열거자 차례의 데이터 이름입니다(에디터 입력 맵의 액션 이름). */
    inline constexpr const utf8* kArrActionName[] = {{
{name_lines}
    }};
}} // namespace sw::editor::editorinput
""")


def make_input_action_names_headers(root: Path) -> dict[str, str]:
    """저장소 @p root 의 입력 맵에서 지은 생성 헤더(파일 이름 → 글)."""
    layout = load_content_layout(root)
    map_header: dict[str, str] = {}
    for table in INPUT_ACTION_TABLES:
        path = root / layout.make_content_path(table.map_id)
        map_header[f"{table.struct_name}.gen.h"] = make_input_action_names_header(path, table, *read_input_map_names(path))
    editor_path = root / layout.make_content_path(EDITOR_INPUT_MAP_ID)
    command_actions = read_command_input_actions(root / layout.make_content_path(EDITOR_COMMAND_FOLDER_ID))
    map_header[EDITOR_INPUT_ACTIONS_HEADER_NAME] = make_editor_input_actions_header(
        editor_path, [action for action in read_input_map_names(editor_path)[0] if action not in command_actions])
    return map_header


class InputActionNamesGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        for file_name, text in make_input_action_names_headers(get_project_root()).items():
            write_generated_file(header_dir / file_name, text, tag=INPUT_ACTION_NAMES_TAG)
