"""
Scripts/generators/content_roots.py

콘텐츠 뿌리 표 · 도메인 역할 표(`common/content_roots.py` 가 읽는 `_roots` · `_domainRoles`)로 C++ 헤더(sw/config/ContentRoots.gen.h)를 생성합니다.
C++ `AssetPaths`(`ContentRootKind` · `AssetDomainRole`)가 이 헤더를 읽는다.
"""

from __future__ import annotations

from pathlib import Path

from common.content_roots import ContentRoot, load_content_roots, load_domain_roles
from common.project_constants import CONTENT_FOLDERS_FILE
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, make_generated_header, write_generated_file

TAG = "ContentRoots"


def make_header_text(roots: tuple[ContentRoot, ...], domain_roles: dict[str, str]) -> str:
    rows = " \\\n".join(f'    X( {content_root.kind.capitalize()}, "{content_root.folder}", "{content_root.domain}" )' for content_root in roots)
    role_rows = " \\\n".join(f'    X( {role}, "{name}" )' for role, name in domain_roles.items())
    return make_generated_header("content_roots", f"{CONTENT_FOLDERS_FILE} 의 _roots · _domainRoles", f"""
/**
 * @brief 콘텐츠 뿌리 셋입니다. X( Kind, Folder, Domain ) — Kind = `ContentRootKind` 열거자(줄 순서가 열거 값), Folder = 프로젝트 기준 폴더,
 *        Domain = 그 뿌리의 id 도메인(사람이 적는 뿌리는 빈 글 — 맨 id).
 */
#define SW_CONTENT_ROOT_TABLE( X ) \\
{rows}

/** @brief 역할로 묻는 id 도메인 이름입니다. X( Role, Name ) — Role = `AssetDomainRole` 열거자(줄 순서가 열거 값), Name = 도메인 이름(`/` 로 이은 마디). */
#define SW_ASSET_DOMAIN_ROLE_TABLE( X ) \\
{role_rows}
""")


def _generate_content_roots(header_path: Path) -> None:
    root = get_project_root()
    write_generated_file(header_path, make_header_text(load_content_roots(root), load_domain_roles(root)), tag=TAG)


class ContentRootsGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_content_roots(header_dir / "ContentRoots.gen.h")
