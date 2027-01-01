"""
Scripts/assets/asset_reference_scan.py

에셋 참조 검사(경로 글로 적은 참조가 끊어지면 커밋 전에 잡는다)와 에셋 정체성 명령 `asset-ids`.
"""

from __future__ import annotations

import argparse
import bisect
import functools
import itertools
import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable, Iterator, Mapping

from common.config_file import require_config, require_value
from common.content_layout import SCRATCH, load_domain_roles
from common.git import get_main_working_tree, list_tracked_files, read_blobs
from common.key_tables import ScriptMember
from common.project_constants import DIR_CONFIG, FILE_ASSET_REFERENCE_FIELD_TABLE
from common.repo_index import read_index_blobs
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from assets.asset_guid import (GUID_REFERENCE_PREFIX, ImportedFolder, LAYOUT, META_EXTENSION, REDIRECT_FILE_NAME, Rules, collect_issues, find_asset_id, fix_worktree,
                               list_worktree_ids, load_rules, make_source_disk_path, open_index_outputs, parse_meta, read_worktree_texts, redirect_identity)
from generators.build_steps import read_table_owners


# ------------------------------------------------------------------------------
# 에셋 참조 검사 — 경로 글로 적은 참조(CMake · 정체성이 없는 폴더 · 작업 사본처럼 글로 남는 것)가 끊어지면 커밋 전에 잡는다.
# GUID 로 적은 참조(`guid:<32자>`)는 색인을 짓는 쪽(`App --check-asset-refs` · 쿠킹)이 본다. 정체성(GUID · `.meta`)의 짝은 `asset_guid.py`(`asset-ids`)가 본다.
#
# - 어떤 칸이 경로인지는 리플렉션 선언이 정하고 파서가 낸 표(`GENERATED_PATH`, 빌드 생성물) 한 곳에 모인다. 도메인 · 확장자는
#   `Config/Dev/AssetReferenceFields.json`, 임포트 폴더는 `Config/Dev/AssetIdentity.json` 이다. 같은 파일을 C++ 검사(`App --check-asset-refs`,
#   ctest `ToolCheckAssetRefs`)와 에디터 이름 바꾸기 · 옮기기(`AssetReferenceFields`), `py -3 -m Scripts move-asset` 이 읽는다.
#   글 모양을 짐작하는 정규식으로 찾지 않는다 — 칸 이름이 목록에 있는 속성 · 요소 글 · JSON 키의 값만, 그 안에서도 도메인(`engine/` …)으로 시작하는 낱말만 경로다.
# - 있음 판정은 스테이지(인덱스) 기준이다. 커밋하지 않은 파일은 없는 것으로 본다(작업 트리에만 있는 파일을 가리킨 커밋은 다른 체크아웃에서 끊긴다).
#   임포트 산출물은 원본과 같은 콘텐츠 경로에 커밋한다. 원본 `.meta` 산출물 표에 오른 이름도 있는 것으로 친다(`open_index_outputs`). 원본이 있다는 것만으로는 치지 않는다.
# - 검사 범위는 인덱스의 모든 참조 파일(Content 의 글 에셋 + `_listCMakeFile`)이다 — 지우거나 옮긴 에셋을 가리키던 다른 파일(역참조)도 같은 판정에서 잡힌다.
#   참조 파일마다 뽑은 경로는 블롭 id 키 색인(`repo_index`)에 두어 커밋마다 바뀐 파일만 다시 읽는다. 저장소가 깨끗해야 하므로(ctest 가 지킨다) 걸린 것은 모두 이 커밋이 고칠 몫이다.
# ------------------------------------------------------------------------------
CONFIG_PATH = "Config/Dev/AssetReferenceFields.json"
ConfigField = ScriptMember.AssetReferenceFieldsConfig     # 설정의 칸 이름(C++ `AssetReferenceFields.h` 의 멤버)
PatternField = ScriptMember.AssetReferenceConfigPattern
GENERATED_PATH = FILE_ASSET_REFERENCE_FIELD_TABLE   # 리플렉션 파서가 낸 경로 칸 표 — 빌드(Scripts/generators/build_steps.py)가 쓴다
MISSING_TABLE_MESSAGE = f"경로 칸 표 {GENERATED_PATH} 가 없거나 옛 꼴이다 — 빌드가 만든다(cmake --build --preset Ninja-Debug, 워크트리는 메인 작업 폴더의 것을 읽는다)"
# 경로 낱말을 가르는 글자(값 하나에 경로 여럿 — 쉼표 · 세미콜론 · 공백). 경로 안에는 오지 않는다(에셋 이름 규칙 `[a-z0-9_.-/]`).
TOKEN_SEPARATORS = ",; \t\r\n#()='"  # `( ) =` 는 명령 글 안의 경로(`object.spawn(prefab=<경로>)`)를 가른다. `#` 뒤는 파일 안의 항목 id 다(`_base="common/definitions/catalogs/common.items.xml#helmet_knight"`). `'` 는 로그 글이 경로를 감싼 따옴표다(`contains="'<경로>' (2 emitters)"`)
# 이 글자가 든 낱말은 경로가 아니라 틀이다(`{bind:…}` · CMake `${…}` · 와일드카드).
TEMPLATE_CHARACTERS = "{}$*%<>"


ENGINE_CONFIG_PREFIXES = (f"{DIR_CONFIG}/Engine/", f"{DIR_CONFIG}/Platform/")   # `EngineConfig` 의 바탕 · 플랫폼 층


PATTERN_ASSET_ID = "AssetID"                 # 에셋 id 패턴(뿌리 칸이 있으면 그 글 뒤) — 맞는 에셋이 있어야 하고 옮기기가 고친다
PATTERN_DOMAIN_RELATIVE = "DomainRelative"   # 도메인(`engine` · `game`) 뒤 경로 패턴 — 어느 도메인에서든 맞으면 된다. 도메인마다 닿아 옮기기가 고치지 않는다
PATTERN_FILE_NAME = "FileName"               # 파일 이름 패턴(`*.psd`) — 자리를 가리키지 않아 맞는지 보지도, 고치지도 않는다
PATTERN_TYPES = (PATTERN_ASSET_ID, PATTERN_DOMAIN_RELATIVE, PATTERN_FILE_NAME)   # C++ `AssetConfigPatternType`


@dataclass(frozen=True)
class ConfigPattern:
    """설정 파일의 glob 패턴 칸 하나(`_listConfigPattern` 의 원소, C++ `AssetReferenceConfigPattern`)."""

    file_pattern: str        # 저장소 기준 설정 파일 패턴(`Config/Game/*.json`)
    key_path: str            # 점으로 이은 키. 가는 길의 배열은 원소마다 내려간다
    category: str                # PATTERN_TYPES 가운데 하나
    within_key: str          # 비지 않으면 같은 객체의 이 칸 패턴에도 맞는 에셋만 센다(뺄 패턴 → 담기 패턴 `_listPattern`)
    may_match_nothing: bool  # 참이면 지금 맞는 에셋이 없어도 된다


@dataclass(frozen=True)
class FieldConfig:
    """`Config/Dev/AssetReferenceFields.json` 의 내용과 임포트 산출물 폴더(`Config/Dev/AssetIdentity.json`)."""

    list_domain: tuple[str, ...]
    list_unchecked_domain: tuple[str, ...]
    list_text_extension: tuple[str, ...]
    set_field: frozenset[str]
    list_imported: tuple[ImportedFolder, ...]
    list_cmake_file: tuple[str, ...]
    list_cmake_argument: tuple[str, ...]
    list_tag_attribute: tuple[str, ...]   # `<요소>.<속성>` 꼴. 리플렉션 칸이 아닌데 참조(`guid:` · 경로)를 담는 속성(시나리오 `Launch.value`, 값이 전역 변수라 형식이 없다)
    list_config_file: tuple[str, ...]   # 경로 칸(리플렉션 표)을 훑는 설정 JSON 의 저장소 기준 패턴
    list_config_pattern: tuple[ConfigPattern, ...]
    list_write_target_field: tuple[str, ...]   # 값이 쓰는 자리(산출물 폴더 · 저장 파일)인 경로 칸 — 옮기기는 고치지만 있는지는 보지 않는다


@dataclass(frozen=True)
class Reference:
    """참조 하나 — 글 안 [start, end) 의 낱말이 경로 `path`(소문자 · `/`)다."""

    line: int
    field: str
    start: int
    end: int
    path: str


def find_field_table(project_root: Path) -> Path | None:
    """
    빌드가 만든 경로 칸 표 — 이 체크아웃의 `build/` 에 없으면 메인 작업 폴더의 것(워크트리는 빌드하지 않는다). 둘 다 없으면 None.
    생성기의 키를 바꾸기 전 빌드가 남긴 표는 없는 것이다. 묶음 검증의 `check-content` 는 첫 빌드 전에도 돌아, 옛 표에서 멈추면 키를 바꾼 묶음의 첫 실행이 늘 진다.
    """
    def is_current(table_path: Path) -> bool:
        return table_path.is_file() and read_table_owners(table_path.read_text(encoding="utf-8")) is not None

    local = project_root / GENERATED_PATH
    if is_current(local):
        return local
    shared = get_main_working_tree(project_root) / GENERATED_PATH
    return shared if is_current(shared) else None


def load_config(project_root: Path) -> FieldConfig:
    """규칙(도메인 · 확장자 · 임포트 폴더 · CMake)과 칸 목록(파서가 낸 표 하나)을 읽습니다. 파일이 없거나 칸이 빠지면 예외다(기본값으로 검사하지 않는다)."""
    config_path, generated_path = project_root / CONFIG_PATH, find_field_table(project_root)
    if generated_path is None:
        raise FileNotFoundError(MISSING_TABLE_MESSAGE)
    document = require_config(config_path)
    generated = require_config(generated_path)
    set_field: set[str] = set()
    set_write_target: set[str] = set()
    for owner in require_value(generated, "listOwner", list, generated_path):
        set_field.update(require_value(owner, "listProperty", list, generated_path))
        # 쓰는 자리 칸(`PROPERTY( WriteTarget )`)은 생성 표가 주인마다 적는다. 쓰는 자리가 없는 주인은 키를 적지 않는다(생성기 `_make_row`).
        list_write_target = owner.get("listWriteTargetProperty", [])
        if not isinstance(list_write_target, list):
            raise ValueError(f"{generated_path}: listWriteTargetProperty 는 배열이어야 한다: {list_write_target!r}")
        set_write_target.update(list_write_target)
    rules = load_rules(project_root)
    list_config_pattern = tuple(ConfigPattern(require_value(entry, PatternField._filePattern, str, config_path), require_value(entry, PatternField._keyPath, str, config_path),
                                              require_value(entry, PatternField._type, str, config_path), require_value(entry, PatternField._withinKey, str, config_path), require_value(entry, PatternField._bMayMatchNothing, bool, config_path))
                                for entry in require_value(document, ConfigField._listConfigPattern, list, config_path))
    list_bad_type = [entry.category for entry in list_config_pattern if entry.category not in PATTERN_TYPES]
    if list_bad_type:
        raise ValueError(f"{CONFIG_PATH}: {ConfigField._listConfigPattern} 의 {PatternField._type} {list_bad_type} 는 {PATTERN_TYPES} 가운데 하나여야 한다")
    # 작업 도메인은 경로지만 실행마다의 사본이라 있는지 보지 않는다. 이름은 도메인 역할 표가 정한다(C++ `AssetReferenceFields::load` 와 같다).
    scratch_domain = load_domain_roles(project_root)[SCRATCH]
    return FieldConfig((*LAYOUT.reference_domains, scratch_domain), (*require_value(document, ConfigField._listUncheckedDomain, list, config_path), scratch_domain),
                       tuple(require_value(document, ConfigField._listTextExtension, list, config_path)), frozenset(set_field), rules.list_imported,
                       tuple(require_value(document, ConfigField._listCMakeFile, list, config_path)), tuple(require_value(document, ConfigField._listCMakeArgument, list, config_path)),
                       tuple(require_value(document, ConfigField._listTagAttribute, list, config_path)), tuple(require_value(document, ConfigField._listConfigFile, list, config_path)), list_config_pattern,
                       tuple(sorted(set_write_target)))


# ----------------------------------------------------------------------------------------------------------------------------------
# 뽑기 — C++ `AssetReferenceFields::extract` 와 같은 규칙이다(둘을 고치면 함께 고친다)
# ----------------------------------------------------------------------------------------------------------------------------------
def _append_tokens(text: str, value_start: int, value_end: int, field: str, config: FieldConfig, get_line_of: Callable[[int], int], out: list[Reference]) -> None:
    """값 [valueStart, valueEnd) 을 낱말로 갈라 도메인으로 시작하는 것만 참조로 더합니다."""
    cursor = value_start
    while cursor < value_end:
        while cursor < value_end and text[cursor] in TOKEN_SEPARATORS:
            cursor += 1
        token_start = cursor
        while cursor < value_end and text[cursor] not in TOKEN_SEPARATORS:
            cursor += 1
        token = text[token_start:cursor]
        if not token or any(character in TEMPLATE_CHARACTERS for character in token):
            continue
        normalized = token.replace("\\", "/").lower()
        if any(normalized.startswith(domain + "/") for domain in config.list_domain):
            out.append(Reference(get_line_of(token_start), field, token_start, cursor, normalized))


def _make_line_of(text: str) -> Callable[[int], int]:
    list_line_start = [0] + [match.end() for match in re.finditer("\n", text)]
    return functools.partial(bisect.bisect_right, list_line_start)   # offset 앞의 줄 시작 수 = 줄 번호


_XML_ATTRIBUTE = re.compile(r"([A-Za-z_][\w.:-]*)\s*=\s*(\"([^\"]*)\"|'([^']*)')")
_XML_TAG_NAME = re.compile(r"</?\s*([A-Za-z_][\w.:-]*)")


def _extract_xml(text: str, config: FieldConfig) -> list[Reference]:
    """XML: 목록에 든 이름의 속성 값과, 목록에 든 이름의 요소 안 글(`<_list<이름>><item>경로</item></_list<이름>>` 포함). 주석은 건너뛴다."""
    out: list[Reference] = []
    get_line_of = _make_line_of(text)
    list_open_field: list[str] = []
    cursor = 0
    length = len(text)
    while cursor < length:
        tag_start = text.find("<", cursor)
        text_end = length if tag_start < 0 else tag_start
        if list_open_field and text_end > cursor:
            _append_tokens(text, cursor, text_end, list_open_field[-1], config, get_line_of, out)
        if tag_start < 0:
            break
        if text.startswith("<?", tag_start) or text.startswith("<!", tag_start):
            cursor = _find_markup_end(text, tag_start)
            continue
        tag_end = _find_tag_end(text, tag_start)
        tag = text[tag_start:tag_end]
        name_match = _XML_TAG_NAME.match(tag)
        if name_match is None:
            cursor = tag_start + 1
            continue
        name = name_match.group(1)
        if tag.startswith("</"):
            if list_open_field and list_open_field[-1] == name:
                list_open_field.pop()
        else:
            for attribute in _XML_ATTRIBUTE.finditer(tag, name_match.end()):
                if attribute.group(1) in config.set_field or f"{name}.{attribute.group(1)}" in config.list_tag_attribute:
                    group = 3 if attribute.group(3) is not None else 4
                    _append_tokens(text, tag_start + attribute.start(group), tag_start + attribute.end(group), attribute.group(1), config, get_line_of, out)
            self_closing = tag.rstrip(">").rstrip().endswith("/")
            if not self_closing and (name in config.set_field or (list_open_field and name == "item")):
                list_open_field.append(name if name in config.set_field else list_open_field[-1])
        cursor = tag_end
    return out


def _find_markup_end(text: str, markup_start: int) -> int:
    """`<?…?>` 선언 · `<!--…-->` 주석 · `<!…>` 가 끝난 다음 자리입니다. 닫히지 않으면 글 끝입니다(C++ `XMLDocument::findMarkupEnd` 와 같은 규칙)."""
    closing, closing_from = ">", markup_start + 2
    if text.startswith("<!--", markup_start):
        closing, closing_from = "-->", markup_start + 4
    elif text.startswith("<?", markup_start):
        closing = "?>"
    close_at = text.find(closing, closing_from)
    return len(text) if close_at < 0 else close_at + len(closing)


def _find_tag_end(text: str, tag_start: int) -> int:
    """`>` 다음 자리입니다. 따옴표 안의 `>` 는 건너뛴다."""
    quote = ""
    for index in range(tag_start + 1, len(text)):
        character = text[index]
        if quote:
            if character == quote:
                quote = ""
        elif character in "\"'":
            quote = character
        elif character == ">":
            return index + 1
    return len(text)


_JSON_KEY = re.compile(r"\"([A-Za-z_][\w.-]*)\"\s*:\s*")
_JSON_STRING = re.compile(r"\"((?:[^\"\\]|\\.)*)\"")


def _extract_json(text: str, config: FieldConfig) -> list[Reference]:
    """JSON: 목록에 든 키의 글 값, 또는 글 배열의 원소."""
    out: list[Reference] = []
    get_line_of = _make_line_of(text)
    for key_match in _JSON_KEY.finditer(text):
        field = key_match.group(1)
        if field not in config.set_field:
            continue
        cursor = key_match.end()
        if cursor < len(text) and text[cursor] == "\"":
            value_match = _JSON_STRING.match(text, cursor)
            if value_match:
                _append_tokens(text, value_match.start(1), value_match.end(1), field, config, get_line_of, out)
        elif cursor < len(text) and text[cursor] == "[":
            array_end = text.find("]", cursor)
            for value_match in _JSON_STRING.finditer(text, cursor, len(text) if array_end < 0 else array_end):
                _append_tokens(text, value_match.start(1), value_match.end(1), field, config, get_line_of, out)
    return out


def _extract_cmake(text: str, config: FieldConfig) -> list[Reference]:
    """CMake: `_listCMakeArgument` 의 인자(`--render-portraits=<경로>`) 값. 앞은 공백 · 따옴표 · 줄 처음이어야 한다."""
    out: list[Reference] = []
    get_line_of = _make_line_of(text)
    for argument in config.list_cmake_argument:
        prefix = argument + "="
        start = text.find(prefix)
        while start >= 0:
            boundary = start == 0 or text[start - 1] in " \t\r\n\"("
            value_start = start + len(prefix)
            value_end = value_start
            while value_end < len(text) and text[value_end] not in " \t\r\n\")":
                value_end += 1
            if boundary:
                _append_tokens(text, value_start, value_end, argument, config, get_line_of, out)
            start = text.find(prefix, value_end)
    return out


def extract_references(relative_path: str, text: str, config: FieldConfig) -> list[Reference]:
    """파일 하나(저장소 기준 경로로 종류를 고른다)의 참조를 뽑습니다."""
    normalized = relative_path.replace("\\", "/")
    if normalized in config.list_cmake_file:
        return _extract_cmake(text, config)
    if normalized.lower().endswith(".json"):
        return _extract_json(text, config)
    return _extract_xml(text, config)


# ----------------------------------------------------------------------------------------------------------------------------------
# 있음 판정
# ----------------------------------------------------------------------------------------------------------------------------------
class AssetSet:
    """있는 에셋 id(소문자, `Content/` 뒤)와 그 폴더들입니다."""

    def __init__(self, list_asset_id: Iterable[str]) -> None:
        self.set_file: set[str] = set()
        self.set_folder: set[str] = set()
        for asset_id in list_asset_id:
            lowered = asset_id.lower()
            self.set_file.add(lowered)
            slash = lowered.rfind("/")
            while slash > 0:
                folder = lowered[:slash]
                if folder in self.set_folder:
                    break
                self.set_folder.add(folder)
                slash = lowered.rfind("/", 0, slash)

    def contains(self, asset_id: str) -> bool:
        return asset_id in self.set_file or asset_id in self.set_folder


def make_asset_set(list_index: Iterable[str], list_output_id: Iterable[str]) -> AssetSet:
    """인덱스 파일의 에셋 id 와 원본 `.meta` 산출물 표의 산출물 id(`open_index_outputs` 의 요약 열쇠)로 있음 집합을 짓습니다."""
    list_id = [asset_id for path in list_index if (asset_id := find_asset_id(path)) is not None]
    return AssetSet([*list_id, *list_output_id])


def _is_checked(reference: Reference, config: FieldConfig) -> bool:
    return is_checked_path(reference.path, config)


def is_checked_path(asset_id: str, config: FieldConfig) -> bool:
    return not any(asset_id.startswith(domain + "/") for domain in config.list_unchecked_domain)


def is_referrer(relative_path: str, config: FieldConfig) -> bool:
    """참조를 훑는 파일인지 — 배포 · 개발 전용 콘텐츠의 글 에셋(사본 도메인 밖)과 CMake 파일. 임포터가 참조를 맞추는 산출물은 `list_referrers` 가 뺀다."""
    normalized = relative_path.replace("\\", "/")
    if normalized in config.list_cmake_file or is_config_referrer(normalized, config):
        return True
    lowered = normalized.lower()
    if not lowered.endswith(config.list_text_extension) or not LAYOUT.is_asset_path(lowered):
        return False
    if lowered.rsplit("/", 1)[-1] == REDIRECT_FILE_NAME:
        return False   # 리다이렉트 표는 저장된 기록의 옛 경로를 적는 글이다 — 참조가 아니다(`from` 은 다른 형식의 경로 칸 이름이기도 하다, C++ `AssetReferenceFields::isReferrer` 와 같다)
    asset_id = find_asset_id(lowered) or ""
    return not any(asset_id.startswith(domain + "/") for domain in config.list_unchecked_domain)


def list_referrers(list_index: Iterable[str], config: FieldConfig, set_output_id: Iterable[str], rules: Rules) -> list[str]:
    """인덱스에서 참조를 훑는 파일. 산출물 표에 오른 산출물 가운데 임포터가 참조를 맞추는 종류(`_bGeneratedReferrers` 줄의 접미사)는 뺀다
    (C++ `AssetReferenceFields::isGeneratedReferrerName` + `AssetIdentityRules::isImportOutput` — 산출물은 손 에셋과 같은 `Content/` 에 있어 자리로는 가르지 못한다)."""
    suffixes = tuple(suffix for imported in rules.list_imported if imported.generated_referrers for suffix in imported.list_output_suffix)
    set_generated = {output_id for output_id in set_output_id if output_id.endswith(suffixes)}
    return [path for path in list_index if is_referrer(path, config) and (find_asset_id(path) or "").lower() not in set_generated]


@functools.cache
def _collect_tag_attribute_names(list_tag_attribute: tuple[str, ...]) -> frozenset[str]:
    """글 칸(`<요소>.<속성>`)의 속성 이름 — 참조의 칸 이름(`Reference.field`)은 속성 이름이다."""
    return frozenset(entry.rpartition(".")[2] for entry in list_tag_attribute)


def needs_guid_reference(relative_path: str, field: str, config: FieldConfig) -> bool:
    """
    @p relative_path 의 칸 @p field 가 곁 `.meta` 있는 에셋을 `guid:` 로 적어야 하는 자리인지 — 리플렉션 경로 칸(`AssetRef` · `DataPath`)과 글 칸(`_listTagAttribute`)이 그렇다.
    글 칸의 `guid:` 는 값을 받는 쪽(전역 변수 `GlobalAssetPath` · 개발 명령 `readAssetArgument` · `ExpectLog`)이 푼다. CMake 인자는 값을 글 그대로 넘기고,
    엔진 설정은 에셋 색인을 짓는 값(`_listAssetSearchPriority`)을 들어 색인보다 먼저 읽는다. 쓰는 자리 칸은 에셋을 가리키지 않는다.
    """
    is_reference_field = field in config.set_field or field in _collect_tag_attribute_names(config.list_tag_attribute)
    return is_reference_field and field not in config.list_write_target_field and not relative_path.startswith(ENGINE_CONFIG_PREFIXES)


def find_path_reference_problems(map_reference: dict[str, list[Reference]], map_guid: dict[str, str], config: FieldConfig) -> list[str]:
    """곁 `.meta` 가 있는 에셋(@p map_guid: 소문자 에셋 id → GUID)을 경로로 적은 참조를 `파일:줄: 칸 = '경로'` 로 모읍니다."""
    return [f"{relative_path}:{reference.line}: {reference.field} = '{reference.path}' — 곁 .meta 가 있는 에셋은 '{GUID_REFERENCE_PREFIX}{map_guid[reference.path]}' 로 적는다"
            for relative_path, list_reference in map_reference.items() for reference in list_reference
            if reference.path in map_guid and needs_guid_reference(relative_path, reference.field, config)]


def rewrite_path_references(relative_path: str, text: str, map_guid: Mapping[str, str], config: FieldConfig) -> tuple[str, int]:
    """
    파일 하나의 글에서 곁 `.meta` 가 있는 에셋(@p map_guid: 소문자 에셋 id → GUID)을 경로로 적은 참조를 `guid:<32자>` 로 고쳐 씁니다. 반환은 (글, 고친 수).
    고치는 자리는 `find_path_reference_problems` 가 알리는 자리와 같다(같은 뽑기 · 같은 `needs_guid_reference`). 칸 밖의 글은 그대로다.
    """
    list_edit = [(reference.start, reference.end, GUID_REFERENCE_PREFIX + map_guid[reference.path]) for reference in extract_references(relative_path, text, config)
                 if reference.path in map_guid and needs_guid_reference(relative_path, reference.field, config)]
    for start, end, rewritten in sorted(list_edit, reverse=True):
        text = text[:start] + rewritten + text[end:]
    return text, len(list_edit)


def is_config_referrer(relative_path: str, config: FieldConfig) -> bool:
    """경로 칸을 훑는 설정 파일(`_listConfigFile` 패턴에 맞는 저장소 기준 경로)인지."""
    return _compile_any_path_pattern(config.list_config_file)(relative_path)


# ----------------------------------------------------------------------------------------------------------------------------------
# 설정 파일의 glob 패턴 칸 — C++ `AssetReferenceFields::findUnmatchedPatterns` 와 같은 규칙이다
# ----------------------------------------------------------------------------------------------------------------------------------
def _wildcard_to_regex(segment: str) -> re.Pattern[str]:
    return re.compile("".join(".*" if character == "*" else "." if character == "?" else re.escape(character) for character in segment), re.IGNORECASE)


def _matches_segments(list_pattern: list[re.Pattern[str] | None], pattern_index: int, list_text: list[str], text_index: int) -> bool:
    while pattern_index < len(list_pattern):
        segment = list_pattern[pattern_index]
        if segment is None:   # `**`
            return any(_matches_segments(list_pattern, pattern_index + 1, list_text, skip) for skip in range(text_index, len(list_text) + 1))
        if text_index >= len(list_text) or not segment.fullmatch(list_text[text_index]):
            return False
        pattern_index += 1
        text_index += 1
    return text_index == len(list_text)


@functools.cache   # 패턴은 설정의 몇십 개뿐인데 `lint --all` 이 파일 수 × 패턴 수(약 140 만 번)만큼 묻는다. 부를 때마다 정규식을 지으면 린트 시간의 2 할이었다
def _compile_path_pattern(pattern: str) -> Callable[[str], bool]:
    """C++ `AssetImportRules::matchesPathPattern` 과 같은 판정 함수 — `/` 없는 패턴은 파일 이름에, 있으면 마디별로. `*` · `?` 는 마디를 넘지 않고 마디 `**` 만 넘는다. 대소문자 무시."""
    if "/" not in pattern:
        name = _wildcard_to_regex(pattern)
        return lambda path: bool(name.fullmatch(path.rsplit("/", 1)[-1]))
    list_segment = [segment for segment in pattern.split("/") if segment]
    list_pattern = [None if segment == "**" else _wildcard_to_regex(segment) for segment in list_segment]
    # 와일드카드 앞 마디는 글 그대로라 앞머리로 먼저 거른다(에셋 수 × 패턴 수 만큼 부른다).
    literal = "/".join(itertools.takewhile(lambda segment: not any(character in "*?" for character in segment), list_segment)).lower()
    size = len(literal)   # 앞머리만 소문자로 견준다 — 경로 전체를 낮추면 커밋 훅의 경로 2 만 개 × 패턴마다였다
    return lambda path: path[:size].lower() == literal and _matches_segments(list_pattern, 0, [segment for segment in path.split("/") if segment], 0)


@functools.cache
def _compile_any_path_pattern(list_pattern: tuple[str, ...]) -> Callable[[str], bool]:
    """패턴 여럿 가운데 하나에 맞는가(겹친 패턴은 한 번만 본다) — 저장소 경로마다 묻는 고르기(`list_pattern_files` · `is_config_referrer`)가 쓴다."""
    list_match = [_compile_path_pattern(pattern) for pattern in dict.fromkeys(list_pattern)]
    return lambda path: any(match(path) for match in list_match)


def _matches_path_pattern(pattern: str, path: str) -> bool:
    return _compile_path_pattern(pattern)(path)


def _collect_owners(value: object, list_key: list[str], out: list[dict]) -> None:
    """@p value 에서 키 길 @p list_key 를 따라 내려간 객체들을 모은다. 가는 길의 배열은 원소마다 내려간다."""
    if isinstance(value, list):
        for element in value:
            _collect_owners(element, list_key, out)
    elif isinstance(value, dict):
        if not list_key:
            out.append(value)
        elif list_key[0] in value:
            _collect_owners(value[list_key[0]], list_key[1:], out)


def _read_texts(value: object) -> list[str]:
    """칸 값의 글(글 하나 · 글 배열의 원소)."""
    return [value] if isinstance(value, str) else [element for element in value if isinstance(element, str)] if isinstance(value, list) else []


def _list_entries(relative_path: str, config: FieldConfig) -> list[ConfigPattern]:
    return [entry for entry in config.list_config_pattern if _matches_path_pattern(entry.file_pattern, relative_path)]


def extract_config_patterns(relative_path: str, text: str, config: FieldConfig) -> list[list]:
    """
    설정 파일 하나에서 검사할 패턴을 `[키 길, 패턴, 안이어야 하는 패턴 목록 또는 None, 도메인 기준인가]` 줄로 뽑습니다.
    `_bMayMatchNothing` 칸과 파일 이름 패턴(`FileName`)은 빼고, 줄은 JSON 으로 쓸 수 있는 값이라 린트 색인(`repo_index`)에 그대로 둔다. 판정은 `_find_unmatched` 다.
    """
    list_entry = [entry for entry in _list_entries(relative_path, config) if not entry.may_match_nothing and entry.category != PATTERN_FILE_NAME]
    if not list_entry:
        return []
    document = json.loads(text)
    list_row: list[list] = []
    for entry in list_entry:
        *list_parent_key, key = entry.key_path.split(".")
        list_owner: list[dict] = []
        _collect_owners(document, list_parent_key, list_owner)
        for owner in list_owner:
            # 담기 패턴이 비면(임포트 규칙 필터는 포함 목록이 비면 모두 포함) 뺄 패턴을 그 안으로 좁히지 않는다.
            list_within = _read_texts(owner.get(entry.within_key)) if entry.within_key else []
            list_row += [[entry.key_path, written, list_within or None, entry.category == PATTERN_DOMAIN_RELATIVE] for written in _read_texts(owner.get(key))]
    return list_row


def _strip_domain(asset_id: str) -> str:
    """도메인 아래 경로. 콘텐츠 도메인이 아니면 첫 마디만 뗀다."""
    parts = LAYOUT.split_asset_id(asset_id)
    return parts.relative if parts is not None else asset_id.partition("/")[2]


def _find_unmatched(list_row: Iterable[list], assets: AssetSet, config: FieldConfig) -> list[tuple[str, str]]:
    """
    `extract_config_patterns` 의 줄 가운데 맞는 에셋이 없는 패턴을 `(키 길, 패턴 소문자)` 로 냅니다.
    안이어야 하는 패턴(`_withinKey` — 뺄 패턴의 담기 패턴)이 있으면 그것에도 맞는 에셋만 센다. 담기 패턴 밖만 가리키는 뺄 패턴은 아무것도 빼지 않는다.
    """
    set_owner_id = assets.set_file
    set_domain_relative: set[str] | None = None
    out: list[tuple[str, str]] = []
    for key_path, pattern, list_within, is_domain_relative in list_row:
        if is_domain_relative and set_domain_relative is None:
            set_domain_relative = {_strip_domain(owner_id) for owner_id in set_owner_id if "/" in owner_id}
        set_candidate = set_domain_relative if is_domain_relative else set_owner_id
        list_within_match = [_compile_path_pattern(within) for within in list_within] if list_within is not None else None
        matches = _compile_path_pattern(pattern)
        if not any(matches(candidate) and (list_within_match is None or any(within(candidate) for within in list_within_match)) for candidate in set_candidate):
            out.append((key_path, pattern.lower()))
    return out


def find_unmatched_patterns(relative_path: str, text: str, assets: AssetSet, config: FieldConfig) -> list[tuple[str, str]]:
    """설정 파일 하나에서 맞는 에셋이 없는 패턴(C++ `AssetReferenceFields::findUnmatchedPatterns` 와 같은 규칙)."""
    return _find_unmatched(extract_config_patterns(relative_path, text, config), assets, config)


def _iterate_json_strings(text: str) -> Iterator[tuple[str, int, int]]:
    """
    JSON 글의 문자열 값마다 `(점으로 이은 키 길, 내용 시작, 내용 끝)` 을 냅니다. 배열은 키 길에 들지 않고 키 글은 값이 아니다.
    글 자리가 있어야 그 자리만 고쳐 쓸 수 있다(표준 json 은 자리를 주지 않는다). C++ `AssetReferenceFieldsInternal::forEachJSONString` 과 같은 규칙이다.
    """
    list_frame: list[tuple[bool, int]] = []   # (객체인가, 열 때의 키 길 길이)
    key_path = ""
    expect_key = False
    cursor = 0
    length = len(text)
    while cursor < length:
        character = text[cursor]
        if character == "{" or character == "[":
            list_frame.append((character == "{", len(key_path)))
            expect_key = character == "{"
        elif character == "}" or character == "]":
            if list_frame:
                key_path = key_path[:list_frame.pop()[1]]
            expect_key = False
        elif character == ",":
            expect_key = bool(list_frame) and list_frame[-1][0]
        elif character == '"':
            content_end = cursor + 1
            while content_end < length and text[content_end] != '"':
                content_end += 2 if text[content_end] == "\\" else 1
            if expect_key:
                base = key_path[:list_frame[-1][1]]
                key_path = f"{base}.{text[cursor + 1:content_end]}" if base else text[cursor + 1:content_end]
                expect_key = False
            else:
                yield key_path, cursor + 1, content_end
            cursor = content_end
        cursor += 1


def find_undeclared_path_values(relative_path: str, text: str, config: FieldConfig) -> list[tuple[str, str]]:
    """
    경로 칸을 훑는 설정 파일에서 값이 에셋 경로 모양(도메인 `engine/…` 으로 시작)이거나 glob 모양(`*` 가 든)인데 선언 밖인 칸을 `(키 길, 값)` 으로 냅니다.
    선언은 리플렉션 경로 칸 표(키 길의 끝 이름)와 이 파일의 `_listConfigPattern` 키 길이다. 칸 이름으로 짐작하지 않고 값 모양으로 찾는다 — 새 칸이 선언을 비켜 가면 그 칸의 끊긴 경로를 아무도 못 잡는다.
    """
    if not is_config_referrer(relative_path, config):
        return []
    set_declared = {entry.key_path for entry in _list_entries(relative_path, config)}
    out: list[tuple[str, str]] = []
    for key_path, start, end in _iterate_json_strings(text):
        value = text[start:end]
        lowered = value.replace("\\", "/").lower()
        # 경로 · 패턴에는 빈칸이 오지 않는다(에셋 이름 규칙) — 설명 글(`$schema_note`)의 `*` 는 패턴이 아니다.
        # 원본 id(`raw/…`)도 경로다 — 참조 도메인 목록(`list_domain`)에는 원본 도메인이 없어 원본 경로 칸이 선언을 비켜 갔다(모델 임포트 규칙).
        # 도메인 이름뿐인 `dev/<도메인>` · `dev/dlc`(에셋 검색 목록)는 에셋을 가리키지 않는다.
        is_domain_path = lowered.removeprefix(LAYOUT.development_domain + "/") not in LAYOUT.reference_domains and any(lowered.startswith(domain + "/") for domain in (*config.list_domain, LAYOUT.source_domain))
        is_path_shape = not any(character.isspace() for character in value) and (is_domain_path or "*" in value)
        if is_path_shape and key_path.rsplit(".", 1)[-1] not in config.set_field and key_path not in set_declared:
            out.append((key_path, value))
    return out


class RewriteRules:
    """(옛 접두, 새 접두, 폴더인가) 규칙의 색인 — 옮기기 표가 수천 줄이어도 경로 하나를 마디 수만큼만 찾는다. 같은 옛 접두가 둘이면 앞 줄이 이긴다."""

    def __init__(self, list_rule: list[tuple[str, str, bool]]) -> None:
        self.map_exact: dict[str, str] = {}
        self.map_prefix: dict[str, str] = {}
        for old_prefix, new_prefix, is_prefix in list_rule:
            self.map_exact.setdefault(old_prefix, new_prefix)
            if is_prefix:
                self.map_prefix.setdefault(old_prefix, new_prefix)

    def find(self, path: str, lowered: str) -> str | None:
        if (exact := self.map_exact.get(lowered)) is not None:
            return exact
        for end in range(len(lowered) - 1, 0, -1):   # 가장 긴 접두가 이긴다
            if lowered[end] in "/." and (new_prefix := self.map_prefix.get(lowered[:end])) is not None:
                return new_prefix + path[end:]
        return None


def rewrite_asset_path(path: str, list_rule: list[tuple[str, str, bool]] | RewriteRules, ignore_case: bool = False) -> str | None:
    """
    @p path 가 옮기는 자리(규칙의 옛 자리 그 자체, 또는 폴더 · 산출물 접두 규칙이면 그 아래 `/` · `.`)면 새 자리로 바꾼 글, 아니면 None.
    규칙 접두는 소문자다(`move_asset._make_rules`). 옮기기의 참조 · 리터럴은 글자 그대로 견주고, 설정 패턴 칸(C++ `rewriteConfigPatterns`)만 @p ignore_case 로 견준다.
    """
    rules = list_rule if isinstance(list_rule, RewriteRules) else RewriteRules(list_rule)
    return rules.find(path, path.lower() if ignore_case else path)


def rewrite_config_patterns(relative_path: str, text: str, list_rule: list[tuple[str, str, bool]], config: FieldConfig) -> tuple[str, int]:
    """
    설정 파일의 에셋 id 패턴 칸(`AssetID`) 가운데 옮기는 자리를 가리키는 것을 새 자리로 고쳐 씁니다. 반환은 (글, 고친 수).
    도메인 기준 패턴은 모든 도메인에 닿아 한 도메인의 옮기기로 고치지 않는다. C++ `AssetReferenceFields::rewriteConfigPatterns` 와 같은 규칙이다.
    """
    set_key_path = {entry.key_path for entry in _list_entries(relative_path, config) if entry.category == PATTERN_ASSET_ID}
    if not set_key_path:
        return text, 0
    json.loads(text)   # JSON 이 아니면 고치지 않는다(예외)
    list_edit: list[tuple[int, int, str]] = []
    for key_path, start, end in _iterate_json_strings(text):
        if key_path not in set_key_path:
            continue
        rewritten = rewrite_asset_path(text[start:end], list_rule, ignore_case=True)
        if rewritten is not None:
            list_edit.append((start, end, rewritten))
    for start, end, rewritten in sorted(list_edit, reverse=True):
        text = text[:start] + rewritten + text[end:]
    return text, len(list_edit)


# ----------------------------------------------------------------------------------------------------------------------------------
# 인덱스(스테이지) 읽기
# ----------------------------------------------------------------------------------------------------------------------------------
def read_staged_texts(project_root: Path, list_relative_path: list[str]) -> dict[str, str]:
    """
    커밋하는 인덱스의 글(`:경로`). 범위의 파일은 인덱스에 있으므로 못 읽으면 멈춘다(건너뛰면 검사 없이 지나간다).
    `repo_index.read_index_blobs` 는 작업 트리 바이트를 대신하려고 체크아웃이 바꾸는 파일 · 못 읽은 파일을 빼므로, 빠진 것은 여기서 마저 읽어 커밋할 글 전부를 낸다.
    """
    map_data = read_index_blobs(project_root, list_relative_path)
    map_blob = read_blobs(project_root, [f":{path}" for path in list_relative_path if path not in map_data])
    list_missing = [spec[1:] for spec, data in map_blob.items() if data is None]
    if list_missing:
        raise RuntimeError(f"git cat-file: '{list_missing[0]}' 를 읽지 못했습니다(못 읽은 파일 {len(list_missing)} 개)")
    map_data.update((spec[1:], data) for spec, data in map_blob.items())
    return {path: map_data[path].decode("utf-8", "replace") for path in list_relative_path}


def _collect_problems(list_relative_path: list[str], map_text: dict[str, str], assets: AssetSet, config: FieldConfig) -> list[str]:
    """참조 파일들에서 없는 경로를 `파일:줄: 칸 = '경로'` 로 모읍니다."""
    return collect_reference_problems({path: extract_references(path, map_text[path], config) for path in list_relative_path}, assets, config)


def collect_reference_problems(map_reference: dict[str, list[Reference]], assets: AssetSet, config: FieldConfig) -> list[str]:
    list_problem: list[str] = []
    for relative_path, list_reference in map_reference.items():
        for reference in list_reference:
            if not _is_checked(reference, config) or reference.field in config.list_write_target_field:
                continue
            if not assets.contains(reference.path):
                list_problem.append(f"{relative_path}:{reference.line}: {reference.field} = '{reference.path}' 가 없습니다")
    return list_problem


def list_pattern_files(list_relative_path: Iterable[str], config: FieldConfig) -> list[str]:
    """패턴 칸을 선언한 설정 파일(`_listConfigPattern` 의 `_filePattern`)."""
    matches = _compile_any_path_pattern(tuple(entry.file_pattern for entry in config.list_config_pattern))
    return [path for path in list_relative_path if matches(path)]


def collect_pattern_problems(map_row: dict[str, list[list]], assets: AssetSet, config: FieldConfig) -> list[str]:
    """설정 파일들의 패턴 줄(`extract_config_patterns`) 가운데 맞는 에셋이 없는 것을 `파일: 키 길 = '패턴'` 으로 모읍니다."""
    return [f"{relative_path}: {key_path} = '{pattern}' 에 맞는 에셋이 없습니다(뺄 패턴이면 담기 패턴 안에서, 빈 패턴이 정상인 칸이면 {CONFIG_PATH} 의 {PatternField._bMayMatchNothing})"
            for relative_path, list_row in map_row.items() for key_path, pattern in _find_unmatched(list_row, assets, config)]


def collect_undeclared_problems(map_row: dict[str, list]) -> list[str]:
    """설정 파일들의 선언 밖 경로 모양 칸(`find_undeclared_path_values`)을 `파일: 키 길 = '값'` 으로 모읍니다."""
    return [f"{relative_path}: {key_path} = '{value}' 는 에셋 경로 · 패턴 모양인데 선언 밖 칸이다 — 리플렉션 경로 칸(AssetRef · DataPath)으로 두거나 {CONFIG_PATH} 의 {ConfigField._listConfigPattern} 에 적는다"
            for relative_path, list_row in map_row.items() for key_path, value in list_row]


def _rewrite_worktree_path_references(project_root: Path) -> tuple[int, int]:
    """
    작업 트리의 참조 파일에서 곁 `.meta` 가 있는 에셋을 경로로 적은 참조를 `guid:` 로 고쳐 씁니다(`asset-ids --rewrite-references`). 반환은 (고친 참조 수, 고친 파일 수).
    바이트로 읽고 써서 줄 끝(CRLF · LF)과 BOM 을 그대로 둔다. 정체성은 작업 트리의 곁 `.meta` 에서 읽는다 — 산출물 표의 줄(곁 `.meta` 없는 산출물)은 경로로 적어도 되므로 고치지 않는다.
    """
    config = load_config(project_root)
    rules = load_rules(project_root)
    list_index = [path for path in list_tracked_files(project_root) if (project_root / path).is_file()]
    map_guid: dict[str, str] = {}
    for path in list_index:
        asset_id = find_asset_id(path) or ""
        meta = parse_meta((project_root / path).read_text(encoding="utf-8")) if asset_id.endswith(META_EXTENSION) else None
        if meta is not None:
            map_guid[asset_id[:-len(META_EXTENSION)].lower()] = meta[0]
    reference_count = file_count = 0
    for path in list_referrers(list_index, config, open_index_outputs(project_root, rules).summary, rules):
        text = (project_root / path).read_bytes().decode("utf-8")
        rewritten, count = rewrite_path_references(path, text, map_guid, config)
        if count:
            (project_root / path).write_bytes(rewritten.encode("utf-8"))
            reference_count += count
            file_count += 1
    return reference_count, file_count


def find_working_tree_reference_problems(project_root: Path) -> list[str]:
    """작업 트리 전체 검사(손으로 돌릴 때) — 인덱스의 파일 목록, 작업 트리의 내용."""
    config = load_config(project_root)
    list_index = [path for path in list_tracked_files(project_root) if (project_root / path).is_file()]
    rules = load_rules(project_root)
    set_output_id = open_index_outputs(project_root, rules).summary
    assets = make_asset_set(list_index, set_output_id)
    list_referrer = list_referrers(list_index, config, set_output_id, rules)
    map_text = {path: (project_root / path).read_text(encoding="utf-8", errors="replace") for path in list_referrer}
    map_row = {path: extract_config_patterns(path, (project_root / path).read_text(encoding="utf-8"), config) for path in list_pattern_files(list_index, config)}
    map_undeclared = {path: find_undeclared_path_values(path, map_text[path], config) for path in list_referrer if is_config_referrer(path, config)}
    return _collect_problems(list_referrer, map_text, assets, config) + collect_pattern_problems(map_row, assets, config) + collect_undeclared_problems(map_undeclared)


# ------------------------------------------------------------------------------
# 에셋 정체성(`AssetIdsCommand`)
# ------------------------------------------------------------------------------
class AssetIdsCommand(Command):
    """
    에셋 정체성(GUID) 명령 — 판정 · 고치기는 `asset_guid.py`, 검사는 `verify/check_content.py` 의 `identity` 갈래다.

      py -3 -m Scripts asset-ids              # 작업 트리 검사(결함을 찍는다)
      py -3 -m Scripts asset-ids --fix        # 없는 GUID 를 만들고, 짝 잃은 .meta 를 다시 붙이고, 복사본에 새 GUID 를 준다
      py -3 -m Scripts asset-ids --redirect <지울 id> <남길 id>  # 두 에셋을 합친다 — 지울 쪽 참조가 남길 쪽으로 풀리는 줄을 리다이렉트 표에 적는다
      py -3 -m Scripts asset-ids --rewrite-references  # 곁 .meta 가 있는 에셋을 경로로 적은 참조(`check-content` 가 알리는 자리)를 guid: 로 고쳐 쓴다
    """

    name = "asset-ids"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--fix", action="store_true", help="없는 GUID 를 만들고, 짝 잃은 .meta 를 다시 붙이고, 복사본에 새 GUID 를 준다")
        parser.add_argument("--redirect", nargs=2, metavar=("지울_id", "남길_id"), help="지울 에셋을 가리키던 참조가 남길 에셋으로 풀리는 줄을 리다이렉트 표에 적는다")
        parser.add_argument("--rewrite-references", action="store_true", help="곁 .meta 가 있는 에셋을 경로로 적은 참조(경로 칸 · 글 칸)를 guid:<32자> 로 고쳐 쓴다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        project_root = context.root
        if args.rewrite_references:
            reference_count, file_count = _rewrite_worktree_path_references(project_root)
            print(f"[asset-ids] 경로 참조 {reference_count}곳({file_count} 파일)을 guid: 로 고쳐 썼다")
            return ExitCode.PASSED
        if args.redirect:
            table_id = redirect_identity(project_root, *args.redirect)
            print(f"[asset-ids] {make_source_disk_path(table_id)} 에 정체성 대체 줄을 적었다 — 이제 '{args.redirect[0]}' 를 지운다")
            return ExitCode.PASSED
        if args.fix:
            left = fix_worktree(project_root)
            print(f"[asset-ids] {'FAIL' if left else 'OK'} — 남은 결함 {left}건")
            return ExitCode.FAILURE if left else ExitCode.PASSED
        rules = load_rules(project_root)
        list_issue, map_guid = collect_issues(read_worktree_texts(project_root, list_worktree_ids(project_root), rules), rules)
        for issue in list_issue:
            print(f"  - {issue}")
        print(f"[asset-ids] {'FAIL' if list_issue else 'OK'} — 정체성 {len(map_guid)}개, 결함 {len(list_issue)}건")
        return ExitCode.FAILURE if list_issue else ExitCode.PASSED
