"""
바뀐 파일이 닿는 시나리오를 고른다 — 시나리오가 여는 씬 · 에셋의 참조 닫힘과, 시나리오가 쓰는 단계 · 감시 값 · 로그 id 를 정의한 소스.

묶음 검증의 changed 단계(`verify-history changed`)는 시나리오 XML · 골든이 바뀐 것만 골라, 셰이더 · 머티리얼 · 게임 데이터 · 감시 값이 바뀌어 지는 시나리오는 gpu-release 끝에서야 졌다.

  에셋   시나리오 글(주석 밖)이 적은 Content 경로 · GUID 에서 시작해, 그 파일들이 적은 것을 끝까지 따라간다(씬 → 프리팹 → 머티리얼 → 셰이더 → `#include`).
         커밋한 파일에 없는 임포트 산출물(아직 임포트하지 않은 자리)은 같은 콘텐츠 경로의 원본(`iterate_imported_sources`)으로 푼다(`Config/Dev/AssetIdentity.json`).
         산출물 GUID 는 원본 `.meta` 의 산출물 표 줄이라 임포트하지 않은 작업 트리에서도 원본으로 이어진다.
         엔진이 코드로 고르는 기본 에셋(패스 셰이더)과 이름으로 고르는 카탈로그 항목은 보지 못한다 — 모든 시나리오에 닿는 것이라 gpu-release 의 몫이다.
  소스   바뀐 .cpp · 헤더가 정의한 감시 값 · 단계 · 로그 id 를 시나리오가 `watch=` · `<단계` · `<ExpectLog id=` 로 쓰면 닿는다. 단계 · 감시 값 등록 매크로는 이름으로
         글자 리터럴만 받으므로(`"" pKind` · `"" pName`, 상수 변수면 컴파일 오류) 아래 정규식이 모든 등록 줄을 읽는다.
  상한   파일 하나가 닿는 시나리오가 `_changedReachPerFile` 을 넘으면(공통 셰이더 · `Assets.Pending`) 고르게 뽑은 그 수만, 모두 합쳐 `_changedReachTotal` 까지만 고른다
         (`Config/Verify/Verify.json`). 빼 놓은 수는 줄로 남기고 gpu-release 가 돈다.
  캐시   글에서 뽑은 낱말(`FileTokens`)은 파일마다 고친 시각 · 크기와 함께 본 트리 `build/Cache/IncludeIndexCache` 에 둔다(`read_file_tokens`). 묶음 검증 한 번에
         changed · gpu-release · load 가 저마다 이 표를 만드는데, 바뀌지 않은 파일은 열지 않는다.
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import re
import time
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Iterable, Mapping, Sequence
from common.compile_database import INCLUDE_CACHE_RACY_NS, INCLUDE_INDEX_CACHE_DIR, QUOTED_INCLUDE  # noqa: E402
from common.config_file import read_json  # noqa: E402
from common.git import get_main_working_tree  # noqa: E402

from common.golden_names import SCENARIO_SUFFIX, SCENARIO_WATCH_USE  # noqa: E402
from common.project_constants import CPP_TEXT_SUFFIXES  # noqa: E402
from common.project_paths import is_test_path  # noqa: E402
from common.shared_file_update import replace_text_atomically  # noqa: E402
from assets.asset_guid import (META_EXTENSION, ImportedFolder, find_asset_id, iterate_imported_sources, make_import_source_id,  # noqa: E402
                               make_source_disk_path, parse_meta)

#: 다른 파일을 적는 글 에셋. 나머지(그림 · 소리 · 모델)는 잎이다.
TEXT_SUFFIXES = (".xml", ".material", ".json", ".hlsl", ".hlsli", ".pipeline")
COMMENT = re.compile(r"<!--.*?-->|/\*.*?\*/", re.S)
# 낱말 머리에서만 시작하고 첫 마디를 되물리지 않는다. 없으면 `/` 없는 긴 낱말(직렬화한 바이트 · 해시)마다 위치를 하나씩 옮겨 다시 맞춰 보아
# 길이의 제곱으로 느려진다(Content 2053 개에 2.6 초). 찾는 낱말은 같다.
PATH_TOKEN = re.compile(r"(?<![A-Za-z0-9_\-])[A-Za-z0-9_\-]++(?:/[A-Za-z0-9_.\-]+)+")
GUID_TOKEN = re.compile(r"\b[0-9a-f]{32}\b")
WATCH_DEFINITION = re.compile(r'\bSW_AUTOMATION_(?:\w+_)?WATCH\(\s*\w+,\s*"([^"]+)"')
REFLECTED_WATCH_DEFINITION = re.compile(r'\bFUNCTION\([^)]*\bWatch\s*=\s*"([^"]+)"')  # 반사 감시 값은 런타임 헤더의 `FUNCTION( Watch = "…" )` 다(`ReflectedDevEntrySubsystem`)
STEP_DEFINITION = re.compile(r'\bSW_AUTOMATION_STEP\(\s*\w+,\s*"([^"]+)"')
LOG_DEFINITION = re.compile(r'\bSW_LOG_\w+_ID\(\s*"([^"]+)"')
STEP_USE = re.compile(r"<([A-Za-z]\w*)\b")
SHADER_INCLUDE_ROOTS = ("engine/shaders", "common/shaders")   # 자기 폴더 다음에 찾는 자리(C++ ShaderSourceResolver 의 include 루트 도메인)
LOG_USE = re.compile(r'<ExpectLog\b[^>]*\bid="([^"]+)"')
#: 시나리오 글이 쓰는 이름의 (종류, 꼴) — 종류는 소스 쪽 정의(`find_source_reach`)와 짝을 짓는 글이다.
USE_PATTERNS = (("watch", SCENARIO_WATCH_USE), ("step", STEP_USE), ("log", LOG_USE))
SHADER_SUFFIXES = (".hlsl", ".hlsli")
#: 낱말 캐시 항목 꼴의 판. `FileTokens` 의 칸이나 낱말을 뽑는 법을 바꾸면 올린다(정규식 글은 파일 이름의 지문에 따로 든다).
TOKEN_CACHE_FORMAT = "1"


@dataclass(frozen=True)
class Reach:
    """바뀐 파일 하나가 닿는 시나리오들(Content 기준, 이름 순)."""

    path: str
    list_scenario: tuple[str, ...]


@dataclass(frozen=True)
class FileTokens:
    """글 에셋 · 메타 하나에서 뽑은 낱말. 낱말이 가리키는 파일은 Content 목록 전체가 있어야 정해지므로(`_resolve_references`) 캐시에는 낱말만 둔다."""

    paths: tuple[str, ...]                # 주석 밖의 경로 낱말
    guids: tuple[str, ...]                # 주석 밖의 GUID 낱말. 메타는 원본 GUID 와 산출물 표의 GUID
    includes: tuple[str, ...]             # 셰이더의 따옴표 include
    uses: tuple[tuple[str, str], ...]     # 시나리오가 쓰는 (종류, 이름) — `USE_PATTERNS`


def _strip_comments(text: str) -> str:
    return COMMENT.sub(" ", text)


def extract_tokens(path: str, text: str) -> FileTokens:
    """@p path(Content 기준)의 글에서 낱말을 뽑는다. 메타는 읽지 못하면 GUID 가 없다(`asset-ids` 가 알린다)."""
    if path.endswith(META_EXTENSION):
        meta = parse_meta(text)
        return FileTokens((), () if meta is None else (meta[0], *(output_guid for _, output_guid in meta[3])), (), ())
    plain = _strip_comments(text)
    list_use = [(kind, name) for kind, pattern in USE_PATTERNS for name in pattern.findall(plain)] if path.endswith(SCENARIO_SUFFIX) else []
    return FileTokens(tuple(dict.fromkeys(PATH_TOKEN.findall(plain))), tuple(dict.fromkeys(GUID_TOKEN.findall(plain))),
                      tuple(QUOTED_INCLUDE.findall(plain)) if path.endswith(SHADER_SUFFIXES) else (), tuple(dict.fromkeys(list_use)))


def resolve_token(token: str, set_content: frozenset[str] | set[str], list_imported: Sequence[ImportedFolder]) -> str | None:
    """글의 경로 낱말이 가리키는 커밋한 파일(에셋 id). 커밋하지 않은 임포트 산출물이면 그 원본, 없으면 None."""
    path = token.lower().rstrip(".")
    if path in set_content:
        return path
    for source_id, _ in iterate_imported_sources(path, tuple(list_imported)):
        if source_id in set_content:
            return source_id
    content_id = path
    if "/" not in content_id:
        return None
    folder, file_name = content_id.rsplit("/", 1)
    stem = file_name.split(".")[0]
    # 같은 폴더의 산출물 이름이 원본 이름으로 시작하기도 한다(`tree.glb` → `tree_leaf.material`) — 가장 긴 이름이 그 원본이다.
    for length in range(len(stem), 0, -1):
        if length < len(stem) and stem[length] != "_":
            continue
        for imported in list_imported:
            for extension in imported.list_source_extension:
                candidate = f"{folder}/{stem[:length]}{extension}"
                candidate = candidate if imported.packed_source else make_import_source_id(candidate)
                if candidate in set_content:
                    return candidate
    return None


def _resolve_references(path: str, tokens: FileTokens, set_content: frozenset[str] | set[str], map_guid: Mapping[str, str], list_imported: Sequence[ImportedFolder]) -> set[str]:
    """글 파일 하나의 낱말(@p tokens)이 가리키는 Content 파일들."""
    set_reference = {resolved for token in tokens.paths if (resolved := resolve_token(token, set_content, list_imported)) is not None}
    set_reference |= {map_guid[guid] for guid in tokens.guids if guid in map_guid}
    list_folder = (PurePosixPath(path).parent, *map(PurePosixPath, SHADER_INCLUDE_ROOTS))
    for name in tokens.includes:
        candidate = next((found for folder in list_folder if (found := (folder / name).as_posix()) in set_content), None)
        if candidate is not None:
            set_reference.add(candidate)
    set_reference.discard(path)
    return set_reference


def collect_references(path: str, text: str, set_content: frozenset[str] | set[str], map_guid: Mapping[str, str], list_imported: Sequence[ImportedFolder]) -> set[str]:
    """글 파일 하나가 가리키는 Content 파일들."""
    return _resolve_references(path, extract_tokens(path, text), set_content, map_guid, list_imported)


def map_meta_identities(meta_path: str, text: str) -> dict[str, str]:
    """원본 `.meta` 하나가 든 GUID → 그 원본(Content 기준). 원본 GUID 와 산출물 표의 줄 — 산출물은 커밋하지 않으므로 원본으로 잇는다. 읽지 못하면 빈 표다(`asset-ids` 가 알린다)."""
    return dict.fromkeys(extract_tokens(meta_path, text).guids, find_asset_of(meta_path))


def find_asset_of(content_path: str) -> str:
    """`.meta` 는 그 에셋의 것이다."""
    return content_path[:-len(META_EXTENSION)] if content_path.endswith(META_EXTENSION) else content_path


def map_referrers(map_reference: Mapping[str, set[str]]) -> dict[str, set[str]]:
    """참조 표를 뒤집는다(파일 → 그 파일을 적은 파일들)."""
    map_referrer: dict[str, set[str]] = {}
    for path, set_reference in map_reference.items():
        for reference in set_reference:
            map_referrer.setdefault(reference, set()).add(path)
    return map_referrer


def find_referrer_closure(asset: str, map_referrer: Mapping[str, set[str]]) -> set[str]:
    """@p asset 에서 참조를 거꾸로 끝까지 따라 닿는 파일 모두(@p asset 포함)."""
    set_seen = {asset}
    list_open = [asset]
    while list_open:
        for referrer in map_referrer.get(list_open.pop(), ()):
            if referrer not in set_seen:
                set_seen.add(referrer)
                list_open.append(referrer)
    return set_seen


def is_asset_change(content_path: str) -> bool:
    """시나리오가 아닌 Content 파일. 시나리오와 골든(Content 밖)은 제 시나리오를 바로 고른다(changed_tests.select_scenarios)."""
    return not find_asset_of(content_path).endswith(SCENARIO_SUFFIX)


def find_asset_reach(list_changed: Iterable[str], map_reference: Mapping[str, set[str]]) -> list[Reach]:
    """바뀐 Content 파일(시나리오 · 골든 밖)마다 참조를 거꾸로 따라 닿는 시나리오."""
    map_referrer = map_referrers(map_reference)
    list_reach: list[Reach] = []
    for changed in list_changed:
        if not is_asset_change(changed):
            continue
        set_seen = find_referrer_closure(find_asset_of(changed), map_referrer)
        list_scenario = tuple(sorted(path for path in set_seen if path.endswith(SCENARIO_SUFFIX)))
        if list_scenario:
            list_reach.append(Reach(changed, list_scenario))
    return list_reach


def find_source_reach(map_source: Mapping[str, str], map_scenario_use: Mapping[str, Iterable[tuple[str, str]]]) -> list[Reach]:
    """바뀐 소스(경로 → 글)마다 그 파일이 정의한 감시 값 · 단계 · 로그 id 를 쓰는 시나리오. @p map_scenario_use 는 시나리오 → 그 글이 쓰는 (종류, 이름)(`FileTokens.uses`)이다."""
    map_use: dict[tuple[str, str], set[str]] = {}
    for scenario, list_use in map_scenario_use.items():
        for use in list_use:
            map_use.setdefault(use, set()).add(scenario)
    list_reach: list[Reach] = []
    for path, text in map_source.items():
        set_scenario: set[str] = set()
        for kind, pattern in (("watch", WATCH_DEFINITION), ("watch", REFLECTED_WATCH_DEFINITION), ("step", STEP_DEFINITION), ("log", LOG_DEFINITION)):
            for name in pattern.findall(text):
                set_scenario |= map_use.get((kind, name), set())
        if set_scenario:
            list_reach.append(Reach(path, tuple(sorted(set_scenario))))
    return list_reach


def _sample(list_item: Sequence[str], limit: int) -> list[str]:
    """고르게 뽑은 @p limit 개(모자라면 전부) — 같은 입력이면 늘 같다."""
    if len(list_item) <= limit:
        return list(list_item)
    return [list_item[index * len(list_item) // limit] for index in range(limit)]


def select_reached(list_reach: Sequence[Reach], set_selected: set[str], per_file: int, total: int) -> tuple[dict[str, list[str]], list[str]]:
    """(시나리오 → 그것을 고른 바뀐 파일들, 알림 줄). 이미 고른 시나리오(`set_selected`)는 다시 세지 않는다."""
    map_chosen: dict[str, list[str]] = {}
    list_line: list[str] = []
    for reach in sorted(list_reach, key=lambda reach: (len(reach.list_scenario), reach.path)):   # 좁게 닿는 파일부터 — 상한에 걸려도 그 파일의 시나리오가 남는다
        list_rest = [scenario for scenario in reach.list_scenario if scenario not in set_selected]
        list_picked = _sample(list_rest, per_file)
        if len(list_picked) < len(list_rest):
            list_line.append(f"{reach.path} → 시나리오 {len(list_rest)} 개 가운데 {len(list_picked)} 개(나머지는 gpu-release)")
        for scenario in list_picked:
            if scenario in map_chosen:
                map_chosen[scenario].append(reach.path)
            elif len(map_chosen) < total:
                map_chosen[scenario] = [reach.path]
    set_reached = {scenario for reach in list_reach for scenario in reach.list_scenario} - set_selected
    if len(map_chosen) < len(set_reached):
        list_line.append(f"바뀐 파일이 닿는 시나리오 {len(set_reached)} 개 가운데 {len(map_chosen)} 개를 고른다(상한 {total})")
    return map_chosen, list_line


def read_reach(project_root: Path, list_changed: Sequence[str], list_content: Sequence[str]) -> list[Reach]:
    """저장소에서 읽어 닿는 시나리오를 구한다. `list_changed` 는 저장소 기준 경로, `list_content` 는 추적하는 Content 파일(저장소 기준)이다."""
    map_scenario_use, map_reference = read_reference_map(project_root, list_content)
    list_changed_content = [asset_id for path in list_changed if (asset_id := find_asset_id(path)) is not None]
    map_source = {path: (project_root / path).read_text(encoding="utf-8", errors="replace")
                  for path in list_changed if path.startswith("Source/") and path.endswith(CPP_TEXT_SUFFIXES) and not is_test_path(path)}
    return find_asset_reach(list_changed_content, map_reference) + find_source_reach(map_source, map_scenario_use)


def _find_token_cache(project_root: Path) -> Path:
    """@p project_root 의 낱말 캐시 파일(본 트리 `build/Cache/IncludeIndexCache` — 역 포함 표와 같은 꼴의 캐시라 그 폴더를 같이 쓰고 `clean-dev-caches` 가 정리한다).
    트리 자리와 낱말을 뽑는 꼴(판 · 정규식)이 이름에 든다. 꼴이 바뀌면 옛 파일을 믿지 않고 새 파일로 다시 뽑는다."""
    list_pattern = [COMMENT, PATH_TOKEN, GUID_TOKEN, QUOTED_INCLUDE, *(pattern for _, pattern in USE_PATTERNS)]
    digest = hashlib.sha256(repr([TOKEN_CACHE_FORMAT, str(project_root), *(pattern.pattern for pattern in list_pattern)]).encode("utf-8")).hexdigest()[:16]
    return get_main_working_tree(project_root) / INCLUDE_INDEX_CACHE_DIR / f"content-tokens.{digest}.json"


def read_file_tokens(project_root: Path, list_id: Sequence[str], cache_file: Path | None) -> dict[str, FileTokens]:
    """
    에셋 id → 그 글에서 뽑은 낱말(@p list_id 차례). @p cache_file 을 주면 고친 시각 · 크기가 같은 파일은 열지 않고 지난번에 뽑은 것을 쓴다(`IncludeIndex` 와 같은 판정).
    글 에셋 · 메타 7000 개를 모두 여는 데 25~40 초, stat 만은 1 초였다(2026-12-25, 다른 작업자와 디스크를 나눌 때).
    """
    map_cached: dict[str, list] = {}
    if cache_file is not None:
        with contextlib.suppress(OSError, ValueError):
            map_cached = read_json(cache_file)
    racy_after = time.time_ns() - INCLUDE_CACHE_RACY_NS
    map_entry: dict[str, list] = {}
    for asset_id in list_id:
        path = project_root / make_source_disk_path(asset_id)
        stat = path.stat()
        cached = map_cached.get(asset_id)
        if cached is not None and cached[0] == stat.st_mtime_ns and cached[1] == stat.st_size:
            map_entry[asset_id] = cached
            continue
        tokens = extract_tokens(asset_id, path.read_text(encoding="utf-8", errors="replace"))
        map_entry[asset_id] = [stat.st_mtime_ns if stat.st_mtime_ns < racy_after else -1, stat.st_size,
                               list(tokens.paths), list(tokens.guids), list(tokens.includes), [list(use) for use in tokens.uses]]
    if cache_file is not None and map_entry != map_cached:
        cache_file.parent.mkdir(parents=True, exist_ok=True)
        replace_text_atomically(cache_file, json.dumps(map_entry))
    return {asset_id: FileTokens(tuple(paths), tuple(guids), tuple(includes), tuple((kind, name) for kind, name in uses))
            for asset_id, (_, _, paths, guids, includes, uses) in map_entry.items()}


def read_reference_map(project_root: Path, list_content: Sequence[str]) -> tuple[dict[str, tuple[tuple[str, str], ...]], dict[str, set[str]]]:
    """(시나리오 → 그 글이 쓰는 (종류, 이름), 글 에셋 → 그 글이 가리키는 Content 파일들), 모두 Content 기준. `list_content` 는 추적하는 Content 파일(저장소 기준)이다."""
    from assets.asset_guid import load_rules
    list_id = [asset_id for path in list_content if (asset_id := find_asset_id(path)) is not None]
    set_content = frozenset(path for path in list_id if not path.endswith(META_EXTENSION))
    map_tokens = read_file_tokens(project_root, [path for path in list_id if path.endswith((*TEXT_SUFFIXES, META_EXTENSION))], _find_token_cache(project_root))
    map_guid = {guid: find_asset_of(path) for path, tokens in map_tokens.items() if path.endswith(META_EXTENSION) for guid in tokens.guids}
    list_imported = load_rules(project_root).list_imported
    map_reference = {path: _resolve_references(path, tokens, set_content, map_guid, list_imported) for path, tokens in map_tokens.items() if not path.endswith(META_EXTENSION)}
    return {path: tokens.uses for path, tokens in map_tokens.items() if path.endswith(SCENARIO_SUFFIX)}, map_reference
