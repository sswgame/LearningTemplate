"""
Scripts/common/content_roots.py

콘텐츠 배치 표 `Config/Build/ContentFolders.json`(`_contentFolder` · `_kindFolders` · `_domains`)와 역할 도메인 표(`_domainRoles`)를 읽고, 에셋 id 와 디스크 자리를 서로 바꾼다.
자리는 `Content/<도메인 폴더>/<종류 폴더>/<나머지>` 하나다. 도메인 폴더 하나가 자기 배포 콘텐츠(`resource`) · 임포트 원본(`raw`) · 개발 전용(`dev`)을 모두 갖는다.

  Content/engine/resource/x            engine/x
  Content/engine/dev/x                 dev/engine/x
  Content/engine/raw/x                 raw/engine/x
  Content/engine/raw/dev/x             raw/dev/engine/x          개발 전용 산출물의 원본
  Content/game/<게임>/resource/x       game/x                    게임 폴더 이름은 `GAME_NAME` 의 소문자이고 id 에는 나오지 않는다(언리얼 `/Game/`)
  Content/game/<게임>/dlc/<이름>/resource/x   dlc/<이름>/x

C++ `AssetPaths`(생성 헤더 `ContentRoots.gen.h`, `generators/content_roots.py`)와 같은 표 · 같은 규칙이다.
"""

from __future__ import annotations

import functools
import re
from dataclasses import dataclass
from pathlib import Path

from .config_file import ConfigError, require_table
from .project_constants import CONTENT_FOLDERS_FILE, GAME_NAME

AUTHORED, SOURCE, DEVELOPMENT = "authored", "source", "development"
KINDS = (AUTHORED, SOURCE, DEVELOPMENT)   # 줄 순서 = C++ `ContentRootKind` 열거 값
# 도메인 역할 = C++ `AssetDomainRole` 열거자 철자, 순서 = 열거 값. ImportSource 는 `_kindFolders` 의 source 줄 도메인이라 `_domainRoles` 에 적지 않는다.
SCRATCH, IMPORT_SOURCE, IMPORT_SCRATCH, AUTOMATION, AUTOSAVE = "Scratch", "ImportSource", "ImportScratch", "Automation", "Autosave"
SCENARIO_FIXTURE = "ScenarioFixture"
ROLES = (SCRATCH, IMPORT_SOURCE, IMPORT_SCRATCH, AUTOMATION, AUTOSAVE, SCENARIO_FIXTURE)
_FOLDER_SHAPE = re.compile(r"[A-Za-z_]+")
_DOMAIN_SHAPE = re.compile(r"[a-z]+")


@dataclass(frozen=True)
class ContentKind:
    kind: str     # KINDS 가운데 하나
    folder: str   # 도메인 폴더 아래 폴더(`resource` · `raw` · `dev`)
    domain: str   # id 앞에 붙는 마디(`raw` · `dev`). 사람이 적는 종류만 빈 글이다(맨 id)


@dataclass(frozen=True)
class ContentDomain:
    name: str     # id 의 도메인 마디(`engine` · `game`)
    folder: str   # 콘텐츠 뿌리 아래 폴더(`engine` · `game/hub`)


@dataclass(frozen=True)
class AssetIDParts:
    """에셋 id 하나를 가른 것(C++ `AssetPaths` 의 `ContentIDParts`)."""

    kind: str            # KINDS 가운데 하나
    is_development: bool  # `dev/…` 이거나 그 원본(`raw/dev/…`)인가
    layer: str           # 도메인 이름. DLC 는 `dlc/<이름>`
    domain: str          # 종류 마디까지 붙은 앞부분(`engine` · `dev/engine` · `raw/dev/engine`)
    relative: str        # 도메인 아래(도메인 자신이면 빈 글, 받은 표기 그대로)


@dataclass(frozen=True)
class ContentLayout:
    """콘텐츠 배치 표 하나. 에셋 id ↔ 저장소 경로를 바꾸는 곳은 이 형식뿐이다."""

    root_folder: str                       # `Content`
    kinds: tuple[ContentKind, ...]         # KINDS 순서
    domains: tuple[ContentDomain, ...]
    dlc_folder: str                        # 게임 폴더 아래 DLC 의 부모 폴더 이름이자 id 첫 마디(`dlc`)
    table_path: Path                       # 읽은 표 파일. 이 배치로 사실을 뽑는 색인이 판에 넣는다

    @property
    def source_domain(self) -> str:
        return self.kinds[KINDS.index(SOURCE)].domain

    @property
    def development_domain(self) -> str:
        return self.kinds[KINDS.index(DEVELOPMENT)].domain

    @property
    def reference_domains(self) -> tuple[str, ...]:
        """배포 · 개발 전용 에셋 id 의 첫 마디 전부. 도메인이 빠진 `dev/x` 도 끊긴 참조로 걸리게 첫 마디만 본다(C++ `AssetPaths::collectReferenceDomains`)."""
        return (*(domain.name for domain in self.domains), self.dlc_folder, self.development_domain)

    @property
    def dlc_parent(self) -> str:
        """콘텐츠 뿌리 아래 DLC 폴더들의 부모(`game/hub/dlc`)."""
        return f"{next(domain.folder for domain in self.domains if domain.name == 'game')}/{self.dlc_folder}"

    def split_asset_id(self, asset_id: str) -> AssetIDParts | None:
        """@p asset_id 를 가른다. 콘텐츠 도메인이 아니면(역할 도메인 · 모르는 첫 마디 · `dev` 뿐인 글) None."""
        segments = asset_id.replace("\\", "/").split("/")
        lowered = [segment.lower() for segment in segments]
        position = 0
        is_source = lowered[0] == self.source_domain
        position += is_source
        is_development = lowered[position:position + 1] == [self.development_domain]
        position += is_development
        if lowered[position:position + 1] == [self.dlc_folder]:
            count = 2
        else:
            count = 1 if any(lowered[position:position + 1] == [domain.name] for domain in self.domains) else 0
        layer = "/".join(lowered[position:position + count])
        if count == 0 or len(segments) < position + count or not lowered[position + count - 1]:
            return None
        kind = SOURCE if is_source else DEVELOPMENT if is_development else AUTHORED
        return AssetIDParts(kind, is_development, layer, "/".join(lowered[:position + count]), "/".join(segments[position + count:]))

    def _find_layer_folder(self, layer: str) -> str:
        head, _, name = layer.partition("/")
        return f"{self.dlc_parent}/{name}" if head == self.dlc_folder else next(domain.folder for domain in self.domains if domain.name == layer)

    def make_content_path(self, asset_id: str) -> str:
        """에셋 id(또는 도메인 이름)의 저장소 기준 경로 — C++ `AssetPaths::joinContentPath`. 자리가 없는 id 면 ValueError."""
        parts = self.split_asset_id(asset_id)
        if parts is None:
            raise ValueError(f"'{asset_id}' 는 콘텐츠 도메인({' · '.join(domain.name for domain in self.domains)} · {self.dlc_folder}/<이름>, 앞에 {self.source_domain}/ · {self.development_domain}/)의 에셋 id 가 아니다")
        folder = [self.root_folder, self._find_layer_folder(parts.layer), self.kinds[KINDS.index(parts.kind)].folder]
        if parts.kind == SOURCE and parts.is_development:
            folder.append(self.development_domain)
        return "/".join([*folder, parts.relative] if parts.relative else folder)

    def find_asset_id(self, path: str) -> str | None:
        """저장소 기준 경로의 에셋 id — `make_content_path` 의 짝(C++ `AssetPaths::toContentAssetID`). 종류 폴더 밖이면 None."""
        segments = path.replace("\\", "/").split("/")
        lowered = [segment.lower() for segment in segments]
        if lowered[0] != self.root_folder.lower():
            return None
        dlc = self.dlc_parent.split("/")
        if lowered[1:1 + len(dlc)] == dlc and len(lowered) > 1 + len(dlc):
            layer, position = f"{self.dlc_folder}/{lowered[1 + len(dlc)]}", 2 + len(dlc)
        else:
            found = next((domain for domain in self.domains if lowered[1:1 + domain.folder.count("/") + 1] == domain.folder.split("/")), None)
            if found is None:
                return None
            layer, position = found.name, 2 + found.folder.count("/")
        kind = next((kind for kind in self.kinds if lowered[position:position + 1] == [kind.folder]), None)
        if kind is None:
            return None
        position += 1
        head = [kind.domain] if kind.domain else []
        if kind.kind == SOURCE and lowered[position:position + 1] == [self.development_domain]:
            head.append(self.development_domain)
            position += 1
        return "/".join([*head, layer, *segments[position:]])

    def find_path_kind(self, path: str) -> str | None:
        """저장소 기준 경로의 종류(KINDS). 종류 폴더 밖이면 None."""
        asset_id = self.find_asset_id(path)
        parts = self.split_asset_id(asset_id) if asset_id is not None else None
        return parts.kind if parts is not None else None

    def is_asset_path(self, path: str) -> bool:
        """임포트 원본이 아닌 콘텐츠(배포 · 개발 전용) 파일의 저장소 기준 경로인가."""
        return self.find_path_kind(path) in (AUTHORED, DEVELOPMENT)

    def list_layers(self, project_root: Path) -> list[str]:
        """id 의 도메인 이름 — 표의 도메인과 디스크에 있는 DLC(`dlc/<이름>`, 이름 차례)."""
        dlc_root = project_root / self.root_folder / self.dlc_parent
        list_dlc = sorted(folder.name for folder in dlc_root.iterdir() if folder.is_dir()) if dlc_root.is_dir() else []
        return [domain.name for domain in self.domains] + [f"{self.dlc_folder}/{name}" for name in list_dlc]

    def list_kind_folders(self, project_root: Path, *kinds: str) -> list[str]:
        """디스크에 있는 @p kinds 종류의 폴더(저장소 기준)를 도메인 차례로 낸다."""
        prefix = {content_kind.kind: content_kind.domain + "/" if content_kind.domain else "" for content_kind in self.kinds}
        list_folder = [self.make_content_path(prefix[kind] + layer) for layer in self.list_layers(project_root) for kind in kinds]
        return [folder for folder in list_folder if (project_root / folder).is_dir()]


def load_content_layout(root: Path) -> ContentLayout:
    """
    배치 표를 읽는다. 종류마다 한 줄이고 도메인 마디는 authored 만 비며, 폴더 · 도메인 · DLC 이름은 서로 겹치지 않는 소문자 한 마디다
    (겹치면 디스크 경로 하나가 두 id 로 읽힌다). 어기면 ConfigError.
    """
    path = root / CONTENT_FOLDERS_FILE
    table = require_table(path)
    root_folder = table.get("_contentFolder")
    if not isinstance(root_folder, str) or _FOLDER_SHAPE.fullmatch(root_folder) is None:
        raise ConfigError(path, f"_contentFolder '{root_folder}' 는 영문 폴더 이름 한 마디다")
    by_kind: dict[str, ContentKind] = {}
    for row in _require_rows(path, table, "_kindFolders", {"_folder": str, "_kind": str, "_domain": str}):
        kind = ContentKind(row["_kind"], row["_folder"], row["_domain"])
        if kind.kind not in KINDS or kind.kind in by_kind:
            raise ConfigError(path, f"_kindFolders 의 _kind '{kind.kind}' 는 {'/'.join(KINDS)} 가운데 하나이고 한 번씩이다")
        if (kind.kind == AUTHORED) != (kind.domain == "") or (kind.domain and _DOMAIN_SHAPE.fullmatch(kind.domain) is None):
            raise ConfigError(path, f"_kindFolders 의 _domain '{kind.domain}' — authored 만 비고 나머지는 소문자 한 마디다")
        by_kind[kind.kind] = kind
    if set(by_kind) != set(KINDS):
        raise ConfigError(path, f"_kindFolders 에 {'/'.join(KINDS)} 가 하나씩 있어야 한다")
    domains: list[ContentDomain] = []
    dlc_folder = ""
    for row in _require_rows(path, table, "_domains", {"_domain": str, "_bPerGame": bool}, {"_dlcFolder": str}):
        name = row["_domain"]
        if row["_bPerGame"] != ("_dlcFolder" in row) or (row["_bPerGame"] and dlc_folder):
            raise ConfigError(path, f"_domains 의 '{name}' — 게임마다 폴더를 나누는 줄(_bPerGame)은 하나이고 그 줄만 _dlcFolder 를 적는다")
        dlc_folder = row.get("_dlcFolder", dlc_folder)
        domains.append(ContentDomain(name, f"{name}/{GAME_NAME.lower()}" if row["_bPerGame"] else name))
    if not dlc_folder:
        raise ConfigError(path, "_domains 에 _bPerGame 줄이 없다")
    names = [kind.folder for kind in by_kind.values()] + [domain.name for domain in domains] + [dlc_folder]
    marks = [kind.domain for kind in by_kind.values() if kind.domain] + [domain.name for domain in domains] + [dlc_folder]
    if any(_DOMAIN_SHAPE.fullmatch(name) is None for name in names) or len(set(names)) != len(names) or len(set(marks)) != len(marks):
        raise ConfigError(path, f"종류 폴더 · 도메인 · DLC 이름은 서로 겹치지 않는 소문자 한 마디다: {names}")
    return ContentLayout(root_folder, tuple(by_kind[kind] for kind in KINDS), tuple(domains), dlc_folder, path)


@functools.lru_cache(maxsize=None)
def get_content_layout(root: Path) -> ContentLayout:
    """체크아웃 @p root 의 배치 표(프로세스마다 한 번 읽는다)."""
    return load_content_layout(root)


def _require_rows(path: Path, table: dict[str, object], key: str, required: dict[str, type], optional: dict[str, type] | None = None) -> list[dict]:
    """표의 목록 @p key 를 칸 이름 · 형식까지 확인해 돌려준다. 어기면 ConfigError."""
    rows = table.get(key)
    if not isinstance(rows, list):
        raise ConfigError(path, f"{key} 는 목록이어야 한다")
    allowed = required | (optional or {})
    for row in rows:
        if not isinstance(row, dict) or not set(required) <= set(row) <= set(allowed) or not all(isinstance(row[name], allowed[name]) for name in row):
            raise ConfigError(path, f"{key} 의 줄은 {' · '.join(allowed)} 칸이다: {row}")
    return rows


def load_domain_roles(root: Path) -> dict[str, str]:
    """
    역할 → 도메인 이름(`_parent` 줄은 `<부모 이름>/<마디>`)을 ROLES 순서로 돌려준다. 역할마다 한 번이고 빠지면 안 된다(폴백 없음).
    이름은 소문자 한 마디이고 이름끼리 · 콘텐츠 도메인과 겹치지 않는다. ImportSource 는 `_kindFolders` 의 source 줄 도메인이다. 어기면 ConfigError.
    """
    path = root / CONTENT_FOLDERS_FILE
    rows = require_table(path).get("_domainRoles")
    if not isinstance(rows, list):
        raise ConfigError(path, "_domainRoles 는 목록이어야 한다")
    layout = load_content_layout(root)
    by_role: dict[str, tuple[str, str]] = {IMPORT_SOURCE: ("", layout.source_domain)}
    for row in rows:
        keys = set(row) if isinstance(row, dict) else set()
        if keys not in ({"_role", "_domain"}, {"_role", "_parent", "_domain"}) or not all(isinstance(value, str) for value in row.values()):
            raise ConfigError(path, f"_domainRoles 의 줄은 _role · _domain(과 _parent) 글이다: {row}")
        role = row["_role"]
        if role not in ROLES or role in by_role:
            raise ConfigError(path, f"_domainRoles 의 _role '{role}' 는 {'/'.join(ROLES)} 가운데 하나이고 한 번씩이다(ImportSource 는 _kindFolders 의 source 줄)")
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
    content_marks = {layout.development_domain, layout.dlc_folder, *(domain.name for domain in layout.domains)}
    if len(set(names.values())) != len(names) or content_marks & set(names.values()):
        raise ConfigError(path, f"_domainRoles 의 도메인 이름이 겹친다: {names}")
    return names
