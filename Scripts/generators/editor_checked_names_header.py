"""
Scripts/generators/editor_checked_names_header.py

에디터 데이터에 적힌 이름을 C++ 이름 목록(`EditorCheckedName` 의 `TList::kArrName`)으로 옮긴다. 이름을 데이터와 C++ 에 따로 적지 않는다.
- sw/config/EditorIconNames.gen.h: 아이콘 글리프 표(`editor/fonts/sw_editor_icons.glyphs.xml`)의 `_name` → `EditorIconNameList`.
- sw/config/EditorThemeKeys.gen.h: 바탕 테마 벌(`editor/theme/*.tokens.json` 가운데 `_base` 가 없는 파일)의 `_color` · `_metric` 키 →
  `EditorThemeColorKeyList` · `EditorThemeMetricKeyList`. 다른 벌은 바탕을 물려받아 같은 키를 가진다(C++ `EditorThemeTokens::loadTheme` 이 벌마다 대조한다).
Godot 가 아이콘 SVG 폴더에서 빌드 때 `editor_icons.gen.h` 를 만드는 것과 같은 자리다.
"""

from __future__ import annotations

import re
import xml.etree.ElementTree as ElementTree
from pathlib import Path

from common.config_file import CONFIG_BASE_KEY, describe_path, require_config, require_value
from common.content_layout import load_content_layout
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, GeneratorError, make_generated_header, write_generated_file

TAG = "EditorCheckedNames"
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


def make_header_text(source: Path, map_list: dict[str, list[str]]) -> str:
    """이름 목록 구조체(`<구조체 이름>::kArrName`)들을 담은 헤더 글. @p source 는 이름을 읽은 파일이다."""
    body = "\n".join(_make_list_struct(struct_name, list_name) for struct_name, list_name in map_list.items())
    return make_generated_header("editor_checked_names_header", describe_path(source), f"\nnamespace sw::editor\n{{\n{body}}} // namespace sw::editor\n")


def make_headers(root: Path) -> dict[str, str]:
    """저장소 @p root 의 에디터 콘텐츠에서 지은 생성 헤더(파일 이름 → 글)."""
    layout = load_content_layout(root)
    icon_path = root / layout.make_content_path(ICON_TABLE_ID)
    theme_path, list_color, list_metric = read_theme_keys(root / layout.make_content_path(THEME_FOLDER_ID))
    return {ICON_HEADER_NAME: make_header_text(icon_path, {"EditorIconNameList": read_icon_names(icon_path)}),
            THEME_HEADER_NAME: make_header_text(theme_path, {"EditorThemeColorKeyList": list_color, "EditorThemeMetricKeyList": list_metric})}


class EditorCheckedNamesGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        for file_name, text in make_headers(get_project_root()).items():
            write_generated_file(header_dir / file_name, text, tag=TAG)
