"""
Scripts/verify/affected_tests.py

바뀐 파일이 닿는 시나리오를 고른다 — 시나리오가 여는 씬 · 에셋의 참조 닫힘과, 시나리오가 쓰는 단계 · 감시 값 · 로그 id 를 정의한 소스.

묶음 검증의 changed 단계(`verify-history changed`)는 시나리오 XML · 골든이 바뀐 것만 골라, 셰이더 · 머티리얼 · 게임 데이터 · 감시 값이 바뀌어 지는 시나리오는 gpu-release 끝에서야 졌다.

  에셋   시나리오 글(주석 밖)이 적은 Content 경로 · GUID 에서 시작해, 그 파일들이 적은 것을 끝까지 따라간다(씬 → 프리팹 → 머티리얼 → 셰이더 → `#include`).
         커밋한 파일에 없는 임포트 산출물(아직 임포트하지 않은 자리)은 같은 콘텐츠 경로의 원본(`iterate_imported_sources`)으로 푼다(`Config/Dev/AssetIdentity.json`).
         산출물 GUID 는 원본 `.meta` 의 산출물 표 줄이라 임포트하지 않은 작업 트리에서도 원본으로 이어진다.
         엔진이 코드로 고르는 기본 에셋(패스 셰이더)과 이름으로 고르는 카탈로그 항목은 보지 못한다 — 모든 시나리오에 닿는 것이라 gpu-release 의 몫이다.
  소스   바뀐 .cpp · 헤더의 형식(같은 폴더 · 같은 이름의 헤더 · .inl · .cpp, `_read_type_text`)이 정의한 감시 값 · 단계 · 개발 명령 · HUD 섹션 · Exec 메서드 · 로그 id 를
         시나리오가 `watch=` · `<단계` · `line="명령 …"` · `<ExpectLog | AllowLog id=` 로 쓰면 닿는다. 단계 · 감시 값 등록 매크로는 이름으로
         글자 리터럴만 받으므로(`"" pType` · `"" pName`, 상수 변수면 컴파일 오류) 아래 정규식이 모든 등록 줄을 읽는다.
         또 그 형식이 정의한 컴포넌트를 태그(`<…Component`)로 놓은 씬 · 프리팹을 여는 가장 가까운 시나리오(`_find_nearest_scenarios`)에도 닿는다. 키트 · 샘플 게임 폴더(`FEATURE_FOLDER`) 안의 파일은
         규칙 · 뷰모델처럼 컴포넌트가 없어도 그 폴더의 컴포넌트가 놓인 곳에 닿는다.
         보지 못하는 것: 다른 파일이 등록한 감시 값이 읽는 형식(Dev 의 감시 값 파일 → 런타임 형식), 도우미를 거쳐 나가는 로그 id, 코드가 붙이는 컴포넌트.
  상한   파일 하나가 닿는 시나리오가 `_changedReachPerFile` 을 넘으면(공통 셰이더 · `Assets.Pending`) 고르게 뽑은 그 수만, 모두 합쳐 `_changedReachTotal` 까지만 고른다
         (`Scripts/verify/Verify.json`). 빼 놓은 수는 줄로 남기고 gpu-release 가 돈다(에셋은 전부, 소스는 `select_source_scenarios`).
  캐시   글에서 뽑은 낱말(`FileTokens`)은 파일마다 고친 시각 · 크기와 함께 본 트리 `build/Cache/IncludeIndexCache` 에 둔다(`read_file_tokens`). 묶음 검증 한 번에
         changed · gpu-release 가 저마다 이 표를 만드는데, 바뀌지 않은 파일은 열지 않는다.

바뀐 파일에 기대는 단위 테스트 TU 고르기. 갈래 병합 검사(`merge-branch`)와 묶음 검증의 `changed` 단계가 함께 쓴다.

닿음은 tidy 와 같은 역 포함 표(`IncludeIndex.find_including_units`)로 센다. 상한을 넘으면 가까운 것부터 고르고(`UnitReach.rank`), 같은 자리면 이름 차례다.
"""

from __future__ import annotations

import contextlib
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import time
from typing import Iterable, Mapping, Sequence

from assets import asset_guid
from common import content_layout, include_graph
from common.include_graph import INCLUDE_CACHE_RACY_NS, INCLUDE_INDEX_CACHE_DIR, QUOTED_INCLUDE, HEADER_EXTENSIONS, SOURCE_EXTENSIONS, IncludeIndex
from common.config_file import read_json
from common.cpp_text import DEV_COMMAND, DEV_HUD, DEV_STEP, DEV_WATCH, find_dev_registrations, find_reflected_dev_entries
from common.git import get_main_working_tree
from common.content_layout import SCENARIO_SUFFIX, find_scenario_uses
from common.project_constants import CPP_TEXT_SUFFIXES
from common.project_paths import is_test_path, UNIT_TEST_ROOT
from common.file_store import replace_text_atomically
from assets.asset_guid import META_EXTENSION, ImportedFolder, find_asset_id, iterate_imported_sources, make_import_source_id, make_source_disk_path, parse_meta


# ------------------------------------------------------------------------------
# 바뀐 파일이 닿는 시나리오
# ------------------------------------------------------------------------------
#: 다른 파일을 적는 글 에셋. 나머지(그림 · 소리 · 모델)는 잎이다.
TEXT_SUFFIXES = (".xml", ".material", ".json", ".hlsl", ".hlsli", ".pipeline")
COMMENT = re.compile(r"<!--.*?-->|/\*.*?\*/", re.S)
# 낱말 머리에서만 시작하고 첫 마디를 되물리지 않는다. 없으면 `/` 없는 긴 낱말(직렬화한 바이트 · 해시)마다 위치를 하나씩 옮겨 다시 맞춰 보아
# 길이의 제곱으로 느려진다(Content 2053 개에 2.6 초). 찾는 낱말은 같다.
PATH_TOKEN = re.compile(r"(?<![A-Za-z0-9_\-])[A-Za-z0-9_\-]++(?:/[A-Za-z0-9_.\-]+)+")
GUID_TOKEN = re.compile(r"\b[0-9a-f]{32}\b")
LOG_DEFINITION = re.compile(r'\bSW_LOG_\w+_ID\(\s*"([^"]+)"')
#: `FUNCTION( …, Exec )` 가 붙은 메서드의 이름 — 시나리오가 `exec <오브젝트> <이름> …` 으로 부른다(`ExecFunctionCommand::run` 이 메서드 이름으로 찾는다). 글 안의 `Exec` 은 건너뛴다.
EXEC_FUNCTION = re.compile(r'\bFUNCTION\((?:[^()"]|"(?:[^"\\\n]|\\.)*")*\bExec\s*(?:,(?:[^()"]|"(?:[^"\\\n]|\\.)*")*)?\)[^;{(]*?\b(\w+)\s*\(')
SHADER_INCLUDE_ROOTS = ("engine/shaders", "common/shaders")   # 자기 폴더 다음에 찾는 자리(C++ ShaderSourceResolver 의 include 루트 도메인)
LOG = "log"
COMPONENT = "component"
#: 씬 · 프리팹은 컴포넌트를 클래스 이름 태그로 놓는다.
COMPONENT_TAG = re.compile(r"<([A-Za-z0-9_]+Component)\b")
#: 컴포넌트 클래스의 정의(상속 목록이 있는 것 — 앞 선언은 아니다).
COMPONENT_CLASS = re.compile(r"\bclass\s+(?:SW_\w+\s+)?(\w+Component)\s*(?:final\s*)?:(?!:)")
#: 키트(`Kits/<갈래>/<장르>/<키트>`) · 샘플 게임(`Samples/<게임 묶음>/<게임>`) 폴더. 그 안 파일은 폴더가 정의한 컴포넌트에 함께 닿는다.
FEATURE_FOLDER = re.compile(r"Source/Game/(?:Framework/Kits/[^/]+/[^/]+|Samples/[^/]+)/[^/]+(?=/)")
#: 소스의 등록 종류 → 시나리오가 그 이름을 쓰는 종류(`extract_tokens`). 디버그 HUD 섹션 · 분류도 명령 줄의 낱말이다(`line="hud.print physics"`).
REGISTRATION_USES = {DEV_WATCH: DEV_WATCH, DEV_STEP: DEV_STEP, DEV_COMMAND: DEV_COMMAND, DEV_HUD: DEV_COMMAND}
SHADER_SUFFIXES = (".hlsl", ".hlsli")
#: 글에서 낱말을 뽑는 코드(`extract_tokens` 와 그것이 쓰는 메타 읽기 · 정규식)가 있는 파일. 내용이 낱말 캐시의 지문에 든다. 메타 칸 이름은 `ScriptMember.<형식>.<칸>` 의
#: 철자가 곧 값이라 바뀌면 asset_guid.py 도 바뀐다.
TOKEN_CODE_FILES = tuple(Path(file) for file in (__file__, asset_guid.__file__, include_graph.__file__, content_layout.__file__))


@dataclass(frozen=True)
class Reach:
    """바뀐 파일 하나가 닿는 시나리오들(Content 기준, 이름 순)."""

    path: str
    scenario_list: tuple[str, ...]


@dataclass(frozen=True)
class FileTokens:
    """글 에셋 · 메타 하나에서 뽑은 낱말. 낱말이 가리키는 파일은 Content 목록 전체가 있어야 정해지므로(`resolve_references`) 캐시에는 낱말만 둔다."""

    paths: tuple[str, ...]                # 주석 밖의 경로 낱말
    guids: tuple[str, ...]                # 주석 밖의 GUID 낱말. 메타는 원본 GUID 와 산출물 표의 GUID
    includes: tuple[str, ...]             # 셰이더의 따옴표 include
    uses: tuple[tuple[str, str], ...]     # 시나리오가 쓰는 (종류, 이름)(`content_layout.find_scenario_uses`), 다른 XML 은 놓은 컴포넌트(`COMPONENT`)


def _strip_comments(text: str) -> str:
    return COMMENT.sub(" ", text)


def extract_tokens(path: str, text: str) -> FileTokens:
    """@p path(Content 기준)의 글에서 낱말을 뽑는다. 메타는 읽지 못하면 GUID 가 없다(`asset-ids` 가 알린다)."""
    if path.endswith(META_EXTENSION):
        meta = parse_meta(text)
        return FileTokens((), () if meta is None else (meta[0], *(output_guid for _, output_guid in meta[3])), (), ())
    plain = _strip_comments(text)
    if path.endswith(SCENARIO_SUFFIX):
        uses = find_scenario_uses(text)
        # 맞은 글의 낱말마다 이름 하나다 — 명령 줄 `line="exec Shop pickRow 2"` 은 낱말 넷이고, 넘기는 줄 `netplay.command clients hud.print x` 의 뒤 낱말도 명령이다.
        use_list = [(category, name) for category, found_list in ((DEV_WATCH, uses.watch), (DEV_STEP, uses.step), (LOG, uses.log_id), (DEV_COMMAND, uses.command_line))
                    for found in found_list for name in found.split()]
    else:
        use_list = [(COMPONENT, name) for name in COMPONENT_TAG.findall(plain)] if path.endswith(".xml") else []
    return FileTokens(tuple(dict.fromkeys(PATH_TOKEN.findall(plain))), tuple(dict.fromkeys(GUID_TOKEN.findall(plain))),
                      tuple(QUOTED_INCLUDE.findall(plain)) if path.endswith(SHADER_SUFFIXES) else (), tuple(dict.fromkeys(use_list)))


def resolve_token(token: str, content_set: frozenset[str] | set[str], imported_list: Sequence[ImportedFolder]) -> str | None:
    """글의 경로 낱말이 가리키는 커밋한 파일(에셋 id). 커밋하지 않은 임포트 산출물이면 그 원본, 없으면 None."""
    path = token.lower().rstrip(".")
    if path in content_set:
        return path
    for source_id, _ in iterate_imported_sources(path, tuple(imported_list)):
        if source_id in content_set:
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
        for imported in imported_list:
            for extension in imported.source_extensions:
                candidate = f"{folder}/{stem[:length]}{extension}"
                candidate = candidate if imported.packed_source else make_import_source_id(candidate)
                if candidate in content_set:
                    return candidate
    return None


def resolve_references(path: str, tokens: FileTokens, content_set: frozenset[str] | set[str], guid_map: Mapping[str, str], imported_list: Sequence[ImportedFolder]) -> set[str]:
    """글 파일 하나의 낱말(@p tokens)이 가리키는 Content 파일들."""
    reference_set = {resolved for token in tokens.paths if (resolved := resolve_token(token, content_set, imported_list)) is not None}
    reference_set |= {guid_map[guid] for guid in tokens.guids if guid in guid_map}
    folder_list = (PurePosixPath(path).parent, *map(PurePosixPath, SHADER_INCLUDE_ROOTS))
    for name in tokens.includes:
        candidate = next((found for folder in folder_list if (found := (folder / name).as_posix()) in content_set), None)
        if candidate is not None:
            reference_set.add(candidate)
    reference_set.discard(path)
    return reference_set


def find_asset_of(content_path: str) -> str:
    """`.meta` 는 그 에셋의 것이다."""
    return content_path[:-len(META_EXTENSION)] if content_path.endswith(META_EXTENSION) else content_path


def map_referrers(reference_map: Mapping[str, set[str]]) -> dict[str, set[str]]:
    """참조 표를 뒤집는다(파일 → 그 파일을 적은 파일들)."""
    referrer_map: dict[str, set[str]] = {}
    for path, reference_set in reference_map.items():
        for reference in reference_set:
            referrer_map.setdefault(reference, set()).add(path)
    return referrer_map


def find_referrer_closure(asset: str, referrer_map: Mapping[str, set[str]]) -> set[str]:
    """@p asset 에서 참조를 거꾸로 끝까지 따라 닿는 파일 모두(@p asset 포함)."""
    seen_set = {asset}
    open_list = [asset]
    while open_list:
        for referrer in referrer_map.get(open_list.pop(), ()):
            if referrer not in seen_set:
                seen_set.add(referrer)
                open_list.append(referrer)
    return seen_set


def _find_nearest_scenarios(asset: str, referrer_map: Mapping[str, set[str]]) -> set[str]:
    """@p asset 에서 참조를 거꾸로 한 걸음씩 가며 시나리오가 처음 나오는 거리의 시나리오들(@p asset 이 시나리오면 자신). 끝까지 따라가면 미니게임 목록을 지나 허브를 여는 시나리오 전부가 된다."""
    seen_set = {asset}
    level_set = {asset}
    while level_set:
        scenario_set = {path for path in level_set if path.endswith(SCENARIO_SUFFIX)}
        if scenario_set:
            return scenario_set
        level_set = {referrer for path in level_set for referrer in referrer_map.get(path, ())} - seen_set
        seen_set |= level_set
    return set()


def is_asset_change(content_path: str) -> bool:
    """시나리오가 아닌 Content 파일. 시나리오와 골든(Content 밖)은 제 시나리오를 바로 고른다(changed_tests.select_scenarios)."""
    return not find_asset_of(content_path).endswith(SCENARIO_SUFFIX)


def find_asset_reach(list_changed: Iterable[str], reference_map: Mapping[str, set[str]]) -> list[Reach]:
    """바뀐 Content 파일(시나리오 · 골든 밖)마다 참조를 거꾸로 따라 닿는 시나리오."""
    referrer_map = map_referrers(reference_map)
    reaches: list[Reach] = []
    for changed in list_changed:
        if not is_asset_change(changed):
            continue
        seen_set = find_referrer_closure(find_asset_of(changed), referrer_map)
        scenario_list = tuple(sorted(path for path in seen_set if path.endswith(SCENARIO_SUFFIX)))
        if scenario_list:
            reaches.append(Reach(changed, scenario_list))
    return reaches


def find_source_reach(source_map: Mapping[str, str], file_use_map: Mapping[str, Iterable[tuple[str, str]]], component_map: Mapping[str, Iterable[str]],
                      reference_map: Mapping[str, set[str]]) -> list[Reach]:
    """
    바뀐 소스(경로 → 글)마다 그 글이 정의한 감시 값 · 단계 · 개발 명령 · HUD 섹션 · Exec 메서드 · 로그 id 를 쓰는 시나리오와, @p component_map(경로 → 컴포넌트 이름)를
    놓은 파일을 여는 시나리오. @p file_use_map 는 Content 글 → 그 글이 쓰는 (종류, 이름)(`FileTokens.uses`), @p reference_map 는 참조 표다.
    """
    use_map: dict[tuple[str, str], set[str]] = {}
    for file, use_list in file_use_map.items():
        for use in use_list:
            use_map.setdefault(use, set()).add(file)
    referrer_map = map_referrers(reference_map)
    reaches: list[Reach] = []
    for path, text in source_map.items():
        user_set: set[str] = set()
        # 등록 줄은 린트 feature-refs 와 같은 읽기다(`common.cpp_text`). 반사 감시 값 · 개발 명령 · Exec 메서드는 런타임 헤더의 `PROPERTY | FUNCTION( … )` 메타데이터다.
        name_list = [(REGISTRATION_USES[registration.category], registration.name) for registration in find_dev_registrations(text)]
        name_list += [(DEV_WATCH, name) for name in find_reflected_dev_entries(text, "Watch")]
        name_list += [(DEV_COMMAND, name) for name in (*find_reflected_dev_entries(text, "DevCommand"), *EXEC_FUNCTION.findall(text))]
        name_list += [(LOG, name) for name in LOG_DEFINITION.findall(text)]
        name_list += [(COMPONENT, name) for name in component_map.get(path, ())]
        for use in name_list:
            user_set |= use_map.get(use, set())
        scenario_set = {found for user in user_set for found in _find_nearest_scenarios(user, referrer_map)}
        if scenario_set:
            reaches.append(Reach(path, tuple(sorted(scenario_set))))
    return reaches


def _sample(item_list: Sequence[str], limit: int) -> list[str]:
    """고르게 뽑은 @p limit 개(모자라면 전부) — 같은 입력이면 늘 같다."""
    if len(item_list) <= limit:
        return list(item_list)
    return [item_list[index * len(item_list) // limit] for index in range(limit)]


def select_reached(reaches: Sequence[Reach], selected_set: set[str], per_file: int, total: int) -> tuple[dict[str, list[str]], list[str]]:
    """(시나리오 → 그것을 고른 바뀐 파일들, 알림 줄). 이미 고른 시나리오(`selected_set`)는 다시 세지 않는다."""
    chosen_map: dict[str, list[str]] = {}
    line_list: list[str] = []
    for reach in sorted(reaches, key=lambda reach: (len(reach.scenario_list), reach.path)):   # 좁게 닿는 파일부터 — 상한에 걸려도 그 파일의 시나리오가 남는다
        rests = [scenario for scenario in reach.scenario_list if scenario not in selected_set]
        picked_list = _sample(rests, per_file)
        if len(picked_list) < len(rests):
            line_list.append(f"{reach.path} → 시나리오 {len(rests)} 개 가운데 {len(picked_list)} 개(나머지는 gpu-release, 넓게 닿는 소스는 거기서도 표본)")
        for scenario in picked_list:
            if scenario in chosen_map:
                chosen_map[scenario].append(reach.path)
            elif len(chosen_map) < total:
                chosen_map[scenario] = [reach.path]
    reached_set = {scenario for reach in reaches for scenario in reach.scenario_list} - selected_set
    if len(chosen_map) < len(reached_set):
        line_list.append(f"바뀐 파일이 닿는 시나리오 {len(reached_set)} 개 가운데 {len(chosen_map)} 개를 고른다(상한 {total})")
    return chosen_map, line_list


def select_source_scenarios(reaches: Sequence[Reach], wide: int, sample: int) -> set[str]:
    """
    gpu-release 가 바뀐 소스 때문에 돌 시나리오. 닿는 수가 @p wide 이하인 파일(제 시나리오를 가진 형식)은 전부고, 넘는 파일(자동화 단계 · 공용 감시 값처럼
    어느 시나리오나 쓰는 이름)은 changed 와 같이 고르게 뽑은 @p sample 개다 — 넓은 파일까지 전부 고르면 파일 하나가 전체 실행이 된다.
    """
    return {scenario for reach in reaches for scenario in (reach.scenario_list if len(reach.scenario_list) <= wide else _sample(reach.scenario_list, sample))}


def _read_type_text(project_root: Path, path: str) -> str:
    """
    바뀐 소스 @p path 와 같은 형식의 파일(같은 폴더 · 같은 이름의 헤더 · .inl · .cpp)의 글을 이은 것 — 닿음은 파일이 아니라 형식 단위로 센다.
    반사 감시 값 · 개발 명령은 헤더의 메타데이터 한 줄이고(`FUNCTION( Watch = "…" )`) 몸통은 .cpp 에 있어, 바뀐 파일의 글만 읽으면 몸통만 바꾼 커밋이 그 이름을 쓰는 시나리오에 닿지 않았다.
    이름이 다른 파일(그 헤더를 포함하는 .cpp)로는 넓히지 않는다 — 공용 헤더 하나가 거의 모든 시나리오에 닿는다.
    """
    file = project_root / path
    file_list = [file, *(sibling for suffix in CPP_TEXT_SUFFIXES if (sibling := file.with_suffix(suffix)) != file and sibling.is_file())]
    return "\n".join(sibling.read_text(encoding="utf-8", errors="replace") for sibling in file_list)


def _find_folder_components(folder: Path) -> list[str]:
    """@p folder 아래 C++ 글이 정의한 컴포넌트 이름."""
    return sorted({name for file in folder.rglob("*") if file.suffix in CPP_TEXT_SUFFIXES
                   for name in COMPONENT_CLASS.findall(file.read_text(encoding="utf-8", errors="replace"))})


def read_source_reach(project_root: Path, list_changed: Sequence[str], file_use_map: Mapping[str, Iterable[tuple[str, str]]],
                      reference_map: Mapping[str, set[str]]) -> list[Reach]:
    """바뀐 파일(@p list_changed, 저장소 기준) 가운데 제품 소스마다 그 형식(`_read_type_text`)이 정의한 이름을 쓰거나 컴포넌트를 놓은 시나리오."""
    source_map = {path: _read_type_text(project_root, path)
                  for path in list_changed if path.startswith("Source/") and path.endswith(CPP_TEXT_SUFFIXES) and not is_test_path(path)}
    folder_map: dict[str, list[str]] = {}
    component_map: dict[str, list[str]] = {}
    for path, text in source_map.items():
        folder = FEATURE_FOLDER.match(path)
        if folder is None:
            component_map[path] = COMPONENT_CLASS.findall(text)
            continue
        if folder.group(0) not in folder_map:
            folder_map[folder.group(0)] = _find_folder_components(project_root / folder.group(0))
        component_map[path] = folder_map[folder.group(0)]
    return find_source_reach(source_map, file_use_map, component_map, reference_map)


def read_reach(project_root: Path, list_changed: Sequence[str], contents: Sequence[str]) -> list[Reach]:
    """저장소에서 읽어 닿는 시나리오를 구한다. `list_changed` 는 저장소 기준 경로, `contents` 는 추적하는 Content 파일(저장소 기준)이다."""
    file_use_map, reference_map = read_reference_map(project_root, contents)
    changed_contents = [asset_id for path in list_changed if (asset_id := find_asset_id(path)) is not None]
    return find_asset_reach(changed_contents, reference_map) + read_source_reach(project_root, list_changed, file_use_map, reference_map)


def find_token_cache(project_root: Path) -> Path:
    """@p project_root 의 낱말 캐시 파일(본 트리 `build/Cache/IncludeIndexCache` — 역 포함 표와 같은 꼴의 캐시라 그 폴더를 같이 쓰고 `clean-dev-caches` 가 정리한다).
    트리 자리와 낱말을 뽑는 코드(`TOKEN_CODE_FILES`)의 내용이 이름에 든다. 코드가 바뀌면 옛 파일을 믿지 않고 새 파일로 다시 뽑는다."""
    digest = hashlib.sha256(str(project_root).encode("utf-8"))
    for path in TOKEN_CODE_FILES:
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return get_main_working_tree(project_root) / INCLUDE_INDEX_CACHE_DIR / f"content-tokens.{digest.hexdigest()[:16]}.json"


def read_file_tokens(project_root: Path, ids: Sequence[str], cache_file: Path | None) -> dict[str, FileTokens]:
    """
    에셋 id → 그 글에서 뽑은 낱말(@p ids 차례). @p cache_file 을 주면 고친 시각 · 크기가 같은 파일은 열지 않고 지난번에 뽑은 것을 쓴다(`IncludeIndex` 와 같은 판정).
    글 에셋 · 메타 7000 개를 모두 여는 데 25~40 초, stat 만은 1 초였다(2026-12-25, 다른 작업자와 디스크를 나눌 때).
    """
    cached_map: dict[str, list] = {}
    if cache_file is not None:
        with contextlib.suppress(OSError, ValueError):
            cached_map = read_json(cache_file)
    racy_after = time.time_ns() - INCLUDE_CACHE_RACY_NS
    entry_map: dict[str, list] = {}
    for asset_id in ids:
        path = project_root / make_source_disk_path(asset_id)
        stat = path.stat()
        cached = cached_map.get(asset_id)
        if cached is not None and cached[0] == stat.st_mtime_ns and cached[1] == stat.st_size:
            entry_map[asset_id] = cached
            continue
        tokens = extract_tokens(asset_id, path.read_text(encoding="utf-8", errors="replace"))
        entry_map[asset_id] = [stat.st_mtime_ns if stat.st_mtime_ns < racy_after else -1, stat.st_size,
                               list(tokens.paths), list(tokens.guids), list(tokens.includes), [list(use) for use in tokens.uses]]
    if cache_file is not None and entry_map != cached_map:
        cache_file.parent.mkdir(parents=True, exist_ok=True)
        replace_text_atomically(cache_file, json.dumps(entry_map))
    return {asset_id: FileTokens(tuple(paths), tuple(guids), tuple(includes), tuple((category, name) for category, name in uses))
            for asset_id, (_, _, paths, guids, includes, uses) in entry_map.items()}


def read_reference_map(project_root: Path, contents: Sequence[str]) -> tuple[dict[str, tuple[tuple[str, str], ...]], dict[str, set[str]]]:
    """(시나리오 · XML → 그 글이 쓰는 (종류, 이름), 글 에셋 → 그 글이 가리키는 Content 파일들), 모두 Content 기준. `contents` 는 추적하는 Content 파일(저장소 기준)이다."""
    from assets.asset_guid import load_rules
    ids = [asset_id for path in contents if (asset_id := find_asset_id(path)) is not None]
    content_set = frozenset(path for path in ids if not path.endswith(META_EXTENSION))
    tokens_map = read_file_tokens(project_root, [path for path in ids if path.endswith((*TEXT_SUFFIXES, META_EXTENSION))], find_token_cache(project_root))
    guid_map = {guid: find_asset_of(path) for path, tokens in tokens_map.items() if path.endswith(META_EXTENSION) for guid in tokens.guids}
    imported_list = load_rules(project_root).imported_list
    reference_map = {path: resolve_references(path, tokens, content_set, guid_map, imported_list) for path, tokens in tokens_map.items() if not path.endswith(META_EXTENSION)}
    return {path: tokens.uses for path, tokens in tokens_map.items() if tokens.uses}, reference_map


# ------------------------------------------------------------------------------
# 바뀐 파일에 기대는 단위 테스트 TU
# ------------------------------------------------------------------------------
# 닿는 테스트 상한. merge-branch 는 묶음마다 App 을 한 번 띄우고(기동 · 케이스 몇 초) 60 이면 몇 분이다.
# 더 넓게 닿는 공용 헤더 변경은 전체 실행과 같아 묶음 검증의 cpu 단계에 맡긴다.
DEPENDENT_TEST_LIMIT = 60
HEADER_SUFFIXES = HEADER_EXTENSIONS | {".inl"}


@dataclass(frozen=True)
class UnitReach:
    distance: int   # 건넌 포함 · 링크 수
    origin: str     # 닿게 한 바뀐 파일(저장소 기준 경로)
    guessed: bool   # 바뀐 .cpp 가 포함하는 헤더에서 출발한 근사(그 헤더의 정의가 이 .cpp 에 있으리라는 짐작)

    @property
    def rank(self) -> tuple[bool, int]:
        """가까운 차례의 열쇠. 근사로 닿은 것은 거리와 관계없이 짝 헤더 · 바뀐 헤더로 닿은 것 뒤다(공용 헤더를 포함하는 .cpp 는 거의 모든 테스트에 거리 2 로 닿는다)."""
        return self.guessed, self.distance


@dataclass(frozen=True)
class DependentSelection:
    changed: list[str]     # 바뀐 테스트(그대로 돈다)
    dependent: list[str]   # 바뀐 소스에 기대는 테스트, 가까운 차례 · 같은 자리는 이름 차례
    limit: int

    def list_run(self) -> list[str]:
        return [*self.changed, *self.dependent[:self.limit]]

    def count_dropped(self) -> int:
        return max(0, len(self.dependent) - self.limit)

    def describe(self) -> str:
        return (f"바뀐 테스트 {len(self.changed)} · 닿는 테스트 {len(self.dependent)} · 뺀 것 {self.count_dropped()}"
                f"(상한 {self.limit}, 넘은 것은 묶음 검증 cpu 단계가 돈다)")


def select_nearest(list_changed: Sequence[str], rank_map: Mapping[str, tuple[bool, int]], limit: int = DEPENDENT_TEST_LIMIT) -> DependentSelection:
    """@p rank_map(테스트 → `UnitReach.rank`)에서 바뀐 테스트를 빼고 가까운 차례로 늘어놓는다."""
    changed_set = set(list_changed)
    dependent_list = sorted((name for name in rank_map if name not in changed_set), key=lambda name: (rank_map[name], name))
    return DependentSelection(list(dict.fromkeys(list_changed)), dependent_list, limit)


def find_include_index_cache(tree_root: Path) -> Path:
    """닿는 테스트를 고르는 역 포함 표의 캐시 폴더(본 트리 `build/Cache/IncludeIndexCache`, `IncludeIndex` 의 cache_folder). merge-branch 와 changed 단계가 같은 캐시를 나눈다.
    캐시 없이는 부를 때마다 C++ 파일 7700 개를 모두 연다(2026-12-25 changed 단계에서 7~23 초, 캐시가 있으면 0.5 초)."""
    return get_main_working_tree(tree_root) / INCLUDE_INDEX_CACHE_DIR


def _list_pair_headers(path: str, tree_root: Path) -> list[str]:
    """.cpp 의 짝 헤더(같은 폴더 · 같은 이름, tidy `select_entries` 와 같은 짝) 가운데 있는 것."""
    return [Path(path).with_suffix(suffix).as_posix() for suffix in sorted(HEADER_EXTENSIONS) if (tree_root / Path(path).with_suffix(suffix)).is_file()]


def _list_included_sources(path: str, tree_root: Path) -> list[str]:
    """@p path 가 따옴표로 포함하는 `Source/` 헤더 가운데 있는 것."""
    file = tree_root / path
    if not file.is_file():
        return []
    return [f"Source/{include}" for include in QUOTED_INCLUDE.findall(file.read_text(encoding="utf-8", errors="replace"))
            if Path(include).suffix.lower() in HEADER_SUFFIXES and (tree_root / "Source" / include).is_file()]


def _add_start(start_map: dict[str, tuple[int, str]], header: str, distance: int, origin: str) -> None:
    if header not in start_map or start_map[header][0] > distance:
        start_map[header] = (distance, origin)


def _find_linked_units(start_map: Mapping[str, tuple[int, str]], index: IncludeIndex, tree_root: Path) -> dict[str, tuple[int, str]]:
    """@p start_map 를 포함하는 .cpp, 그리고 닿은 Source .cpp 의 짝 헤더를 포함하는 .cpp(바뀐 헤더 → 구현 .cpp → 그 짝 헤더를 쓰는 쪽). 링크는 한 번만 건넌다 — 더 건너면 거의 모든 테스트에 닿는다."""
    unit_map = index.find_including_units(start_map, tree_root)
    link_map: dict[str, tuple[int, str]] = {}
    for unit, (distance, origin) in unit_map.items():
        if unit.startswith("Source/"):
            for header in _list_pair_headers(unit, tree_root):
                if header not in start_map:
                    _add_start(link_map, header, distance + 1, origin)
    for unit, reach in index.find_including_units(link_map, tree_root).items():
        if unit not in unit_map or unit_map[unit][0] > reach[0]:
            unit_map[unit] = reach
    return unit_map


def find_dependent_tests(list_changed: Sequence[str], index: IncludeIndex, tree_root: Path) -> dict[str, UnitReach]:
    """
    바뀐 파일에 닿는 단위 테스트 TU(`Test/Unit/…` .cpp) → 가장 가까운 닿음. 바뀐 테스트 TU 자신은 뺀다.
    바뀐 헤더(.h · .hpp · .inl)와 바뀐 .cpp 의 짝 헤더에서 출발하고, 닿은 구현 .cpp 의 짝 헤더로 한 번 더 건넌다(`_find_linked_units`).
    짝이 아닌 헤더의 선언을 바뀐 .cpp 에서 정의한 경우는 그 .cpp 가 포함하는 Source 헤더에서 출발해 근사한다(`UnitReach.guessed`).
    """
    exact_map: dict[str, tuple[int, str]] = {}
    guess_map: dict[str, tuple[int, str]] = {}
    for name in list_changed:
        suffix = Path(name).suffix.lower()
        if suffix in HEADER_SUFFIXES:
            _add_start(exact_map, name, 0, name)
        elif suffix in SOURCE_EXTENSIONS and name.startswith("Source/"):
            for header in _list_pair_headers(name, tree_root):
                _add_start(exact_map, header, 0, name)
            for header in _list_included_sources(name, tree_root):
                _add_start(guess_map, header, 0, name)
    reach_map = {unit: UnitReach(distance, origin, True) for unit, (distance, origin) in _find_linked_units(guess_map, index, tree_root).items()}
    reach_map |= {unit: UnitReach(distance, origin, False) for unit, (distance, origin) in _find_linked_units(exact_map, index, tree_root).items()}
    changed_set = set(list_changed)
    return {unit: reach for unit, reach in sorted(reach_map.items()) if unit.startswith(UNIT_TEST_ROOT) and unit not in changed_set}
