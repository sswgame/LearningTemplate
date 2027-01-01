"""
Scripts/common/content_layout.py

콘텐츠와 골든이 놓이는 자리 — 에셋 id 와 디스크 경로를 서로 바꾸고, 시나리오 · 골든 파일 이름을 읽는다.
"""

from __future__ import annotations

import functools
import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Mapping

from common.config_file import ConfigError, require_table
from common.project_constants import CONTENT_FOLDERS_FILE, DIR_RUNTIME_GAME_PRESET, GAME_NAME
from common.project_paths import get_project_root
from common.key_tables import GoldenMetaKey


# ------------------------------------------------------------------------------
# 콘텐츠 배치 표 `Config/Build/ContentFolders.json`(`_contentFolder` · `_platformFolder` · `_typeFolders` · `_domains`)와 역할 도메인 표(`_domainRoles`)를 읽고, 에셋 id 와 디스크 자리를 서로 바꾼다.
# 자리는 `Content/<도메인 폴더>/<종류 폴더>/<나머지>` 하나다. 도메인 폴더 하나가 자기 배포 콘텐츠(`resource`) · 임포트 원본(`raw`) · 개발 전용(`dev`)을 모두 갖는다.
#
#   Content/engine/resource/x            engine/x
#   Content/engine/dev/x                 dev/engine/x
#   Content/engine/raw/x                 raw/engine/x
#   Content/engine/raw/dev/x             raw/dev/engine/x          개발 전용 산출물의 원본
#   Content/game/<게임>/resource/x       game/x                    게임 폴더 이름은 게임 이름의 소문자이고 id 에는 나오지 않는다(언리얼 `/Game/`)
#   Content/game/<게임>/dlc/<이름>/resource/x   dlc/<이름>/x
#   Content/engine/platform/<플랫폼>/resource/x   engine/x 를 그 플랫폼에서만 덮는 파일. 도메인 폴더(DLC 도) 바로 아래에 두 마디가 끼고 나머지는 기본 경로와 같다.
#                                        제 id 가 없다 — `split_platform_path` 로 기본 경로를 얻어 그 id 를 묻는다(언리얼 `Platforms/<플랫폼>/Content`)
#
# 배치는 게임마다 하나다(`get_content_layout( root, game )`) — `game/…` · `dlc/…` id 는 그 게임 안에서만 뜻이 있다. 게임 목록은 `list_game_names` 이고,
# 게임을 주지 않으면 빌드가 고른 게임(`GAME_NAME`)이다. 경로만 보는 검사(check-content 의 자리 · 모양)는 모든 게임의 배치(`list_content_layouts`)로 본다.
# C++ `AssetPaths`(생성 헤더 `ContentRoots.gen.h`, `generators/config_headers.py`)와 같은 표 · 같은 규칙이다.
# ------------------------------------------------------------------------------
AUTHORED, SOURCE, DEVELOPMENT = "authored", "source", "development"
TYPES = (AUTHORED, SOURCE, DEVELOPMENT)   # 줄 순서 = C++ `ContentRootType` 열거 값
# 도메인 역할 = C++ `AssetDomainRole` 열거자 철자, 순서 = 열거 값. ImportSource 는 `_typeFolders` 의 source 줄 도메인이라 `_domainRoles` 에 적지 않는다.
SCRATCH, IMPORT_SOURCE, IMPORT_SCRATCH, AUTOMATION, AUTOSAVE = "Scratch", "ImportSource", "ImportScratch", "Automation", "Autosave"
SCENARIO_FIXTURE = "ScenarioFixture"
ROLES = (SCRATCH, IMPORT_SOURCE, IMPORT_SCRATCH, AUTOMATION, AUTOSAVE, SCENARIO_FIXTURE)
_FOLDER_SHAPE = re.compile(r"[A-Za-z_]+")
_DOMAIN_SHAPE = re.compile(r"[a-z]+")


@dataclass(frozen=True)
class ContentType:
    category: str     # TYPES 가운데 하나
    folder: str   # 도메인 폴더 아래 폴더(`resource` · `raw` · `dev`)
    domain: str   # id 앞에 붙는 마디(`raw` · `dev`). 사람이 적는 종류만 빈 글이다(맨 id)


@dataclass(frozen=True)
class ContentDomain:
    name: str     # id 의 도메인 마디(`engine` · `game`)
    folder: str   # 콘텐츠 뿌리 아래 폴더(`engine` · `game/hub`)


@dataclass(frozen=True)
class AssetIDParts:
    """에셋 id 하나를 가른 것(C++ `AssetPaths` 의 `ContentIDParts`)."""

    category: str            # TYPES 가운데 하나
    is_development: bool  # `dev/…` 이거나 그 원본(`raw/dev/…`)인가
    layer: str           # 도메인 이름. DLC 는 `dlc/<이름>`
    domain: str          # 종류 마디까지 붙은 앞부분(`engine` · `dev/engine` · `raw/dev/engine`)
    relative: str        # 도메인 아래(도메인 자신이면 빈 글, 받은 표기 그대로)


@dataclass(frozen=True)
class ContentLayout:
    """콘텐츠 배치 표 하나. 에셋 id ↔ 저장소 경로를 바꾸는 곳은 이 형식뿐이다."""

    root_folder: str                       # `Content`
    categories: tuple[ContentType, ...]         # TYPES 순서
    domains: tuple[ContentDomain, ...]
    game: ContentDomain                    # `domains` 가운데 게임마다 폴더가 나뉘는 줄(`_bPerGame`) — 이 배치의 게임 폴더(`game/hub`)
    dlc_folder: str                        # 게임 폴더 아래 DLC 의 부모 폴더 이름이자 id 첫 마디(`dlc`)
    platform_folder: str                   # 도메인 폴더 아래 플랫폼 전용 에셋의 부모 폴더 이름(`platform`)
    table_path: Path                       # 읽은 표 파일. 이 배치로 사실을 뽑는 색인이 판에 넣는다

    @functools.cached_property
    def source_domain(self) -> str:
        return self.categories[TYPES.index(SOURCE)].domain

    @functools.cached_property
    def development_domain(self) -> str:
        return self.categories[TYPES.index(DEVELOPMENT)].domain

    @property
    def reference_domains(self) -> tuple[str, ...]:
        """배포 · 개발 전용 에셋 id 의 첫 마디 전부. 도메인이 빠진 `dev/x` 도 끊긴 참조로 걸리게 첫 마디만 본다(C++ `AssetPaths::collectReferenceDomains`)."""
        return (*(domain.name for domain in self.domains), self.dlc_folder, self.development_domain)

    @property
    def dlc_parent(self) -> str:
        """콘텐츠 뿌리 아래 DLC 폴더들의 부모(`game/hub/dlc`)."""
        return f"{self.game.folder}/{self.dlc_folder}"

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
        category = SOURCE if is_source else DEVELOPMENT if is_development else AUTHORED
        return AssetIDParts(category, is_development, layer, "/".join(lowered[:position + count]), "/".join(segments[position + count:]))

    def _find_layer_folder(self, layer: str) -> str:
        head, _, name = layer.partition("/")
        return f"{self.dlc_parent}/{name}" if head == self.dlc_folder else next(domain.folder for domain in self.domains if domain.name == layer)

    def make_content_path(self, asset_id: str) -> str:
        """에셋 id(또는 도메인 이름)의 저장소 기준 경로 — C++ `AssetPaths::joinContentPath`. 자리가 없는 id 면 ValueError."""
        parts = self.split_asset_id(asset_id)
        if parts is None:
            raise ValueError(f"'{asset_id}' 는 콘텐츠 도메인({' · '.join(domain.name for domain in self.domains)} · {self.dlc_folder}/<이름>, 앞에 {self.source_domain}/ · {self.development_domain}/)의 에셋 id 가 아니다")
        folder = [self.root_folder, self._find_layer_folder(parts.layer), self.categories[TYPES.index(parts.category)].folder]
        if parts.category == SOURCE and parts.is_development:
            folder.append(self.development_domain)
        return "/".join([*folder, parts.relative] if parts.relative else folder)

    @functools.cached_property
    def _map_folder_id(self) -> dict[str, str | None]:
        return {}   # 폴더 → 에셋 id(`find_asset_id` 가 채운다)

    def find_asset_id(self, path: str) -> str | None:
        """저장소 기준 경로의 에셋 id — `make_content_path` 의 짝(C++ `AssetPaths::toContentAssetID`). 종류 폴더 밖이면 None(플랫폼이 덮는 파일도 — 기본 파일이 그 id 의 주인이다)."""
        # 파일의 id 는 폴더의 id + 이름이다. 커밋 훅이 경로 2 만 개를 여러 번 물어 폴더(약 1 천 개)마다 한 번만 푼다. 원본 폴더 바로 아래의 `dev` 만 이름이 아니라 종류 마디다
        folder, _, name = path.replace("\\", "/").rpartition("/")
        if folder not in self._map_folder_id:
            self._map_folder_id[folder] = self._parse_asset_id(folder)
        folder_id = self._map_folder_id[folder]
        return self._parse_asset_id(path) if folder_id is None or name.lower() == self.development_domain else f"{folder_id}/{name}"

    def _parse_asset_id(self, path: str) -> str | None:
        # 콘텐츠 뿌리 밖(저장소 파일의 절반 남짓)은 마디를 가르기 전에 거른다 — 커밋마다 저장소 파일 모두를 묻는 규칙이 둘이다(comment-refs · feature-refs)
        root_length = len(self.root_folder)
        if path[:root_length].lower() != self.root_folder.lower() or path[root_length:root_length + 1] not in ("/", "\\"):
            return None
        segments = path.replace("\\", "/").split("/")
        lowered = [segment.lower() for segment in segments]
        found = self._find_layer(lowered)
        if found is None:
            return None
        layer, position = found
        category = next((category for category in self.categories if lowered[position:position + 1] == [category.folder]), None)
        if category is None:
            return None
        position += 1
        head = [category.domain] if category.domain else []
        if category.category == SOURCE and lowered[position:position + 1] == [self.development_domain]:
            head.append(self.development_domain)
            position += 1
        return "/".join([*head, layer, *segments[position:]])

    def _find_layer(self, lowered: list[str]) -> tuple[str, int] | None:
        """저장소 기준 경로의 소문자 마디에서 도메인 이름과 도메인 폴더 다음 마디의 자리. 도메인 폴더 밖이면 None."""
        dlc = self.dlc_parent.split("/")
        if lowered[1:1 + len(dlc)] == dlc and len(lowered) > 1 + len(dlc):
            return f"{self.dlc_folder}/{lowered[1 + len(dlc)]}", 2 + len(dlc)
        found = next((domain for domain in self.domains if lowered[1:1 + domain.folder.count("/") + 1] == domain.folder.split("/")), None)
        return (found.name, 2 + found.folder.count("/")) if found is not None else None

    def split_platform_path(self, path: str) -> tuple[str, str] | None:
        """플랫폼이 덮는 파일(폴더)의 저장소 기준 경로를 (플랫폼 폴더 이름, 기본 경로)로 가른다. 덮는 자리가 아니면 None. 이름이 플랫폼 표에 있는지는 check-content 가 본다."""
        segments = path.replace("\\", "/").split("/")
        lowered = [segment.lower() for segment in segments]
        if self.platform_folder not in lowered or lowered[0] != self.root_folder.lower():
            return None
        found = self._find_layer(lowered)
        if found is None or lowered[found[1]] != self.platform_folder or len(segments) < found[1] + 2:
            return None
        return segments[found[1] + 1], "/".join([*segments[:found[1]], *segments[found[1] + 2:]])

    def make_platform_path(self, base_path: str, platform: str) -> str:
        """기본 경로 @p base_path 를 @p platform 에서 덮는 저장소 기준 경로 — `split_platform_path` 의 짝. 도메인 폴더 밖이면 ValueError."""
        segments = base_path.replace("\\", "/").split("/")
        found = self._find_layer([segment.lower() for segment in segments])
        if found is None:
            raise ValueError(f"'{base_path}' 는 콘텐츠 도메인 폴더 아래가 아니다")
        return "/".join([*segments[:found[1]], self.platform_folder, platform, *segments[found[1]:]])

    def find_base_asset_id(self, path: str) -> str | None:
        """`find_asset_id` 와 같되, 플랫폼이 덮는 파일이면 그것이 덮는 에셋의 id 다 — 바뀐 파일이 어느 에셋에 닿는지 물을 때 쓴다."""
        found = self.split_platform_path(path)
        return self.find_asset_id(path if found is None else found[1])

    def find_path_type(self, path: str) -> str | None:
        """저장소 기준 경로의 종류(TYPES). 종류 폴더 밖이면 None."""
        asset_id = self.find_asset_id(path)
        parts = self.split_asset_id(asset_id) if asset_id is not None else None
        return parts.category if parts is not None else None

    def is_asset_path(self, path: str) -> bool:
        """임포트 원본이 아닌 콘텐츠(배포 · 개발 전용) 파일의 저장소 기준 경로인가."""
        return self.find_path_type(path) in (AUTHORED, DEVELOPMENT)

    def list_layers(self, project_root: Path) -> list[str]:
        """id 의 도메인 이름 — 표의 도메인과 디스크에 있는 DLC(`dlc/<이름>`, 이름 차례)."""
        dlc_root = project_root / self.root_folder / self.dlc_parent
        list_dlc = sorted(folder.name for folder in dlc_root.iterdir() if folder.is_dir()) if dlc_root.is_dir() else []
        return [domain.name for domain in self.domains] + [f"{self.dlc_folder}/{name}" for name in list_dlc]

    def list_type_folders(self, project_root: Path, *categories: str) -> list[str]:
        """디스크에 있는 @p types 종류의 폴더(저장소 기준)를 도메인 차례로 낸다."""
        prefix = {content_type.category: content_type.domain + "/" if content_type.domain else "" for content_type in self.categories}
        list_folder = [self.make_content_path(prefix[category] + layer) for layer in self.list_layers(project_root) for category in categories]
        return [folder for folder in list_folder if (project_root / folder).is_dir()]


def list_game_names(root: Path) -> tuple[str, ...]:
    """게임 이름(이름 차례) — 게임 프리셋 `Config/Game/<게임>.json` 의 파일 줄기다. 게임을 더하는 곳은 프리셋과 콘텐츠 폴더뿐이고(짝은 check-content 가 본다) 이름 목록을 따로 적지 않는다."""
    return tuple(sorted(path.stem for path in (root / DIR_RUNTIME_GAME_PRESET).glob("*.json")))


def load_content_layout(root: Path, game: str = GAME_NAME) -> ContentLayout:
    """
    게임 @p game 의 배치 표를 읽는다. 종류마다 한 줄이고 도메인 마디는 authored 만 비며, 폴더 · 도메인 · DLC 이름은 서로 겹치지 않는 소문자 한 마디다
    (겹치면 디스크 경로 하나가 두 id 로 읽힌다). 어기면 ConfigError.
    """
    path = root / CONTENT_FOLDERS_FILE
    table = require_table(path)
    root_folder = table.get("_contentFolder")
    if not isinstance(root_folder, str) or _FOLDER_SHAPE.fullmatch(root_folder) is None:
        raise ConfigError(path, f"_contentFolder '{root_folder}' 는 영문 폴더 이름 한 마디다")
    by_type: dict[str, ContentType] = {}
    for row in _require_rows(path, table, "_typeFolders", {"_folder": str, "_type": str, "_domain": str}):
        category = ContentType(row["_type"], row["_folder"], row["_domain"])
        if category.category not in TYPES or category.category in by_type:
            raise ConfigError(path, f"_typeFolders 의 _type '{category.category}' 는 {'/'.join(TYPES)} 가운데 하나이고 한 번씩이다")
        if (category.category == AUTHORED) != (category.domain == "") or (category.domain and _DOMAIN_SHAPE.fullmatch(category.domain) is None):
            raise ConfigError(path, f"_typeFolders 의 _domain '{category.domain}' — authored 만 비고 나머지는 소문자 한 마디다")
        by_type[category.category] = category
    if set(by_type) != set(TYPES):
        raise ConfigError(path, f"_typeFolders 에 {'/'.join(TYPES)} 가 하나씩 있어야 한다")
    domains: list[ContentDomain] = []
    game_domain: ContentDomain | None = None
    dlc_folder = ""
    for row in _require_rows(path, table, "_domains", {"_domain": str, "_bPerGame": bool}, {"_dlcFolder": str}):
        name = row["_domain"]
        if row["_bPerGame"] != ("_dlcFolder" in row) or (row["_bPerGame"] and dlc_folder):
            raise ConfigError(path, f"_domains 의 '{name}' — 게임마다 폴더를 나누는 줄(_bPerGame)은 하나이고 그 줄만 _dlcFolder 를 적는다")
        dlc_folder = row.get("_dlcFolder", dlc_folder)
        domains.append(ContentDomain(name, f"{name}/{game.lower()}" if row["_bPerGame"] else name))
        if row["_bPerGame"]:
            game_domain = domains[-1]
    if game_domain is None:
        raise ConfigError(path, "_domains 에 _bPerGame 줄이 없다")
    platform_folder = table.get("_platformFolder")
    if not isinstance(platform_folder, str):
        raise ConfigError(path, f"_platformFolder '{platform_folder}' 는 폴더 이름 한 마디다")
    names = [category.folder for category in by_type.values()] + [domain.name for domain in domains] + [dlc_folder, platform_folder]
    marks = [category.domain for category in by_type.values() if category.domain] + [domain.name for domain in domains] + [dlc_folder]
    if any(_DOMAIN_SHAPE.fullmatch(name) is None for name in names) or len(set(names)) != len(names) or len(set(marks)) != len(marks):
        raise ConfigError(path, f"종류 폴더 · 도메인 · DLC · 플랫폼 폴더 이름은 서로 겹치지 않는 소문자 한 마디다: {names}")
    return ContentLayout(root_folder, tuple(by_type[category] for category in TYPES), tuple(domains), game_domain, dlc_folder, platform_folder, path)


@functools.lru_cache(maxsize=None)
def get_content_layout(root: Path, game: str = GAME_NAME) -> ContentLayout:
    """체크아웃 @p root 에서 게임 @p game 의 배치(프로세스마다 한 번 읽는다)."""
    return load_content_layout(root, game)


def list_content_layouts(root: Path) -> tuple[ContentLayout, ...]:
    """모든 게임(`list_game_names`)의 배치. 공용 도메인(engine · common · editor)의 경로는 어느 배치로 풀어도 같다."""
    return tuple(get_content_layout(root, game) for game in list_game_names(root))


def find_layout_of(path: str, list_layout: tuple[ContentLayout, ...]) -> tuple[ContentLayout, str] | None:
    """저장소 기준 경로 @p path 를 에셋 id 로 푸는 첫 배치와 그 id(플랫폼이 덮는 파일은 덮는 에셋의 id). 어느 게임의 종류 폴더도 아니면 None."""
    return next(((layout, asset_id) for layout in list_layout if (asset_id := layout.find_base_asset_id(path)) is not None), None)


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
    이름은 소문자 한 마디이고 이름끼리 · 콘텐츠 도메인과 겹치지 않는다. ImportSource 는 `_typeFolders` 의 source 줄 도메인이다. 어기면 ConfigError.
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
            raise ConfigError(path, f"_domainRoles 의 _role '{role}' 는 {'/'.join(ROLES)} 가운데 하나이고 한 번씩이다(ImportSource 는 _typeFolders 의 source 줄)")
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


# ------------------------------------------------------------------------------
# 시나리오 · 골든 파일 이름 규칙을 두는 한 곳. 엔진이 짓는 이름(`AutomationGoldenUtil::makeGoldenID`)을 스크립트가 읽을 때는 모두 여기를 쓴다.
#
#   골든 그림   저장소 `Test/Integration/Scenario/Fixtures/golden/<시나리오 폴더>/<Scenario name>.<골든 이름>.<백엔드 꼬리><플랫폼 꼬리>.ppm`
#               (Windows 는 플랫폼 꼬리가 빈 글). 엔진 id 는 픽스처 도메인(`ContentFolders.json` 의 ScenarioFixture 역할) 아래 `golden/<시나리오 폴더>/…` 다
#   기록 메타   같은 이름의 `.golden.json`(`AutomationGoldenUtil::makeMetaID`). `scenario` 칸이 그 골든을 쓴 시나리오의 에셋 id 다
#   시나리오    에셋 id `<시나리오 폴더>/<줄기>.scenario.xml`(`dev/<도메인>/automation/…` = 디스크 `Content/<도메인>/dev/automation/…`), 이름은 파일 속 `<Scenario name="…">`(파일 줄기와 다를 수 있다)
#
# 골든의 시나리오는 메타의 `scenario` 칸으로 고른다. 파일 이름 앞머리로 짐작하면 시나리오 이름을 바꿀 때 조용히 어긋난다. 칸이 없으면 오류다.
#
# 골든은 게임 콘텐츠가 아니라 테스트 기준이라 `Content/` 밖에 두고 팩에 굽지 않는다(언리얼 스크린샷 비교의 기준 그림도 프로젝트 `Test/` 아래다).
# ------------------------------------------------------------------------------
SCENARIO_SUFFIX = ".scenario.xml"
_SCENARIO_COMMENT = re.compile(r"<!--.*?-->", re.S)
_SCENARIO_WATCH_USE = re.compile(r'\bwatch="([^"]+)"')
_SCENARIO_COMMAND_LINE_USE = re.compile(r'\bline="([^"]+)"')
_SCENARIO_LOG_USE = re.compile(r'<(?:ExpectLog|AllowLog)\b[^>]*?\bid="([^"]*)"')
_SCENARIO_IMAGE_USE = re.compile(r"<ExpectImage\b([^>]*)", re.I)
_GOLDEN_ATTRIBUTE = re.compile(r"\bgolden\s*=\s*[\"']([^\"']+)[\"']", re.I)
_SCENARIO_STEP_USE = re.compile(r"<([A-Za-z]\w*)\b")
LAYOUT = get_content_layout(get_project_root())
#: 픽스처 도메인을 붙이는 소스 트리 폴더(C++ `kAutomationFixtureFolder` 와 같은 글)
FIXTURE_FOLDER = "Test/Integration/Scenario/Fixtures"
GOLDEN_FOLDER = "golden"
#: 골든의 저장소 뿌리. 그 아래는 시나리오의 에셋 id 폴더를 그대로 비춘다
GOLDEN_ROOT = f"{FIXTURE_FOLDER}/{GOLDEN_FOLDER}"
IMAGE_SUFFIX = ".ppm"
META_SUFFIX = ".golden.json"
#: 플랫폼 꼬리(`AutomationGoldenUtil::getPlatformTag`). 골든을 뜨는 플랫폼은 이 둘이다(Android · 웹은 아직 체인이 없다).
PLATFORM_SUFFIX = {"Windows": "", "Linux": ".linux"}
SCENARIO_NAME = re.compile(r"<Scenario\b[^>]*?\bname\s*=\s*[\"']([^\"']+)[\"']")
# 판정기 실패 줄(`AutomationEvaluator::evaluateImage`)은 `differs from its golden: <찍은 파일> vs <골든 id>: …` 꼴이다. 골든 id 는 소문자에 공백이 없고
# 찍은 파일 경로는 공백을 품을 수 있어 `vs` 앞은 짧게 잡는다. 이름 안의 `.ppm`(`ppmat_…`)에서 끊지 않게 `.ppm:` 까지 본다.
MISMATCH_LINE = re.compile(r"differs from its golden: (.+?) vs (\S+\.ppm):")
RECORDED_LINE = re.compile(r"no golden (\S+\.ppm) yet - recorded it now")


@dataclass(frozen=True)
class GoldenImageName:
    key: str           # 플랫폼 · 백엔드 꼬리를 뺀 앞(`<골든 폴더>/<시나리오>.<골든>`)
    backend_tag: str   # `dx12` · `vk` …
    platform: str      # PLATFORM_SUFFIX 의 열쇠


@functools.lru_cache(maxsize=None)
def _get_fixture_domain(root: Path) -> str:
    """픽스처 도메인 이름(표 `ContentFolders.json` 의 ScenarioFixture 줄). 표가 틀리면 ConfigError."""
    return load_domain_roles(root)[SCENARIO_FIXTURE]


def is_golden_path(path: str) -> bool:
    """저장소 경로가 골든 뿌리 아래인가."""
    return path.startswith(GOLDEN_ROOT + "/")


def make_golden_path(root: Path, golden_id: str) -> str | None:
    """엔진 골든 id(`<픽스처 도메인>/golden/…`)의 저장소 경로. 픽스처 도메인의 골든 폴더 밖이면 없음."""
    prefix = f"{_get_fixture_domain(root)}/{GOLDEN_FOLDER}/"
    return f"{GOLDEN_ROOT}/{golden_id[len(prefix):]}" if golden_id.startswith(prefix) else None


def make_golden_id(root: Path, golden_path: str) -> str | None:
    """골든 저장소 경로의 엔진 id. 골든 뿌리 밖이면 없음."""
    return f"{_get_fixture_domain(root)}/{golden_path[len(FIXTURE_FOLDER) + 1:]}" if is_golden_path(golden_path) else None


def make_golden_folder(scenario_path: str) -> str:
    """시나리오 저장소 경로의 골든 폴더 저장소 경로(`<GOLDEN_ROOT>/<에셋 id 의 폴더>`)."""
    return f"{GOLDEN_ROOT}/{_make_scenario_id(scenario_path).rpartition('/')[0]}"


def _make_scenario_id(scenario_path: str) -> str:
    """시나리오 저장소 경로의 에셋 id. 배포 · 개발 전용 콘텐츠 밖이면 ValueError."""
    if (asset_id := LAYOUT.find_asset_id(scenario_path)) is None or not LAYOUT.is_asset_path(scenario_path):
        raise ValueError(f"콘텐츠 뿌리 밖 시나리오다: {scenario_path}")
    return asset_id


def make_scenario_path(scenario_id: str) -> str:
    """시나리오 에셋 id 의 저장소 경로 — `_make_scenario_id` 의 짝이다."""
    return LAYOUT.make_content_path(scenario_id)


def find_editor_stage_id(root: Path, stage: str) -> str:
    """편집기 단계 이름의 시나리오 에셋 id. 편집기 묶음은 닿는 에셋에 따라 여러 도메인에 나뉘어 있어 디스크에서 찾는다. 하나로 정해지지 않으면 ValueError."""
    list_path = [f"{folder}/automation/engine/editor/{stage}{SCENARIO_SUFFIX}" for folder in LAYOUT.list_type_folders(root, DEVELOPMENT)]
    list_found = [path for path in list_path if (root / path).is_file()]
    if len(list_found) != 1:
        raise ValueError(f"편집기 단계 '{stage}' 의 시나리오가 하나가 아니다: {list_found or list_path}")
    return _make_scenario_id(list_found[0])


def parse_golden_image(path: str) -> GoldenImageName | None:
    """골든 그림 경로를 나눈다. `.ppm` 이 아니거나 백엔드 꼬리가 없으면 없음."""
    if not path.endswith(IMAGE_SUFFIX):
        return None
    stem = path[:-len(IMAGE_SUFFIX)]
    platform = next((name for name, suffix in PLATFORM_SUFFIX.items() if suffix and stem.endswith(suffix)), "Windows")
    stem = stem[:len(stem) - len(PLATFORM_SUFFIX[platform])]
    key, _, tag = stem.rpartition(".")
    return GoldenImageName(key, tag, platform) if key and tag else None


def make_meta_path(image_path: str) -> str:
    if not image_path.endswith(IMAGE_SUFFIX):
        raise ValueError(f"골든 그림이 아니다: {image_path}")
    return image_path[:-len(IMAGE_SUFFIX)] + META_SUFFIX


def read_scenario_name_text(text: str) -> str | None:
    """시나리오 글의 `<Scenario name>`. 없으면 없음(시나리오 읽기 검사가 잡는다)."""
    match = SCENARIO_NAME.search(text)
    return match.group(1) if match is not None else None


def find_unrecorded_goldens(root: Path, map_scenario_text: Mapping[str, str], list_golden: Iterable[str]) -> dict[str, list[str]]:
    """
    시나리오(에셋 id → 글) → Windows 골든이 덜 갖춰진 `<ExpectImage>` 의 골든 열쇠(`GoldenImageName.key`). 모두 갖춘 시나리오는 싣지 않는다.
    @p list_golden 은 추적하는 골든 저장소 경로다. 갖출 백엔드는 거기 나오는 꼬리 전부로 본다 — 백엔드 하나에서만 도는 시나리오도 덜 갖춘 쪽에 든다(부르는 쪽은 기록 실행에 남긴다).
    """
    map_tag: dict[str, set[str]] = {}
    for path in list_golden:
        image = parse_golden_image(path)
        if image is not None and image.platform == "Windows":
            map_tag.setdefault(image.key, set()).add(image.backend_tag)
    set_every_tag = set().union(*map_tag.values())
    map_missing: dict[str, list[str]] = {}
    for scenario, text in map_scenario_text.items():
        for attributes in _SCENARIO_IMAGE_USE.findall(_SCENARIO_COMMENT.sub(" ", text)):
            golden = _GOLDEN_ATTRIBUTE.search(attributes)
            file_name = f"{read_scenario_name_text(text)}.{golden.group(1) if golden is not None else ''}".lower()
            key = f"{make_golden_folder(make_scenario_path(scenario))}/{file_name}"
            if key not in map_tag or map_tag[key] != set_every_tag:
                map_missing.setdefault(scenario, []).append(key)
    return map_missing


@dataclass(frozen=True)
class ScenarioUses:
    """시나리오 글이 이름을 쓰는 자리의 글(나오는 차례, 되풀이 포함)."""

    watch: list[str]          # `watch="…"`(`<Expect>` · `<WaitUntil>`)
    command_line: list[str]   # `line="…"` 명령 줄 통째
    log_id: list[str]         # `<ExpectLog | AllowLog id="…">`
    step: list[str]           # 태그 이름(단계)


def find_scenario_uses(text: str) -> ScenarioUses:
    """린트 feature-refs 와 바뀐 시나리오 고르기가 함께 읽는 한 곳이다. 주석 안은 쓰는 것이 아니다."""
    plain = _SCENARIO_COMMENT.sub(" ", text)
    return ScenarioUses(_SCENARIO_WATCH_USE.findall(plain), _SCENARIO_COMMAND_LINE_USE.findall(plain),
                        _SCENARIO_LOG_USE.findall(plain), _SCENARIO_STEP_USE.findall(plain))


class GoldenMetaError(ValueError):
    """골든 메타가 없거나 시나리오를 선언하지 않았다(폴백 없이 멈춘다)."""


def read_meta_scenario(meta_text: str, meta_path: str) -> str:
    """메타 글의 `scenario` 칸(시나리오 에셋 id). 글이 JSON 이 아니거나 칸이 비면 GoldenMetaError."""
    try:
        value = json.loads(meta_text).get(GoldenMetaKey.scenario)
    except (ValueError, AttributeError) as problem:
        raise GoldenMetaError(f"{meta_path}: 골든 메타를 읽지 못했다 - {problem}") from problem
    if not isinstance(value, str) or not value:
        raise GoldenMetaError(f"{meta_path}: 골든 메타에 시나리오 칸 '{GoldenMetaKey.scenario}' 가 없다 - 기록 실행으로 다시 뜨거나 그 칸을 적는다")
    return value


def read_golden_scenario_id(root: Path, golden_path: str) -> str:
    """골든(그림 · 메타) 저장소 경로의 시나리오 에셋 id — 그 메타의 `scenario` 칸이다. 메타가 없거나 칸이 없으면 GoldenMetaError."""
    meta_path = golden_path if golden_path.endswith(META_SUFFIX) else make_meta_path(golden_path)
    if not (root / meta_path).is_file():
        raise GoldenMetaError(f"{meta_path}: 골든 메타가 없다 - 메타의 '{GoldenMetaKey.scenario}' 칸이 골든의 시나리오를 정한다")
    return read_meta_scenario((root / meta_path).read_text(encoding="utf-8"), meta_path)


def find_golden_scenario(root: Path, golden_path: str) -> str:
    """골든 저장소 경로의 시나리오 저장소 경로(`make_scenario_path`). 메타가 시나리오를 선언하지 않거나 그 시나리오 파일이 없으면 GoldenMetaError."""
    scenario = make_scenario_path(read_golden_scenario_id(root, golden_path))
    if not (root / scenario).is_file():
        raise GoldenMetaError(f"{golden_path}: 메타가 가리키는 시나리오 {scenario} 가 없다 - 시나리오를 옮겼으면 move-asset 으로 옮긴다")
    return scenario


def parse_mismatched_goldens(text: str) -> set[str]:
    """실행 출력 · 로그에서 허용치를 넘어 진 골든 id(엔진 id — 저장소 경로는 `make_golden_path`)."""
    return {golden for _, golden in MISMATCH_LINE.findall(text)}


def parse_mismatched_shots(text: str) -> dict[str, str]:
    """실행 출력 · 로그에서 진 골든 id → 그때 찍은 그림 파일(시나리오의 `file`, 실행 폴더 기준)."""
    return {golden: shot for shot, golden in MISMATCH_LINE.findall(text)}


def parse_recorded_goldens(text: str) -> set[str]:
    """실행 출력 · 로그에서 `-scenario-record-missing-golden` 이 새로 쓴 골든 id(엔진 id)."""
    return set(RECORDED_LINE.findall(text))
