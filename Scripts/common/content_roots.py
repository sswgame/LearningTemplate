"""
Scripts/common/content_roots.py

Config/Rules/Lint/ContentFolders.json 의 `_roots`(콘텐츠 뿌리 셋: 폴더 · 종류 · id 도메인)와 `_domainRoles`(역할로 묻는 id 도메인 이름)를 읽는다.
C++ 생성 헤더(`generate/content_roots.py`)와 `assets/asset_guid.py` 가 이 표 하나를 읽어 뿌리 폴더 · 도메인 이름을 두 곳에 적지 않는다.
임포트 산출물은 따로 뿌리를 두지 않고 원본과 같은 상대 경로의 `Content` 에 둔다(언리얼 .uasset 처럼 커밋한다).
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

from .config_file import ConfigError, require_table
from .project_constants import CONTENT_FOLDERS_FILE

AUTHORED, SOURCE, DEVELOPMENT = "authored", "source", "development"
KINDS = (AUTHORED, SOURCE, DEVELOPMENT)   # 줄 순서 = C++ `ContentRootKind` 열거 값
# 도메인 역할 = C++ `AssetDomainRole` 열거자 철자, 순서 = 열거 값. ImportSource 는 `_roots` 의 source 줄 도메인이라 `_domainRoles` 에 적지 않는다.
SCRATCH, IMPORT_SOURCE, IMPORT_SCRATCH, AUTOMATION, AUTOSAVE = "Scratch", "ImportSource", "ImportScratch", "Automation", "Autosave"
SCENARIO_FIXTURE = "ScenarioFixture"
ROLES = (SCRATCH, IMPORT_SOURCE, IMPORT_SCRATCH, AUTOMATION, AUTOSAVE, SCENARIO_FIXTURE)
_FOLDER_SHAPE = re.compile(r"[A-Za-z_]+")
_DOMAIN_SHAPE = re.compile(r"[a-z]+")


@dataclass(frozen=True)
class ContentRoot:
    folder: str   # 프로젝트 기준 폴더(`Content` · `Content_Raw` · `Content_Dev`)
    kind: str     # KINDS 가운데 하나
    domain: str   # id 도메인. 사람이 적는 뿌리만 빈 글이다(맨 id)


def load_content_roots(root: Path) -> tuple[ContentRoot, ...]:
    """`_roots` 를 KINDS 순서로 돌려준다. 종류마다 한 줄이고 도메인은 authored 만 비며 나머지는 겹치지 않는 소문자 한 마디다. 어기면 ConfigError."""
    path = root / CONTENT_FOLDERS_FILE
    rows = require_table(path).get("_roots")
    if not isinstance(rows, list):
        raise ConfigError(path, "_roots 는 목록이어야 한다")
    by_kind: dict[str, ContentRoot] = {}
    for row in rows:
        if not isinstance(row, dict) or set(row) != {"_folder", "_kind", "_domain"} or not all(isinstance(value, str) for value in row.values()):
            raise ConfigError(path, f"_roots 의 줄은 _folder · _kind · _domain 글 셋이다: {row}")
        content_root = ContentRoot(row["_folder"], row["_kind"], row["_domain"])
        if content_root.kind not in KINDS or content_root.kind in by_kind:
            raise ConfigError(path, f"_roots 의 _kind '{content_root.kind}' 는 {'/'.join(KINDS)} 가운데 하나이고 한 번씩이다")
        if _FOLDER_SHAPE.fullmatch(content_root.folder) is None:
            raise ConfigError(path, f"_roots 의 _folder '{content_root.folder}' 는 영문 폴더 이름 한 마디다")
        if (content_root.kind == AUTHORED) != (content_root.domain == "") or (content_root.domain and _DOMAIN_SHAPE.fullmatch(content_root.domain) is None):
            raise ConfigError(path, f"_roots 의 _domain '{content_root.domain}' — authored 만 비고 나머지는 소문자 한 마디다")
        if any(content_root.domain == other.domain or content_root.folder == other.folder for other in by_kind.values()):
            raise ConfigError(path, f"_roots 의 폴더 · 도메인이 겹친다: {row}")
        by_kind[content_root.kind] = content_root
    if set(by_kind) != set(KINDS):
        raise ConfigError(path, f"_roots 에 {'/'.join(KINDS)} 가 하나씩 있어야 한다")
    return tuple(by_kind[kind] for kind in KINDS)


def make_content_path(list_root: tuple[ContentRoot, ...], asset_id: str) -> str:
    """에셋 id(또는 도메인 이름)의 프로젝트 기준 경로 — 도메인이 있는 뿌리(`raw/…` · `dev/…`)는 그 폴더, 나머지는 사람이 적는 뿌리(C++ `AssetPaths::joinContentPath`)."""
    normalized = asset_id.replace("\\", "/")
    for content_root in list_root:
        if content_root.domain and (normalized.lower() + "/").startswith(content_root.domain + "/"):
            return content_root.folder + normalized[len(content_root.domain):]
    return f"{list_root[0].folder}/{normalized}"


def load_domain_roles(root: Path) -> dict[str, str]:
    """
    역할 → 도메인 이름(`_parent` 줄은 `<부모 이름>/<마디>`)을 ROLES 순서로 돌려준다. 역할마다 한 번이고 빠지면 안 된다(폴백 없음).
    이름은 소문자 한 마디이고 이름끼리 겹치지 않는다. ImportSource 는 `_roots` 의 source 줄 도메인이다. 어기면 ConfigError.
    """
    path = root / CONTENT_FOLDERS_FILE
    rows = require_table(path).get("_domainRoles")
    if not isinstance(rows, list):
        raise ConfigError(path, "_domainRoles 는 목록이어야 한다")
    by_role: dict[str, tuple[str, str]] = {IMPORT_SOURCE: ("", load_content_roots(root)[KINDS.index(SOURCE)].domain)}
    for row in rows:
        keys = set(row) if isinstance(row, dict) else set()
        if keys not in ({"_role", "_domain"}, {"_role", "_parent", "_domain"}) or not all(isinstance(value, str) for value in row.values()):
            raise ConfigError(path, f"_domainRoles 의 줄은 _role · _domain(과 _parent) 글이다: {row}")
        role = row["_role"]
        if role not in ROLES or role in by_role:
            raise ConfigError(path, f"_domainRoles 의 _role '{role}' 는 {'/'.join(ROLES)} 가운데 하나이고 한 번씩이다(ImportSource 는 _roots 의 source 줄)")
        if _DOMAIN_SHAPE.fullmatch(row["_domain"]) is None:
            raise ConfigError(path, f"_domainRoles 의 _domain '{row['_domain']}' 는 소문자 한 마디다")
        by_role[role] = (row.get("_parent", ""), row["_domain"])
    if set(by_role) != set(ROLES):
        raise ConfigError(path, f"_domainRoles 에 {'/'.join(sorted(set(ROLES) - set(by_role)))} 역할이 없다")
    names: dict[str, str] = {}

    def resolve(role: str, depth: int) -> str:
        parent, domain = by_role[role]
        if parent == "":
            return domain
        if parent not in by_role or depth >= len(ROLES):
            raise ConfigError(path, f"_domainRoles 의 _parent '{parent}' 는 다른 역할 이름이고 돌지 않는다")
        return f"{resolve(parent, depth + 1)}/{domain}"

    for role in ROLES:
        names[role] = resolve(role, 0)
    if len(set(names.values())) != len(names):
        raise ConfigError(path, f"_domainRoles 의 도메인 이름이 겹친다: {names}")
    return names
