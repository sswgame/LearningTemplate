"""
Scripts/refactor/migrate_content_layout.py

Content 배치 재설계 L7(일회용 이전 명령): playground 팩 하나(`Content/game/playground/`)가 품은 게임 서른 개를 게임마다 팩(`Content/game/<게임>/`)으로 나눈다.
Lyra 의 GameFeature 플러그인이 제 Content 뿌리를 갖는 것과 같은 꼴이다. 낸 팩이 없어 리다이렉트 · 호환 줄은 두지 않는다.

  py -3 -m Scripts migrate-content-layout --plan                    # 배정 · 충돌 · 같음 검사 예측만 찍는다
  py -3 -m Scripts migrate-content-layout --apply                   # 옮기고 경로를 고친 뒤 같음 검사를 다시 한다(어긋나면 1)
  py -3 -m Scripts migrate-content-layout --clean-legacy-derived    # 옛 산출물(Derived/Imported/game/playground · 옛 자리 산출물 · 스탬프)을 지운다
  py -3 -m Scripts migrate-content-layout --clean-legacy-derived --dry-run   # 지울 것만 찍는다

옛 자리 산출물은 임포트 산출물을 파생 뿌리(`Derived/Imported/`, id `imported/`)로 옮기기 전에 쓴 추적 안 된 파일이다. 쿠커는 그것을 사람이 적는 파일로 모아
정체성 없음(PackCookNoIdentity)으로 지고, 기동 색인은 MissingMeta · MissingHeader 를 남긴다. 거두는 것(추적하지 않는 파일만, `git ls-files --others --exclude-standard`):
  Content/**/{models,textures,heightfields,outfitatlases,visemes}/**   옛 산출물 자리(곁 파일 .bonelod.xml · .mirrortable.xml 은 사람이 쓴 것이라 뺀다)
  Content/**/voice/import.stamp                                     옛 립싱크 스탬프
  Content_Raw/**/import.stamp · Content_Raw/**/import.*.stamp       옛 임포트 스탬프(장부는 파생 뿌리로 옮겼다)

차례:
  P0 지문 — GUID 를 가진 파일마다 내용 해시(원본은 .meta 와 함께). 옮긴 뒤의 해시는 같은 경로 고치기를 옛 글에 적용한 값이어야 한다.
  P1 이동 — 파일 단위로 옮기고 git add 한다(git 이 내용으로 이름 바꾸기를 따라간다).
  P2 곁 파일 — `.meta` 는 원본과 같은 자리로.
  P3 팩 뿌리 · 매니페스트 — `playground.pack.xml` 은 허브 팩(`game/hub/hub.pack.xml`)이 되고 게임 팩들을 의존으로 적는다.
     런타임(MinigameSubsystem · GameSettings)은 게임 프리셋의 팩 루트 하나만 읽으므로 데이터 줄은 허브 매니페스트에 남는다(GUID 는 어느 팩에 있든 색인이 푼다).
  P4 경로 고치기 — 추적 글 파일 속 `game/playground/…`(원본 `raw/` · 산출물 `imported/` · 디스크 `Content/` 꼴 포함)를 새 자리로. 시나리오 이름(`game.playground.*`)과
     골든 이름은 그대로라 골든을 다시 뜨지 않는다.
  P5 다시 임포트 — 옮긴 원본 수와 다시 임포트할 명령을 찍는다(산출물은 커밋하지 않는다).

배정 규칙(사용자 결정 2026-12-06):
  - 게임 폴더(`<게임>/…`)는 그 게임 팩. `kitdemo_*` 는 `kitdemos` 한 팩, `testbed` · `localplayers` 는 `testbed`(자동화 · 편집기 전용) 팩, `hub` 는 허브 팩.
  - 두 게임 이상이 쓰는 것은 `common/<형식>/…`. 허브(모든 게임을 의존으로 둔다)와 testbed(자동화 전용)가 쓰는 것은 세지 않는다. common 이 가리키는 것도 common 으로 간다.
  - 팩 뿌리 경로로 읽는 데이터(`data` · `audio` · `layers` · `input`)는 허브 팩. 매니페스트가 소유를 적은 줄(`owner`)은 그 소유의 팩.
  - 미니게임 정의는 소유의 팩, 시나리오는 첫 맵의 팩(없으면 testbed), 골든은 제 시나리오를 따른다.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath

from common.command import Command, ScriptContext
from common.exit_code import ExitCode
from common.git import list_tracked_files, run_git_or_raise
from common.golden_names import GOLDEN_FOLDER, SCENARIO_NAME, SCENARIO_SUFFIX, find_golden_scenario
from assets.asset_guid import META_EXTENSION, parse_meta

OLD_PACK = "game/playground"
CONTENT, CONTENT_RAW = "Content", "Content_Raw"
HUB, TESTBED, KITDEMOS, COMMON = "hub", "testbed", "kitdemos", "common"
TEST_BED_OWNERS = frozenset({"testbed", "localplayers"})
KIT_DEMO_PREFIX = "kitdemo_"
AUTOMATION = "automation"
MINIGAMES = "minigames"
# 팩 뿌리 아래 형식 폴더 — 이 이름이 아닌 첫 마디는 소유(게임) 폴더다.
ROOT_TYPE_FOLDERS = frozenset({AUTOMATION, "audio", "data", "heightfields", "input", "layers", "materials", MINIGAMES, "models", "pipeline", "prefabs", "shaders", "textures"})
# 런타임 · 쿠커가 게임 팩 뿌리에서 경로로 읽는 형식 폴더 — 허브 팩에 남긴다(ContentFolders.json `_packRoot` 설명).
HUB_ROOT_FOLDERS = frozenset({"data", "audio", "layers", "input"})
OLD_MANIFEST = "playground.pack.xml"
MANIFEST_SUFFIX = ".pack.xml"
SCENE_SUFFIX = ".scene.xml"

HEADER = re.compile(r'<\?asset guid="([0-9a-f]{32})"')
GUID_TOKEN = re.compile(r"(?<![0-9A-Za-z])[0-9a-f]{32}(?![0-9A-Za-z])")
PATH_TOKEN = re.compile(r"(?<![A-Za-z0-9_.\-])(?P<lead>Content_Raw/|Content/|Derived/Imported/|raw/|imported/)?game/playground(?![A-Za-z0-9_\-])(?P<rest>(?:/[A-Za-z0-9_.*\-]+)*)(?P<slash>/?)")
RAW_PREFIXES = ("Content_Raw/", "raw/")
IMPORTED_PREFIXES = ("Derived/Imported/", "imported/")
DEPENDS_LINE = re.compile(r'^(?P<indent>[ \t]*)<Depends pack="[^"]*"/>(?P<eol>\r?\n)', re.MULTILINE)

# 경로를 고치는 추적 글 파일의 자리. 이 스크립트 · 그 테스트는 옛 경로를 적으려고 있어 빼고, 기준선 표는 린트 `--ratchet` 이 고친다.
REWRITE_ROOTS = (CONTENT + "/", CONTENT_RAW + "/", "Source/", "Test/", "Scripts/", "Config/", "cmake/", "docs/agents/", ".claude/", "Tools/")
REWRITE_ROOT_FILES = ("CMakeLists.txt", ".gitignore", "CLAUDE.md", "AGENTS.md")
REWRITE_SKIP = ("Scripts/refactor/migrate_content_layout.py", "Scripts/refactor/tests/test_migrate_content_layout.py", "Config/Rules/Lint/AssetsBaseline.json")
BINARY_SUFFIXES = (".ppm", ".png", ".dds", ".glb", ".bin", ".wav", ".ogg", ".jpg", ".exr", ".hdr", ".ttf", ".otf", ".ktx", ".layerweights", ".mesh", ".anim")


# ---------------------------------------------------------------------------------------------------------------------------------------------
# 배정(순수 함수 — 테스트가 저장소 없이 부른다)
# ---------------------------------------------------------------------------------------------------------------------------------------------

def owner_pack(owner: str) -> str:
    """소유 폴더 이름의 새 팩."""
    if owner.startswith(KIT_DEMO_PREFIX):
        return KITDEMOS
    if owner in TEST_BED_OWNERS:
        return TESTBED
    return owner


def split_sub(rel: str) -> list[str]:
    """`game/playground/<…>` 의 팩 안 마디들."""
    assert rel.startswith(OLD_PACK + "/"), rel
    return rel[len(OLD_PACK) + 1:].split("/")


def is_owner_head(head: str, is_last: bool) -> bool:
    return not is_last and head not in ROOT_TYPE_FOLDERS


def make_new_rel(rel: str, pack: str) -> str:
    """옛 `game/playground/…` 를 팩 @p pack(`common` 이면 공용 도메인)의 자리로. 소유 폴더는 떼고(그 팩 뿌리가 곧 소유다) 형식 폴더부터 잇는다."""
    parts = split_sub(rel)
    if len(parts) == 1:
        name = f"{HUB}{MANIFEST_SUFFIX}" if parts[0] == OLD_MANIFEST else parts[0]
        return f"game/{pack}/{name}"
    body = parts[1:] if is_owner_head(parts[0], False) else parts
    return "/".join([COMMON if pack == COMMON else f"game/{pack}", *body])


@dataclass
class Item:
    """옮길 파일 하나(원본은 .meta 를 곁에 둔다)."""
    root: str                                  # Content | Content_Raw
    rel: str                                   # 뿌리 아래 경로(game/playground/…)
    guids: tuple[str, ...] = ()                # 제 GUID(원본은 산출물 GUID 도)
    has_meta: bool = False
    text: str | None = None                    # 글 파일이면 그 글
    meta_text: str | None = None               # .meta 글(머티리얼 리맵이 `guid:` 로 가리킨다)
    refs: set[str] = field(default_factory=set)        # 이 파일이 가리키는 항목 키
    referrers: set[str] = field(default_factory=set)   # 이 파일을 가리키는 항목 키(옮기는 것만)

    @property
    def key(self) -> str:
        return f"{self.root}/{self.rel}"

    @property
    def parts(self) -> list[str]:
        return split_sub(self.rel)


def assign_packs(items: dict[str, Item], manifest_owner: dict[str, str]) -> tuple[dict[str, str], list[str]]:
    """항목 키 → 새 팩(`common` 포함). @p manifest_owner 는 GUID → 매니페스트 줄의 소유. 정하지 못한 까닭 목록도 돌려준다."""
    pack: dict[str, str] = {}
    issues: list[str] = []
    owner_heads = {item.parts[0] for item in items.values() if is_owner_head(item.parts[0], len(item.parts) == 1)}

    def owner_name_pack(name: str) -> str | None:
        if name in owner_heads or name.startswith(KIT_DEMO_PREFIX) or name in TEST_BED_OWNERS:
            return owner_pack(name)
        head = next((h for h in sorted(owner_heads, key=len, reverse=True) if name.startswith(h + "_")), None)
        return owner_pack(head) if head is not None else None

    def first_scene_pack(item: Item) -> str | None:
        text = item.text or ""

        def position(key: str) -> int:
            found = text.find(items[key].rel)
            return found if found >= 0 else len(text)

        for ref in sorted(item.refs, key=lambda key: (position(key), key)):
            target = items[ref]
            if target.rel.endswith(SCENE_SUFFIX) and is_owner_head(target.parts[0], len(target.parts) == 1):
                return owner_pack(target.parts[0])
        return None

    # 1) 자리로 정해지는 것
    pending: list[Item] = []
    for item in items.values():
        parts = item.parts
        head = parts[0]
        owned = next((manifest_owner[g] for g in item.guids if g in manifest_owner), None)
        if len(parts) == 1:
            pack[item.key] = HUB
        elif is_owner_head(head, False):
            pack[item.key] = owner_pack(head)
        elif owned:
            found = owner_name_pack(owned)
            if found is None:
                pending.append(item)   # 폴더 없는 소유(cardtable · smoketest) — 맵으로 정한다
            else:
                pack[item.key] = found
        elif head in HUB_ROOT_FOLDERS:
            pack[item.key] = HUB
        else:
            pending.append(item)

    # 2) 미니게임 정의 · 시나리오는 맵의 팩
    rest: list[Item] = []
    for item in pending:
        if head_is(item, MINIGAMES) or item.rel.endswith(SCENARIO_SUFFIX):
            found = first_scene_pack(item)
            pack[item.key] = found if found is not None else (TESTBED if item.rel.endswith(SCENARIO_SUFFIX) else HUB)
        else:
            rest.append(item)

    # 3) 골든은 제 시나리오, 그 밖의 자동화 파일은 가리키는 시나리오들의 팩(갈리면 testbed)
    scenario_files = [i.key for i in items.values() if i.rel.endswith(SCENARIO_SUFFIX)]
    scenario_names = {i.key: n for i in items.values() if i.rel.endswith(SCENARIO_SUFFIX) and (n := read_name(i.text)) is not None}
    others: list[Item] = []
    for item in rest:
        if head_is(item, AUTOMATION):
            if f"/{GOLDEN_FOLDER}/" in item.key:
                owner = find_golden_scenario(item.key, scenario_files, scenario_names)
                if owner is None:
                    issues.append(f"골든의 시나리오를 찾지 못했다: {item.key}")
                pack[item.key] = pack.get(owner, TESTBED) if owner else TESTBED
            else:
                users = {pack.get(r) for r in item.referrers if items[r].rel.endswith(SCENARIO_SUFFIX)} - {None}
                pack[item.key] = users.pop() if len(users) == 1 else TESTBED
        else:
            others.append(item)

    # 4) 형식 폴더의 나머지는 쓰는 게임으로 — 고정점까지(가리키는 쪽의 팩이 정해져야 한다)
    for _ in range(len(others) + 1):
        changed = False
        for item in others:
            users = game_users(item, items, pack)
            if len(users) >= 2:
                choice = COMMON
            elif len(users) == 1:
                choice = next(iter(users))
            elif any(pack.get(r) == HUB for r in item.referrers):
                choice = HUB
            elif item.referrers and all(pack.get(r) == TESTBED for r in item.referrers):
                choice = TESTBED
            else:
                choice = HUB
            if pack.get(item.key) != choice:
                pack[item.key] = choice
                changed = True
        if not changed:
            break

    # 5) 다른 게임이 쓰는 게임 파일은 common, common 이 가리키는 것도 common
    for _ in range(len(items) + 1):
        changed = False
        for item in items.values():
            if pack[item.key] in (COMMON, HUB, TESTBED) or head_is(item, AUTOMATION) or len(item.parts) == 1:
                continue
            users = game_users(item, items, pack)
            by_common = any(pack.get(r) == COMMON for r in item.referrers)
            if (users - {pack[item.key]}) or by_common:
                if head_is(item, *HUB_ROOT_FOLDERS) or head_is(item, MINIGAMES):
                    issues.append(f"팩 뿌리 경로로 읽는 파일을 다른 게임 · common 이 가리킨다(옮기지 않음): {item.key}")
                    continue
                pack[item.key] = COMMON
                changed = True
        if not changed:
            break
    return pack, issues


def head_is(item: Item, *heads: str) -> bool:
    parts = item.parts
    return len(parts) > 1 and parts[0] in heads


def game_users(item: Item, items: dict[str, Item], pack: dict[str, str]) -> set[str]:
    """@p item 을 가리키는 게임 팩(허브 · testbed 는 세지 않는다 — 허브는 모든 게임을 의존으로 두고 testbed 는 자동화 전용이다)."""
    return {p for r in item.referrers if (p := pack.get(r)) is not None and p not in (HUB, TESTBED)}


def read_name(text: str | None) -> str | None:
    match = SCENARIO_NAME.search(text or "")
    return match.group(1) if match else None


# ---------------------------------------------------------------------------------------------------------------------------------------------
# 경로 고치기
# ---------------------------------------------------------------------------------------------------------------------------------------------

def make_folder_map(file_map: dict[str, str]) -> dict[str, str | None]:
    """옛 폴더 → 새 폴더. 그 아래 파일이 모두 같은 새 폴더로 갔을 때만 값이 있고, 갈렸으면 None."""
    folder_map: dict[str, str | None] = {}
    for old, new in file_map.items():
        old_parts, new_parts = old.split("/"), new.split("/")
        for depth in range(2, len(old_parts)):
            suffix = old_parts[depth:]
            if new_parts[len(new_parts) - len(suffix):] != suffix:
                candidate = None
            else:
                candidate = "/".join(new_parts[:len(new_parts) - len(suffix)])
            folder = "/".join(old_parts[:depth])
            if folder in folder_map and folder_map[folder] != candidate:
                folder_map[folder] = None
            else:
                folder_map.setdefault(folder, candidate)
    return folder_map


def estimate_new_rel(rel: str, owners: frozenset[str]) -> str:
    """파일이 없는 경로(테스트의 가짜 경로 · 지운 파일 · glob)는 첫 마디로 짐작한다: 있는 소유 폴더(@p owners)면 그 팩, 아니면 허브의 형식 폴더."""
    parts = split_sub(rel)
    if parts[0] == OLD_MANIFEST:
        return f"game/{HUB}/{HUB}{MANIFEST_SUFFIX}"
    if parts[0] in owners or parts[0].startswith(KIT_DEMO_PREFIX) or parts[0] in TEST_BED_OWNERS:
        return make_new_rel(rel, owner_pack(parts[0])) if len(parts) > 1 else f"game/{owner_pack(parts[0])}"
    return "/".join([f"game/{HUB}", *parts])


def collect_owner_heads(folders: dict[str, str | None]) -> frozenset[str]:
    """폴더 표에서 팩 바로 아래 소유 폴더 이름들(형식 폴더는 뺀다)."""
    return frozenset(folder.split("/")[2] for folder in folders if folder.count("/") == 2) - ROOT_TYPE_FOLDERS


@dataclass
class PathMaps:
    authored: dict[str, str]
    raw: dict[str, str]
    authored_folders: dict[str, str | None]
    raw_folders: dict[str, str | None]
    raw_stems: list[tuple[str, str]]   # (옛 원본 줄기, 새 줄기) — 긴 것부터. 산출물 id 는 `imported/<원본 줄기>[.…|/…]` 다
    owners: frozenset[str]             # 옛 팩의 소유 폴더 이름(짐작이 형식 폴더와 가른다)

    @staticmethod
    def make(authored: dict[str, str], raw: dict[str, str]) -> PathMaps:
        stems = sorted(((old.rsplit(".", 1)[0], new.rsplit(".", 1)[0]) for old, new in raw.items() if not old.endswith(META_EXTENSION) and "." in old.rsplit("/", 1)[-1]),
                       key=lambda pair: len(pair[0]), reverse=True)
        authored_folders, raw_folders = make_folder_map(authored), make_folder_map(raw)
        return PathMaps(authored, raw, authored_folders, raw_folders, stems, collect_owner_heads(authored_folders) | collect_owner_heads(raw_folders))


@dataclass
class RewriteResult:
    text: str
    count: int = 0
    estimated: list[str] = field(default_factory=list)


def map_path(rel: str, files: dict[str, str], folders: dict[str, str | None], owners: frozenset[str], result: RewriteResult) -> str:
    if rel == OLD_PACK:
        return f"game/{HUB}"
    if rel in files:
        return files[rel]
    if rel.startswith(OLD_PACK + "/*"):
        return "game" + rel[len(OLD_PACK):]   # 소유 폴더마다 고르던 glob 은 이제 게임 팩마다 고른다
    stem = rel.rstrip(".")
    if stem + SCENARIO_SUFFIX in files:   # 글 속 시나리오는 파일 줄기(`…/automation/fog`)로 적는다
        return files[stem + SCENARIO_SUFFIX][:-len(SCENARIO_SUFFIX)] + rel[len(stem):]
    star = rel.find("*")
    head = rel if star < 0 else rel[:star].rsplit("/", 1)[0]
    tail = "" if star < 0 else rel[len(head):]
    probe = head
    while probe.count("/") >= 2:
        mapped = folders.get(probe)
        if mapped is not None:
            return mapped + head[len(probe):] + tail
        if probe in folders:   # 갈린 폴더 — 그 아래 경로가 파일로 맞지 않으면 짐작한다
            break
        probe = probe.rsplit("/", 1)[0]
    result.estimated.append(rel)
    return estimate_new_rel(head, owners) + tail if head != OLD_PACK else f"game/{HUB}" + tail


def map_imported(rel: str, maps: PathMaps, result: RewriteResult) -> str:
    for old_stem, new_stem in maps.raw_stems:
        if rel == old_stem or rel.startswith(old_stem + ".") or rel.startswith(old_stem + "/"):
            return new_stem + rel[len(old_stem):]
    return map_path(rel, maps.raw, maps.raw_folders, maps.owners, result)


def rewrite_text(text: str, maps: PathMaps) -> RewriteResult:
    """글 속 옛 팩 경로를 새 자리로 바꾼다. 앞 글자가 낱말 글자면 다른 낱말이라 두지 않는다."""
    result = RewriteResult(text)

    def replace(match: re.Match[str]) -> str:
        lead = match.group("lead") or ""
        rel = OLD_PACK + match.group("rest")
        if lead in RAW_PREFIXES:
            new = map_path(rel, maps.raw, maps.raw_folders, maps.owners, result)
        elif lead in IMPORTED_PREFIXES:
            new = map_imported(rel, maps, result)
        else:
            new = map_path(rel, maps.authored, maps.authored_folders, maps.owners, result)
        result.count += 1
        return lead + new + match.group("slash")

    result.text = PATH_TOKEN.sub(replace, text)
    return result


def add_pack_dependencies(manifest_text: str, list_pack: list[str]) -> str:
    """허브 매니페스트의 `<Depends pack="common"/>` 뒤에 게임 팩 의존 줄을 더한다(줄 끝 · 들여쓰기는 그 줄을 따른다)."""
    match = DEPENDS_LINE.search(manifest_text)
    if match is None:
        raise RuntimeError("허브 매니페스트에 <Depends> 줄이 없다 — 어디에 더할지 모른다")
    lines = "".join(f'{match.group("indent")}<Depends pack="game/{pack}"/>{match.group("eol")}' for pack in list_pack)
    return manifest_text[:match.end()] + lines + manifest_text[match.end():]


# ---------------------------------------------------------------------------------------------------------------------------------------------
# 저장소 읽기
# ---------------------------------------------------------------------------------------------------------------------------------------------

def read_text(path: Path) -> str | None:
    if path.name.lower().endswith(BINARY_SUFFIXES):
        return None
    data = path.read_bytes()
    if b"\0" in data[:4096]:
        return None
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def hash_bytes(*blobs: bytes) -> str:
    digest = hashlib.sha256()
    for blob in blobs:
        digest.update(len(blob).to_bytes(8, "little"))
        digest.update(blob)
    return digest.hexdigest()


def collect_items(root: Path) -> dict[str, Item]:
    items: dict[str, Item] = {}
    tracked = set(list_tracked_files(root, f"{CONTENT}/{OLD_PACK}", f"{CONTENT_RAW}/{OLD_PACK}"))
    for path in sorted(tracked):
        if path.endswith(META_EXTENSION) and path[:-len(META_EXTENSION)] in tracked:
            continue   # 곁 파일 — 원본과 함께 옮긴다
        top, rel = path.split("/", 1)
        item = Item(top, rel, has_meta=path + META_EXTENSION in tracked)
        item.text = read_text(root / path)
        guids: list[str] = []
        if item.text is not None and (header := HEADER.search(item.text[:512])):
            guids.append(header.group(1))
        if item.has_meta:
            item.meta_text = (root / (path + META_EXTENSION)).read_text(encoding="utf-8")
            meta = parse_meta(item.meta_text)
            if meta is None:
                raise RuntimeError(f"{path}{META_EXTENSION} 를 읽지 못했다")
            guids.append(meta[0])
            guids += [guid for _, guid in meta[3]]
        item.guids = tuple(guids)
        items[item.key] = item
    return items


def find_ref_keys(text: str, guid_owner: dict[str, str], authored_index: dict[str, list[str]], raw_index: dict[str, list[str]], raw_stems: list[str]) -> set[str]:
    """글 @p text 가 가리키는 옮길 항목 키(GUID · 경로)."""
    found = {guid_owner[g] for g in GUID_TOKEN.findall(text) if g in guid_owner}
    for match in PATH_TOKEN.finditer(text):
        lead = match.group("lead") or ""
        rel = (OLD_PACK + match.group("rest")).split("*", 1)[0].rstrip("/")
        if lead in IMPORTED_PREFIXES:
            stem = next((old for old in raw_stems if rel == old or rel.startswith(old + ".") or rel.startswith(old + "/")), None)
            found |= set(raw_index.get(stem, [])) if stem is not None else set()
            continue
        index = raw_index if lead in RAW_PREFIXES else authored_index
        found |= set(index.get(rel, []))
    return found


def link_references(items: dict[str, Item]) -> None:
    """항목끼리의 참조(GUID · 경로)를 잇는다 — `refs` · `referrers`."""
    guid_owner = {g: item.key for item in items.values() for g in item.guids}
    authored_index: dict[str, list[str]] = {}
    raw_index: dict[str, list[str]] = {}
    for item in items.values():
        index = raw_index if item.root == CONTENT_RAW else authored_index
        parts = item.rel.split("/")
        for depth in range(3, len(parts) + 1):
            index.setdefault("/".join(parts[:depth]), []).append(item.key)
        if item.root == CONTENT_RAW and "." in parts[-1]:
            raw_index.setdefault(item.rel.rsplit(".", 1)[0], []).append(item.key)
    raw_stems = sorted({item.rel.rsplit(".", 1)[0] for item in items.values() if item.root == CONTENT_RAW and "." in item.rel.rsplit("/", 1)[-1]}, key=len, reverse=True)
    for item in items.values():
        if item.rel.endswith(OLD_MANIFEST):
            continue   # 매니페스트는 모든 데이터를 적는다 — 쓰는 게임을 세지 않는다
        text = "\n".join(t for t in (item.text, item.meta_text) if t is not None)
        item.refs = find_ref_keys(text, guid_owner, authored_index, raw_index, raw_stems) - {item.key}
        for ref in item.refs:
            items[ref].referrers.add(item.key)


def read_manifest_owners(items: dict[str, Item]) -> dict[str, str]:
    manifest = items.get(f"{CONTENT}/{OLD_PACK}/{OLD_MANIFEST}")
    if manifest is None or manifest.text is None:
        raise RuntimeError(f"{CONTENT}/{OLD_PACK}/{OLD_MANIFEST} 가 없다 — 이미 옮겼는가")
    owners: dict[str, str] = {}
    for match in re.finditer(r'<Data kind="[^"]*" owner="([^"]+)" asset="([0-9a-f]{32})"', manifest.text):
        owners[match.group(2)] = match.group(1)
    return owners


def list_rewrite_files(root: Path) -> list[str]:
    listed = list_tracked_files(root)
    return [p for p in listed if (p.startswith(REWRITE_ROOTS) or p in REWRITE_ROOT_FILES) and p not in REWRITE_SKIP and not p.lower().endswith(BINARY_SUFFIXES)]


def collect_scenario_names(root: Path) -> list[str]:
    names = []
    for path in list_tracked_files(root, CONTENT):
        if path.endswith(SCENARIO_SUFFIX):
            name = read_name((root / path).read_text(encoding="utf-8", errors="replace"))
            if name:
                names.append(name)
    return sorted(names)


# ---------------------------------------------------------------------------------------------------------------------------------------------
# 계획
# ---------------------------------------------------------------------------------------------------------------------------------------------

@dataclass
class Plan:
    items: dict[str, Item]
    pack: dict[str, str]
    moves: list[tuple[str, str]]                # (옛 저장소 경로, 새 저장소 경로) — .meta 포함
    maps: PathMaps
    issues: list[str]
    digest_before: dict[str, tuple[str, str]]   # GUID → (옛 팩, 해시)
    expected_after: dict[str, tuple[str, str]]       # GUID → (새 팩, 옮기고 고친 뒤 해시)
    manifest_text: str
    list_pack: list[str]
    others: dict[str, str]                           # 옮기지 않는 팩의 GUID 글 파일 → GUID


def pack_of(content_rel: str) -> str:
    parts = content_rel.split("/")
    return "/".join(parts[:2]) if parts[0] == "game" else parts[0]


def make_plan(root: Path) -> Plan:
    items = collect_items(root)
    owners = read_manifest_owners(items)
    link_references(items)
    pack, issues = assign_packs(items, owners)

    authored: dict[str, str] = {}
    raw: dict[str, str] = {}
    moves: list[tuple[str, str]] = []
    for key, item in sorted(items.items()):
        new_rel = make_new_rel(item.rel, pack[key])
        (raw if item.root == CONTENT_RAW else authored)[item.rel] = new_rel
        moves.append((key, f"{item.root}/{new_rel}"))
        if item.has_meta:
            moves.append((key + META_EXTENSION, f"{item.root}/{new_rel}{META_EXTENSION}"))
            raw_meta = raw if item.root == CONTENT_RAW else authored
            raw_meta[item.rel + META_EXTENSION] = new_rel + META_EXTENSION
    seen: dict[str, str] = {}
    for old, new in moves:
        if new in seen:
            issues.append(f"새 자리가 겹친다: {seen[new]} · {old} -> {new}")
        seen[new] = old
        if (root / new).exists():
            issues.append(f"새 자리에 이미 파일이 있다: {new}")
    maps = PathMaps.make(authored, raw)

    list_pack = sorted({p for p in pack.values() if p not in (HUB, COMMON)})
    manifest_key = f"{CONTENT}/{OLD_PACK}/{OLD_MANIFEST}"
    manifest_text = add_pack_dependencies(rewrite_text(items[manifest_key].text or "", maps).text, list_pack)

    before: dict[str, tuple[str, str]] = {}
    after: dict[str, tuple[str, str]] = {}
    for key, item in items.items():
        if not item.guids:
            continue
        blobs = [(root / key).read_bytes()]
        if item.has_meta:
            blobs.append((root / (key + META_EXTENSION)).read_bytes())
        old_hash = hash_bytes(*blobs)
        if key == manifest_key:
            blobs[0] = manifest_text.encode("utf-8")
        elif item.text is not None:
            blobs[0] = rewrite_text(item.text, maps).text.encode("utf-8")
        new_pack = pack_of(make_new_rel(item.rel, pack[key]))
        for guid in item.guids:
            before[guid] = (OLD_PACK, old_hash)
            after[guid] = (new_pack, hash_bytes(*blobs))
    # 옮기지 않는 팩(engine · common · editor)의 글도 경로가 고쳐진다 — 같은 GUID 에 고친 글의 해시여야 한다.
    others: dict[str, str] = {}
    for relative in list_tracked_files(root, CONTENT):
        if relative.startswith(f"{CONTENT}/{OLD_PACK}/") or relative.lower().endswith(BINARY_SUFFIXES):
            continue
        text = read_text(root / relative)
        header = HEADER.search(text[:512]) if text is not None else None
        if text is None or header is None:
            continue
        domain = pack_of(relative.split("/", 1)[1])
        before[header.group(1)] = (domain, hash_bytes(text.encode("utf-8")))
        after[header.group(1)] = (domain, hash_bytes(rewrite_text(text, maps).text.encode("utf-8")))
        others[relative] = header.group(1)
    return Plan(items, pack, moves, maps, issues, before, after, manifest_text, list_pack, others)


def measure_after(root: Path, plan: Plan) -> dict[str, tuple[str, str]]:
    """옮긴 뒤 디스크에서 다시 잰 GUID → (팩, 해시)."""
    measured: dict[str, tuple[str, str]] = {}
    for key, item in plan.items.items():
        if not item.guids:
            continue
        new_rel = make_new_rel(item.rel, plan.pack[key])
        path = root / item.root / new_rel
        blobs = [path.read_bytes()]
        if item.has_meta:
            blobs.append((root / item.root / (new_rel + META_EXTENSION)).read_bytes())
        if not item.has_meta and HEADER.search(blobs[0][:512].decode("utf-8", "replace")) is None:
            continue   # 머리를 잃었다 — 아래 비교가 빠진 GUID 로 잡는다
        for guid in item.guids:
            measured[guid] = (pack_of(new_rel), hash_bytes(*blobs))
    for relative, guid in plan.others.items():
        measured[guid] = (pack_of(relative.split("/", 1)[1]), hash_bytes((root / relative).read_bytes()))
    return measured


def compare_digest_tables(expected: dict[str, tuple[str, str]], actual: dict[str, tuple[str, str]]) -> list[str]:
    problems = [f"GUID 를 잃었다: {g}" for g in sorted(expected.keys() - actual.keys())]
    problems += [f"GUID 가 늘었다: {g}" for g in sorted(actual.keys() - expected.keys())]
    problems += [f"팩 · 내용이 다르다: {g} 예상 {expected[g]} 실제 {actual[g]}" for g in sorted(expected.keys() & actual.keys()) if expected[g] != actual[g]]
    return problems


def print_plan(plan: Plan, name: str) -> None:
    by_pack: dict[str, int] = {}
    for key, item in plan.items.items():
        domain = pack_of(make_new_rel(item.rel, plan.pack[key]))
        by_pack[f"{item.root}:{domain}"] = by_pack.get(f"{item.root}:{domain}", 0) + 1
    for label, count in sorted(by_pack.items()):
        print(f"[{name}] {label}: {count}")
    guid_by_pack: dict[str, int] = {}
    for pack, _ in plan.expected_after.values():
        guid_by_pack[pack] = guid_by_pack.get(pack, 0) + 1
    moved = sum(1 for pack, _ in plan.digest_before.values() if pack == OLD_PACK)
    print(f"[{name}] P0 지문: GUID {len(plan.digest_before)} 개(옮기는 {OLD_PACK} {moved} · 경로만 고치는 다른 팩 {len(plan.others)}) → 팩마다 "
          + ", ".join(f"{p} {c}" for p, c in sorted(guid_by_pack.items())))
    common = sorted(key for key, p in plan.pack.items() if p == COMMON)
    for key in common:
        print(f"[{name}] common 으로: {key}")
    print(f"[{name}] P1 · P2 이동 {len(plan.moves)} 개(곁 파일 포함), 새 게임 팩 {len(plan.list_pack) + 1} 개: {HUB}, {', '.join(plan.list_pack)}")
    for issue in plan.issues:
        print(f"[{name}] 문제: {issue}")


def move_files(root: Path, moves: list[tuple[str, str]]) -> None:
    for old, new in moves:
        target = root / new
        target.parent.mkdir(parents=True, exist_ok=True)
        os.replace(root / old, target)


def remove_empty_folders(folder: Path) -> None:
    if not folder.is_dir():
        return
    for path in sorted((p for p in folder.rglob("*") if p.is_dir()), key=lambda p: len(p.parts), reverse=True):
        if not any(path.iterdir()):
            path.rmdir()
    if not any(folder.iterdir()):
        folder.rmdir()


def rewrite_repository(root: Path, maps: PathMaps, skip: set[str]) -> tuple[int, int, list[str], list[tuple[str, str]]]:
    """추적 글 파일의 경로를 고친다(줄 끝 · 바이트는 고친 곳 밖에서 그대로). (고친 파일 수, 고친 경로 수, 짐작한 경로, 옮길 바깥 파일)을 돌려준다."""
    file_count = path_count = 0
    estimated: list[str] = []
    outside_moves: list[tuple[str, str]] = []
    for relative in list_rewrite_files(root):
        if relative in skip:
            continue
        if not relative.startswith((CONTENT + "/", CONTENT_RAW + "/")) and "game/playground/" in relative:
            new_path = rewrite_text(relative, maps).text
            if new_path != relative:
                outside_moves.append((relative, new_path))
        path = root / relative
        text = read_text(path) if path.is_file() else None
        if text is None or "game/playground" not in text:
            continue
        result = rewrite_text(text, maps)
        estimated += [f"{relative}: {g}" for g in result.estimated]
        if result.text != text:
            path.write_bytes(result.text.encode("utf-8"))
            file_count += 1
            path_count += result.count
    return file_count, path_count, estimated, outside_moves


OLD_OUTPUT_FOLDERS = frozenset({"models", "textures", "heightfields", "outfitatlases", "visemes"})
OLD_DIGEST_FILE = re.compile(r"import(\.[^/]+)?\.stamp")
# 옛 산출물 폴더에 손으로 쓰는 곁 파일(Skeleton::makeSidePath) — 아직 커밋하지 않았어도 사람이 쓴 것이라 지우지 않는다
HAND_WRITTEN_SUFFIXES = (".bonelod.xml", ".mirrortable.xml")


def is_old_output(path: str) -> bool:
    """@p path(저장소 기준 `/` 경로)가 옛 자리 산출물 · 스탬프 꼴인가."""
    parts = PurePosixPath(path).parts
    if len(parts) < 2:
        return False
    if parts[0] == CONTENT_RAW:
        return OLD_DIGEST_FILE.fullmatch(parts[-1]) is not None
    if parts[0] != CONTENT:
        return False
    if parts[-1] == "import.stamp" and len(parts) >= 3 and parts[-2] == "voice":
        return True
    return any(part in OLD_OUTPUT_FOLDERS for part in parts[1:-1]) and not parts[-1].endswith(HAND_WRITTEN_SUFFIXES)


def find_leftovers(root: Path) -> list[str]:
    """@p root(저장소 작업 트리)에서 추적하지 않는 옛 산출물 · 스탬프."""
    listed = run_git_or_raise(["ls-files", "-z", "--others", "--exclude-standard", "--", CONTENT, CONTENT_RAW], cwd=root)
    return sorted(path for path in listed.split("\0") if path and is_old_output(path))


def clean_legacy_derived(root: Path, name: str, plan_only: bool) -> int:
    targets = [root / "Derived" / "Imported" / OLD_PACK]
    listed = [root / p for p in find_leftovers(root)]
    failed = 0
    for target in [t for t in targets if t.exists()] + listed:
        print(f"[{name}] {'지울 것' if plan_only else '지운다'}: {target.relative_to(root).as_posix()}")
        if plan_only:
            continue
        try:
            shutil.rmtree(target) if target.is_dir() else target.unlink(missing_ok=True)
        except OSError as error:
            failed += 1
            print(f"[{name}] 못 지웠다: {target} — {error}")
    return ExitCode.FAILURE if failed else ExitCode.PASSED


class MigrateContentLayoutCommand(Command):
    name = "migrate-content-layout"
    help = "Content 배치 L7: playground 팩을 게임마다 팩(Content/game/<게임>/) · common 으로 나눈다(--plan 은 찍기만, --apply 는 옮기고 같음 검사)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        group = parser.add_mutually_exclusive_group(required=True)
        group.add_argument("--plan", action="store_true", help="배정 · 충돌 · 같음 검사 예측만 찍는다")
        group.add_argument("--apply", action="store_true", help="옮기고 경로를 고친 뒤 같음 검사를 다시 한다")
        group.add_argument("--clean-legacy-derived", action="store_true", help="옛 산출물 · 장부(Derived/Imported/game/playground, 옛 자리 산출물 · 스탬프)를 지운다")
        parser.add_argument("--dry-run", action="store_true", help="--clean-legacy-derived 에서 지울 것만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        if args.clean_legacy_derived:
            return clean_legacy_derived(root, self.name, args.dry_run)
        names_before = collect_scenario_names(root)
        plan = make_plan(root)
        print_plan(plan, self.name)
        print(f"[{self.name}] 시나리오 {len(names_before)} 개 — 이름은 그대로 둔다(골든도 그대로)")
        if plan.issues:
            print(f"[{self.name}] 문제 {len(plan.issues)} 건 — 고친 뒤 다시 돈다")
            return ExitCode.FAILURE
        if args.plan:
            return ExitCode.PASSED

        move_files(root, plan.moves)
        hub_manifest = root / CONTENT / f"game/{HUB}/{HUB}{MANIFEST_SUFFIX}"
        hub_manifest.write_bytes(plan.manifest_text.encode("utf-8"))
        remove_empty_folders(root / CONTENT / OLD_PACK)
        remove_empty_folders(root / CONTENT_RAW / OLD_PACK)
        run_git_or_raise(["add", "-A", "--", CONTENT, CONTENT_RAW], cwd=root)   # 고치기가 새 자리를 추적 파일로 읽는다
        file_count, path_count, estimated, outside_moves = rewrite_repository(root, plan.maps, {hub_manifest.relative_to(root).as_posix()})
        for old, new in outside_moves:
            (root / new).parent.mkdir(parents=True, exist_ok=True)
            os.replace(root / old, root / new)
        for old, _ in outside_moves:
            remove_empty_folders((root / old).parent)
        run_git_or_raise(["add", "-A", "--", CONTENT, CONTENT_RAW, *sorted({p for pair in outside_moves for p in pair})], cwd=root)
        run_git_or_raise(["add", "-u"], cwd=root)
        print(f"[{self.name}] P4 경로 고치기: 파일 {file_count} 개, 경로 {path_count} 곳(짐작 {len(estimated)} 곳), 바깥 파일 옮김 {len(outside_moves)} 개")
        for line in estimated:
            print(f"[{self.name}] 짐작한 경로(파일이 없다): {line}")

        problems = compare_digest_tables(plan.expected_after, measure_after(root, plan))
        names_after = collect_scenario_names(root)
        if names_after != names_before:
            problems.append(f"시나리오 이름 목록이 바뀌었다: 빠짐 {sorted(set(names_before) - set(names_after))[:5]} 늚 {sorted(set(names_after) - set(names_before))[:5]}")
        for problem in problems[:50]:
            print(f"[{self.name}] 같음 검사 실패: {problem}")
        print(f"[{self.name}] 같음 검사: GUID {len(plan.expected_after)} 개 {'같음' if not problems else f'어긋남 {len(problems)} 건'}, 시나리오 이름 {len(names_after)} 개")
        raw_moved = sum(1 for item in plan.items.values() if item.root == CONTENT_RAW)
        print(f"[{self.name}] P5 다시 임포트: 원본 {raw_moved} 개를 옮겼다 — `--clean-legacy-derived` 뒤 App --import-models · --import-textures · --import-heightfields 로 산출물을 다시 짓는다")
        return ExitCode.FAILURE if problems else ExitCode.PASSED
