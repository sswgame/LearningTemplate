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
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Callable, Iterable, Mapping, Sequence
from common.compile_database import QUOTED_INCLUDE  # noqa: E402
from common.cpp_text import DEV_STEP, DEV_WATCH, find_dev_registrations, find_reflected_dev_entries  # noqa: E402

from common.golden_names import SCENARIO_SUFFIX, SCENARIO_WATCH_USE  # noqa: E402
from common.project_constants import CPP_TEXT_SUFFIXES  # noqa: E402
from common.project_paths import is_test_path  # noqa: E402
from assets.asset_guid import (META_EXTENSION, ImportedFolder, find_asset_id, iterate_imported_sources, make_import_source_id,  # noqa: E402
                               make_source_disk_path, parse_meta)

#: 다른 파일을 적는 글 에셋. 나머지(그림 · 소리 · 모델)는 잎이다.
TEXT_SUFFIXES = (".xml", ".material", ".json", ".hlsl", ".hlsli", ".pipeline")
COMMENT = re.compile(r"<!--.*?-->|/\*.*?\*/", re.S)
# 낱말 머리에서만 시작하고 첫 마디를 되물리지 않는다. 없으면 `/` 없는 긴 낱말(직렬화한 바이트 · 해시)마다 위치를 하나씩 옮겨 다시 맞춰 보아
# 길이의 제곱으로 느려진다(Content 2053 개에 2.6 초). 찾는 낱말은 같다.
PATH_TOKEN = re.compile(r"(?<![A-Za-z0-9_\-])[A-Za-z0-9_\-]++(?:/[A-Za-z0-9_.\-]+)+")
GUID_TOKEN = re.compile(r"\b[0-9a-f]{32}\b")
LOG_DEFINITION = re.compile(r'\bSW_LOG_\w+_ID\(\s*"([^"]+)"')
STEP_USE = re.compile(r"<([A-Za-z]\w*)\b")
SHADER_INCLUDE_ROOTS = ("engine/shaders", "common/shaders")   # 자기 폴더 다음에 찾는 자리(C++ ShaderSourceResolver 의 include 루트 도메인)
LOG_USE = re.compile(r'<ExpectLog\b[^>]*\bid="([^"]+)"')


@dataclass(frozen=True)
class Reach:
    """바뀐 파일 하나가 닿는 시나리오들(Content 기준, 이름 순)."""

    path: str
    list_scenario: tuple[str, ...]


def _strip_comments(text: str) -> str:
    return COMMENT.sub(" ", text)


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


def collect_references(path: str, text: str, set_content: frozenset[str] | set[str], map_guid: Mapping[str, str], list_imported: Sequence[ImportedFolder]) -> set[str]:
    """글 파일 하나가 가리키는 Content 파일들."""
    plain = _strip_comments(text)
    set_reference = {resolved for token in PATH_TOKEN.findall(plain) if (resolved := resolve_token(token, set_content, list_imported)) is not None}
    set_reference |= {map_guid[guid] for guid in GUID_TOKEN.findall(plain) if guid in map_guid}
    if path.endswith((".hlsl", ".hlsli")):
        list_folder = (PurePosixPath(path).parent, *map(PurePosixPath, SHADER_INCLUDE_ROOTS))
        for name in QUOTED_INCLUDE.findall(plain):
            candidate = next((found for folder in list_folder if (found := (folder / name).as_posix()) in set_content), None)
            if candidate is not None:
                set_reference.add(candidate)
    set_reference.discard(path)
    return set_reference


def map_meta_identities(meta_path: str, text: str) -> dict[str, str]:
    """원본 `.meta` 하나가 든 GUID → 그 원본(Content 기준). 원본 GUID 와 산출물 표의 줄 — 산출물은 커밋하지 않으므로 원본으로 잇는다. 읽지 못하면 빈 표다(`asset-ids` 가 알린다)."""
    meta = parse_meta(text)
    if meta is None:
        return {}
    source = find_asset_of(meta_path)
    return {guid: source for guid in (meta[0], *(output_guid for _, output_guid in meta[3]))}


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


def find_source_reach(map_source: Mapping[str, str], map_scenario_text: Mapping[str, str]) -> list[Reach]:
    """바뀐 소스(경로 → 글)마다 그 파일이 정의한 감시 값 · 단계 · 로그 id 를 쓰는 시나리오."""
    map_use: dict[tuple[str, str], set[str]] = {}
    for scenario, text in map_scenario_text.items():
        plain = _strip_comments(text)
        for kind, pattern in ((DEV_WATCH, SCENARIO_WATCH_USE), (DEV_STEP, STEP_USE), ("log", LOG_USE)):
            for name in pattern.findall(plain):
                map_use.setdefault((kind, name), set()).add(scenario)
    list_reach: list[Reach] = []
    for path, text in map_source.items():
        set_scenario: set[str] = set()
        # 감시 값 · 단계의 등록 줄은 린트 feature-refs 와 같은 읽기다(`common.cpp_text`). 반사 감시 값은 런타임 헤더의 `PROPERTY | FUNCTION( Watch = "…" )` 다.
        list_name = [(registration.kind, registration.name) for registration in find_dev_registrations(text) if registration.kind in (DEV_WATCH, DEV_STEP)]
        list_name += [(DEV_WATCH, name) for name in find_reflected_dev_entries(text, "Watch")]
        list_name += [("log", name) for name in LOG_DEFINITION.findall(text)]
        for kind, name in list_name:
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
    map_text, map_reference = read_reference_map(project_root, list_content)
    list_changed_content = [asset_id for path in list_changed if (asset_id := find_asset_id(path)) is not None]
    map_source = {path: (project_root / path).read_text(encoding="utf-8", errors="replace")
                  for path in list_changed if path.startswith("Source/") and path.endswith(CPP_TEXT_SUFFIXES) and not is_test_path(path)}
    map_scenario_text = {path: text for path, text in map_text.items() if path.endswith(SCENARIO_SUFFIX)}
    return find_asset_reach(list_changed_content, map_reference) + find_source_reach(map_source, map_scenario_text)


def read_reference_map(project_root: Path, list_content: Sequence[str]) -> tuple[dict[str, str], dict[str, set[str]]]:
    """(글 에셋 → 글, 글 에셋 → 그 글이 가리키는 Content 파일들), 모두 Content 기준. `list_content` 는 추적하는 Content 파일(저장소 기준)이다."""
    from assets.asset_guid import load_rules
    list_id = [asset_id for path in list_content if (asset_id := find_asset_id(path)) is not None]
    set_content = frozenset(path for path in list_id if not path.endswith(META_EXTENSION))
    read: Callable[[str], str] = lambda asset_id: (project_root / make_source_disk_path(asset_id)).read_text(encoding="utf-8", errors="replace")
    map_text = {path: read(path) for path in list_id if path.endswith(TEXT_SUFFIXES)}
    map_guid: dict[str, str] = {}
    for path in list_id:
        if path.endswith(META_EXTENSION):
            map_guid.update(map_meta_identities(path, read(path)))
    list_imported = load_rules(project_root).list_imported
    return map_text, {path: collect_references(path, text, set_content, map_guid, list_imported) for path, text in map_text.items()}
