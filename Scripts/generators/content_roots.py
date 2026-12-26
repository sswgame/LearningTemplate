"""
Scripts/generators/content_roots.py

콘텐츠 배치 표 · 도메인 역할 표(`common/content_layout.py` 가 읽는 `_contentFolder` · `_kindFolders` · `_domains` · `_domainRoles`)로 C++ 헤더(sw/config/ContentRoots.gen.h)를 생성합니다.
C++ `AssetPaths`(`ContentRootKind` · `AssetDomainRole`)가 이 헤더를 읽는다.
"""

from __future__ import annotations

from pathlib import Path

from common.content_layout import ContentLayout, load_content_layout, load_domain_roles
from common.project_constants import CONTENT_FOLDERS_FILE
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, make_generated_header, write_generated_file

TAG = "ContentRoots"


def make_header_text(layout: ContentLayout, domain_roles: dict[str, str]) -> str:
    kind_rows = " \\\n".join(f'    X( {kind.kind.capitalize()}, "{kind.folder}", "{kind.domain}" )' for kind in layout.kinds)
    domain_rows = " \\\n".join(f'    X( "{domain.name}", "{domain.folder}" )' for domain in layout.domains)
    role_rows = " \\\n".join(f'    X( {role}, "{name}" )' for role, name in domain_roles.items())
    return make_generated_header("content_roots", f"{CONTENT_FOLDERS_FILE} 의 _contentFolder · _kindFolders · _domains · _domainRoles", f"""
/** @brief 프로젝트 루트 아래 콘텐츠 뿌리 폴더 이름입니다(Core 의 `constant::path::kContentFolder` 와 같아야 한다). */
#define SW_CONTENT_FOLDER "{layout.root_folder}"
/**
 * @brief 도메인 폴더 아래 종류 폴더입니다. X( Kind, Folder, Domain ) — Kind = `ContentRootKind` 열거자(줄 순서가 열거 값), Folder = 도메인 폴더 아래 폴더 한 마디,
 *        Domain = 그 종류의 id 앞에 붙는 마디(사람이 적는 종류는 빈 글 — 맨 id).
 */
#define SW_CONTENT_KIND_TABLE( X ) \\
{kind_rows}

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
    write_generated_file(header_path, make_header_text(load_content_layout(root), load_domain_roles(root)), tag=TAG)


class ContentRootsGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_content_roots(header_dir / "ContentRoots.gen.h")
