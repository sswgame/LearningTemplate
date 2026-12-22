"""
Scripts/generators/dev_source_folders.py

Config/Rules/Build/DevFolders.json(개발 전용 소스 자리의 단일 출처)을 읽어 C++ 헤더(sw/config/DevSourceFolders.gen.h)를 생성합니다.
개발 등록 매크로 · 테스트 전역 변수의 경로 검사(`Core/Base/DevSourcePath.h`)가 이 표를 읽는다. CMake(`ExcludedSources.cmake`)는 같은 JSON 의
`_devFolderAllowed` 로 배포에서 `Dev/` 를 뺀다 — 자리를 두 곳에 적지 않는다.
"""

from __future__ import annotations

from pathlib import Path

from generators.generator_output import CodeGenerator, GeneratorError, make_generated_header, write_generated_file
from common.config_file import require_table
from common.project_constants import DEV_FOLDERS_FILE
from common.project_paths import SOURCE_ROOT, get_project_root

TAG = "DevSourceFolders"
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


def is_dev_kind_path(path: str, tables: dict[str, list[str]]) -> bool:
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

    return has_folder_below("_devFolderAllowed", "Dev") or has_folder_below("_editorFolderAllowed", "Editor")


def make_header_text(tables: dict[str, list[str]]) -> str:
    def array(name: str, section: str) -> str:
        items = ", ".join(f'"{prefix}"' for prefix in tables[section])
        return f"    inline constexpr const char* {name}[] = {{ {items} }};"

    return make_generated_header("dev_source_folders", f"{DEV_FOLDERS_FILE} (접두어는 `Source/` 기준, 구분자는 `/`)", f"""
namespace sw
{{
    /** @brief `Dev/` 단위 폴더를 둘 수 있는 자리입니다. `Dev/` 로 끝나면 그 폴더 하나, 아니면 그 아래 어느 `Dev/` 든이다(`_devFolderAllowed`). */
{array("kArrDevFolderPrefix", "_devFolderAllowed")}
    /** @brief 통째로 개발 전용인 모듈 폴더입니다(`_devModuleRoots`). */
{array("kArrDevModuleRoot", "_devModuleRoots")}
    /** @brief 그 아래 `Editor/` 폴더가 에디터 확장 모듈인 자리입니다(`_editorFolderAllowed`). */
{array("kArrEditorFolderPrefix", "_editorFolderAllowed")}
}} // namespace sw
""")


def generate_dev_source_folders(header_path: Path) -> None:
    write_generated_file(header_path, make_header_text(load_tables(get_project_root())), tag=TAG)


class DevSourceFoldersGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        generate_dev_source_folders(header_dir / "DevSourceFolders.gen.h")
