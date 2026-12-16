"""
에셋 파일 · 폴더를 옮기고(이름 바꾸기 포함) 그것을 가리키는 참조를 한 번에 고친다 — 언리얼 Fix Up Redirectors 를 옮기면서 바로 하는 것과 같다.

  py -3 -m Scripts move-asset common/prefabs/props/bow.prefab.xml common/prefabs/weapons/bow.prefab.xml [--dry-run]
  py -3 -m Scripts move-asset game/hub/materials game/hub/surfaces
  py -3 -m Scripts move-asset <옛1> <새1> <옛2> <새2> …   # 여러 쌍을 차례로 — 끊어진 참조 검사(4)는 끝에 한 번

경로는 에셋 id(`Content/` 뒤 — 앞에 `Content/` 를 붙여도 된다)다. 임포트 원본은 원본 도메인 id(`raw/<경로>` = `Content_Raw/<경로>`)로 옮기고,
콘텐츠 쪽 폴더를 옮기면 같은 상대 경로의 원본(`raw/<옛>`)도 `raw/<새>` 로, 원본 폴더를 옮기면 같은 상대 경로의 콘텐츠 폴더(산출물)도 따라 옮긴다. 하는 일:
  1. `git mv`: 원본 곁의 정체성 서술(`<파일>.meta`)도 함께 옮기고 그 안의 원본 이름을 새 이름으로 쓴다(GUID 는 그대로다. 옮겨도 정체성은 같다).
     원본 파일이면 그 산출물 표의 산출물도 새 원본 자리로 옮긴다(표의 이름은 원본 기준이라 GUID 가 그대로다. 언리얼이 `.uasset` 을 옮기듯 다시 임포트하지 않는다).
  2. 참조 파일(Content 의 글 에셋 · 테스트 CMake)에서 경로 글(GUID 참조는 옮겨도 그대로다)을 담은 칸(`Config/Dev/AssetReferenceFields.json` — 커밋 전 검사 · `App --check-asset-refs` ·
     에디터 이름 바꾸기와 같은 목록)의 값만 새 경로로. 폴더면 그 아래 경로 전부, 원본(파일 · 원본 폴더)이면 그 임포트 산출물 경로(`<…>/models/x…`)도.
     코드(`Source` · `Test` · `Scripts` 의 C++ · 파이썬)는 문자열 리터럴 전체가 옮기는 경로(또는 그 폴더 아래)인 것만 바꾼다(`REWRITE_ONLY_CODE_FOLDERS`).
     칸 밖의 글(주석 · 문서 · 출처 표)은 고치지 않는다 — 끝에 남은 옛 경로를 찍는다.
  3. 팩 이름 바꾸기(`game/<옛>` → `game/<새>`)면 팩 이름이 든 이름도 함께: 골든 파일(`<Scenario name>.<이름>.<백엔드>…` — `AutomationGoldenUtil::makeGoldenID`)의
     `game.<옛>.` 접두, 글 파일(C++ · 파이썬 · CMake · JSON · XML) 속 시나리오 이름 `game.<옛>.`, 콘텐츠 경로 문자열 `game/<옛>/`, CTest 체인 이름
     `Scenario.<옛>`(`Test/Integration/Scenario/CMakeLists.txt` 가 팩 이름으로 짓는다 — 격리 표 · 로그 이름), 따옴표로 끝나는 도메인 `"game/<옛>"`(게임 프리셋 `_packRoot`), 팩 줄기 `game_<옛>`,
     씬 청크 이름 `scene_<옛>_`, 대소문자 · 구분자가 다른 경로 `Game/<Old>/` · `Game\\<Old>/`(옛 이름의 대소문자 꼴을 새 이름에 옮긴다).
     정확한 접두만 바꾼다(앞 글자가 낱말 글자면 다른 낱말이다) — 일반 낱말 `Empty` 는 건드리지 않는다. 리다이렉트 표는 옛 id 를 적으려고 있어 건너뛴다.
     팩 흡수(`game/<옛>` → `game/<새>/<하위>` — 폐기할 게임을 허브 팩의 미니게임 폴더로)면 콘텐츠 경로 `game/<옛>/` 와 도메인 `"game/<옛>"` 만 새 자리로 바꾸고,
     시나리오 이름 `game.<옛>.` · 체인 `Scenario.<옛>` 은 새 자리를 시나리오마다 고르므로 남은 목록에 찍는다.
     시나리오 파일 하나를 옮기면(`….scenario.xml` → `….scenario.xml`) 이름이 파일을 따라간다: `<Scenario name>` 의 끝 마디는 새 파일 이름, 팩 마디는 새 팩이고
     그 시나리오의 골든(`Test/Integration/Scenario/Fixtures/golden/<폴더>/<이름>.<골든>.<백엔드>…`)과 글 속 그 이름도 함께 바꾼다(골든은 이름만 — 그림은 다시 찍지 않는다).
     그 시나리오의 골든은 메타(`.golden.json`)의 `scenario` 칸으로 고른다. 메타가 없으면 아무것도 옮기지 않고 멈춘다.
     콘텐츠 폴더를 옮기면 그 폴더를 비춘 골든 폴더(`…/Fixtures/golden/<옛 id>`)도 `…/golden/<새 id>` 로 따라간다.
     어느 옮기기든 골든 메타의 `scenario` 칸이 옮긴 경로를 가리키면 새 경로로 고친다.
  4. 작업 트리 전체를 검사해 끊어진 참조가 남았으면 알린다(실패 코드).
`--resume` 은 파일 옮기기를 건너뛰고 2–5 만 다시 돈다 — 규칙을 넓힌 뒤 이미 옮긴 자리에 적용한다(바꾸기는 모두 정확한 접두라 두 번 돌아도 같다).
산출물 곁 `import.stamp` 는 옛 원본 id 를 적고 있어 다음 임포트가 옮긴 원본을 다시 임포트한다.
"""

from __future__ import annotations

import argparse
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from common.script_command import Command, ScriptContext
from common.cpp_text import CPP_TOKEN
from common.exit_code import ExitCode
from common.git import list_tracked_files, move_tracked_file, run_git
from common.golden_names import (GOLDEN_ROOT, IMAGE_SUFFIX, META_SCENARIO_KEY, META_SUFFIX, SCENARIO_SUFFIX, is_golden_path, make_golden_folder, read_golden_scenario_id,
                                 read_scenario_name_text)
from assets.asset_guid import (IMPORT_SOURCE_DOMAIN, META_EXTENSION, find_asset_id, find_import_source_content_id, make_import_source_id, make_meta_text, make_output_id,
                               make_source_disk_path, parse_meta)
from assets.asset_reference_scan import (FieldConfig, find_working_tree_reference_problems, extract_references, is_referrer, CONTENT_FOLDER, REDIRECT_FILE_NAME, load_config,
                                         make_redirect_table_id, rewrite_config_patterns)

NAME_CHARACTERS = set("abcdefghijklmnopqrstuvwxyz0123456789_.-/")
# 옮긴 뒤 옛 경로가 칸 밖에 남았는지 훑는 글 파일 — 경로 칸의 글 에셋 · 문서 · 출처 표 · 테스트 CMake.
LEFTOVER_SUFFIX = (".xml", ".json", ".material", ".md", ".txt", ".cpp", ".h", ".py", ".cmake", ".js")
# 팩 이름 바꾸기에서 팩 이름 문자열(시나리오 이름 · 콘텐츠 경로)을 고치는 글 파일 — 문서(.md)는 사람이 읽고 고친다(남은 목록에 찍힌다).
# 번역 팩(.po 의 `#:` 출처 줄) · 셰이더 · 머티리얼 · 셸 스크립트 · .gitignore 예외 줄도 팩 경로를 적는다.
# `Tools/` 의 우리 확장(launch-args · comment-fold)은 자바스크립트다.
PACK_STRING_SUFFIX = (".cpp", ".h", ".hpp", ".inl", ".py", ".cmake", ".json", ".xml", ".po", ".hlsl", ".hlsli", ".material", ".sh", ".js")
PACK_STRING_FILE_NAME = ("CMakeLists.txt", ".gitignore")
# 옮기기가 문자열 리터럴을 고치는 코드 폴더. 고치기 전용이라 없는 참조 검사(lint assets · ToolCheckAssetRefs)는 이 목록을 보지 않는다(테스트의 가짜 경로가 걸린다).
# 공유 규칙 파일(AssetReferenceFields.json)에 두지 않는다: C++ 짝(에디터 옮기기)은 소스를 고치지 않아 이 칸을 읽을 일이 없는데, 설정 읽기가 엄격해 칸을 더하면 C++ 형식에도 칸이 생긴다.
REWRITE_ONLY_CODE_FOLDERS = ("Source/", "Test/", "Scripts/")
CPP_SUFFIX = (".cpp", ".h", ".hpp", ".inl")
# C++ 은 `cpp_text.CPP_TOKEN` 으로 리터럴을 고른다. 파이썬 삼중 따옴표(독스트링)는 설명 글이라 고치지 않는다.
# 골든 메타의 시나리오 칸 줄(C++ `AutomationGoldenUtil::makeMetaText` 가 한 줄에 쓴다)
META_SCENARIO_LINE = re.compile(r'(?P<head>"' + META_SCENARIO_KEY + r'"\s*:\s*")(?P<id>[^"]*)(?P<tail>")')
PYTHON_LITERAL = re.compile(r"#[^\n]*|\"\"\"[\s\S]*?\"\"\"|'''[\s\S]*?'''|(?P<quote>[\"'])(?P<body>(?:(?!(?P=quote))[^\\\n]|\\.)*)(?P=quote)")


@dataclass(frozen=True)
class PackRename:
    """팩 이름 바꾸기(`game/<옛>` → `game/<새>`)의 이름 접두들."""
    old_pack: str
    new_pack: str

    @property
    def old_scenario_prefix(self) -> str:
        return f"game.{self.old_pack}."

    @property
    def new_scenario_prefix(self) -> str:
        return f"game.{self.new_pack}."


@dataclass
class PackStringCount:
    scenario_name: int = 0   # `<Scenario name="game.<옛>.…">`
    other_name: int = 0      # 그 밖의 `game.<옛>.` (시나리오 목록 · 체인 · 주석)
    path: int = 0            # `game/<옛>/`
    chain: int = 0           # CTest 체인 이름 `Scenario.<옛>`(뒤에 `.<하위>` 가 붙어도)
    domain: int = 0          # 따옴표 속 도메인 `"game/<옛>"` · 팩 줄기 `game_<옛>`


def get_pack_rename(old_id: str, new_id: str) -> PackRename | None:
    """두 id 가 모두 팩 뿌리(`game/<팩>`)면 팩 이름 바꾸기다."""
    old_parts, new_parts = old_id.split("/"), new_id.split("/")
    if len(old_parts) == 2 and len(new_parts) == 2 and old_parts[0] == new_parts[0] == "game":
        return PackRename(old_parts[1], new_parts[1])
    return None


@dataclass(frozen=True)
class PackAbsorb:
    """팩 흡수(`game/<옛>` → `game/<새>/<하위>`)의 옛 팩 이름과 새 자리."""
    old_pack: str
    new_id: str


def get_pack_absorb(old_id: str, new_id: str) -> PackAbsorb | None:
    """옛 id 가 팩 뿌리이고 새 id 가 다른 팩 아래 폴더면 팩 흡수다."""
    old_parts, new_parts = old_id.split("/"), new_id.split("/")
    if len(old_parts) == 2 and len(new_parts) > 2 and old_parts[0] == new_parts[0] == "game" and old_parts[1] != new_parts[1]:
        return PackAbsorb(old_parts[1], new_id)
    return None


def rewrite_absorbed_strings(text: str, absorb: PackAbsorb) -> tuple[str, int]:
    """글 속 `game/<옛>/…` 경로와 따옴표로 끝나는 도메인 `"game/<옛>"` 를 새 자리로. 앞 글자가 낱말 글자(`mygame/<옛>/`)거나 더 긴 이름이면 두지 않는다."""
    pattern = re.compile(r"(?<![A-Za-z0-9_.])game/" + re.escape(absorb.old_pack) + r"(?=[/\"'`])")
    return pattern.subn(absorb.new_id, text)


@dataclass(frozen=True)
class ScenarioRename:
    """시나리오 파일 하나를 옮길 때 바뀌는 시나리오 이름과 골든 폴더."""
    old_name: str
    new_name: str
    old_golden_folder: str
    new_golden_folder: str
    old_id: str   # 옮기기 전 시나리오 에셋 id — 골든 메타의 `scenario` 칸이 이것인 골든이 이 시나리오의 것이다


def get_scenario_rename(old_id: str, new_id: str, text: str) -> ScenarioRename | None:
    """두 id 가 모두 시나리오 파일이고 이름의 끝 마디가 파일 이름이면 새 이름을 짓는다. 팩 마디(`game.<팩>.`)는 새 팩을 따르고 그 밖의 앞 마디(`editor.` · `engine.`)는 그대로다."""
    if not old_id.endswith(SCENARIO_SUFFIX) or not new_id.endswith(SCENARIO_SUFFIX):
        return None
    old_name = read_scenario_name_text(text)
    old_folder, _, old_file = old_id.rpartition("/")
    new_folder, _, new_file = new_id.rpartition("/")
    old_stem, new_stem = old_file[:-len(SCENARIO_SUFFIX)], new_file[:-len(SCENARIO_SUFFIX)]
    if old_name is None or not old_name.endswith("." + old_stem):
        return None
    list_part = old_name[:-len(old_stem) - 1].split(".")
    new_parts = new_id.split("/")
    if len(list_part) > 1 and list_part[0] == new_parts[0] == "game":
        list_part[1] = new_parts[1]
    new_name = ".".join([*list_part, new_stem])
    return ScenarioRename(old_name, new_name, make_golden_folder(f"{CONTENT_FOLDER}/{old_id}"), make_golden_folder(f"{CONTENT_FOLDER}/{new_id}"), old_id)


def list_golden_folder_moves(list_index: list[str], old_id: str, new_id: str) -> list[tuple[str, str]]:
    """콘텐츠 폴더를 옮길 때 그 폴더를 비춘 골든 폴더(`GOLDEN_ROOT/<id>`) 아래 파일마다 (옛 경로, 새 경로) — 골든은 Content 밖이라 폴더 옮기기에 들지 않는다."""
    old_folder, new_folder = f"{GOLDEN_ROOT}/{old_id}/", f"{GOLDEN_ROOT}/{new_id}/"
    return [(path, new_folder + path[len(old_folder):]) for path in list_index if path.startswith(old_folder)]


def list_scenario_golden_renames(list_index: list[str], rename: ScenarioRename, read_scenario_id: Callable[[str], str]) -> list[tuple[str, str]]:
    """
    그 시나리오의 골든 파일(그림 · 기록 메타)마다 (옛 경로, 새 경로). 골든의 시나리오는 메타의 `scenario` 칸(@p read_scenario_id — 골든 경로 → 시나리오 에셋 id,
    `golden_names.read_golden_scenario_id`)이 정한다. 메타가 없으면 GoldenMetaError, 그 골든의 이름이 시나리오 이름으로 시작하지 않으면 ValueError(엔진이 지은 이름이 아니다).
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
        rewritten = rewrite_path(match.group("id"), list_rule)
        if rewritten is None:
            return match.group(0)
        count += 1
        return match.group("head") + rewritten + match.group("tail")

    return META_SCENARIO_LINE.sub(replace, text), count


def rewrite_scenario_name(text: str, rename: ScenarioRename) -> tuple[str, int]:
    """글 속 시나리오 이름(골든 id 접두 포함)을 새 이름으로. 더 긴 이름(`game.x.mountain`)은 두지 않는다."""
    pattern = re.compile(r"(?<![A-Za-z0-9_.])" + re.escape(rename.old_name) + r"(?![A-Za-z0-9_])")
    return pattern.subn(rename.new_name, text)


def list_leftover_patterns(old_id: str, absorb: PackAbsorb | None) -> list[str]:
    """옮긴 뒤 칸 밖에 남았는지 훑을 옛 글(소문자) — 흡수면 바꾸지 않은 시나리오 이름 · 체인 이름도."""
    list_pattern = [old_id.lower()]
    if absorb is not None:
        list_pattern += [f"game.{absorb.old_pack}.", f"scenario.{absorb.old_pack}"]
    return list_pattern


def is_domain_root(asset_id: str, list_pack_domain: tuple[str, ...]) -> bool:
    """도메인 뿌리(`game/<팩>` · `dlc/<묶음>` · `common` …) — 그 아래 표 하나를 런타임 검색 순서가 읽는다."""
    return make_redirect_table_id(asset_id, list_pack_domain) == f"{asset_id}/{REDIRECT_FILE_NAME}"


def rewrite_pack_strings(text: str, rename: PackRename) -> tuple[str, PackStringCount]:
    """글 속 `game.<옛>.` 시나리오 이름과 `game/<옛>/` 경로 접두를 새 팩 이름으로. 앞 글자가 낱말 글자(`mygame/empty/`)면 다른 낱말이라 두지 않는다."""
    count = PackStringCount()
    old_name, new_name = rename.old_scenario_prefix, rename.new_scenario_prefix
    scenario_pattern = re.compile(r"(<Scenario\b[^>]*?\bname\s*=\s*[\"'])" + re.escape(old_name))
    count.scenario_name = len(scenario_pattern.findall(text))
    name_pattern = re.compile(r"(?<![A-Za-z0-9_.])" + re.escape(old_name))
    text, name_total = name_pattern.subn(new_name, text)
    count.other_name = name_total - count.scenario_name
    path_pattern = re.compile(r"(?<![A-Za-z0-9_.])" + re.escape(f"game/{rename.old_pack}/"))
    text, count.path = path_pattern.subn(f"game/{rename.new_pack}/", text)
    chain_pattern = re.compile(r"(?<![A-Za-z0-9_.])Scenario\." + re.escape(rename.old_pack) + r"(?![A-Za-z0-9_])")
    text, count.chain = chain_pattern.subn(f"Scenario.{rename.new_pack}", text)
    domain_pattern = re.compile(r"(?<![A-Za-z0-9_.])game/" + re.escape(rename.old_pack) + r"(?=[\"'`])")   # `"game/<옛>"` · `".../Content/game/<옛>"`
    text, domain_count = domain_pattern.subn(f"game/{rename.new_pack}", text)
    stem_pattern = re.compile(r"(?<![A-Za-z0-9_])game_" + re.escape(rename.old_pack) + r"(?![A-Za-z0-9_])")
    text, stem_count = stem_pattern.subn(f"game_{rename.new_pack}", text)
    chunk_pattern = re.compile(r"(?<![A-Za-z0-9_])scene_" + re.escape(rename.old_pack) + "_")   # 씬 청크 이름 `scene_<팩>_<씬>`(`PackSceneChunkPlan::makeSceneChunkName`)
    text, chunk_count = chunk_pattern.subn(f"scene_{rename.new_pack}_", text)
    count.domain = domain_count + stem_count + chunk_count
    # 대소문자 · 구분자가 다른 경로(`Game/Old/Maps` · `Game\\Old/` — 경로를 맞춤 꼴로 접는 테스트 자료)는 옛 이름의 대소문자 꼴을 새 이름에 옮긴다.
    folded_pattern = re.compile(r"(?<![A-Za-z0-9_.])((?i:game)[/\\]+)(" + "".join(f"[{c.lower()}{c.upper()}]" if c.isalpha() else re.escape(c) for c in rename.old_pack)
                                + r")(?=[/\\\"'`])")
    text, folded_count = folded_pattern.subn(lambda match: match.group(1) + match_case(match.group(2), rename.new_pack), text)
    count.path += folded_count
    return text, count


def match_case(sample: str, name: str) -> str:
    """@p name 을 @p sample 의 대소문자 꼴(모두 소문자 · 모두 대문자 · 첫 글자만 대문자)로."""
    if sample.isupper():
        return name.upper()
    if sample[:1].isupper():
        return name[:1].upper() + name[1:]
    return name


def is_pack_string_file(relative_path: str) -> bool:
    name = relative_path.rsplit("/", 1)[-1]
    return (relative_path.lower().endswith(PACK_STRING_SUFFIX) or name in PACK_STRING_FILE_NAME) and name != REDIRECT_FILE_NAME   # 표는 옛 id 를 적는 글이다


def list_golden_renames(list_index: list[str], rename: PackRename) -> list[tuple[str, str]]:
    """골든 폴더의 `game.<옛>.…` 파일(그림 · 기록 메타)마다 (옛 경로, 새 경로) — 팩 폴더 밖 골든도 이름에 팩이 들면 함께."""
    list_rename = []
    for path in list_index:
        folder, _, name = path.rpartition("/")
        if is_golden_path(path) and name.startswith(rename.old_scenario_prefix):
            list_rename.append((path, f"{folder}/{rename.new_scenario_prefix}{name[len(rename.old_scenario_prefix):]}"))
    return list_rename


def to_asset_id(argument: str) -> str:
    """인자를 에셋 id 로 바꾼다(`Content/` · `Content_Raw/` 를 붙여도 된다 — 뒤쪽은 원본 도메인 `raw/…`). 빈 마디 · `.` · `..` · 드라이브(`:`)가 있으면 두 뿌리 밖을 옮길 수 있으므로 ValueError."""
    normalized = argument.replace("\\", "/").strip("/")
    normalized = find_asset_id(normalized) or normalized
    if ":" in normalized or any(part in ("", ".", "..") for part in normalized.split("/")) or normalized.lower() == IMPORT_SOURCE_DOMAIN:
        raise ValueError(f"'{argument}' 는 Content/ · Content_Raw/ 아래 에셋 id 가 아닙니다(빈 마디 · '.' · '..' · 드라이브)")
    return normalized


def list_companion_pairs(root: Path, list_pair: list[tuple[str, str]], resume: bool) -> list[tuple[str, str]]:
    """콘텐츠 쪽을 옮기는 쌍마다 같은 상대 경로의 원본(`raw/<옛>` → `raw/<새>`)을, 원본 폴더를 옮기는 쌍마다 같은 상대 경로의 콘텐츠 폴더를 바로 뒤에 붙인다.
    원본과 산출물 자리가 함께 간다. 원본 파일의 산출물은 `move_outputs` 가 산출물 표로 옮긴다(산출물 이름이 원본 이름과 다를 수 있다)."""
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


def make_rules(old_id: str, new_id: str, is_folder: bool, config: FieldConfig) -> list[tuple[str, str, bool]]:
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
        rule = (old_body, new_body, True)   # 산출물은 `<이름>.mesh` · `<이름>/…` — 접두로 바꾼다
        if rule not in list_rule:
            list_rule.append(rule)
    return list_rule


def rewrite_path(path: str, list_rule: list[tuple[str, str, bool]]) -> str | None:
    for old_prefix, new_prefix, is_prefix in list_rule:
        if path == old_prefix:
            return new_prefix
        if is_prefix and (path.startswith(old_prefix + "/") or path.startswith(old_prefix + ".")):
            return new_prefix + path[len(old_prefix):]
    return None


def rewrite_references(relative_path: str, text: str, list_rule: list[tuple[str, str, bool]], config: FieldConfig) -> tuple[str, int]:
    """참조 칸의 값 가운데 규칙에 맞는 낱말만 바꿉니다. 뒤에서부터 바꿔 앞 자리가 밀리지 않게 한다."""
    list_edit = []
    for reference in extract_references(relative_path, text, config):
        if (rewritten := rewrite_path(reference.path, list_rule)) is not None:
            list_edit.append((reference.start, reference.end, rewritten))
    for start, end, rewritten in sorted(list_edit, reverse=True):
        text = text[:start] + rewritten + text[end:]
    return text, len(list_edit)


def is_rewrite_only_code_file(relative_path: str) -> bool:
    return relative_path.startswith(REWRITE_ONLY_CODE_FOLDERS) and relative_path.endswith((*CPP_SUFFIX, ".py"))


def rewrite_code_literals(relative_path: str, text: str, list_rule: list[tuple[str, str, bool]]) -> tuple[str, int]:
    """C++ · 파이썬 문자열 리터럴 가운데 글 전체가 규칙에 맞는 경로(앞에 `Content/` 가 붙어도)인 것만 바꿉니다. 주석 · 독스트링 · 다른 경로는 그대로다."""
    pattern = CPP_TOKEN if relative_path.endswith(CPP_SUFFIX) else PYTHON_LITERAL
    count = 0

    def replace(match: re.Match[str]) -> str:
        nonlocal count
        body = match.group("body")
        if body is None:
            return match.group(0)
        asset_id = find_asset_id(body)   # `Content/…` · `Content_Raw/…` 는 디스크 경로 꼴로 되돌려 쓴다
        rewritten = rewrite_path(body if asset_id is None else asset_id, list_rule)
        if rewritten is None:
            return match.group(0)
        count += 1
        start, end = match.start("body") - match.start(), match.end("body") - match.start()
        return match.group(0)[:start] + (rewritten if asset_id is None else make_source_disk_path(rewritten)) + match.group(0)[end:]

    return pattern.sub(replace, text), count


def git_move(root: Path, old_path: str, new_path: str) -> None:
    move_tracked_file(root, old_path, new_path)
    folder = (root / old_path).parent
    content = root / old_path.split("/", 1)[0]   # 뿌리(Content · Content_Raw)는 남긴다
    while folder != content and folder.is_dir() and not any(folder.iterdir()):   # 비워진 옛 폴더를 남기지 않는다
        folder.rmdir()
        folder = folder.parent


def move_sidecar(root: Path, old_path: str, new_path: str) -> None:
    """원본 곁의 `.meta` 를 원본과 함께 옮기고 원본 이름 칸을 새 이름으로 쓴다(GUID · 내용 주소 · 임포트 예외 · 산출물 표는 그대로 — 표의 이름은 원본 기준이다)."""
    old_meta, new_meta = old_path + META_EXTENSION, new_path + META_EXTENSION
    if not (root / old_meta).is_file():
        return
    meta = parse_meta((root / old_meta).read_text(encoding="utf-8"))
    if meta is None:
        raise RuntimeError(f"{old_meta} 를 읽지 못했다 — 손으로 고친 뒤 다시 옮긴다")
    git_move(root, old_meta, new_meta)
    (root / new_meta).write_bytes(make_meta_text(new_path, meta[0], meta[2], meta[1], meta[3], meta[4]).encode("utf-8"))
    result = run_git(["add", new_meta], cwd=root)
    if not result.succeeded:
        raise RuntimeError(f"git add {new_meta} 실패: {result.stderr.strip()}")


def move_outputs(root: Path, old_id: str, new_id: str, config: FieldConfig) -> None:
    """옮긴 원본 파일(@p new_id, .meta 는 이미 옮겼다)의 산출물 표 줄마다 옛 원본 자리의 산출물을 새 원본 자리로 옮긴다. 디스크에 없는 줄은 건너뛴다."""
    new_meta = root / make_source_disk_path(new_id + META_EXTENSION)
    meta = parse_meta(new_meta.read_text(encoding="utf-8")) if new_meta.is_file() else None
    for name, _ in meta[3] if meta else ():
        old_output, new_output = make_output_id(old_id, name, config.list_imported), make_output_id(new_id, name, config.list_imported)
        if old_output and new_output and (root / make_source_disk_path(old_output)).is_file():
            git_move(root, make_source_disk_path(old_output), make_source_disk_path(new_output))


def report_leftovers(root: Path, list_pattern: list[str]) -> None:
    """칸 밖에 옛 경로 · 이름(@p list_pattern, 소문자)이 남은 추적 글 파일(주석 · 출처 표 · 문서)을 알립니다. 고치지 않는다 — 경로인지 사람이 읽고 정한다."""
    list_leftover = []
    for relative_path in list_tracked_files(root):
        if not relative_path.lower().endswith(LEFTOVER_SUFFIX) or relative_path.endswith("/" + REDIRECT_FILE_NAME) or not (root / relative_path).is_file():
            continue   # 리다이렉트 표는 옛 id 를 적으려고 있다
        lowered_text = (root / relative_path).read_bytes().decode("utf-8", "replace").lower()
        if any(pattern_text in lowered_text for pattern_text in list_pattern):
            list_leftover.append(relative_path)
    for relative_path in list_leftover:
        print(f"  [남은 옛 경로 — 칸 밖] {relative_path}")


class MoveAssetCommand(Command):
    name = "move-asset"
    help = "에셋 파일 · 폴더를 옮기고 경로 칸(Config/Dev/AssetReferenceFields.json)의 참조를 고친다(에셋 id old new)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("id", nargs="+", help="옛 에셋 id(파일 또는 폴더)와 새 에셋 id — 여러 쌍이면 차례로 옮긴다")
        parser.add_argument("--dry-run", action="store_true", help="고칠 파일만 찍는다")
        parser.add_argument("--resume", action="store_true", help="파일은 이미 옮겼다 — 이름 · 참조 · 옛 경로 표 고치기만 다시 돈다(도구 규칙을 넓힌 뒤 같은 옮기기에 적용)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if len(args.id) % 2 != 0:
            self.parser.error("옛 id 와 새 id 는 짝이다")

        try:
            list_pair = [(to_asset_id(old_argument), to_asset_id(new_argument)) for old_argument, new_argument in zip(args.id[0::2], args.id[1::2])]
        except ValueError as error:
            self.parser.error(str(error))   # 한 쌍이라도 틀리면 아무것도 옮기기 전에 멈춘다

        root = context.root
        list_pair = list_companion_pairs(root, list_pair, args.resume)
        config = load_config(root)
        problem = find_pairs_problem(root, config, list_pair, args.resume)
        if problem is not None:
            print(f"[move-asset] {problem} — 아무것도 옮기지 않았습니다")
            return ExitCode.USAGE_ERROR
        for old_id, new_id in list_pair:
            exit_code = move_one(root, config, old_id, new_id, args.dry_run, args.resume)
            if exit_code != ExitCode.PASSED:
                return exit_code
        if args.dry_run:
            return ExitCode.PASSED

        list_problem = find_working_tree_reference_problems(root)
        for problem in list_problem:
            print(f"  - {problem}")
        if list_problem:
            print(f"[move-asset] 끊어진 참조 {len(list_problem)}건이 남았습니다 — 목록에 없는 칸이면 그 칸을 AssetRef<T> · DataPath 로 선언한다(Config/Dev/AssetReferenceFields.generated.json)")
            return ExitCode.FAILURE
        return ExitCode.PASSED


def read_scenario_rename(root: Path, old_id: str, new_id: str, moved_path: str, is_folder: bool) -> ScenarioRename | None:
    """두 id 가 시나리오 파일일 때만 그 글을 읽어 이름 바꿈을 짓는다(다른 에셋 — 큰 그림 · 소리 — 은 읽지 않는다)."""
    if is_folder or not old_id.endswith(SCENARIO_SUFFIX) or not new_id.endswith(SCENARIO_SUFFIX):
        return None
    return get_scenario_rename(old_id, new_id, (root / moved_path).read_bytes().decode("utf-8", "surrogateescape"))


def find_move_problem(root: Path, config: FieldConfig, old_id: str, new_id: str, resume: bool) -> str | None:
    """한 쌍을 옮길 수 없는 까닭(옮길 수 있으면 None). 디스크를 읽기만 한다 — 여러 쌍이면 부르는 쪽이 하나라도 옮기기 전에 모든 쌍에 부른다."""
    old_path, new_path = make_source_disk_path(old_id), make_source_disk_path(new_id)
    if not set(new_id) <= NAME_CHARACTERS:
        return f"'{new_id}' 는 에셋 이름 규칙(소문자 · 숫자 · '_' · '-' · '.' · '/')에 맞지 않습니다"
    moved_path = new_path if resume else old_path   # 다시 돌기면 옮긴 자리가 있고 옛 자리가 없어야 한다
    if not (root / moved_path).exists() or (resume and (root / old_path).exists()):
        return f"'{moved_path}' 가 없습니다" + (f"(또는 옛 자리 '{old_path}' 가 아직 있습니다)" if resume else "")
    if not resume and ((root / new_path).exists() or (root / (new_path + META_EXTENSION)).exists()):
        return f"'{new_path}'(또는 그 .meta)가 이미 있습니다"
    is_folder = (root / moved_path).is_dir()
    # 옛 도메인 뿌리를 통째로 옮기면 옛 도메인 폴더가 사라진다 — 그 표의 줄(정체성 대체)은 새 도메인 표에 있어야 읽힌다.
    is_root_move = is_folder and is_domain_root(old_id, config.list_pack_domain)
    if is_root_move and not is_domain_root(new_id, config.list_pack_domain) and (root / moved_path / REDIRECT_FILE_NAME).is_file():
        return f"'{moved_path}/{REDIRECT_FILE_NAME}' 는 옮긴 뒤 아무 검색 순서도 읽지 않는다 — 그 줄을 {make_redirect_table_id(new_id, config.list_pack_domain)} 에 먼저 합친 뒤 지우고 다시 옮긴다"
    scenario = read_scenario_rename(root, old_id, new_id, moved_path, is_folder)
    if scenario is not None:
        try:   # 시나리오의 골든은 옮기기 전에 고른다 — 메타가 시나리오를 선언하지 않았으면 옮기지 않는다
            list_scenario_golden_renames(list_tracked_files(root, scenario.old_golden_folder), scenario, lambda golden: read_golden_scenario_id(root, golden))
        except ValueError as problem:   # GoldenMetaError 포함
            return str(problem)
    return None


def find_pairs_problem(root: Path, config: FieldConfig, list_pair: list[tuple[str, str]], resume: bool) -> str | None:
    """여러 쌍을 하나라도 옮기기 전에 모두 본다 — 뒤 쌍이 멈추면 앞 쌍만 옮긴 채 남았다. 앞 쌍이 만드는 자리(체인 `a→b`, `b→c`)는 그 차례에 `move_one` 이 본다."""
    list_new = [new_id for _, new_id in list_pair]
    duplicate = next((new_id for index, new_id in enumerate(list_new) if new_id in list_new[:index]), None)
    if duplicate is not None:
        return f"'{duplicate}' 로 옮기는 쌍이 둘 이상입니다"
    for index, (old_id, new_id) in enumerate(list_pair):
        if any(old_id == earlier or old_id.startswith(earlier + "/") for earlier in list_new[:index]):
            # 옛 자리는 앞 쌍이 만든다 — 새 자리만 지금 본다
            new_path = make_source_disk_path(new_id)
            if not set(new_id) <= NAME_CHARACTERS:
                return f"'{new_id}' 는 에셋 이름 규칙(소문자 · 숫자 · '_' · '-' · '.' · '/')에 맞지 않습니다"
            if not resume and ((root / new_path).exists() or (root / (new_path + META_EXTENSION)).exists()):
                return f"'{new_path}'(또는 그 .meta)가 이미 있습니다"
            continue
        problem = find_move_problem(root, config, old_id, new_id, resume)
        if problem is not None:
            return problem
    return None


def move_one(root: Path, config: FieldConfig, old_id: str, new_id: str, dry_run: bool, resume: bool) -> ExitCode:
    """한 쌍을 옮기고 참조 · 이름 · 옛 경로 표를 고칩니다(끊어진 참조 검사는 부르는 쪽이 끝에 한 번). 옮길 수 없으면 까닭을 찍고 USAGE_ERROR."""
    problem = find_move_problem(root, config, old_id, new_id, resume)
    if problem is not None:
        print(f"[move-asset] {problem} — 아무것도 옮기지 않았습니다")
        return ExitCode.USAGE_ERROR
    old_path, new_path = make_source_disk_path(old_id), make_source_disk_path(new_id)
    moved_path = new_path if resume else old_path
    is_folder = (root / moved_path).is_dir()
    list_rule = make_rules(old_id, new_id, is_folder, config)
    rename = get_pack_rename(old_id, new_id)
    absorb = get_pack_absorb(old_id, new_id)
    scenario = read_scenario_rename(root, old_id, new_id, moved_path, is_folder)
    list_scenario_golden: list[tuple[str, str]] = []
    if scenario is not None:   # find_move_problem 이 이미 고를 수 있음을 보았다
        list_scenario_golden = list_scenario_golden_renames(list_tracked_files(root, scenario.old_golden_folder), scenario,
                                                            lambda golden: read_golden_scenario_id(root, golden))

    if not dry_run and not resume:
        git_move(root, old_path, new_path)
        if not is_folder:
            move_sidecar(root, old_path, new_path)   # 폴더는 안의 .meta 가 함께 간다
            move_outputs(root, old_id, new_id, config)
    if is_folder and not resume:
        for old_golden, new_golden in list_golden_folder_moves(list_tracked_files(root, f"{GOLDEN_ROOT}/{old_id}"), old_id, new_id):
            print(f"  [골든 폴더] {old_golden} -> {new_golden}")
            if not dry_run:
                git_move(root, old_golden, new_golden)
    list_golden = list_golden_renames(list_tracked_files(root), rename) if rename is not None else []
    if scenario is not None:
        list_golden = list_scenario_golden
        print(f"  [시나리오 이름] {scenario.old_name} -> {scenario.new_name}")
    for old_golden, new_golden in list_golden:
        print(f"  [골든] {old_golden} -> {new_golden.rsplit('/', 1)[-1]}")
        if not dry_run:
            git_move(root, old_golden, new_golden)
    fixed_count, string_file_count, string_count = 0, 0, PackStringCount()
    for relative_path in list_tracked_files(root):
        if not (root / relative_path).is_file():
            continue
        is_field_file = is_referrer(relative_path, config)
        is_string_file = (rename is not None or absorb is not None or scenario is not None) and is_pack_string_file(relative_path)
        is_code_file = is_rewrite_only_code_file(relative_path)
        is_golden_meta = is_golden_path(relative_path) and relative_path.endswith(META_SUFFIX)
        if not is_field_file and not is_string_file and not is_code_file and not is_golden_meta:
            continue
        text = (root / relative_path).read_bytes().decode("utf-8", "surrogateescape")
        if is_golden_meta:
            # 메타의 `scenario` 칸이 골든의 시나리오를 정한다(golden_names) — 옮긴 시나리오를 따라가지 않으면 다음 changed 가 멈춘다
            rewritten, edit_count = rewrite_golden_meta_scenario(text, list_rule)
        elif is_field_file:
            rewritten, edit_count = rewrite_references(relative_path, text, list_rule, config)
            # 설정의 에셋 id glob 패턴 칸(`_listConfigPattern`)도 옮긴 자리로.
            rewritten, pattern_count = rewrite_config_patterns(relative_path, rewritten, list_rule, config)
            edit_count += pattern_count
        else:
            rewritten, edit_count = rewrite_code_literals(relative_path, text, list_rule) if is_code_file else (text, 0)
        if is_string_file and absorb is not None:
            rewritten, absorbed_count = rewrite_absorbed_strings(rewritten, absorb)
            if absorbed_count:
                string_file_count += 1
                string_count.path += absorbed_count
                print(f"  [팩 흡수 경로] {relative_path}: {absorbed_count}")
        elif is_string_file and scenario is not None:
            rewritten, name_count = rewrite_scenario_name(rewritten, scenario)
            if name_count:
                print(f"  [시나리오 이름] {relative_path}: {name_count}")
        elif is_string_file:
            rewritten, count = rewrite_pack_strings(rewritten, rename)
            if count.scenario_name + count.other_name + count.path + count.chain + count.domain:
                string_file_count += 1
                string_count.scenario_name += count.scenario_name
                string_count.other_name += count.other_name
                string_count.path += count.path
                string_count.chain += count.chain
                string_count.domain += count.domain
                print(f"  [팩 이름 문자열] {relative_path}: 시나리오 이름 {count.scenario_name} · 그 밖 이름 {count.other_name} · 경로 {count.path} · "
                      f"체인 {count.chain} · 도메인 {count.domain}")
        if edit_count:
            fixed_count += 1
            print(f"  {relative_path}: {edit_count}")
        if rewritten != text and not dry_run:
            (root / relative_path).write_bytes(rewritten.encode("utf-8", "surrogateescape"))
    print(f"[move-asset] {old_id} -> {new_id}: 참조 파일 {fixed_count} 개{' (dry run — 아무것도 바꾸지 않았다)' if dry_run else ''}")
    if rename is not None:
        print(f"[move-asset] 팩 이름 {rename.old_pack} -> {rename.new_pack}: 골든 {len(list_golden)} 개, 문자열 파일 {string_file_count} 개 — "
              f"시나리오 이름 {string_count.scenario_name} · 그 밖 이름 {string_count.other_name} · 경로 {string_count.path} · 체인 {string_count.chain} · 도메인 {string_count.domain}")
    if absorb is not None:
        print(f"[move-asset] 팩 흡수 {absorb.old_pack} -> {absorb.new_id}: 문자열 파일 {string_file_count} 개 — 경로 {string_count.path}"
              f"(시나리오 이름 game.{absorb.old_pack}. · 체인 Scenario.{absorb.old_pack} 은 남은 목록을 보고 고친다)")
    if not dry_run:
        report_leftovers(root, list_leftover_patterns(old_id, absorb) + ([scenario.old_name.lower()] if scenario is not None else []))
    return ExitCode.PASSED
