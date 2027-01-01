"""
Scripts/verify/affected_tests.py

바뀐 파일이 닿는 시나리오를 고른다 — 시나리오가 여는 씬 · 에셋의 참조 닫힘과, 시나리오가 쓰는 단계 · 감시 값 · 로그 id 를 정의한 소스.

묶음 검증의 changed 단계(`verify-history changed`)는 시나리오 XML · 골든이 바뀐 것만 골라, 셰이더 · 머티리얼 · 게임 데이터 · 감시 값이 바뀌어 지는 시나리오는 gpu-release 끝에서야 졌다.

  에셋   시나리오 글(주석 밖)이 적은 Content 경로 · GUID 에서 시작해, 그 파일들이 적은 것을 끝까지 따라간다(씬 → 프리팹 → 머티리얼 → 셰이더 → `#include`).
         커밋한 파일에 없는 임포트 산출물(아직 임포트하지 않은 자리)은 같은 콘텐츠 경로의 원본(`iterate_imported_sources`)으로 푼다(`Config/Dev/AssetIdentity.json`).
         산출물 GUID 는 원본 `.meta` 의 산출물 표 줄이라 임포트하지 않은 작업 트리에서도 원본으로 이어진다.
         엔진이 코드로 고르는 기본 에셋(패스 셰이더)과 이름으로 고르는 카탈로그 항목은 보지 못한다 — 모든 시나리오에 닿는 것이라 gpu-release 의 몫이다.
  소스   바뀐 .cpp · 헤더의 형식(`_read_type_text` — 같은 폴더 · 같은 이름의 헤더 · .inl · .cpp, 이름이 다른 파일에 둔 몸통이면 그 형식의 헤더)이 정의한 감시 값 · 단계 · 개발 명령 ·
         HUD 섹션 · 개발 명령 메서드를 시나리오가 `watch=` · `<단계` · `line="명령 …"` 으로 쓰면 닿는다. 로그 id 는 시나리오가 `<ExpectLog | AllowLog id=` 로 적은 글이 그 형식의 글에
         글자 리터럴로 있으면 닿는다(`context.addError( "…"` 같은 도우미를 거쳐도). 단계 · 감시 값 등록 매크로는 이름으로 글자 리터럴만 받으므로(`"" pType` · `"" pName`,
         상수 변수면 컴파일 오류) 정규식이 모든 등록 줄을 읽는다.
         또 그 형식이 정의한 컴포넌트를 태그(`<…Component`)로 놓은 씬 · 프리팹을 여는 가장 가까운 시나리오(`_find_nearest_scenarios`)에도 닿는다. 키트 · 샘플 게임 폴더(`FEATURE_FOLDER`) 안의 파일은
         규칙 · 뷰모델처럼 컴포넌트가 없어도 그 폴더의 컴포넌트가 놓인 곳에 닿는다.
         간접 닿음(파일마다 따로 센다 — 직접 닿음에 섞으면 넓어져 gpu-release 가 직접 닿는 것까지 표본만 돈다): 다른 파일의 등록 줄이 그 형식을 읽는 이름(`Dev` 의 감시 값 파일 → 런타임 형식,
         `SourceUses.reads`), 그 형식의 컴포넌트를 코드로 붙이는 파일의 컴포넌트가 놓인 곳(`SourceUses.attaches`).
         보지 못하는 것: 등록 콜백이 형식 이름을 적지 않고 읽는 값(다른 파일의 함수 · `auto` 로 받은 것).
         두 번 건넌 부착(붙이는 컴포넌트도 코드가 붙인 것)은 잇지 않는다 — 끝까지 건너도 시나리오가 더 붙는 파일이 없다(2026-12-28, 부착 대상 형식의 파일 99 개 가운데 0 개).
  상한   파일 하나가 닿는 시나리오가 `_changedReachPerFile` 을 넘으면(공통 셰이더 · `Assets.Pending`) 고르게 뽑은 그 수만, 모두 합쳐 `_changedReachTotal` 까지만 고른다
         (`Scripts/verify/Verify.json`). 빼 놓은 수는 줄로 남기고 gpu-release 가 돈다(에셋은 전부, 소스는 `select_source_scenarios`).
  캐시   에셋 글에서 뽑은 낱말(`FileTokens`)과 소스에서 뽑은 낱말(`SourceUses`)은 파일마다 고친 시각 · 크기와 함께 본 트리 `build/Cache/IncludeIndexCache` 에 둔다(`_read_by_stat`).
         묶음 검증 한 번에 changed · gpu-release 가 저마다 이 표를 만드는데, 바뀌지 않은 파일은 열지 않는다.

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
from typing import Callable, Iterable, Mapping, Sequence

from assets import asset_guid
from common import content_layout, cpp_text, include_graph
from common.include_graph import INCLUDE_CACHE_RACY_NS, INCLUDE_INDEX_CACHE_DIR, QUOTED_INCLUDE, HEADER_EXTENSIONS, SOURCE_EXTENSIONS, IncludeIndex
from common.config_file import read_json
from common.cpp_text import (CPP_IDENTIFIER, DEV_COMMAND, DEV_HUD, DEV_STEP, DEV_WATCH, find_dev_registrations, find_function_spans, find_reflected_dev_entries, match_brace,
                             strip_code, strip_comments_and_strings)
from common.git import get_main_working_tree
from common.content_layout import SCENARIO_SUFFIX, find_scenario_uses
from common.project_constants import CPP_TEXT_SUFFIXES, is_shader_source
from common.project_paths import EDITOR_FOLDER, SOURCE_FOLDER, SOURCE_ROOT, UNIT_TEST_ROOT, is_test_path
from common.file_store import replace_text_atomically
from assets.asset_guid import META_EXTENSION, ImportedFolder, find_asset_id, find_base_asset_id, iterate_imported_sources, make_import_source_id, make_source_disk_path, parse_meta


# ------------------------------------------------------------------------------
# 바뀐 파일이 닿는 시나리오
# ------------------------------------------------------------------------------
#: 셰이더(`is_shader_source`) 말고 다른 파일을 적는 글 에셋. 나머지(그림 · 소리 · 모델)는 잎이다.
TEXT_SUFFIXES = (".xml", ".material", ".json", ".pipeline")
COMMENT = re.compile(r"<!--.*?-->|/\*.*?\*/", re.S)
# 낱말 머리에서만 시작하고 첫 마디를 되물리지 않는다. 없으면 `/` 없는 긴 낱말(직렬화한 바이트 · 해시)마다 위치를 하나씩 옮겨 다시 맞춰 보아
# 길이의 제곱으로 느려진다(Content 2053 개에 2.6 초). 찾는 낱말은 같다.
PATH_TOKEN = re.compile(r"(?<![A-Za-z0-9_\-])[A-Za-z0-9_\-]++(?:/[A-Za-z0-9_.\-]+)+")
GUID_TOKEN = re.compile(r"\b[0-9a-f]{32}\b")
#: `FUNCTION( …, DevCommand )` · `FUNCTION( DevCommand = "…" )` 가 붙은 메서드의 이름 — 시나리오가 `exec <오브젝트> <이름> …` 으로 부른다(`ExecFunctionCommand::run` 이 메서드 이름으로 찾는다). 글 안의 `DevCommand` 는 건너뛴다.
EXEC_FUNCTION = re.compile(r'\bFUNCTION\((?:[^()"]|"(?:[^"\\\n]|\\.)*")*\bDevCommand\s*(?:=\s*"(?:[^"\\\n]|\\.)*"\s*)?(?:,(?:[^()"]|"(?:[^"\\\n]|\\.)*")*)?\)[^;{(]*?\b(\w+)\s*\(')
SHADER_INCLUDE_ROOTS = ("engine/shaders", "common/shaders")   # 자기 폴더 다음에 찾는 자리(C++ ShaderSourceResolver 의 include 루트 도메인)
LOG = "log"
COMPONENT = "component"
#: 씬 · 프리팹은 컴포넌트를 클래스 이름 태그로 놓는다.
COMPONENT_TAG = re.compile(r"<([A-Za-z0-9_]+Component)\b")
#: 컴포넌트 클래스의 정의(상속 목록이 있는 것 — 앞 선언은 아니다).
COMPONENT_CLASS = re.compile(r"\bclass\s+(?:SW_\w+\s+)?(\w+Component)\s*(?:final\s*)?:(?!:)")
#: 키트(`Kits/<갈래>/<장르>/<키트>`) · 샘플 게임(`Samples/<게임 묶음>/<게임>`) 폴더. 그 안 파일은 폴더가 정의한 컴포넌트에 함께 닿는다.
FEATURE_FOLDER = re.compile(r"Source/Game/(?:Framework/Kits/[^/]+/[^/]+|Samples/[^/]+)/[^/]+(?=/)")
#: 에디터 자체 테스트(`--test-editor`)는 App 에 지어 넣어 시나리오가 부른다 — 테스트 소스지만 닿음을 센다.
EDITOR_SELF_TEST_ROOT = f"{UNIT_TEST_ROOT}{EDITOR_FOLDER}/"
#: 파일 위쪽(namespace 안 한 칸까지)에 적은 형식의 정의. 중첩 형식은 이름이 파일마다 겹쳐(`Record` · `Params`) 세지 않고, 앞 선언 · `enum class` 는 맞지 않는다.
TYPE_DEFINITION = re.compile(r"^ {0,4}(?:template\s*<[^>\n]*>\s*)?(?:class|struct)\s+(?:alignas\([^)\n]*\)\s*)?(?:SW_\w+\s+)?(\w+)\s*(?:final\s*)?(?::(?!:)|\{|$)", re.M)
#: 코드가 컴포넌트를 붙이는 줄 — `addComponent<T>` · 이름으로 붙이는 `addComponent…( … "XxxComponent"`.
COMPONENT_ATTACH = re.compile(r'\b\w*[aA]ddComponent\w*(?:\s*<\s*(?:\w+::)*(\w+)|\s*\([^;()]*?"(\w+Component)")')
#: 소스 낱말을 읽을 파일을 고르는 첫 거르기 — 등록 매크로의 머리나 컴포넌트 부착이 없는 글은 더 보지 않는다.
SOURCE_USE_HINT = re.compile(r"SW_AUTOMATION_|SW_DEV_|SW_DEBUG_HUD_|ddComponent")
#: 소스의 등록 종류 → 시나리오가 그 이름을 쓰는 종류(`extract_tokens`). 디버그 HUD 섹션 · 분류도 명령 줄의 낱말이다(`line="hud.print physics"`).
REGISTRATION_USES = {DEV_WATCH: DEV_WATCH, DEV_STEP: DEV_STEP, DEV_COMMAND: DEV_COMMAND, DEV_HUD: DEV_COMMAND}
#: `constexpr` 상수 · 표의 정의(함수는 이름 앞의 `(` 에 걸려 맞지 않는다). 맞은 끝이 초기화 식의 시작이다.
CONSTANT_DEFINITION = re.compile(r"\bconstexpr\b[^;=(){}]*?\b(\w+)\s*(?:\[[^\]\n]*\]\s*)?(?==|\{)")
STATEMENT_STOP = re.compile(r"[{;]")
#: 글에서 낱말을 뽑는 코드(`extract_tokens` · `_extract_source_uses` 와 그것이 쓰는 메타 읽기 · 정규식)가 있는 파일. 내용이 캐시의 지문에 든다. 메타 칸 이름은
#: `ScriptMember.<형식>.<칸>` 의 철자가 곧 값이라 바뀌면 asset_guid.py 도 바뀐다.
TOKEN_CODE_FILES = tuple(Path(file) for file in (__file__, asset_guid.__file__, include_graph.__file__, content_layout.__file__, cpp_text.__file__))


@dataclass(frozen=True)
class Reach:
    """바뀐 파일 하나가 닿는 시나리오들(Content 기준, 이름 순)."""

    path: str
    list_scenario: tuple[str, ...]


@dataclass(frozen=True)
class FileTokens:
    """글 에셋 · 메타 하나에서 뽑은 낱말. 낱말이 가리키는 파일은 Content 목록 전체가 있어야 정해지므로(`resolve_references`) 캐시에는 낱말만 둔다."""

    paths: tuple[str, ...]                # 주석 밖의 경로 낱말
    guids: tuple[str, ...]                # 주석 밖의 GUID 낱말. 메타는 원본 GUID 와 산출물 표의 GUID
    includes: tuple[str, ...]             # 셰이더의 따옴표 include
    uses: tuple[tuple[str, str], ...]     # 시나리오가 쓰는 (종류, 이름)(`content_layout.find_scenario_uses`), 다른 XML 은 놓은 컴포넌트(`COMPONENT`)


@dataclass(frozen=True)
class SourceUses:
    """소스 파일 하나에서 뽑은 낱말 — 바뀐 형식의 간접 닿음에 쓴다."""

    reads: tuple[tuple[str, str, tuple[str, ...]], ...]   # 등록 줄마다 (시나리오가 쓰는 종류, 이름, 등록 인자와 같은 파일의 콜백 몸통 · 상수가 적은 형식 낱말)
    attaches: tuple[str, ...]                              # 코드가 붙이는 컴포넌트 이름


def _find_statement_end(code: str, index: int) -> int:
    """@p index 가 든 문장의 `;` 자리. 중괄호(묶음 초기화 · 람다 몸통) 안의 `;` 는 건너뛴다."""
    while (found := STATEMENT_STOP.search(code, index)) is not None and found.group() == "{":
        index = match_brace(code, found.start()) + 1
    return len(code) if found is None else found.start()


def _find_registration_reads(text: str) -> list[tuple[str, str, tuple[str, ...]]]:
    """
    등록 줄마다 그것이 읽는 형식 낱말 — 인자 목록과, 거기서 이름으로 이어지는 같은 파일의 함수(머리 · 몸통) · `constexpr` 상수(선언 문장)에 적은 대문자 낱말. 끝까지 따라간다.
    게터를 상수에 담아 등록하면(`constexpr auto kRead = &tryGet<&EngineConfig::_render>;`) 형식 이름은 그 식에만 있다.
    포함 관계로 넓히면 감시 값 파일 하나가 포함하는 헤더 전부에 닿아 지난 100 커밋에서 시나리오 7092 개를 더 골랐다.
    """
    list_registration = find_dev_registrations(text)
    if not list_registration:
        return []
    code = strip_code(text)   # 같은 길이 — 등록 줄의 자리를 그대로 쓴다
    map_body: dict[str, list[str]] = {}
    for span in find_function_spans(code):
        head = max(code.rfind(character, 0, span.open_index) for character in ";{}") + 1
        map_body.setdefault(span.name.rsplit("::", 1)[-1], []).append(code[head:span.close_index])
    for match in CONSTANT_DEFINITION.finditer(code):
        map_body.setdefault(match.group(1), []).append(code[match.start():_find_statement_end(code, match.end())])
    list_read: list[tuple[str, str, tuple[str, ...]]] = []
    for registration in list_registration:
        set_name = set(CPP_IDENTIFIER.findall(code[registration.start:registration.end]))
        list_open = [name for name in set_name if name in map_body]
        set_called = set(list_open)
        while list_open:
            for body in map_body[list_open.pop()]:
                for name in CPP_IDENTIFIER.findall(body):
                    set_name.add(name)
                    if name in map_body and name not in set_called:
                        set_called.add(name)
                        list_open.append(name)
        list_read.append((REGISTRATION_USES[registration.category], registration.name, tuple(sorted(name for name in set_name if name[0].isupper()))))
    return list_read


def _extract_source_uses(text: str) -> SourceUses:
    """@p text(C++ 글)에서 등록 줄이 읽는 형식과 코드가 붙이는 컴포넌트를 뽑는다."""
    if SOURCE_USE_HINT.search(text) is None:
        return SourceUses((), ())
    attaches = (typed or named for typed, named in COMPONENT_ATTACH.findall(text))
    return SourceUses(tuple(_find_registration_reads(text)), tuple(sorted({name for name in attaches if name.endswith("Component")})))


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
        list_use = [(category, name) for category, list_found in ((DEV_WATCH, uses.watch), (DEV_STEP, uses.step), (LOG, uses.log_id), (DEV_COMMAND, uses.command_line))
                    for found in list_found for name in found.split()]
    else:
        list_use = [(COMPONENT, name) for name in COMPONENT_TAG.findall(plain)] if path.endswith(".xml") else []
    return FileTokens(tuple(dict.fromkeys(PATH_TOKEN.findall(plain))), tuple(dict.fromkeys(GUID_TOKEN.findall(plain))),
                      tuple(QUOTED_INCLUDE.findall(plain)) if is_shader_source(path) else (), tuple(dict.fromkeys(list_use)))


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


def resolve_references(path: str, tokens: FileTokens, set_content: frozenset[str] | set[str], map_guid: Mapping[str, str], list_imported: Sequence[ImportedFolder]) -> set[str]:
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


def _find_nearest_scenarios(asset: str, map_referrer: Mapping[str, set[str]]) -> set[str]:
    """@p asset 에서 참조를 거꾸로 한 걸음씩 가며 시나리오가 처음 나오는 거리의 시나리오들(@p asset 이 시나리오면 자신). 끝까지 따라가면 미니게임 목록을 지나 허브를 여는 시나리오 전부가 된다."""
    set_seen = {asset}
    set_level = {asset}
    while set_level:
        set_scenario = {path for path in set_level if path.endswith(SCENARIO_SUFFIX)}
        if set_scenario:
            return set_scenario
        set_level = {referrer for path in set_level for referrer in map_referrer.get(path, ())} - set_seen
        set_seen |= set_level
    return set()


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


def find_source_reach(map_source: Mapping[str, str], map_file_use: Mapping[str, Iterable[tuple[str, str]]], map_component: Mapping[str, Iterable[str]],
                      map_reference: Mapping[str, set[str]], map_indirect: Mapping[str, Iterable[tuple[str, str]]] | None = None) -> list[Reach]:
    """
    바뀐 소스(경로 → 글)마다 그 글이 정의한 감시 값 · 단계 · 개발 명령(메서드 이름 포함) · HUD 섹션과 글자 리터럴로 적은 로그 id 를 쓰는 시나리오와, @p map_component(경로 → 컴포넌트 이름)를
    놓은 파일을 여는 시나리오. @p map_indirect(경로 → (종류, 이름))의 이름이 닿는 시나리오는 직접 닿는 것을 뺀 뒤 그 파일의 둘째 `Reach` 다.
    @p map_file_use 는 Content 글 → 그 글이 쓰는 (종류, 이름)(`FileTokens.uses`), @p map_reference 는 참조 표다.
    """
    map_use: dict[tuple[str, str], set[str]] = {}
    for file, list_use in map_file_use.items():
        for use in list_use:
            map_use.setdefault(use, set()).add(file)
    map_referrer = map_referrers(map_reference)
    set_log = {name for category, name in map_use if category == LOG}

    def find_scenarios(list_name: Iterable[tuple[str, str]]) -> set[str]:
        set_user = {user for use in list_name for user in map_use.get(use, ())}
        return {found for user in set_user for found in _find_nearest_scenarios(user, map_referrer)}

    list_reach: list[Reach] = []
    for path, text in map_source.items():
        # 등록 줄은 린트 feature-refs 와 같은 읽기다(`common.cpp_text`). 반사 감시 값 · 개발 명령은 런타임 헤더의 `PROPERTY | FUNCTION( … )` 메타데이터다.
        list_name = [(REGISTRATION_USES[registration.category], registration.name) for registration in find_dev_registrations(text)]
        list_name += [(DEV_WATCH, name) for name in find_reflected_dev_entries(text, "Watch")]
        list_name += [(DEV_COMMAND, name) for name in (*find_reflected_dev_entries(text, "DevCommand"), *EXEC_FUNCTION.findall(text))]
        list_name += [(LOG, name) for name in set_log if f'"{name}"' in text]
        list_name += [(COMPONENT, name) for name in map_component.get(path, ())]
        set_direct = find_scenarios(list_name)
        set_indirect = find_scenarios((map_indirect or {}).get(path, ())) - set_direct
        list_reach += [Reach(path, tuple(sorted(found))) for found in (set_direct, set_indirect) if found]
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
            list_line.append(f"{reach.path} → 시나리오 {len(list_rest)} 개 가운데 {len(list_picked)} 개(나머지는 gpu-release, 넓게 닿는 소스는 거기서도 표본)")
        for scenario in list_picked:
            if scenario in map_chosen:
                map_chosen[scenario].append(reach.path)
            elif len(map_chosen) < total:
                map_chosen[scenario] = [reach.path]
    set_reached = {scenario for reach in list_reach for scenario in reach.list_scenario} - set_selected
    if len(map_chosen) < len(set_reached):
        list_line.append(f"바뀐 파일이 닿는 시나리오 {len(set_reached)} 개 가운데 {len(map_chosen)} 개를 고른다(상한 {total})")
    return map_chosen, list_line


def select_source_scenarios(list_reach: Sequence[Reach], wide: int, sample: int) -> set[str]:
    """
    gpu-release 가 바뀐 소스 때문에 돌 시나리오. 닿는 수가 @p wide 이하인 파일(제 시나리오를 가진 형식)은 전부고, 넘는 파일(자동화 단계 · 공용 감시 값처럼
    어느 시나리오나 쓰는 이름)은 changed 와 같이 고르게 뽑은 @p sample 개다 — 넓은 파일까지 전부 고르면 파일 하나가 전체 실행이 된다.
    """
    return {scenario for reach in list_reach for scenario in (reach.list_scenario if len(reach.list_scenario) <= wide else _sample(reach.list_scenario, sample))}


def _list_type_files(file: Path) -> list[Path]:
    """@p file 과 같은 폴더 · 같은 이름의 헤더 · .inl · .cpp(자신이 앞)."""
    return [file, *(sibling for suffix in CPP_TEXT_SUFFIXES if (sibling := file.with_suffix(suffix)) != file and sibling.is_file())]


def _read_texts(list_file: Iterable[Path]) -> str:
    return "\n".join(file.read_text(encoding="utf-8", errors="replace") for file in list_file)


def _read_type_text(project_root: Path, path: str) -> str:
    """
    바뀐 소스 @p path 와 같은 형식의 파일의 글을 이은 것 — 닿음은 파일이 아니라 형식 단위로 센다.
    반사 감시 값 · 개발 명령은 헤더의 메타데이터 한 줄이고(`FUNCTION( Watch = "…" )`) 몸통은 .cpp 에 있어, 바뀐 파일의 글만 읽으면 몸통만 바꾼 커밋이 그 이름을 쓰는 시나리오에 닿지 않았다.
    몸통을 이름이 다른 .cpp 에 나눠 두면(`Foo.h` 의 메서드를 `FooRows.cpp` 가 정의) 그 .cpp 가 정의한 메서드의 형식을 선언한 포함 헤더와 그 짝이 더 든다.
    포함만 하는 헤더로는 넓히지 않는다 — 공용 헤더 하나가 거의 모든 시나리오에 닿는다.
    """
    file = project_root / path
    list_file = _list_type_files(file)
    if file.suffix == ".cpp" and file.is_file():
        text = _read_texts([file])
        set_member_of = {span.name.split("::")[-2] for span in find_function_spans(strip_code(text)) if "::" in span.name and "#" not in span.name}
        for include in QUOTED_INCLUDE.findall(text) if set_member_of else ():
            header = project_root / SOURCE_FOLDER / include
            if header not in list_file and header.is_file() and set_member_of & set(TYPE_DEFINITION.findall(strip_comments_and_strings(_read_texts([header])))):
                list_file += [found for found in _list_type_files(header) if found not in list_file]
    return _read_texts(list_file)


def _find_folder_components(folder: Path) -> list[str]:
    """@p folder 아래 C++ 글이 정의한 컴포넌트 이름."""
    return sorted({name for file in folder.rglob("*") if file.suffix in CPP_TEXT_SUFFIXES
                   for name in COMPONENT_CLASS.findall(file.read_text(encoding="utf-8", errors="replace"))})


def _find_components(project_root: Path, path: str, text: str, map_folder: dict[str, list[str]]) -> list[str]:
    """소스 @p path(형식의 글 @p text)가 함께 닿는 컴포넌트 — 키트 · 샘플 게임 폴더면 그 폴더의 것(@p map_folder 에 기억), 아니면 그 형식이 정의한 것."""
    folder = FEATURE_FOLDER.match(path)
    if folder is None:
        return COMPONENT_CLASS.findall(text)
    if folder.group(0) not in map_folder:
        map_folder[folder.group(0)] = _find_folder_components(project_root / folder.group(0))
    return map_folder[folder.group(0)]


def _read_source_uses(project_root: Path, cache_file: Path | None) -> dict[str, SourceUses]:
    """`Source` 의 C++ 파일(저장소 기준) → 뽑은 낱말. 바뀌지 않은 파일은 @p cache_file 의 것을 쓴다(캐시 없이 파일 6900 개를 읽으면 7~15 초)."""
    map_path = {file.relative_to(project_root).as_posix(): file for file in (project_root / SOURCE_FOLDER).rglob("*") if file.suffix in CPP_TEXT_SUFFIXES}

    def extract(path: str, text: str) -> list:
        uses = _extract_source_uses(text)
        return [[[category, name, list(types)] for category, name, types in uses.reads], list(uses.attaches)]

    return {path: SourceUses(tuple((category, name, tuple(types)) for category, name, types in reads), tuple(attaches))
            for path, (reads, attaches) in _read_by_stat(map_path, cache_file, extract).items()}


def _find_indirect_uses(project_root: Path, map_source: Mapping[str, str], map_folder: dict[str, list[str]]) -> dict[str, list[tuple[str, str]]]:
    """
    바뀐 소스(경로 → 형식의 글)마다 간접으로 닿는 (종류, 이름): 그 형식을 읽는 다른 파일의 등록 이름과, 그 형식의 컴포넌트를 코드로 붙이는 파일의 컴포넌트.
    """
    map_type = {path: set(TYPE_DEFINITION.findall(strip_comments_and_strings(text))) for path, text in map_source.items()}
    if not any(map_type.values()):
        return {}
    map_source_uses = _read_source_uses(project_root, find_cache_file(project_root, "source-uses"))
    map_reader: dict[str, set[tuple[str, str]]] = {}     # 형식 → 그것을 읽는 등록
    map_attacher: dict[str, set[str]] = {}               # 컴포넌트 → 그것을 붙이는 파일
    for path, uses in map_source_uses.items():
        for category, name, list_type in uses.reads:
            for type_name in list_type:
                map_reader.setdefault(type_name, set()).add((category, name))
        for component in uses.attaches:
            map_attacher.setdefault(component, set()).add(path)
    map_host: dict[str, list[str]] = {}                  # 붙이는 파일 → 그 파일의 컴포넌트
    map_indirect: dict[str, list[tuple[str, str]]] = {}
    for path, set_type in map_type.items():
        list_use = [use for type_name in sorted(set_type) for use in sorted(map_reader.get(type_name, ()))]
        for host_path in sorted({found for type_name in set_type for found in map_attacher.get(type_name, ())}):
            if host_path not in map_host:
                map_host[host_path] = _find_components(project_root, host_path, _read_texts(_list_type_files(project_root / host_path)), map_folder)
            list_use += [(COMPONENT, name) for name in map_host[host_path]]
        map_indirect[path] = list_use
    return map_indirect


def read_source_reach(project_root: Path, list_changed: Sequence[str], map_file_use: Mapping[str, Iterable[tuple[str, str]]],
                      map_reference: Mapping[str, set[str]]) -> list[Reach]:
    """바뀐 파일(@p list_changed, 저장소 기준) 가운데 제품 소스 · 에디터 자체 테스트마다 그 형식(`_read_type_text`)이 직접 · 간접으로 닿는 시나리오."""
    map_source = {path: _read_type_text(project_root, path) for path in list_changed
                  if path.endswith(CPP_TEXT_SUFFIXES) and (path.startswith(EDITOR_SELF_TEST_ROOT) or path.startswith(SOURCE_ROOT) and not is_test_path(path))}
    if not map_source:
        return []
    map_folder: dict[str, list[str]] = {}
    map_component = {path: _find_components(project_root, path, text, map_folder) for path, text in map_source.items()}
    return find_source_reach(map_source, map_file_use, map_component, map_reference, _find_indirect_uses(project_root, map_source, map_folder))


def read_reach(project_root: Path, list_changed: Sequence[str], list_content: Sequence[str]) -> list[Reach]:
    """저장소에서 읽어 닿는 시나리오를 구한다. `list_changed` 는 저장소 기준 경로, `list_content` 는 추적하는 Content 파일(저장소 기준)이다."""
    map_file_use, map_reference = read_reference_map(project_root, list_content)
    list_changed_content = [asset_id for path in list_changed if (asset_id := find_base_asset_id(path)) is not None]
    return find_asset_reach(list_changed_content, map_reference) + read_source_reach(project_root, list_changed, map_file_use, map_reference)


def find_cache_file(project_root: Path, stem: str) -> Path:
    """@p project_root 의 캐시 파일(본 트리 `build/Cache/IncludeIndexCache` — 역 포함 표와 같은 꼴의 캐시라 그 폴더를 같이 쓰고 `clean-dev-caches` 가 정리한다).
    트리 자리와 낱말을 뽑는 코드(`TOKEN_CODE_FILES`)의 내용이 이름에 든다. 코드가 바뀌면 옛 파일을 믿지 않고 새 파일로 다시 뽑는다."""
    digest = hashlib.sha256(str(project_root).encode("utf-8"))
    for path in TOKEN_CODE_FILES:
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return get_main_working_tree(project_root) / INCLUDE_INDEX_CACHE_DIR / f"{stem}.{digest.hexdigest()[:16]}.json"


def _read_by_stat(map_path: Mapping[str, Path], cache_file: Path | None, extract: Callable[[str, str], list]) -> dict[str, list]:
    """
    열쇠 → `extract(열쇠, 파일 글)`(JSON 으로 쓸 수 있는 목록, @p map_path 차례). @p cache_file 을 주면 고친 시각 · 크기가 같은 파일은 열지 않고 지난번에 뽑은 것을 쓴다
    (`IncludeIndex` 와 같은 판정).
    """
    map_cached: dict[str, list] = {}
    if cache_file is not None:
        with contextlib.suppress(OSError, ValueError):
            map_cached = read_json(cache_file)
    racy_after = time.time_ns() - INCLUDE_CACHE_RACY_NS
    map_entry: dict[str, list] = {}
    for key, path in map_path.items():
        stat = path.stat()
        cached = map_cached.get(key)
        if cached is not None and cached[0] == stat.st_mtime_ns and cached[1] == stat.st_size:
            map_entry[key] = cached
            continue
        map_entry[key] = [stat.st_mtime_ns if stat.st_mtime_ns < racy_after else -1, stat.st_size, extract(key, path.read_text(encoding="utf-8", errors="replace"))]
    if cache_file is not None and map_entry != map_cached:
        cache_file.parent.mkdir(parents=True, exist_ok=True)
        replace_text_atomically(cache_file, json.dumps(map_entry))
    return {key: value for key, (_, _, value) in map_entry.items()}


def read_file_tokens(project_root: Path, list_id: Sequence[str], cache_file: Path | None) -> dict[str, FileTokens]:
    """
    에셋 id → 그 글에서 뽑은 낱말(@p list_id 차례, `_read_by_stat`). 글 에셋 · 메타 7000 개를 모두 여는 데 25~40 초, stat 만은 1 초였다(2026-12-25, 다른 작업자와 디스크를 나눌 때).
    """
    def extract(asset_id: str, text: str) -> list:
        tokens = extract_tokens(asset_id, text)
        return [list(tokens.paths), list(tokens.guids), list(tokens.includes), [list(use) for use in tokens.uses]]

    map_value = _read_by_stat({asset_id: project_root / make_source_disk_path(asset_id) for asset_id in list_id}, cache_file, extract)
    return {asset_id: FileTokens(tuple(paths), tuple(guids), tuple(includes), tuple((category, name) for category, name in uses))
            for asset_id, (paths, guids, includes, uses) in map_value.items()}


def read_reference_map(project_root: Path, list_content: Sequence[str]) -> tuple[dict[str, tuple[tuple[str, str], ...]], dict[str, set[str]]]:
    """(시나리오 · XML → 그 글이 쓰는 (종류, 이름), 글 에셋 → 그 글이 가리키는 Content 파일들), 모두 Content 기준. `list_content` 는 추적하는 Content 파일(저장소 기준)이다."""
    from assets.asset_guid import load_rules
    list_id = [asset_id for path in list_content if (asset_id := find_asset_id(path)) is not None]
    set_content = frozenset(path for path in list_id if not path.endswith(META_EXTENSION))
    map_tokens = read_file_tokens(project_root, [path for path in list_id if path.endswith((*TEXT_SUFFIXES, META_EXTENSION)) or is_shader_source(path)], find_cache_file(project_root, "content-tokens"))
    map_guid = {guid: find_asset_of(path) for path, tokens in map_tokens.items() if path.endswith(META_EXTENSION) for guid in tokens.guids}
    list_imported = load_rules(project_root).list_imported
    map_reference = {path: resolve_references(path, tokens, set_content, map_guid, list_imported) for path, tokens in map_tokens.items() if not path.endswith(META_EXTENSION)}
    return {path: tokens.uses for path, tokens in map_tokens.items() if tokens.uses}, map_reference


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


def select_nearest(list_changed: Sequence[str], map_rank: Mapping[str, tuple[bool, int]], limit: int = DEPENDENT_TEST_LIMIT) -> DependentSelection:
    """@p map_rank(테스트 → `UnitReach.rank`)에서 바뀐 테스트를 빼고 가까운 차례로 늘어놓는다."""
    set_changed = set(list_changed)
    list_dependent = sorted((name for name in map_rank if name not in set_changed), key=lambda name: (map_rank[name], name))
    return DependentSelection(list(dict.fromkeys(list_changed)), list_dependent, limit)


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
    return [f"{SOURCE_ROOT}{include}" for include in QUOTED_INCLUDE.findall(file.read_text(encoding="utf-8", errors="replace"))
            if Path(include).suffix.lower() in HEADER_SUFFIXES and (tree_root / SOURCE_FOLDER / include).is_file()]


def _add_start(map_start: dict[str, tuple[int, str]], header: str, distance: int, origin: str) -> None:
    if header not in map_start or map_start[header][0] > distance:
        map_start[header] = (distance, origin)


def _find_linked_units(map_start: Mapping[str, tuple[int, str]], index: IncludeIndex, tree_root: Path) -> dict[str, tuple[int, str]]:
    """@p map_start 를 포함하는 .cpp, 그리고 닿은 Source .cpp 의 짝 헤더를 포함하는 .cpp(바뀐 헤더 → 구현 .cpp → 그 짝 헤더를 쓰는 쪽). 링크는 한 번만 건넌다 — 더 건너면 거의 모든 테스트에 닿는다."""
    map_unit = index.find_including_units(map_start, tree_root)
    map_link: dict[str, tuple[int, str]] = {}
    for unit, (distance, origin) in map_unit.items():
        if unit.startswith(SOURCE_ROOT):
            for header in _list_pair_headers(unit, tree_root):
                if header not in map_start:
                    _add_start(map_link, header, distance + 1, origin)
    for unit, reach in index.find_including_units(map_link, tree_root).items():
        if unit not in map_unit or map_unit[unit][0] > reach[0]:
            map_unit[unit] = reach
    return map_unit


def find_dependent_tests(list_changed: Sequence[str], index: IncludeIndex, tree_root: Path) -> dict[str, UnitReach]:
    """
    바뀐 파일에 닿는 단위 테스트 TU(`Test/Unit/…` .cpp) → 가장 가까운 닿음. 바뀐 테스트 TU 자신은 뺀다.
    바뀐 헤더(.h · .hpp · .inl)와 바뀐 .cpp 의 짝 헤더에서 출발하고, 닿은 구현 .cpp 의 짝 헤더로 한 번 더 건넌다(`_find_linked_units`).
    짝이 아닌 헤더의 선언을 바뀐 .cpp 에서 정의한 경우는 그 .cpp 가 포함하는 Source 헤더에서 출발해 근사한다(`UnitReach.guessed`).
    """
    map_exact: dict[str, tuple[int, str]] = {}
    map_guess: dict[str, tuple[int, str]] = {}
    for name in list_changed:
        suffix = Path(name).suffix.lower()
        if suffix in HEADER_SUFFIXES:
            _add_start(map_exact, name, 0, name)
        elif suffix in SOURCE_EXTENSIONS and name.startswith(SOURCE_ROOT):
            for header in _list_pair_headers(name, tree_root):
                _add_start(map_exact, header, 0, name)
            for header in _list_included_sources(name, tree_root):
                _add_start(map_guess, header, 0, name)
    map_reach = {unit: UnitReach(distance, origin, True) for unit, (distance, origin) in _find_linked_units(map_guess, index, tree_root).items()}
    map_reach |= {unit: UnitReach(distance, origin, False) for unit, (distance, origin) in _find_linked_units(map_exact, index, tree_root).items()}
    set_changed = set(list_changed)
    return {unit: reach for unit, reach in sorted(map_reach.items()) if unit.startswith(UNIT_TEST_ROOT) and unit not in set_changed}
