"""
Scripts/generators/content_roots.py

콘텐츠 뿌리 표(`common/content_roots.py` 가 읽는 `_roots`)로 C++ 헤더(sw/config/ContentRoots.gen.h)를 생성합니다. C++ `AssetPaths`(`ContentRootKind`)가 이 헤더를 읽는다.
"""

from __future__ import annotations

from pathlib import Path

from common.content_roots import CONFIG_RELATIVE, ContentRoot, load_content_roots
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, make_generated_header, write_generated_file

TAG = "ContentRoots"


def make_header_text(roots: tuple[ContentRoot, ...]) -> str:
    rows = " \\\n".join(f'    X( {content_root.kind.capitalize()}, "{content_root.folder}", "{content_root.domain}" )' for content_root in roots)
    return make_generated_header("content_roots", f"{CONFIG_RELATIVE} 의 _roots", f"""
/**
 * @brief 콘텐츠 뿌리 둘입니다. X( Kind, Folder, Domain ) — Kind = `ContentRootKind` 열거자(줄 순서가 열거 값), Folder = 프로젝트 기준 폴더,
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
