"""
Scripts/assets/move_asset.py

에셋 파일 · 폴더 옮기기(`move-asset`)와 glTF 원본의 곁 파일 `uri` 읽기 · 고치기.
"""

from __future__ import annotations

import argparse
import os
import posixpath
import re
import struct
import tempfile
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable
from urllib.parse import quote, unquote

from common.command_output import Problem, Severity, output
from common.content_layout import (DEVELOPMENT, GOLDEN_ROOT, IMAGE_SUFFIX, META_SUFFIX, SCENARIO_SUFFIX, is_golden_path, make_golden_folder, read_golden_scenario_id,
                                   read_scenario_name_text)
from common.cpp_text import CPP_TOKEN
from common.git import list_tracked_files, run_git, run_git_bytes_or_raise
from common.key_tables import GoldenMetaKey
from common.project_constants import CPP_TEXT_SUFFIXES
from common.project_paths import SOURCE_ROOT, TEST_ROOT
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from assets.asset_guid import (CONTENT_FOLDER, ImportedFolder, LAYOUT, META_EXTENSION, find_asset_id, find_import_source_content_id, is_extracted_source,
                               make_extracted_image_folder, make_extracted_source_guid, make_import_source_id, make_meta_text, make_output_id, make_source_disk_path,
                               parse_meta, read_source_bytes)
from assets.asset_reference_scan import (FieldConfig, REDIRECT_FILE_NAME, RewriteRules, extract_references, find_working_tree_reference_problems, is_referrer,
                                         load_config, rewrite_asset_path, rewrite_config_patterns)


# ------------------------------------------------------------------------------
# glTF 원본(`.gltf` · `.glb` · `.vrm`)이 곁 파일(버퍼 · 이미지)을 가리키는 상대 `uri` 를 읽고 고친다 — `move-asset` 이 원본을 옮길 때 쓴다.
#
# 경로 칸 표(`Config/Dev/AssetReferenceFields.json`)는 에셋 id 를 적는 글 에셋의 것이라 glTF 의 상대 경로를 모른다.
# ------------------------------------------------------------------------------
GLTF_SUFFIXES = (".gltf", ".glb", ".vrm")
GLB_MAGIC = b"glTF"
GLB_HEADER_SIZE = 12
GLB_CHUNK_HEADER_SIZE = 8
# `uri` 는 images · buffers 에만 있다. JSON 이스케이프가 든 값은 고치지 않는다(`list_linked_files` 도 보지 않는다).
URI_FIELD = re.compile(rb'(?P<head>"uri"\s*:\s*")(?P<uri>[^"\\]*)(?P<tail>")')


def _split_document(data: bytes) -> tuple[bytes, bytes]:
    """(JSON 글, 그 뒤의 이진 덩어리). `.gltf` 는 뒤가 비어 있다."""
    if not data.startswith(GLB_MAGIC):
        return data, b""
    size = struct.unpack_from("<I", data, GLB_HEADER_SIZE)[0]
    start = GLB_HEADER_SIZE + GLB_CHUNK_HEADER_SIZE
    return data[start:start + size], data[start + size:]


def _resolve_uri(folder: str, raw_uri: bytes) -> str | None:
    """원본 폴더 @p folder 의 `uri` 가 가리키는 경로. 파일 안에 담긴 것(`data:`)이면 None."""
    uri = unquote(raw_uri.decode("utf-8"))
    return None if not uri or uri.startswith("data:") else posixpath.normpath(posixpath.join(folder, uri))


def list_linked_files(path: str, data: bytes) -> list[str]:
    """원본 @p path(저장소 기준)의 바이트 @p data 가 `uri` 로 가리키는 곁 파일의 경로. 있는지는 보지 않는다."""
    folder = posixpath.dirname(path)
    list_target = [_resolve_uri(folder, match.group("uri")) for match in URI_FIELD.finditer(_split_document(data)[0])]
    return [target for target in list_target if target is not None]


def _rewrite_links(old_path: str, new_path: str, data: bytes, map_moved: dict[str, str]) -> bytes:
    """@p old_path 에 있던 원본 글 @p data 의 `uri` 가 @p new_path 에서 옮긴 자리(@p map_moved: 옛 경로 → 새 경로)를 가리키게 고친다. 고칠 것이 없으면 그대로다."""
    old_folder, new_folder = posixpath.dirname(old_path), posixpath.dirname(new_path)

    def replace(match: re.Match[bytes]) -> bytes:
        target = _resolve_uri(old_folder, match.group("uri"))
        if target is None or (target not in map_moved and new_folder == old_folder):
            return match.group(0)
        relative = posixpath.relpath(map_moved.get(target, target), new_folder)
        return match.group("head") + quote(relative).encode("utf-8") + match.group("tail")

    document, tail = _split_document(data)
    rewritten = URI_FIELD.sub(replace, document)
    if rewritten == document or not data.startswith(GLB_MAGIC):
        return rewritten if rewritten != document else data
    rewritten = rewritten.rstrip(b" ")
    rewritten += b" " * (-len(rewritten) % 4)   # GLB 덩어리는 4 바이트 경계에서 끝난다(JSON 은 빈칸으로 채운다)
    chunk_type = data[GLB_HEADER_SIZE + 4:GLB_HEADER_SIZE + GLB_CHUNK_HEADER_SIZE]
    total = GLB_HEADER_SIZE + GLB_CHUNK_HEADER_SIZE + len(rewritten) + len(tail)
    return data[:8] + struct.pack("<II", total, len(rewritten)) + chunk_type + rewritten + tail


# ------------------------------------------------------------------------------
# 에셋 파일 · 폴더를 옮기고(`MoveAssetCommand`)
# ------------------------------------------------------------------------------
NAME_CHARACTERS = set("abcdefghijklmnopqrstuvwxyz0123456789_.-/")
# 옮긴 뒤 옛 경로가 칸 밖에 남았는지 훑는 글 파일 — 경로 칸의 글 에셋 · 문서 · 출처 표 · 테스트 CMake.
AUTOMATION_FOLDER = "automation"   # 개발 전용 도메인 폴더 아래 시나리오 묶음 폴더들의 부모
LEFTOVER_SUFFIX = (".xml", ".json", ".material", ".md", ".txt", ".cpp", ".h", ".py", ".cmake", ".js", ".ts")
# 시나리오 이름을 고치는 글 파일 — 문서(.md)는 사람이 읽고 고친다(남은 목록에 찍힌다). `.ts` 는 `Tools/vscode-extension` 이다.
SCENARIO_NAME_SUFFIX = (".cpp", ".h", ".inl", ".py", ".cmake", ".json", ".xml", ".sh", ".js", ".ts")
SCENARIO_NAME_FILE = ("CMakeLists.txt",)
# 옮기기가 문자열 리터럴을 고치는 코드 폴더. 고치기 전용이라 없는 참조 검사(check-content · ToolCheckAssetRefs)는 이 목록을 보지 않는다(테스트의 가짜 경로가 걸린다).
# 공유 규칙 파일(AssetReferenceFields.json)에 두지 않는다: C++ 짝(에디터 옮기기)은 소스를 고치지 않아 이 칸을 읽을 일이 없는데, 설정 읽기가 엄격해 칸을 더하면 C++ 형식에도 칸이 생긴다.
REWRITE_ONLY_CODE_FOLDERS = (SOURCE_ROOT, TEST_ROOT, "Scripts/")
# C++ 은 `cpp_text.CPP_TOKEN` 으로 리터럴을 고른다. 파이썬 삼중 따옴표(독스트링)는 설명 글이라 고치지 않는다.
# 골든 메타의 시나리오 칸 줄(C++ `AutomationGoldenUtil::makeMetaText` 가 한 줄에 쓴다)
META_SCENARIO_LINE = re.compile(r'(?P<head>"' + GoldenMetaKey.scenario + r'"\s*:\s*")(?P<id>[^"]*)(?P<tail>")')
PYTHON_LITERAL = re.compile(r"#[^\n]*|\"\"\"[\s\S]*?\"\"\"|'''[\s\S]*?'''|(?P<quote>[\"'])(?P<body>(?:(?!(?P=quote))[^\\\n]|\\.)*)(?P=quote)")


@dataclass(frozen=True)
class ScenarioRename:
    """시나리오 파일 하나를 옮길 때 바뀌는 시나리오 이름과 골든 폴더."""
    old_name: str
    new_name: str
    old_golden_folder: str
    new_golden_folder: str
    old_id: str   # 옮기기 전 시나리오 에셋 id — 골든 메타의 `scenario` 칸이 이것인 골든이 이 시나리오의 것이다


def _find_scenario_group(asset_id: str) -> str:
    """시나리오 묶음 이름(`dev/<도메인>/automation/<묶음>/…`). 그 자리가 아니면 빈 글."""
    parts = LAYOUT.split_asset_id(asset_id)
    list_part = parts.relative.split("/") if parts is not None and parts.category == DEVELOPMENT else []
    return list_part[1] if len(list_part) > 2 and list_part[0] == AUTOMATION_FOLDER else ""


def get_scenario_rename(old_id: str, new_id: str, text: str) -> ScenarioRename | None:
    """두 id 가 모두 시나리오 파일이고 이름의 끝 마디가 파일 이름이면 새 이름을 짓는다. 팩 마디(`game.<팩>.`)는 새 묶음 폴더(`dev/<도메인>/automation/<팩>/`)를 따르고 그 밖의 앞 마디(`editor.` · `engine.`)는 그대로다."""
    if not old_id.endswith(SCENARIO_SUFFIX) or not new_id.endswith(SCENARIO_SUFFIX):
        return None
    old_name = read_scenario_name_text(text)
    old_folder, _, old_file = old_id.rpartition("/")
    new_folder, _, new_file = new_id.rpartition("/")
    old_stem, new_stem = old_file[:-len(SCENARIO_SUFFIX)], new_file[:-len(SCENARIO_SUFFIX)]
    if old_name is None or not old_name.endswith("." + old_stem):
        return None
    list_part = old_name[:-len(old_stem) - 1].split(".")
    old_group, new_group = _find_scenario_group(old_id), _find_scenario_group(new_id)
    if len(list_part) > 1 and new_group and list_part[:2] == ["game", old_group]:
        list_part[1] = new_group
    new_name = ".".join([*list_part, new_stem])
    return ScenarioRename(old_name, new_name, make_golden_folder(make_source_disk_path(old_id)), make_golden_folder(make_source_disk_path(new_id)), old_id)


def list_golden_folder_moves(list_index: list[str], old_id: str, new_id: str) -> list[tuple[str, str]]:
    """콘텐츠 폴더를 옮길 때 그 폴더를 비춘 골든 폴더(`GOLDEN_ROOT/<id>`) 아래 파일마다 (옛 경로, 새 경로) — 골든은 Content 밖이라 폴더 옮기기에 들지 않는다."""
    old_folder, new_folder = f"{GOLDEN_ROOT}/{old_id}/", f"{GOLDEN_ROOT}/{new_id}/"
    return [(path, new_folder + path[len(old_folder):]) for path in list_index if path.startswith(old_folder)]


def list_scenario_golden_renames(list_index: list[str], rename: ScenarioRename, read_scenario_id: Callable[[str], str]) -> list[tuple[str, str]]:
    """
    그 시나리오의 골든 파일(그림 · 기록 메타)마다 (옛 경로, 새 경로). 골든의 시나리오는 메타의 `scenario` 칸(@p read_scenario_id — 골든 경로 → 시나리오 에셋 id,
    `content_layout.read_golden_scenario_id`)이 정한다. 메타가 없으면 GoldenMetaError, 그 골든의 이름이 시나리오 이름으로 시작하지 않으면 ValueError(엔진이 지은 이름이 아니다).
    """
    list_rename = []
    for path in list_index:
        folder, _, name = path.rpartition("/")
        if folder != rename.old_golden_folder or not path.endswith((IMAGE_SUFFIX, META_SUFFIX)) or read_scenario_id(path) != rename.old_id:
            continue
        if not name.startswith(rename.old_name + "."):
            raise ValueError(f"{path}: 메타는 {rename.old_id} 의 골든이라는데 이름이 시나리오 이름 {rename.old_name} 으로 시작하지 않는다")
        list_rename.append((path, f"{rename.new_golden_folder}/{rename.new_name}{name[len(rename.old_name):]}"))
    return list_rename


def rewrite_golden_meta_scenario(text: str, list_rule: list[tuple[str, str, bool]]) -> tuple[str, int]:
    """골든 메타의 `scenario` 칸(시나리오 에셋 id)을 옮긴 자리로. 칸이 규칙에 맞지 않으면 그대로다."""
    count = 0

    def replace(match: re.Match[str]) -> str:
        nonlocal count
        rewritten = rewrite_asset_path(match.group("id"), list_rule)
        if rewritten is None:
            return match.group(0)
        count += 1
        return match.group("head") + rewritten + match.group("tail")

    return META_SCENARIO_LINE.sub(replace, text), count


def make_scenario_name_rewrite(list_rename: list[ScenarioRename]) -> Callable[[str], tuple[str, int]]:
    """글 속 시나리오 이름(골든 id 접두 포함)을 새 이름으로 바꾸는 함수. 더 긴 이름(`game.x.mountain`)은 두지 않는다. @p list_rename 은 비지 않는다."""
    map_name = {rename.old_name: rename.new_name for rename in list_rename}
    pattern = re.compile(r"(?<![A-Za-z0-9_.])(?:" + "|".join(map(re.escape, sorted(map_name, key=len, reverse=True))) + r")(?![A-Za-z0-9_])")
    return lambda text: pattern.subn(lambda match: map_name[match.group(0)], text)


def _is_scenario_name_file(relative_path: str) -> bool:
    name = relative_path.rsplit("/", 1)[-1]
    return (relative_path.lower().endswith(SCENARIO_NAME_SUFFIX) or name in SCENARIO_NAME_FILE) and name != REDIRECT_FILE_NAME   # 표는 옛 id 를 적는 글이다


def to_asset_id(argument: str) -> str:
    """인자를 에셋 id 로 바꾼다(저장소 경로 `Content/<도메인>/<종류 폴더>/…` 도 받는다). 콘텐츠 도메인이 아니거나 빈 마디 · `.` · `..` · 드라이브(`:`)가 있으면 콘텐츠 뿌리 밖을 옮길 수 있으므로 ValueError."""
    normalized = argument.replace("\\", "/").strip("/")
    normalized = find_asset_id(normalized) or normalized
    if ":" in normalized or any(part in ("", ".", "..") for part in normalized.split("/")) or LAYOUT.split_asset_id(normalized) is None:
        raise ValueError(f"'{argument}' 는 콘텐츠 도메인({' · '.join(LAYOUT.reference_domains)}, 원본은 앞에 {LAYOUT.source_domain}/)의 에셋 id 가 아닙니다(빈 마디 · '.' · '..' · 드라이브)")
    return normalized


def list_companion_pairs(root: Path, list_pair: list[tuple[str, str]], resume: bool) -> list[tuple[str, str]]:
    """콘텐츠 쪽을 옮기는 쌍마다 같은 상대 경로의 원본(`raw/<옛>` → `raw/<새>`)을, 원본 폴더를 옮기는 쌍마다 같은 상대 경로의 콘텐츠 폴더를 바로 뒤에 붙인다.
    원본과 산출물 자리가 함께 간다. 원본 파일의 산출물은 산출물 표를 따라 옮긴다(산출물 이름이 원본 이름과 다를 수 있다)."""
    list_result = []
    for old_id, new_id in list_pair:
        list_result.append((old_id, new_id))
        old_content, new_content = find_import_source_content_id(old_id), find_import_source_content_id(new_id)
        if old_content and new_content:
            if (root / make_source_disk_path(new_id if resume else old_id)).is_dir() and (root / make_source_disk_path(new_content if resume else old_content)).is_dir():
                list_result.append((old_content, new_content))
            continue
        if old_content or new_content:
            continue
        old_source, new_source = make_import_source_id(old_id), make_import_source_id(new_id)
        if (root / make_source_disk_path(new_source if resume else old_source)).exists():
            list_result.append((old_source, new_source))
    return list(dict.fromkeys(list_result))   # 두 뿌리 쌍을 함께 적으면 짝이 겹친다 — 두 번째 옮기기는 옛 자리가 없어 반쯤 옮긴 채 멈춘다


def _make_rules(old_id: str, new_id: str, is_folder: bool, config: FieldConfig) -> list[tuple[str, str, bool]]:
    """(옛 접두, 새 접두, 폴더인가) 규칙들 — 옮긴 것 자신과, 원본(파일 · 원본 폴더)이면 그 임포트 산출물 자리(원본과 같은 콘텐츠 경로).
    C++ `AssetReferenceFields::makeRewriteRules` 와 같다 — 원본 도메인 줄은 `raw/` 를 뗀 자리, 팩 포함 줄(음성)은 사람이 적는 뿌리의 원본 자리 그대로다."""
    old_lower, new_lower = old_id.lower(), new_id.lower()
    list_rule = [(old_lower, new_lower, is_folder)]
    is_authored = not any(find_import_source_content_id(path) for path in (old_lower, new_lower))
    for imported in config.list_imported:
        if imported.packed_source:
            old_body, new_body = (old_lower, new_lower) if is_authored else ("", "")
        else:
            old_body, new_body = find_import_source_content_id(old_lower), find_import_source_content_id(new_lower)
        if not old_body or not new_body:
            continue
        if not is_folder:
            old_extension = next((extension for extension in imported.list_source_extension if old_body.endswith(extension)), "")
            new_extension = next((extension for extension in imported.list_source_extension if new_body.endswith(extension)), "")
            if not old_extension or not new_extension:
                continue
            old_body, new_body = old_body[:-len(old_extension)], new_body[:-len(new_extension)]
        list_rule.append((old_body, new_body, True))   # 산출물은 `<이름>.mesh` · `<이름>/…` — 접두로 바꾼다
        for _, format_folder in imported.list_format if not is_folder else ():   # 폴더째 옮길 때는 산출물 표의 파일마다 규칙을 둔다(`_plan_pair` — 형식 폴더에는 손 에셋도 있다)
            old_format, new_format = imported.make_format_folder(old_body, format_folder), imported.make_format_folder(new_body, format_folder)
            if old_format and new_format:
                list_rule.append((old_format, new_format, True))
    return list(dict.fromkeys(list_rule))


def _rewrite_references(relative_path: str, text: str, list_rule: list[tuple[str, str, bool]], config: FieldConfig) -> tuple[str, int]:
    """참조 칸의 값 가운데 규칙에 맞는 낱말만 바꿉니다. 뒤에서부터 바꿔 앞 자리가 밀리지 않게 한다."""
    list_edit = []
    for reference in extract_references(relative_path, text, config):
        if (rewritten := rewrite_asset_path(reference.path, list_rule)) is not None:
            list_edit.append((reference.start, reference.end, rewritten))
    for start, end, rewritten in sorted(list_edit, reverse=True):
        text = text[:start] + rewritten + text[end:]
    return text, len(list_edit)


def is_rewrite_only_code_file(relative_path: str) -> bool:
    return relative_path.startswith(REWRITE_ONLY_CODE_FOLDERS) and relative_path.endswith((*CPP_TEXT_SUFFIXES, ".py"))


def rewrite_code_literals(relative_path: str, text: str, list_rule: list[tuple[str, str, bool]]) -> tuple[str, int]:
    """C++ · 파이썬 문자열 리터럴 가운데 글 전체가 규칙에 맞는 경로(앞에 `Content/` 가 붙어도)인 것만 바꿉니다. 주석 · 독스트링 · 다른 경로는 그대로다."""
    pattern = CPP_TOKEN if relative_path.endswith(CPP_TEXT_SUFFIXES) else PYTHON_LITERAL
    count = 0

    def replace(match: re.Match[str]) -> str:
        nonlocal count
        body = match.group("body")
        if body is None:
            return match.group(0)
        asset_id = find_asset_id(body)   # `Content/…` 는 디스크 경로 꼴로 되돌려 쓴다
        rewritten = rewrite_asset_path(body if asset_id is None else asset_id, list_rule)
        if rewritten is None:
            return match.group(0)
        count += 1
        start, end = match.start("body") - match.start(), match.end("body") - match.start()
        return match.group(0)[:start] + (rewritten if asset_id is None else make_source_disk_path(rewritten)) + match.group(0)[end:]

    return pattern.sub(replace, text), count


def _list_tree_files(root: Path, list_folder: tuple[str, ...]) -> list[str]:
    """@p list_folder 아래 디스크의 파일(저장소 기준 `/` 경로) — 추적하지 않는 파일도 폴더와 함께 옮긴다."""
    list_result = []
    for folder in list_folder:
        for current, _, list_name in os.walk(root / folder):
            relative = Path(current).relative_to(root).as_posix()
            list_result += [f"{relative}/{name}" for name in list_name]
    return list_result


class VirtualTree:
    """옮긴 뒤의 파일 배치를 디스크를 건드리지 않고 따라간다(지금 경로 → 디스크의 원래 경로). 모든 쌍을 여기서 먼저 옮겨 보고 탈이 없을 때만 디스크를 옮긴다."""

    def __init__(self, list_file: list[str]) -> None:
        self.map_origin = {path: path for path in list_file}
        self.folder_count: Counter[str] = Counter()
        for path in list_file:
            self._count(path, 1)

    def _count(self, path: str, delta: int) -> None:
        end = path.rfind("/")
        while end > 0:
            self.folder_count[path[:end]] += delta
            end = path.rfind("/", 0, end)

    def is_folder(self, path: str) -> bool:
        return self.folder_count[path] > 0

    def exists(self, path: str) -> bool:
        return path in self.map_origin or self.is_folder(path)

    def list_under(self, folder: str) -> list[str]:
        if not self.is_folder(folder):
            return []
        prefix = folder + "/"
        return sorted(path for path in self.map_origin if path.startswith(prefix))

    def move(self, old_path: str, new_path: str) -> None:
        if new_path in self.map_origin:
            raise ValueError(f"'{new_path}' 가 이미 있습니다")
        self.map_origin[new_path] = self.map_origin.pop(old_path)
        self._count(old_path, -1)
        self._count(new_path, 1)


@dataclass
class MovePlan:
    """표 전체의 옮기기 — 파일 배치와 글 바꾸기 규칙."""
    tree: VirtualTree
    list_rule: list[tuple[str, str, bool]]
    list_scenario: list[ScenarioRename]
    list_leftover: list[str]

    def list_moved(self) -> list[tuple[str, str]]:
        """(디스크의 원래 경로, 새 경로) — 자리가 바뀌는 파일만."""
        return sorted((origin, path) for path, origin in self.tree.map_origin.items() if origin != path)


def _add_rules(plan: MovePlan, list_rule: list[tuple[str, str, bool]]) -> None:
    """앞 쌍이 옮긴 자리를 뒤 쌍이 다시 옮기면(`a→b`, `b→c`) 앞 규칙의 새 자리를 고쳐 둔다 — 규칙은 옮기기 전 글에 한 번에 적용한다."""
    rules = RewriteRules(list_rule)
    plan.list_rule = [(old, rules.find(new, new) or new, is_prefix) for old, new, is_prefix in plan.list_rule] + list_rule


def _follow_output_name(name: str, old_source: str, new_source: str) -> str:
    """임포터가 원본 줄기로 지은 산출물 이름(`/<줄기>.prefab.xml` · `/rigs/<줄기>.skeleton.xml`)을 새 원본의 줄기로. 그 밖의 이름(`.mesh` · 원본 안의 이름을 딴 `/materials/…` · `/animation/…`)은 그대로다."""
    old_stem, new_stem = (path.rsplit("/", 1)[-1].rsplit(".", 1)[0] for path in (old_source, new_source))
    for folder in ("/", "/rigs/"):
        if name.lower().startswith(f"{folder}{old_stem.lower()}."):
            return f"{folder}{new_stem}{name[len(folder) + len(old_stem):]}"
    return name


def _list_format_outputs(root: Path, config: FieldConfig, plan: MovePlan, old_path: str, new_path: str) -> list[tuple[str, str]]:
    """원본 폴더째 옮길 때 원본의 `.meta` @p old_path 가 형식 폴더에 둔 산출물의 (옛 id, 새 id). 원본 줄기 곁의 산출물은 짝 콘텐츠 폴더와 함께 가므로 뺀다."""
    old_source, new_source = (find_asset_id(path.removesuffix(META_EXTENSION)) or "" for path in (old_path, new_path))
    old_content = find_import_source_content_id(old_source)
    if not old_path.endswith(META_EXTENSION) or not old_content or not find_import_source_content_id(new_source):
        return []
    meta = parse_meta((root / plan.tree.map_origin[old_path]).read_text(encoding="utf-8"))
    list_result = []
    for name, _ in meta[3] if meta else ():
        old_output, new_output = make_output_id(old_source, name, config.list_imported), make_output_id(new_source, name, config.list_imported)
        if old_output and new_output and not old_output.startswith(old_content.rsplit(".", 1)[0]) and make_source_disk_path(old_output) in plan.tree.map_origin:
            list_result.append((old_output, new_output))
    return list_result


def _move_file(root: Path, config: FieldConfig, plan: MovePlan, old_id: str, new_id: str) -> None:
    """파일 하나를 곁 `.meta` 와 함께 가상 배치에 옮기고, 원본이면 산출물 표의 산출물도 새 원본 자리로 옮긴다. 디스크에 없는 줄은 건너뛴다."""
    tree = plan.tree
    old_path, new_path = make_source_disk_path(old_id), make_source_disk_path(new_id)
    meta_path = old_path + META_EXTENSION
    meta = None
    if meta_path in tree.map_origin:
        meta = parse_meta((root / tree.map_origin[meta_path]).read_text(encoding="utf-8"))
        if meta is None:
            raise ValueError(f"{meta_path} 를 읽지 못했다 — 손으로 고친 뒤 다시 옮긴다")
        tree.move(meta_path, new_path + META_EXTENSION)
    if meta is None or old_path in tree.map_origin:   # 원본이 저장소 밖에 있으면 서술만 있다
        tree.move(old_path, new_path)
    for name, _ in meta[3] if meta else ():
        new_name = _follow_output_name(name, old_id, new_id)
        old_output, new_output = make_output_id(old_id, name, config.list_imported), make_output_id(new_id, new_name, config.list_imported)
        if old_output and new_output and make_source_disk_path(old_output) in tree.map_origin:
            tree.move(make_source_disk_path(old_output), make_source_disk_path(new_output))
            if new_name != name:
                _add_rules(plan, [(old_output, new_output, False)])


def _move_extracted_images(root: Path, config: FieldConfig, plan: MovePlan, old_model: str, new_model: str, resume: bool) -> None:
    """옮긴 모델 원본이 꺼낸 이미지를 새 모델의 이미지 폴더로. 두면 다음 임포트가 새 경로에 새 GUID 로 다시 꺼내 손 데이터의 DDS 참조가 끊긴다. 같은 폴더의 손 텍스처는 그대로다."""
    old_folder, new_folder = (make_extracted_image_folder(asset_id, config.list_imported) for asset_id in (old_model, new_model))
    if not old_folder or not new_folder or old_folder == new_folder:
        return
    prefix = make_source_disk_path(new_folder if resume else old_folder) + "/"
    for meta_path in plan.tree.list_under(prefix[:-1]):
        name = meta_path[len(prefix):].removesuffix(META_EXTENSION)
        origin = plan.tree.map_origin[meta_path]
        if not meta_path.endswith(META_EXTENSION) or "/" in name:
            continue
        meta = parse_meta((root / origin).read_text(encoding="utf-8"))
        if meta is None or not is_extracted_source(find_asset_id(origin.removesuffix(META_EXTENSION)) or "", meta[0]):
            continue
        _add_rules(plan, _make_rules(f"{old_folder}/{name}", f"{new_folder}/{name}", False, config))
        if not resume:
            _move_file(root, config, plan, f"{old_folder}/{name}", f"{new_folder}/{name}")


def _plan_pair(root: Path, config: FieldConfig, plan: MovePlan, old_id: str, new_id: str, resume: bool) -> None:
    """한 쌍을 가상 배치에 옮긴다. 옮길 수 없으면 까닭을 담은 ValueError."""
    tree = plan.tree
    old_path, new_path = make_source_disk_path(old_id), make_source_disk_path(new_id)
    if not set(new_id) <= NAME_CHARACTERS:
        raise ValueError(f"'{new_id}' 는 에셋 이름 규칙(소문자 · 숫자 · '_' · '-' · '.' · '/')에 맞지 않습니다")
    moved_path = new_path if resume else old_path   # 다시 돌기면 옮긴 자리가 있고 옛 자리가 없어야 한다
    if not tree.exists(moved_path) or (resume and tree.exists(old_path)):
        raise ValueError(f"'{moved_path}' 가 없습니다" + (f"(또는 옛 자리 '{old_path}' 가 아직 있습니다)" if resume else ""))
    if not resume and (tree.exists(new_path) or tree.exists(new_path + META_EXTENSION)):
        raise ValueError(f"'{new_path}'(또는 그 .meta)가 이미 있습니다")
    is_folder = tree.is_folder(moved_path)
    domain_root = next((asset_id for asset_id in (old_id, new_id) if (parts := LAYOUT.split_asset_id(asset_id)) is None or not parts.relative), None)
    if domain_root is not None:
        raise ValueError(f"'{domain_root}' 는 도메인 뿌리다 — 도메인은 팩 하나이고 코드가 이름을 알아 옮기지 않는다")

    _add_rules(plan, _make_rules(old_id, new_id, is_folder, config))
    scenario = None
    if not is_folder and old_id.endswith(SCENARIO_SUFFIX) and new_id.endswith(SCENARIO_SUFFIX):
        scenario = get_scenario_rename(old_id, new_id, (root / tree.map_origin[moved_path]).read_bytes().decode("utf-8", "surrogateescape"))

    if scenario is not None:   # 골든의 시나리오는 메타의 `scenario` 칸이 정한다 — 메타가 선언하지 않았으면 ValueError(GoldenMetaError 포함)
        list_golden = list_scenario_golden_renames(tree.list_under(scenario.old_golden_folder), scenario, lambda golden: read_golden_scenario_id(root, tree.map_origin[golden]))
        plan.list_scenario.append(scenario)
        plan.list_leftover.append(scenario.old_name.lower())
        output.detail(f"  [시나리오 이름] {scenario.old_name} -> {scenario.new_name}")
    else:
        list_golden = []

    if not resume:
        if is_folder:
            for path in tree.list_under(old_path):
                for old_output, new_output in _list_format_outputs(root, config, plan, path, new_path + path[len(old_path):]):
                    tree.move(make_source_disk_path(old_output), make_source_disk_path(new_output))
                    _add_rules(plan, [(old_output, new_output, False)])
                tree.move(path, new_path + path[len(old_path):])
        else:
            _move_file(root, config, plan, old_id, new_id)
    for path in tree.list_under(new_path) if is_folder else [new_path]:
        moved_id = find_asset_id(path) or ""
        _move_extracted_images(root, config, plan, old_id + moved_id[len(new_id):], moved_id, resume)
    if is_folder and not resume:
        for old_golden, new_golden in list_golden_folder_moves(tree.list_under(f"{GOLDEN_ROOT}/{old_id}"), old_id, new_id):
            tree.move(old_golden, new_golden)
    for old_golden, new_golden in list_golden:
        output.detail(f"  [골든] {old_golden} -> {new_golden.rsplit('/', 1)[-1]}")
        tree.move(old_golden, new_golden)
    plan.list_leftover.append(old_id.lower())


def _move_platform_files(tree: VirtualTree, list_move: list[tuple[str, str]]) -> None:
    """기본 파일이 옮겨 간 에셋마다 플랫폼이 덮는 파일(`<도메인 폴더>/platform/<플랫폼>/…`)을 새 기본 자리로 따라 옮긴다 — 남으면 기본 파일이 없는 덮는 파일이라 쿠킹이 멈춘다."""
    map_move = dict(list_move)
    for path in list(tree.map_origin):
        found = LAYOUT.split_platform_path(path)
        if found is not None and found[1] in map_move:
            tree.move(path, LAYOUT.make_platform_path(map_move[found[1]], found[0]))


def make_plan(root: Path, config: FieldConfig, list_pair: list[tuple[str, str]], resume: bool) -> MovePlan:
    """모든 쌍을 디스크를 건드리지 않고 차례로 옮겨 본다 — 하나라도 옮길 수 없으면 ValueError 라 앞 쌍만 옮긴 채 남지 않는다."""
    list_new = [new_id for _, new_id in list_pair]
    duplicate = next((new_id for new_id, count in Counter(list_new).items() if count > 1), None)
    if duplicate is not None:
        raise ValueError(f"'{duplicate}' 로 옮기는 쌍이 둘 이상입니다")
    plan = MovePlan(VirtualTree(_list_tree_files(root, (CONTENT_FOLDER, GOLDEN_ROOT))), [], [], [])
    for old_id, new_id in list_pair:
        _plan_pair(root, config, plan, old_id, new_id, resume)
    _move_platform_files(plan.tree, plan.list_moved())
    return plan


def find_files_leaving_lfs(root: Path, list_move: list[tuple[str, str]]) -> list[str]:
    """옛 자리는 Git LFS 인데 새 자리는 `.gitattributes` 의 어느 LFS 패턴에도 안 닿는 파일의 새 경로 — 그대로 옮기면 포인터 대신 원본 바이트가 git 에 들어간다."""
    text = "".join(f"{path}\0" for pair in list_move for path in pair)
    list_field = run_git_bytes_or_raise(["check-attr", "-z", "--stdin", "filter"], cwd=root, input_bytes=text.encode("utf-8"), hook_repository=False).decode("utf-8").split("\0")
    set_lfs = {path for path, value in zip(list_field[0::3], list_field[2::3]) if value == "lfs"}
    return [new_path for old_path, new_path in list_move if old_path in set_lfs and new_path not in set_lfs]


def remove_empty_folders(root: Path, list_old: Iterable[str]) -> None:
    """옮긴 파일 @p list_old(저장소 기준)이 비운 폴더를 지운다."""
    for folder in sorted({(root / old).parent for old in list_old}, key=lambda path: -len(path.parts)):
        while folder != root and folder.is_dir() and not any(folder.iterdir()):
            folder.rmdir()
            folder = folder.parent


def apply_file_moves(root: Path, list_move: list[tuple[str, str]], list_imported: tuple[ImportedFolder, ...]) -> None:
    """디스크에서 옮기고 색인에 한 번에 올린다(파일마다 `git mv` 를 띄우지 않는다). 임시 폴더를 거쳐 서로 자리를 바꾸는 표도 된다."""
    tracked = set(list_tracked_files(root))
    map_image_folder = {old_folder: make_extracted_image_folder(find_asset_id(new_path) or "", list_imported) for old_path, new_path in list_move
                        if (old_folder := make_extracted_image_folder(find_asset_id(old_path) or "", list_imported))}
    with tempfile.TemporaryDirectory(dir=root, prefix=".move_asset_") as stage:
        list_staged = []
        for index, (old_path, new_path) in enumerate(list_move):
            staged = Path(stage) / str(index)
            (root / old_path).replace(staged)
            list_staged.append((staged, root / new_path))
        for staged, target in list_staged:
            target.parent.mkdir(parents=True, exist_ok=True)
            staged.replace(target)
    for old_path, new_path in list_move:
        if not new_path.endswith(META_EXTENSION):
            continue
        old_source, new_source = old_path[:-len(META_EXTENSION)], new_path[:-len(META_EXTENSION)]
        old_id, new_id = find_asset_id(old_source) or "", find_asset_id(new_source) or ""
        # 모델을 따라간 자리의 꺼낸 이미지만 GUID 를 새 경로에서 다시 짓는다. 사람이 이미지만 옮겼으면 GUID 를 지켜 손 에셋이 된다
        follows_model = map_image_folder.get(old_id.rpartition("/")[0], "") == new_id.rpartition("/")[0] != ""
        if not follows_model and old_source.rsplit("/", 1)[-1] == new_source.rsplit("/", 1)[-1]:
            continue
        # 곁 `.meta` 는 원본 이름을 적는다 — 내용 주소 · 임포트 예외는 그대로고, 산출물 표는 원본 줄기를 딴 이름만 바뀐다
        meta = parse_meta((root / new_path).read_text(encoding="utf-8"))
        if meta is not None:
            guid = make_extracted_source_guid(new_id) if follows_model and is_extracted_source(old_id, meta[0]) else meta[0]
            outputs = tuple((_follow_output_name(name, old_source, new_source), output_guid) for name, output_guid in meta[3])
            (root / new_path).write_bytes(make_meta_text(new_source, guid, meta[2], meta[1], outputs, meta[4]).encode("utf-8"))
    remove_empty_folders(root, [old_path for old_path, _ in list_move])
    list_path = [path for old_path, new_path in list_move if old_path in tracked for path in (old_path, new_path)]
    if not list_path:
        return
    with tempfile.NamedTemporaryFile("wb", delete=False) as spec:
        spec.write("\0".join(list_path).encode("utf-8"))
    try:
        result = run_git(["--literal-pathspecs", "add", "-A", f"--pathspec-from-file={spec.name}", "--pathspec-file-nul"], cwd=root)
        if not result.succeeded:
            raise RuntimeError(f"git add 실패: {result.stderr.strip()}")
    finally:
        os.unlink(spec.name)


def rewrite_gltf_sources(root: Path, list_move: list[tuple[str, str]]) -> None:
    """옮긴 뒤 디스크의 glTF 원본마다 곁 파일 `uri` 를 고친다 — 원본이 그대로여도 텍스처가 옮겨 가면 어긋난다."""
    map_moved = dict(list_move)
    map_origin = {new_path: old_path for old_path, new_path in list_move}
    for path in _list_tree_files(root, (CONTENT_FOLDER,)):
        if not path.endswith(GLTF_SUFFIXES):
            continue
        data = read_source_bytes(root / path)
        rewritten = _rewrite_links(map_origin.get(path, path), path, data, map_moved)
        if rewritten != data:
            (root / path).write_bytes(rewritten)
            output.detail(f"  [glTF uri] {path}")


def find_gltf_problems(root: Path) -> list[Problem]:
    """곁 파일이 없는 glTF 원본."""
    return [Problem(f"glTF uri 가 가리키는 '{target}' 가 없다", path) for path in sorted(_list_tree_files(root, (CONTENT_FOLDER,))) if path.endswith(GLTF_SUFFIXES)
            for target in list_linked_files(path, read_source_bytes(root / path)) if not (root / target).is_file()]


def rewrite_tracked_files(root: Path, config: FieldConfig, plan: MovePlan, dry_run: bool) -> dict[str, str]:
    """추적 파일을 한 번만 돌며 참조 칸 · 코드 리터럴 · 골든 메타 · 시나리오 이름을 고친다. 반환은 고친 글(저장소 기준 경로 → 글)이다."""
    rules = RewriteRules(plan.list_rule)
    rewrite_scenario_names = make_scenario_name_rewrite(plan.list_scenario) if plan.list_scenario else None
    map_fixed: dict[str, str] = {}
    for relative_path in list_tracked_files(root):
        is_field_file = is_referrer(relative_path, config)
        is_string_file = rewrite_scenario_names is not None and _is_scenario_name_file(relative_path)
        is_code_file = is_rewrite_only_code_file(relative_path)
        is_golden_meta = is_golden_path(relative_path) and relative_path.endswith(META_SUFFIX)
        if not (is_field_file or is_string_file or is_code_file or is_golden_meta) or not (root / relative_path).is_file():
            continue
        text = (root / relative_path).read_bytes().decode("utf-8", "surrogateescape")
        rewritten, edit_count = text, 0
        if is_golden_meta:
            # 메타의 `scenario` 칸이 골든의 시나리오를 정한다(content_layout) — 옮긴 시나리오를 따라가지 않으면 다음 changed 가 멈춘다
            rewritten, edit_count = rewrite_golden_meta_scenario(text, rules)
        elif is_field_file:
            rewritten, edit_count = _rewrite_references(relative_path, text, rules, config)
            # 설정의 에셋 id glob 패턴 칸(`_listConfigPattern`)도 옮긴 자리로.
            rewritten, pattern_count = rewrite_config_patterns(relative_path, rewritten, rules, config)
            edit_count += pattern_count
        elif is_code_file:
            rewritten, edit_count = rewrite_code_literals(relative_path, text, rules)
        if is_string_file and rewrite_scenario_names is not None:
            rewritten, count = rewrite_scenario_names(rewritten)
            edit_count += count
        if rewritten == text:
            continue
        map_fixed[relative_path] = rewritten
        (output.data if dry_run else output.detail)(f"  {relative_path}: {edit_count}")
        if not dry_run:
            (root / relative_path).write_bytes(rewritten.encode("utf-8", "surrogateescape"))
    output.add_summary(f"고친 참조 파일 {len(map_fixed)} 개{' (dry run — 아무것도 바꾸지 않았다)' if dry_run else ''}")
    return map_fixed


LEFTOVER_TOKEN = re.compile(r"[a-z0-9_.\-/]+")


def find_leftover(text: str, set_pattern: set[str]) -> bool:
    """@p text(소문자)의 경로 · 이름 낱말 가운데 마디 앞에서 시작해 `/` · `.` 앞에서 끝나는 토막이 옛 글인가."""
    for token in set(LEFTOVER_TOKEN.findall(text)):
        start = 0
        while True:
            part = token[start:]
            if part in set_pattern or any(part[:end] in set_pattern for end in range(1, len(part)) if part[end] in "/."):
                return True
            start = token.find("/", start) + 1
            if start == 0:
                break
    return False


def _report_leftovers(root: Path, list_pattern: list[str], map_fixed: dict[str, str]) -> None:
    """고친 글 @p map_fixed(미리보기는 디스크에 쓰지 않았다)와 그 밖의 디스크 글에서, 칸 밖에 옛 경로 · 이름(@p list_pattern, 소문자)이 남은 추적 글 파일(주석 · 출처 표 · 문서)을 알립니다. 고치지 않는다 — 경로인지 사람이 읽고 정한다."""
    set_pattern = {pattern.rstrip("./") for pattern in list_pattern}
    for relative_path in list_tracked_files(root):
        if not relative_path.lower().endswith(LEFTOVER_SUFFIX) or relative_path.endswith("/" + REDIRECT_FILE_NAME) or not (root / relative_path).is_file():
            continue   # 리다이렉트 표는 옛 id 를 적으려고 있다
        text = map_fixed.get(relative_path) or (root / relative_path).read_bytes().decode("utf-8", "replace")
        if find_leftover(text.lower(), set_pattern):
            output.problem(Problem("옛 경로가 남았다(칸 밖)", relative_path, severity=Severity.WARNING))


def plan_asset_moves(root: Path, list_pair: list[tuple[str, str]], resume: bool = False) -> tuple[FieldConfig, MovePlan]:
    """(옛 id, 새 id) 쌍을 옮길 계획. 옮길 수 없는 쌍이 하나라도 있으면 아무것도 건드리지 않고 ValueError 다. `rename-symbol --pairs` 의 `Content/` 줄도 이것을 쓴다."""
    list_pair = list_companion_pairs(root, list_pair, resume)
    config = load_config(root)
    plan = make_plan(root, config, list_pair, resume)
    output.add_summary(f"{len(list_pair)} 쌍, 옮길 파일 {len(plan.list_moved())} 개")
    if list_lost := find_files_leaving_lfs(root, plan.list_moved()):
        raise ValueError(f"새 자리 {len(list_lost)} 개가 Git LFS 를 벗어난다(예: {list_lost[0]}) — .gitattributes 의 패턴을 새 자리로 먼저 고친다")
    return config, plan


def apply_asset_moves(root: Path, config: FieldConfig, plan: MovePlan, dry_run: bool) -> list[Problem]:
    """계획을 적용하고(@p dry_run 이면 고칠 파일만 찍는다) 칸 밖에 남은 옛 경로를 찍는다. 반환은 끊어진 참조다."""
    if not dry_run:
        apply_file_moves(root, plan.list_moved(), config.list_imported)
        rewrite_gltf_sources(root, plan.list_moved())
    _report_leftovers(root, plan.list_leftover, rewrite_tracked_files(root, config, plan, dry_run))
    if dry_run:
        return []
    list_problem = find_working_tree_reference_problems(root) + find_gltf_problems(root)
    for problem in list_problem:
        output.problem(problem._replace(fix="목록에 없는 칸이면 그 칸을 AssetRef<T> · DataPath 로 선언한다(표는 빌드가 다시 만든다)"))
    return list_problem


def _read_pair_table(table_path: Path) -> list[str]:
    """`<옛 id> <새 id>` 줄의 표(빈 줄 · `#` 줄은 건너뛴다)를 인자 목록으로."""
    list_argument = []
    for number, line in enumerate(table_path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        list_part = line.split()
        if len(list_part) != 2:
            raise ValueError(f"{table_path}:{number}: '<옛 id> <새 id>' 가 아니다")
        list_argument += list_part
    return list_argument


class MoveAssetCommand(Command):
    """
    에셋 파일 · 폴더를 옮기고(이름 바꾸기 포함) 그것을 가리키는 참조를 한 번에 고친다 — 언리얼 Fix Up Redirectors 를 옮기면서 바로 하는 것과 같다.

      py -3 -m Scripts move-asset common/prefabs/props/bow.prefab.xml common/prefabs/weapons/bow.prefab.xml [--dry-run]
      py -3 -m Scripts move-asset game/materials/hub game/materials/lobby
      py -3 -m Scripts move-asset <옛1> <새1> <옛2> <새2> …   # 여러 쌍을 차례로. 명령줄에 안 들어가면 --table <표 파일>

    모든 쌍을 가상 배치에 먼저 옮겨 보고(하나라도 안 되면 아무것도 옮기지 않는다), 파일을 한 번에 옮긴 뒤 추적 파일을 한 번만 돌며 고친다.

    경로는 에셋 id(저장소 경로 `Content/<도메인>/<종류 폴더>/…` 로 적어도 된다. 개발 전용은 `dev/<도메인>/…`)다. 임포트 원본은 원본 도메인 id(`raw/<경로>`)로 옮기고,
    콘텐츠 쪽 폴더를 옮기면 같은 상대 경로의 원본(`raw/<옛>`)도 `raw/<새>` 로, 원본 폴더를 옮기면 같은 상대 경로의 콘텐츠 폴더(산출물)도 따라 옮긴다. 하는 일:
      1. 파일 옮기기(색인에 함께 올린다. 새 자리가 `.gitattributes` 의 LFS 패턴을 벗어나면 옮기기 전에 멈춘다): 원본 곁의 정체성 서술(`<파일>.meta`)도 함께 옮기고 그 안의 원본 이름을 새 이름으로 쓴다(GUID 는 그대로다. 옮겨도 정체성은 같다).
         모델 원본이면 그 모델이 꺼낸 이미지 원본(`raw/<x>/textures/<모델>/`)과 그 산출물도 따라 옮긴다. 꺼낸 이미지의 GUID 만 새 경로에서 다시 짓고(그 GUID 가 꺼낸 이미지의 표지다) 산출물 표는 그대로라 DDS 의 GUID 가 이어진다.
         원본 파일이면 그 산출물 표의 산출물도 새 원본 자리로 옮긴다(표의 이름은 원본 기준이라 GUID 가 그대로다. 원본 줄기를 딴 이름 `/<줄기>.prefab.xml` 은 새 줄기로 바꾼다. 언리얼이 `.uasset` 을 옮기듯 다시 임포트하지 않는다).
      2. 참조 파일(Content 의 글 에셋 · 테스트 CMake)에서 경로 글(GUID 참조는 옮겨도 그대로다)을 담은 칸(`Config/Dev/AssetReferenceFields.json` — 커밋 전 검사 · `App --check-asset-refs` ·
         에디터 이름 바꾸기와 같은 목록)의 값만 새 경로로. 폴더면 그 아래 경로 전부, 원본(파일 · 원본 폴더)이면 그 임포트 산출물 경로(`<…>/models/x…`)도.
         코드(`Source` · `Test` · `Scripts` 의 C++ · 파이썬)는 문자열 리터럴 전체가 옮기는 경로(또는 그 폴더 아래)인 것만 바꾼다(`REWRITE_ONLY_CODE_FOLDERS`).
         칸 밖의 글(주석 · 문서 · 출처 표)은 고치지 않는다 — 끝에 남은 옛 경로를 찍는다.
      3. 시나리오 파일 하나를 옮기면(`….scenario.xml` → `….scenario.xml`) 이름이 파일을 따라간다: `<Scenario name>` 의 끝 마디는 새 파일 이름, 팩 마디(`game.<팩>.`)는 새 묶음 폴더
         (`dev/<도메인>/automation/<팩>/`)이고, 그 시나리오의 골든(`Test/Integration/Scenario/Fixtures/golden/<폴더>/<이름>.<골든>.<백엔드>…`)과 글 속 그 이름도 함께 바꾼다(골든은 이름만 — 그림은 다시 찍지 않는다).
         그 시나리오의 골든은 메타(`.golden.json`)의 `scenario` 칸으로 고른다. 메타가 없으면 아무것도 옮기지 않고 멈춘다.
         콘텐츠 폴더를 옮기면 그 폴더를 비춘 골든 폴더(`…/Fixtures/golden/<옛 id>`)도 `…/golden/<새 id>` 로 따라간다.
         어느 옮기기든 골든 메타의 `scenario` 칸이 옮긴 경로를 가리키면 새 경로로 고친다.
      4. glTF 원본(`.gltf` · `.glb` · `.vrm`) 안의 곁 파일 상대 `uri` 를 옮긴 자리로 고친다(원본의 바이트가 바뀌므로 다음 임포트가 그 모델을 다시 임포트한다).
      5. 작업 트리 전체를 검사해 끊어진 참조가 남았으면 알린다(실패 코드).
    `--resume` 은 파일 옮기기와 4 를 건너뛰고 나머지만 다시 돈다 — 규칙을 넓힌 뒤 이미 옮긴 자리에 적용한다(바꾸기는 모두 정확한 접두라 두 번 돌아도 같다).
    산출물 곁 `import.stamp` 는 옛 원본 id 를 적고 있어 다음 임포트가 옮긴 원본을 다시 임포트한다.
    """

    name = "move-asset"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("id", nargs="*", help="옛 에셋 id(파일 또는 폴더)와 새 에셋 id — 여러 쌍이면 차례로 옮긴다")
        parser.add_argument("--table", type=Path, help="`<옛 id> <새 id>` 줄의 표 파일(명령줄 길이 한도를 넘는 옮기기)")
        parser.add_argument("--dry-run", action="store_true", help="고칠 파일과 칸 밖에 남는 옛 경로만 찍는다")
        parser.add_argument("--resume", action="store_true", help="파일은 이미 옮겼다 — 이름 · 참조 · 옛 경로 표 고치기만 다시 돈다(도구 규칙을 넓힌 뒤 같은 옮기기에 적용)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        try:
            list_argument = args.id + (_read_pair_table(args.table) if args.table else [])
            if not list_argument or len(list_argument) % 2 != 0:
                raise ValueError("옛 id 와 새 id 는 짝이다")
            list_pair = [(to_asset_id(old_argument), to_asset_id(new_argument)) for old_argument, new_argument in zip(list_argument[0::2], list_argument[1::2])]
        except ValueError as error:
            self.parser.error(str(error))   # 한 쌍이라도 틀리면 아무것도 옮기기 전에 멈춘다

        try:
            config, plan = plan_asset_moves(context.root, list_pair, args.resume)
        except ValueError as problem:
            output.problem(Problem(f"{problem} — 아무것도 옮기지 않았습니다"))
            return ExitCode.USAGE_ERROR
        return ExitCode.FAILURE if apply_asset_moves(context.root, config, plan, args.dry_run) else ExitCode.PASSED
