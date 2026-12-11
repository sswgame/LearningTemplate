"""
Scripts/generators/content_roots.py

Config/Rules/Lint/ContentFolders.json 의 `_roots`(콘텐츠 뿌리 셋: 폴더 · 종류 · id 도메인)를 읽어 C++ 헤더(sw/config/ContentRoots.gen.h)를 생성합니다.
C++ `AssetPaths`(`ContentRootKind`)와 파이썬 `assets/asset_guid.py` 가 이 표 하나를 읽어 뿌리 폴더 · 도메인 이름을 두 곳에 적지 않는다.
파생인지는 폴더 이름이 아니라 id 도메인으로 가른다(유니티 Library · Godot `.godot/imported` 처럼 생성물은 사람 트리 밖 파생 뿌리에 둔다).
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

from common.config_file import require_table
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, GeneratorError, make_generated_header, write_generated_file

TAG = "ContentRoots"
CONFIG_RELATIVE = "Config/Rules/Lint/ContentFolders.json"
AUTHORED, SOURCE, DERIVED = "authored", "source", "derived"
KINDS = (AUTHORED, SOURCE, DERIVED)   # 줄 순서 = C++ `ContentRootKind` 열거 값
_FOLDER_SHAPE = re.compile(r"[A-Za-z_]+(/[A-Za-z_]+)*")
_DOMAIN_SHAPE = re.compile(r"[a-z]+")


@dataclass(frozen=True)
class ContentRoot:
    folder: str   # 프로젝트 기준 폴더(`Content` · `Content_Raw` · `Derived/Imported`)
    kind: str     # KINDS 가운데 하나
    domain: str   # id 도메인(`raw` · `imported`). 사람이 적는 뿌리만 빈 글이다(맨 id)


def load_content_roots(root: Path) -> tuple[ContentRoot, ...]:
    """`_roots` 를 KINDS 순서로 돌려준다. 종류마다 한 줄이고 도메인은 authored 만 비며 나머지는 소문자 한 마디다. 어기면 GeneratorError."""
    rows = require_table(root / CONFIG_RELATIVE).get("_roots")
    if not isinstance(rows, list):
        raise GeneratorError(CONFIG_RELATIVE, "_roots 는 목록이어야 한다")
    by_kind: dict[str, ContentRoot] = {}
    for row in rows:
        if not isinstance(row, dict) or set(row) != {"_folder", "_kind", "_domain"} or not all(isinstance(value, str) for value in row.values()):
            raise GeneratorError(CONFIG_RELATIVE, f"_roots 의 줄은 _folder · _kind · _domain 글 셋이다: {row}")
        content_root = ContentRoot(row["_folder"], row["_kind"], row["_domain"])
        if content_root.kind not in KINDS or content_root.kind in by_kind:
            raise GeneratorError(CONFIG_RELATIVE, f"_roots 의 _kind '{content_root.kind}' 는 {'/'.join(KINDS)} 가운데 하나이고 한 번씩이다")
        if _FOLDER_SHAPE.fullmatch(content_root.folder) is None:
            raise GeneratorError(CONFIG_RELATIVE, f"_roots 의 _folder '{content_root.folder}' 는 '/' 로 이은 영문 폴더 이름이다")
        if (content_root.kind == AUTHORED) != (content_root.domain == "") or (content_root.domain and _DOMAIN_SHAPE.fullmatch(content_root.domain) is None):
            raise GeneratorError(CONFIG_RELATIVE, f"_roots 의 _domain '{content_root.domain}' — authored 만 비고 나머지는 소문자 한 마디다")
        by_kind[content_root.kind] = content_root
    if set(by_kind) != set(KINDS):
        raise GeneratorError(CONFIG_RELATIVE, f"_roots 에 {'/'.join(KINDS)} 가 하나씩 있어야 한다")
    return tuple(by_kind[kind] for kind in KINDS)


def make_header_text(roots: tuple[ContentRoot, ...]) -> str:
    rows = " \\\n".join(f'    X( {content_root.kind.capitalize()}, "{content_root.folder}", "{content_root.domain}" )' for content_root in roots)
    return make_generated_header("content_roots", f"{CONFIG_RELATIVE} 의 _roots", f"""
/**
 * @brief 콘텐츠 뿌리 셋입니다. X( Kind, Folder, Domain ) — Kind = `ContentRootKind` 열거자(줄 순서가 열거 값), Folder = 프로젝트 기준 폴더,
 *        Domain = 그 뿌리의 id 도메인(사람이 적는 뿌리는 빈 글 — 맨 id).
 */
#define SW_CONTENT_ROOT_TABLE( X ) \\
{rows}
""")


def generate_content_roots(header_path: Path) -> None:
    write_generated_file(header_path, make_header_text(load_content_roots(get_project_root())), tag=TAG)


class ContentRootsGenerator(CodeGenerator):
    def generate(self, output_dir: Path) -> None:
        generate_content_roots(output_dir / "ContentRoots.gen.h")
