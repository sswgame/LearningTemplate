"""
Scripts/lint/lint_rule.py

린트 규칙의 기반 — 규칙 표(예외 · 기준선 · 이름 이력)의 형식과 `LintRule` · `RulePart`, 규칙 찾기 · 파일 보기.
"""

from __future__ import annotations

import abc
import ast
import collections
import functools
import hashlib
import importlib
import json
import re
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Iterable, Mapping, Sequence

from common.command_output import Problem, output
from common.config_file import require_table, require_table_head
from common.cpp_text import blank_preprocessor, strip_comments_and_strings
from common.project_paths import is_test_path
from common.repo_index import (LintScope, ResultStore, digest_file, get_cache_root, get_module_file, get_repo_file_set, get_working_tree_key, list_imported_module_files,
                               list_repo_files, make_file_scope, make_whole_scope, read_parent_texts, read_text, remember_result)
from common.run_process import flat_map_in_interpreters
from common.script_command import COMMANDS, CommandError


# ------------------------------------------------------------------------------
# 이름 이력 표(`Scripts/lint/tables/NamingWordsBannedNames.json` 의 `_bannedNames`)의 줄 꼴 — 막는 규칙(`naming-words`)과 줄을 더하는 개명 도구(`rename-symbol`)가 함께 쓴다.
# ------------------------------------------------------------------------------
#: 이름 이력 표 맨 끝에 고정하는 표지 줄. 갈래 둘이 끝 줄을 따로 더하면 병합이 쉼표 없이 이어 붙여 표가 깨졌다(2026-11-28). 새 줄은 늘 이 위에 들어간다.
BANNED_NAMES_END_KEY = "~"
BANNED_NAMES_ADVICE = re.compile(r"^([A-Za-z_]\w*) — ")   # 이름 이력 줄의 안내 `새 이름 — 까닭`
BANNED_NAMES_END_TEXT = "끝 표지 — 이 줄은 늘 맨 끝에 둔다. 새 줄은 이 위에 쉼표와 함께 더한다(갈래 둘이 끝 줄을 따로 더하면 병합이 쉼표 없이 이어 붙여 표가 깨졌다, 2026-11-28)"


def get_banned_new_name(advice: str) -> str | None:
    """이름 이력 줄의 안내(`새 이름 — 까닭`)가 가리키는 새 이름. 식별자로 시작하지 않는 안내(`지움 — …`)는 None."""
    match = BANNED_NAMES_ADVICE.match(advice)
    return match.group(1) if match is not None else None


# ------------------------------------------------------------------------------
# 린트 규칙의 표 형식 — 규칙 모듈은 판정만 하고, 표 경로 · 머리 칸 확인 · 까닭 검사 · 낡은 줄 찾기 · 래칫 기준선 쓰기는 이 형식이 한다.
# 예전에는 규칙 모듈마다 표 읽기 · "까닭이 비었다" · 낡은 예외 · 기준선 래칫을 손으로 다시 짜, 표 모양이 규칙마다 달라졌다(목록 · 사전 · `_why` · `_reason`).
#
# 경로: 규칙 id 하나에 표 하나 — `Scripts/lint/tables/<규칙 id 의 PascalCase>.json`(`code-patterns` → `CodePatterns.json`). 경로는 `get_table_path` 만 짓는다.
# 기계가 통째로 다시 쓰는 표는 같은 머리에 종류를 붙인 다른 파일이다(`DevMacrosBaseline.json` · `NamingWordsBannedNames.json`) — 사람이 까닭을 적는
# 예외와 `--ratchet` 이 다시 쓰는 수를 한 파일에 두면 갈래마다 병합이 부딪힌다(ESLint 설정과 `eslint-suppressions.json`, PHPStan `phpstan-baseline.neon` 이 나눈 것과 같다).
#
# 머리: 모든 표는 `_comment`(무엇을 담고 누가 읽는가) 하나를 머리로 두고, 칸 키는 모두 `_` 접두 camelCase 다 — 읽을 때 형식이 확인한다.
#
# 두 형식:
# - `ExceptionTable` — 칸 → {키: 까닭}(언리얼 ini 의 섹션 → 키 = 값). 값은 까닭 글이다(까닭과 수를 함께 드는 줄은 `Baseline` 의 `_reason`). 까닭이 빈 줄은
#   위반이고(clang-tidy NOLINT 는 까닭을 강제하지 않아 이유 없는 예외가 쌓인다), 판정이 쓴 키를 기록해 저장소 전체 실행에서 쓰이지 않은 줄을 낡은 예외로 낸다
#   (ESLint `--report-unused-disable-directives`).
# - `Baseline` — 파일 → 종류 → 수(줄마다 선택 `_reason`). 늘면 실패, 줄면 `--ratchet` 이 낮추고, 올리는 길은 `--accept` 하나다. 파일 하나가 한 줄이라
#   갈래가 다른 파일을 고쳐도 병합이 부딪히지 않는다.
# ------------------------------------------------------------------------------
TABLE_FOLDER = "Scripts/lint/tables/"


def get_table_path(rule_id: str, category: str = "") -> str:
    """규칙 @p rule_id 의 표 경로(저장소 기준) — @p type 는 같은 규칙의 기계가 쓰는 표(`Baseline` · `BannedNames`)."""
    return TABLE_FOLDER + "".join(part.capitalize() for part in rule_id.split("-")) + category + ".json"


def read_table(project_root: Path, path: str) -> dict:
    """표 하나를 읽고 머리를 확인한다. 파일이 없으면 멈춘다(빈 표로 대신하지 않는다)."""
    return require_table(project_root / path)


def read_rule_table(project_root: Path, rule_id: str, category: str = "") -> dict:
    return read_table(project_root, get_table_path(rule_id, category))


def _get_reason(value: object) -> str:
    """예외 값의 까닭 글(글이 아니면 빈 글 — 까닭 없는 줄로 센다)."""
    return value.strip() if isinstance(value, str) else ""


class ExceptionTable:
    """
    사유가 붙은 예외 표 — 칸(@p sections) → {키: 까닭}. 판정은 `allows` · `allows_prefix` 로 묻고(쓴 키가 기록된다),
    끝에 `list_problems` 가 까닭 빈 줄과(저장소 전체일 때) 쓰이지 않은 줄을 낸다. 칸이 없으면 멈춘다.
    """

    def __init__(self, path: str, data: Mapping, sections: Sequence[str]) -> None:
        require_table_head(path, data)
        self.path = path
        self._map_section: dict[str, dict[str, object]] = {}
        for section in sections:
            if section not in data:
                raise ValueError(f"{path}: 칸 `{section}` 이 없다")
            entries = data[section]
            if not isinstance(entries, dict):
                raise ValueError(f"{path}: 칸 `{section}` 은 키 → 까닭 객체여야 한다")
            self._map_section[section] = dict(entries)
        self._set_used: set[tuple[str, str]] = set()

    @classmethod
    def load(cls, project_root: Path, rule_id: str, sections: Sequence[str]) -> "ExceptionTable":
        path = get_table_path(rule_id)
        return cls(path, read_table(project_root, path), sections)

    @classmethod
    def make(cls, rule_id: str, **sections: Mapping[str, object]) -> "ExceptionTable":
        """파일 없이 만든 표 — 규칙 모듈의 판정 테스트가 쓴다."""
        return cls(get_table_path(rule_id), {"_comment": "테스트 표", **sections}, tuple(sections))

    def get(self, section: str) -> dict[str, object]:
        return self._map_section[section]

    def mark_used(self, section: str, key: str) -> None:
        self._set_used.add((section, key))

    def allows(self, section: str, key: str) -> bool:
        """@p key 가 칸에 있으면 쓴 것으로 기록하고 참."""
        if key not in self._map_section[section]:
            return False
        self.mark_used(section, key)
        return True

    def allows_prefix(self, section: str, text: str) -> bool:
        """칸의 키 가운데 @p text 의 앞머리인 것이 있으면 쓴 것으로 기록하고 참(폴더 · 경로 앞머리 예외)."""
        for key in self._map_section[section]:
            if text.startswith(key):
                self.mark_used(section, key)
                return True
        return False

    def hint(self, section: str) -> str:
        """위반 안내 끝 — 예외를 어디에 적는가."""
        return f"{self.path} 의 {section} 에 까닭과 함께"

    def list_problems(self, whole_repo: bool) -> list[Problem]:
        """까닭이 빈 줄(늘)과 쓰이지 않은 줄(@p whole_repo 일 때만 — 바뀐 파일만 보고 "쓰이지 않는다" 고 말할 수 없다). 낡은 줄은 모든 칸에서 센다.
        칸마다 끌 수 있으면 꺼 둔 칸에 낡은 줄이 쌓인다 — 판정이 예외를 묻는 자리마다 `allows` · `allows_prefix` · `mark_used` 로 쓴 키를 남긴다."""
        list_problem = [Problem(f"{section} '{key}' 의 까닭이 비었다", self.path) for section, entries in self._map_section.items()
                        for key, value in entries.items() if not _get_reason(value)]
        if whole_repo:
            for section in self._map_section:
                list_problem += [Problem(f"낡은 예외 {section} '{key}' — 더는 걸리지 않는다, 줄을 지운다", self.path)
                                 for key in self._map_section[section] if (section, key) not in self._set_used]
        return list_problem


class Baseline:
    """
    래칫 기준선 표 — `_files` 칸에 파일 → 종류 → 수. 판정(`compare`)은 늘면 실패 · 줄면 낮추라고 하고, `lower` · `accept` 가 고친 뒤 `write` 가
    파일 하나를 한 줄로 쓴다(머리 글은 규칙의 `baseline_comment`, 없으면 표에 있던 글). 파일이 없으면 멈춘다(빈 기준선으로 돌면 검사 없이 지나갈 수 있다).
    """

    def __init__(self, path: str, data: Mapping) -> None:
        require_table_head(path, data)
        self.path = path
        self.comment: str = data["_comment"]
        self.files: dict[str, dict[str, int]] = {}
        self.reasons: dict[str, str] = {}   # 줄마다 선택 `_reason` — 까닭이 있는 줄은 수가 모두 0 이어도 남는다(상한 0 도 제약이다)
        for file, counts in data["_files"].items():
            counts = dict(counts)
            if "_reason" in counts:
                self.reasons[file] = counts.pop("_reason")
            self.files[file] = counts

    @classmethod
    def load(cls, project_root: Path, rule_id: str, new_comment: str = "") -> "Baseline":
        """
        판정은 @p new_comment 없이 부른다(없는 파일은 멈춘다). 다시 쓰는 `--ratchet` · `--accept` 는 규칙의 머리 글을 주어, 없는 파일이면 빈 기준선에서 시작하고
        있는 파일이면 머리를 그 글로 바꾼다 — 표에 남은 글은 규칙을 옮기거나 이름을 바꿀 때 낡는다.
        """
        path = get_table_path(rule_id, "Baseline")
        if new_comment and not (project_root / path).is_file():
            return cls(path, {"_comment": new_comment, "_files": {}})
        table = read_table(project_root, path)
        return cls(path, {**table, "_comment": new_comment or table["_comment"]})

    def get_limits(self, path: str, map_old: Mapping[str, str]) -> dict[str, int]:
        """그 파일의 종류 → 수(옮긴 파일은 옛 경로 @p map_old 의 것)."""
        return self.files.get(path, self.files.get(map_old.get(path, ""), {}))

    def find_changes(self, actual: Mapping[str, Mapping[str, int]], list_path: Iterable[str], map_old: Mapping[str, str],
                     categories: Sequence[str] | None = None) -> list[tuple[str, str, int, int]]:
        """@p list_path 파일마다 지금 수(@p actual)가 기준선과 다른 (파일, 종류, 기준선, 지금 수). 옮긴 파일(@p map_old 새 → 옛)은 옛 경로의 기준선을 이어받는다. @p types 가 없으면 양쪽에 있는 종류 모두."""
        list_change: list[tuple[str, str, int, int]] = []
        for path in sorted(set(list_path)):
            allowed = self.get_limits(path, map_old)
            have = actual.get(path, {})
            for category in sorted({*have, *allowed}) if categories is None else categories:
                count, limit = have.get(category, 0), allowed.get(category, 0)
                if count != limit:
                    list_change.append((path, category, limit, count))
        return list_change

    @staticmethod
    def describe_lowered(path: str, category: str, limit: int, count: int, rule_id: str) -> Problem:
        """줄어든 줄의 안내 — 래칫 명령은 규칙 id 하나로 짓는다(규칙마다 명령 글을 따로 적으면 id 를 바꿀 때 안내만 낡는다)."""
        command = f"py -3 -m Scripts {rule_id if rule_id in COMMAND_RULES else f'lint {rule_id}'} --ratchet"
        return Problem(f"{category} {limit} -> {count} — 줄었다: `{command}` 로 기준선을 낮추고 함께 커밋한다", path)

    def compare(self, actual: Mapping[str, Mapping[str, int]], list_path: Iterable[str], map_old: Mapping[str, str], categories: Sequence[str],
                advise: Callable[[str], str], rule_id: str) -> list[Problem]:
        """@p list_path 파일마다 지금 수(@p actual)를 기준선과 견준다 — 늘면 `advise` 의 안내, 줄면 래칫 안내."""
        return [Problem(f"{category} {limit} -> {count} — 늘었다: {advise(category)}", path) if count > limit else self.describe_lowered(path, category, limit, count, rule_id)
                for path, category, limit, count in self.find_changes(actual, list_path, map_old, categories)]

    def list_missing(self, set_existing: set[str]) -> list[Problem]:
        return [Problem("없는 파일의 기준선 — `--ratchet` 으로 지운다", path) for path in sorted(self.files) if path not in set_existing]

    def lower(self, actual: Mapping[str, Mapping[str, int]], set_existing: set[str]) -> None:
        """줄어든 수만 낮춘다(늘어난 수는 기준선을 지킨다). 없어진 파일은 지운다."""
        lowered: dict[str, dict[str, int]] = {}
        for path, allowed in self.files.items():
            if path not in set_existing:
                continue
            have = actual.get(path, {})
            lowered[path] = {category: min(limit, have.get(category, 0)) for category, limit in allowed.items() if min(limit, have.get(category, 0)) > 0}
        self.files = lowered

    def accept(self, path: str, counts: Mapping[str, int]) -> None:
        """그 파일의 기준선을 지금 수로(올리는 유일한 길)."""
        self.files[path] = dict(counts)

    def dump(self) -> str:
        # 파일 하나가 한 줄이고 합계 줄은 두지 않는다 — 병렬 브랜치가 다른 파일을 낮출 때 병합이 부딪히지 않는다.
        list_line = [f"    {json.dumps(path)}: {json.dumps({**self.files[path], **({'_reason': self.reasons[path]} if path in self.reasons else {})}, ensure_ascii=False)}"
                     for path in sorted(self.files) if self.files[path] or path in self.reasons]
        return f"{{\n  \"_comment\": {json.dumps(self.comment, ensure_ascii=False)},\n  \"_files\": {{\n" + ",\n".join(list_line) + "\n  }\n}\n"

    def write(self, project_root: Path) -> None:
        (project_root / self.path).write_text(self.dump(), encoding="utf-8", newline="\n")

    def update(self, project_root: Path, actual: Mapping[str, Mapping[str, int]], list_accept: Sequence[str] | None) -> None:
        """`--ratchet`(@p list_accept 없음 — 저장소 전체를 센 @p actual 로 낮춘다) · `--accept <파일 · 폴더…>`(그것만 지금 수로)을 적용하고 쓴다."""
        if list_accept is None:
            self.lower(actual, {path for path in self.files if (project_root / path).is_file()})
        else:
            for path in list_accept:
                # 상대 경로는 저장소 뿌리 기준이다 — 지금 폴더(`py -3 -m Scripts` 를 다른 폴더에서 부를 때)로 풀면 relative_to 가 저장소 밖이라 멈추거나 다른 파일을 집는다
                given = Path(path)
                relative = (given if given.is_absolute() else project_root / given).resolve().relative_to(project_root.resolve()).as_posix()
                list_relative = [relative]
                if (project_root / relative).is_dir():   # 폴더면 그 아래에서 센 파일과 기준선에 있던 파일 모두
                    prefix = "" if relative == "." else relative.rstrip("/") + "/"
                    list_relative = sorted(file for file in {*actual, *self.files} if file.startswith(prefix))
                for file in list_relative:
                    output.detail(f"{file}: {self.files.get(file, {})} -> {actual.get(file, {})}")
                    self.accept(file, actual.get(file, {}))
        self.write(project_root)
        output.add_summary(f"기준선 {self.path}")


# ------------------------------------------------------------------------------
# 린트 규칙의 기반 — 규칙 하나 = `rules/` 모듈의 `LintRule` 하위 클래스 하나(+ 표). 클래스를 더하면 규칙이 생기고 지우면 사라진다(clang-tidy 의 check 등록과 같은 자리).
#
# 린트는 형식 · 빌드로 막지 못하는 틈에만 둔다(CLAUDE.md 원칙 1). 규칙을 더하기 전에 형식 · API · 빌드 경계(`Config/Build/Layers/*.toml` 의 층
# `#error` 가드)로 막을 수 없는지 먼저 본다 — `why_not_type` 을 한 줄로 채우지 못하면 린트가 아니다.
#
# 도는 길은 둘로 나뉜다(맵 · 리듀스):
# - `inspect(file)` 은 파일 하나만 보고 찾은 것(피클할 수 있는 값)을 돌려준다. 파일마다 한 번 읽고 한 번 지운 글(`SourceFile.code`)을 고른 규칙 모두가 나눠 쓰고,
#   저장소 전체면 프로세스 풀이 파일을 나눠 맡는다(`inspect_files`). 예전에는 규칙마다 저장소를 돌아, 글 캐시보다 파일이 많은 `--all` 은 같은 파일을 규칙 수만큼 다시 읽고 지웠다.
# - `evaluate(scope, found)` 는 모은 것으로 위반 줄을 낸다 — 예외 표 · 기준선 · 여러 파일의 관계. `inspect` 를 쓰지 않는 규칙(경로만 보는 것, 색인 `repo_index` 로 저장소 전체를
#   보는 것)은 `evaluate` 만 쓴다.
# ------------------------------------------------------------------------------
RULES_FOLDER = Path(__file__).resolve().parent / "rules"   # 규칙과 그 규칙만 쓰는 도우미. 함께 쓰는 도우미 · 명령은 lint/ 에 남는다
#: `lint` 가 아니라 제 이름의 명령이 도는 규칙 — id 가 명령 이름이고 모듈은 명령 표(`COMMANDS`)에 있다. 표 · 자체 검사 · 커밋 훅의 읽기 한도는 린트 규칙과 같은 것을 쓴다.
COMMAND_RULES = ("check-content",)
GROUPS = ("경계", "모양", "이름", "셰이더", "참조", "래칫")   # `--list` 와 도는 차례


@dataclass(frozen=True)
class SourceFile:
    """규칙이 보는 파일 하나 — 글과 지운 글은 처음 물을 때 한 번 만든다."""

    path: str   # 저장소 기준 posix 경로
    text: str   # 줄 끝 LF, BOM 없음

    @functools.cached_property
    def code_with_macros(self) -> str:
        """C++ 의 주석 · 문자열 · 문자 상수를 같은 길이의 공백으로 바꾼 글(전처리 줄은 둔다)."""
        return strip_comments_and_strings(self.text)

    @functools.cached_property
    def code(self) -> str:
        """`code_with_macros` 에서 전처리 줄도 지운 글 — 줄 번호 · 자리가 `text` 와 같다."""
        return blank_preprocessor(self.code_with_macros)

    @functools.cached_property
    def lines(self) -> list[str]:
        return self.text.split("\n")


class RulePart:
    """
    규칙 하나 안의 판정 갈래 — 같은 기전(같은 입력 · 같은 표)의 판정 여럿을 규칙 하나 · 표 하나로 묶을 때 쓴다(`LintRule.parts`). 갈래는 고르기 · 보기 · 판정 ·
    자체 검사를 따로 갖고, id · 표 · 저장소는 그 규칙의 것을 쓴다. 고르기는 `LintRule` 과 같은 선언 칸이다.
    """

    key: str                                  # 규칙의 `inspect` 결과 안에서 이 갈래의 칸 이름
    roots: tuple[str, ...] = ()
    suffixes: tuple[str, ...] = ()
    skip_parts: frozenset[str] = frozenset()
    skip_roots: tuple[str, ...] = ()
    skip_tests: bool = False

    def __init__(self, rule: "LintRule") -> None:
        self.rule = rule
        self.root = rule.root

    @property
    def id(self) -> str:
        return self.rule.id

    def selects(self, path: str) -> bool:
        return (path.startswith(self.roots) and path.endswith(self.suffixes) and self.skip_parts.isdisjoint(path.split("/"))
                and not path.startswith(self.skip_roots) and not (self.skip_tests and is_test_path(path)))

    def inspect(self, file: SourceFile) -> Any:
        raise NotImplementedError(f"{self.id}.{self.key}: selects 가 참이면 inspect 를 채운다")

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[Problem]:
        raise NotImplementedError(f"{self.id}.{self.key}: evaluate 를 채운다")

    def self_check(self) -> None:
        """갈래의 자체 검사(assert)."""

    def load_exceptions(self, *sections: str) -> ExceptionTable:
        return self.rule.load_exceptions(*sections)

    def remember(self, scope: LintScope, list_input: Sequence[object], evaluate: Callable[[], list[Any]]) -> list[Any]:
        """이 갈래의 판정을 입력 지문으로 기억한다(`LintRule.remember`)."""
        return self.rule.remember(scope, self.key, list_input, evaluate)

    def read_table(self, category: str = "") -> dict:
        return self.rule.read_table(category)


class LintRule(abc.ABC):
    id: str             # `py -3 -m Scripts lint <id>`(`COMMAND_RULES` 의 것은 `py -3 -m Scripts <id>`)
    group: str          # `GROUPS` 의 하나
    blocks: str         # 무엇을 막는가
    why_not_type: str   # 왜 형식 · 빌드로 막지 못하는가
    tables: Sequence[str] = ()   # 규칙의 표 종류 — `""` 사람이 까닭을 적는 표(`<id 의 PascalCase>.json`, 자리는 `get_table_path`), `Baseline` 기계가 다시 쓰는 기준선, `BannedNames` 이름 이력
    exceptions: str = ""         # `tables` 밖의 예외 파일(층 표의 칸 등)
    inputs: Sequence[str] = ()   # 그 밖에 읽는 표(파일 · 폴더) — 바뀌면 바뀌지 않은 파일의 판정도 바뀐다
    # 파일 고르기 선언 — 기본 `selects` 가 읽는다. 경로 글만으로 못 정하는 규칙만 `selects` 를 덮어쓴다(확장자 튜플은 `common.project_constants`).
    roots: tuple[str, ...] = ()               # 고를 앞머리(저장소 기준, `Source/` 처럼 `/` 로 끝난다)
    suffixes: tuple[str, ...] = ()            # 고를 확장자 — 비면 아무 파일도 고르지 않는다(`evaluate` 만 쓰는 규칙)
    skip_parts: frozenset[str] = frozenset()  # 경로 마디가 이것이면 뺀다(`ThirdParty`)
    skip_roots: tuple[str, ...] = ()          # 이 앞머리 아래는 뺀다
    skip_tests: bool = False                  # 테스트 소스(`is_test_path`)를 뺀다 — 테스트 경로 글자를 규칙마다 적지 않는다
    baseline_comment: str = ""               # 기준선(`tables` 의 `Baseline`)의 머리 글 — `--ratchet` · `--accept` 가 쓴다
    # `inspect` 결과를 내용 키로 캐시해도 되는가(`lint --all` 이 바뀐 파일만 다시 본다, `result_version`). 결과가 파일 글 · 규칙 모듈의 import 닫힘 · 표(`list_tables`,
    # 기준선 빼고) · `result_inputs` 로만 정해지는 규칙만 참으로 둔다. 다른 파일의 있음(`is_file`) · git 을 inspect 에서 묻는 규칙은 거짓이다.
    caches_inspect: bool = False
    result_inputs: Sequence[str] = ()   # `list_tables` 밖에 inspect 나 기억하는 판정(`remember`)이 읽는 파일(다른 규칙이 주인인 표)
    # 판정 갈래 — 비지 않으면 기본 selects · inspect · evaluate · self_check 가 갈래마다 나눠 맡는다(같은 기전의 판정을 규칙 하나 · 표 하나로).
    parts: Sequence[type[RulePart]] = ()

    def __init__(self, root: Path) -> None:
        self.root = root

    @functools.cached_property
    def list_part(self) -> list[RulePart]:
        return [part(self) for part in self.parts]

    # --- 규칙이 채우는 것 ---------------------------------------------------------------------------------------------------

    def selects(self, path: str) -> bool:
        """이 파일을 `inspect` 할까 — 저장소 기준 posix 경로만 보고 정한다(위 선언 칸, 갈래가 있으면 갈래 하나라도)."""
        if self.parts:
            return any(part.selects(path) for part in self.list_part)
        return (path.startswith(self.roots) and path.endswith(self.suffixes) and self.skip_parts.isdisjoint(path.split("/"))
                and not path.startswith(self.skip_roots) and not (self.skip_tests and is_test_path(path)))

    def inspect(self, file: SourceFile) -> Any:
        """파일 하나에서 찾은 것(없으면 거짓 값). 갈래가 있으면 갈래 칸 → 찾은 것."""
        if self.parts:
            return {part.key: found for part in self.list_part if part.selects(file.path) and (found := part.inspect(file))}
        raise NotImplementedError(f"{self.id}: selects 가 참이면 inspect 를 채운다")

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[Problem]:
        """위반 줄 — @p found 는 경로 순으로 모은 `inspect` 의 거짓이 아닌 결과다. 갈래가 있으면 갈래마다 제 칸만 받는다."""
        if not self.parts:
            raise NotImplementedError(f"{self.id}: evaluate 를 채운다")
        return [problem for part in self.list_part
                for problem in part.evaluate(scope, {path: value[part.key] for path, value in found.items() if part.key in value})]

    def self_check(self) -> None:
        """판정 규칙의 자체 검사(assert) — 저장소를 읽지 않는다."""
        for part in self.list_part:
            part.self_check()

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """기준선에 적을 값(파일 → 수) — 기준선 표(`tables` 의 `Baseline`)가 있는 규칙만 채운다. 기본은 `inspect` 결과 그대로다."""
        return found

    def update_baseline(self, list_accept: Sequence[str] | None) -> None:
        """`--ratchet`(None, 저장소 전체) · `--accept <파일…>`(그 파일만) — 고른 파일을 다시 세어 기준선을 다시 쓴다."""
        if "Baseline" not in self.tables:
            raise CommandError(f"{self.id} 는 기준선이 없다")
        scope = make_whole_scope(self.root) if list_accept is None else make_file_scope(self.root, list_accept)
        found, _ = inspect_files(self.root, {self: scope})
        Baseline.load(self.root, self.id, self.baseline_comment).update(self.root, self.count_baseline(scope, found[self.id]), list_accept)

    # --- 기반이 맡는 것 -----------------------------------------------------------------------------------------------------

    def load_exceptions(self, *sections: str) -> ExceptionTable:
        return ExceptionTable.load(self.root, self.id, sections)

    def read_table(self, category: str = "") -> dict:
        return read_rule_table(self.root, self.id, category)

    def get_table(self, category: str = "") -> str:
        return get_table_path(self.id, category)

    def remember(self, scope: LintScope, part: str, list_input: Sequence[object], evaluate: Callable[[], list[Any]]) -> list[Any]:
        """
        저장소 전체의 사실로 내는 판정 @p evaluate 를 입력 지문으로 기억한다(`repo_index.remember_result`) — 커밋 훅이 include 그래프 · 호출 범위 판정을 커밋마다 되풀이하지 않는다.
        @p list_input 은 판정이 읽는 것의 지문이다(요약 지문 `Facts.digest` · 저장소 목록 `get_repo_digest` · 기준선 글). 규칙의 판(`result_version` — 규칙 코드와
        기준선 밖 표)은 늘 열쇠에 든다. git 의 무시 목록처럼 지문을 낼 수 없는 입력은 @p evaluate 밖에서 읽는다. 저장소 전체 실행은 기억을 쓰지 않는다 —
        @p list_input 이 빠뜨린 입력이 있어도 묶음 검증에서 드러난다. 결과는 JSON 으로 두므로 튜플은 기억에서 꺼내면 리스트다(문제는 `collect_problems` 가 되살린다).
        """
        if scope.whole_repo or not scope.remembers:
            return evaluate()
        return remember_result(self.root, f"{self.id}-{part}" if part else self.id, (self.result_version, *list_input), evaluate)

    def collect_problems(self, scope: LintScope, found: Mapping[str, Any]) -> list[Problem]:
        """`evaluate` 의 문제 — 규칙 id 를 코드로 붙인다. 캐시와 기억(`remember`)은 JSON 이라 튜플이 리스트로 돌아오므로 여기서 되살린다."""
        return [Problem(*row)._replace(code=self.id) for row in self.evaluate(scope, found)]

    def list_problems(self, scope: LintScope) -> list[Problem]:
        """이 규칙 하나만 — 단독 실행의 길."""
        found, _ = inspect_files(self.root, {self: scope})
        return self.collect_problems(scope, found[self.id])

    def describe_tables(self) -> str:
        """`--list` · 실패 줄이 찍는 표."""
        return " · ".join([*(self.get_table(category) for category in self.tables), *([self.exceptions] if self.exceptions else [])])

    def list_tables(self) -> list[str]:
        """규칙이 읽는 표 — 린트 표, 예외 파일과 입력 표(파일 · 폴더)."""
        return [*(self.get_table(category) for category in self.tables), *([self.exceptions.split()[0]] if self.exceptions else []), *self.inputs]

    @functools.cached_property
    def result_version(self) -> str:
        """`inspect` 결과 캐시의 판 — 파이썬 판, 규칙 모듈의 import 닫힘(`SourceFile` 을 짓는 `lint_rule` · `cpp_text` 포함), 기준선 밖 표와 `result_inputs` 의 바이트. 판정 기억(`remember`)의 열쇠에도 든다."""
        baseline = self.get_table("Baseline")
        list_file = list(list_imported_module_files(type(self).__module__))
        for relative in sorted({*(table for table in self.list_tables() if table != baseline), *self.result_inputs}):
            path = self.root / relative
            list_file += sorted(file.relative_to(self.root).as_posix() for file in path.rglob("*") if file.is_file()) if path.is_dir() else [relative]
        digest = hashlib.sha1(sys.version.encode("utf-8"))
        for relative in list_file:
            digest.update(f"\0{relative}\0".encode("utf-8"))
            try:
                digest.update(digest_file(self.root / relative))
            except FileNotFoundError:
                digest.update(b"-")
        return digest.hexdigest()

    def touches_own_code(self, scope: LintScope) -> bool:
        """
        스테이지에 이 규칙만의 코드가 있다 — 이 규칙 모듈만 import 하는 도우미 파일, 그리고 규칙 모듈 자신과 여러 규칙이 import 하는 파일에서 바뀐 최상위 정의 가운데
        이 규칙 클래스가 (거쳐서라도) 쓰고 다른 규칙 모듈은 쓰지 않는 것. 파일로만 세면 `common/cpp_text.py` 처럼 여럿이 쓰는 모듈 안의 한 규칙 몫을 고친 커밋이 저장소 전체를
        다시 보지 않고, 규칙 모듈로만 세면 주제별 파일 하나에 든 규칙 여럿이 한 규칙의 정의 하나에 모두 저장소 전체를 본다.
        """
        if not scope.touches(("Scripts/",), suffixes=(".py",)):
            return False   # 모듈은 모두 Scripts/ 아래의 .py 다. 없으면 import 분석(규칙 모듈 AST, 약 300 ms)을 하지 않는다
        module = type(self).__module__
        map_user_count = count_module_users()
        list_staged = [path for path in list_imported_module_files(module) if scope.touches(roots=(path,))]
        if not list_staged:
            return False   # 이 규칙이 import 하지 않는 스크립트만 바뀌었다. 아래의 정의 분석(모든 모듈의 AST, 약 1 초)을 하지 않는다
        if any(path != get_module_file(module) and map_user_count[path] == 1 for path in list_staged):
            return True
        set_used, map_definition_user_count = _list_used_definitions(module, type(self).__name__), count_definition_users()
        return any((path, name) in set_used and map_definition_user_count[path, name] == 1 for path in list_staged for name in find_changed_definitions(self.root, path))

    def list_inputs(self) -> list[str]:
        """스테이지에 있으면 이 규칙의 자체 검사를 돌릴 파일 · 폴더 — 규칙 모듈과 그것이 import 하는 모든 모듈, 표."""
        return [*list_imported_module_files(type(self).__module__), *self.list_tables()]

    # 커밋 훅은 이 둘로만 묻는다. 스테이지에 Scripts/ 의 .py 가 없으면 표만 본다.
    def touches_own_inputs(self, scope: LintScope) -> bool:
        return scope.touches(roots=self.list_tables()) or self.touches_own_code(scope)

    def touches_inputs(self, scope: LintScope) -> bool:
        return scope.touches(roots=self.list_tables()) or (scope.touches(("Scripts/",), suffixes=(".py",)) and scope.touches(roots=self.list_inputs()))

    def find_table_reach(self, table: str) -> list[str] | None:
        """
        표 @p table 에서 바뀐 줄이 판정을 바꿀 수 있는 파일(저장소 기준) — 줄 단위로 가를 수 없으면 None(저장소 전체). 기본은 기준선 하나만 가른다:
        기준선 줄은 그 파일의 판정에만 닿는다. 새 판에 없는 파일의 줄이 생겼으면 저장소 전체(`list_missing` 이 낸다).
        """
        if "" in self.tables and table == self.get_table():
            return self.find_exception_reach(table)
        if "Baseline" not in self.tables or table != self.get_table("Baseline"):
            return None
        list_text = [read_text(self.root / table), *read_parent_texts(self.root, table)]
        try:
            new, *list_old = [Baseline(table, json.loads(text)).files for text in list_text]   # 없는 판은 TypeError
        except (TypeError, ValueError, KeyError):
            return None   # 판정이 표를 읽다 멈추게 둔다
        set_key = {key for old in list_old for key in old.keys() | new.keys() if old.get(key) != new.get(key)}
        set_repo = get_repo_file_set(self.root)
        if any(key in new and key not in set_repo for key in set_key):
            return None
        return sorted(key for key in set_key if key in set_repo)   # 옛 판에만 있던 없는 파일의 줄은 지워져도 아무 판정도 바꾸지 않는다

    def find_exception_reach(self, table: str) -> list[str] | None:
        """
        예외 표(`ExceptionTable`)에서 바뀐 줄이 닿는 파일. 키가 경로(`경로` · `경로|무엇` · 폴더 앞머리)인 줄은 그 파일 · 폴더의 판정만 바꾼다 — 표 한 줄에
        저장소 전체를 돌지 않는다. 경로가 아닌 키(이름 · 낱말)가 바뀌었거나(더하든 지우든) 칸 모양이 바뀌었으면 None(저장소 전체). 옛 판에만 있던 경로 키는
        지운 파일의 줄이라 닿을 파일이 없어도 된다. 지운 이름 키는 그 이름을 쓰던 파일을 다시 막는데 어느 파일인지 키로 알 수 없다 — 그래서 경로 모양(`/` 를 품었다)이
        아닌 지운 키는 저장소 전체다.
        """
        try:
            new, *list_old = [json.loads(text) for text in [read_text(self.root / table), *read_parent_texts(self.root, table)]]
        except (TypeError, ValueError):
            return None
        set_key: set[str] = set()
        set_new_key: set[str] = set()
        for old in list_old:
            for section in (old.keys() | new.keys()) - {"_comment"}:
                old_entries, new_entries = old.get(section), new.get(section)
                if not isinstance(old_entries, dict) or not isinstance(new_entries, dict):
                    if old_entries != new_entries:
                        return None
                    continue
                list_changed = [key for key in old_entries.keys() | new_entries.keys() if old_entries.get(key) != new_entries.get(key)]
                set_key.update(list_changed)
                set_new_key.update(key for key in list_changed if key in new_entries)
        list_repo = list_repo_files(self.root)
        set_path: set[str] = set()
        for key in set_key:
            prefix = key.split("|")[0]
            list_match = [path for path in list_repo if path == prefix or (prefix.endswith("/") and path.startswith(prefix)) or path.startswith(prefix + "/")]
            if not list_match and (key in set_new_key or "/" not in prefix):
                return None
            set_path.update(list_match)
        return sorted(set_path)

    def list_table_reach(self, scope: LintScope) -> list[str] | None:
        """스테이지에 있는 자기 입력(표와 `touches_own_code`)이 바꾸는 판정의 파일 — 규칙의 코드가 바뀌었거나 줄 단위로 가를 수 없는 표가 바뀌었으면 None(저장소 전체)."""
        if self.touches_own_code(scope):
            return None
        list_path: list[str] = []
        for table in self.list_tables():
            if scope.touches(roots=(table,)):
                list_reach = self.find_table_reach(table)
                if list_reach is None:
                    return None
                list_path += list_reach
        return list_path


def import_rule_classes(list_module: Sequence[str]) -> list[type[LintRule]]:
    """
    모듈마다 import 해 그 모듈이 정의한 `LintRule` 하위 클래스를 모은다. 한 모듈에 규칙이 여럿이어도, 도우미뿐이라 없어도 된다.
    글 모양(`(LintRule):`)으로 고르면 `class X(lint_rule.LintRule):` · 규칙을 물려받은 클래스가 조용히 빠진다 — 모듈 속성의 형식으로 본다.
    """
    return [value for module_name in list_module for value in vars(importlib.import_module(module_name)).values()
            if isinstance(value, type) and issubclass(value, LintRule) and value.__module__ == module_name]


@functools.cache
def find_rules(root: Path) -> dict[str, LintRule]:
    """id → 규칙(`COMMAND_RULES` 의 것도). `Scripts/lint/rules/` 의 모듈이 정의한 `LintRule` 하위 클래스를 모두 모은다(차례는 갈래 · id). 갈래가 표에 없거나 id 가 겹치거나(표 경로를 id 로 짓는다) 하위 폴더에 모듈이 있으면(찾지 않아 조용히 빠진다) 멈춘다."""
    if list_nested := sorted(path.relative_to(RULES_FOLDER).as_posix() for path in RULES_FOLDER.glob("*/**/*.py")):
        sys.exit(f"[lint] {', '.join(list_nested)}: 규칙 모듈은 lint/rules/ 바로 아래에 둔다")
    list_rule = [rule_class(root) for rule_class in import_rule_classes([*(f"lint.rules.{path.stem}" for path in sorted(RULES_FOLDER.glob("*.py"))), *(COMMANDS[name].module for name in COMMAND_RULES)])]
    id_count = collections.Counter(rule.id for rule in list_rule)
    list_bad = [rule.id for rule in list_rule if rule.group not in GROUPS or id_count[rule.id] > 1]
    if list_bad:
        sys.exit(f"[lint] 규칙 {', '.join(list_bad)}: 갈래가 {' · '.join(GROUPS)} 밖이거나 id 가 겹친다")
    return {rule.id: rule for rule in sorted(list_rule, key=lambda rule: (GROUPS.index(rule.group), rule.id))}


@functools.cache
def count_module_users() -> collections.Counter[str]:
    """
    모듈 파일마다 그것을 (거쳐서라도) import 하는 규칙 모듈 수 — 1 이면 그 규칙 모듈의 것, 2 이상이면 함께 쓰는 도우미다. 규칙 수로 세면 한 모듈의 규칙 둘이 쓰는
    도우미가 함께 쓰는 것으로 바뀌어, 그것을 고친 커밋이 저장소 전체를 다시 보지 않는다.
    """
    return collections.Counter(path for module in {rule_class.__module__ for rule_class in LintRule.__subclasses__()} for path in list_imported_module_files(module))


@dataclass(frozen=True)
class Definition:
    code: str                                  # `ast.dump` — 주석과 줄바꿈은 담지 않는다
    set_reference: frozenset[tuple[str, str]]  # 쓰는 (모듈, 이름). 이름 `*` 는 모듈 전부다


def read_definitions(module: str, text: str) -> dict[str, Definition]:
    """
    모듈 글의 최상위 이름 → 정의. 이름을 묶지 않는 문장(import 할 때 도는 것)은 이름 `""` 에 모은다. 함수 안에서 가린 이름은 가르지 않아 쓰는 곳을 더 셀 수는 있어도
    빠뜨리지 않는다. shortcut: 글로 찾는 이름(`getattr(module, "x")`)은 보지 못한다, 규칙이 도우미를 그렇게 부르게 되면 올린다.
    """
    tree = ast.parse(text)
    map_import: dict[str, tuple[str, str]] = {}   # 이름 → (모듈, 그 안의 이름). 모듈 자체면 이름이 `*`
    for node in ast.walk(tree):
        if isinstance(node, ast.ImportFrom) and node.module:
            for alias in node.names:
                submodule = f"{node.module}.{alias.name}"
                map_import[alias.asname or alias.name] = (submodule, "*") if list_imported_module_files(submodule) else (node.module, alias.name)
        elif isinstance(node, ast.Import):
            map_import.update({alias.asname or alias.name.split(".")[0]: (alias.name, "*") for alias in node.names})
    map_part: dict[str, list[Definition]] = collections.defaultdict(list)
    for statement in tree.body:
        list_node = list(ast.walk(statement))
        if isinstance(statement, (ast.Import, ast.ImportFrom)):
            for name in [alias.asname or alias.name.split(".")[0] for alias in statement.names]:
                target, member = map_import.get(name, ("", ""))
                map_part[name].append(Definition(f"{target}.{member}", frozenset({(target, "" if member == "*" else member)})))   # 모듈째 들여온 것은 쓰는 자리가 이름을 고른다
            continue
        set_reference: set[tuple[str, str]] = set()
        set_member_base: set[int] = set()   # `cpp_text.strip_code` 의 앞 이름 — 모듈 전부를 쓰는 것이 아니다
        for node in list_node:
            if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name) and map_import.get(node.value.id, ("", ""))[1] == "*":
                set_reference.add((map_import[node.value.id][0], node.attr))
                set_member_base.add(id(node.value))
            elif isinstance(node, ast.Name):
                set_reference.add((module, node.id))
                if node.id in map_import and id(node) not in set_member_base:
                    set_reference.add(map_import[node.id])
        if isinstance(statement, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            set_name = {statement.name}
        else:
            set_name = {node.id for node in list_node if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Store)}
            set_name |= {node.name for node in list_node if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef))}
            if not isinstance(statement, (ast.Assign, ast.AnnAssign)):
                set_name.add("")
        for name in set_name:
            map_part[name].append(Definition(ast.dump(statement), frozenset(set_reference)))
    return {name: Definition("\n".join(part.code for part in list_part), frozenset().union(*(part.set_reference for part in list_part))) for name, list_part in map_part.items()}


@functools.cache
def _read_module_definitions(module: str) -> dict[str, Definition]:
    """Scripts 안 모듈의 지금 글(Scripts 밖이면 빈 표)."""
    if get_module_file(module) not in list_imported_module_files(module):
        return {}
    return read_definitions(module, (RULES_FOLDER.parents[1] / f"{module.replace('.', '/')}.py").read_text(encoding="utf-8"))


def find_used_definitions(list_root: Iterable[tuple[str, str]]) -> dict[tuple[str, str], Definition]:
    """
    @p list_root 의 (모듈, 이름 — `*` 는 모듈 전부)이 거쳐서라도 쓰는 최상위 정의((모듈, 이름) → 정의). 닿은 모듈의 import 할 때 도는 문장(이름 `""`)도 든다.
    묶음 검증이 단계마다 실행하는 검증 스크립트를 가를 때도 쓴다(`verify_record._read_stage_scripts`).
    """
    map_seen: dict[tuple[str, str], Definition] = {}
    list_pending = list(list_root)
    while list_pending:
        owner, name = list_pending.pop()
        map_definition = _read_module_definitions(owner)
        for used in map_definition if name == "*" else {name, ""} & map_definition.keys():
            if (owner, used) not in map_seen:
                map_seen[owner, used] = map_definition[used]
                list_pending.extend(map_definition[used].set_reference)
    return map_seen


@functools.cache
def _list_used_definitions(module: str, name: str = "*") -> frozenset[tuple[str, str]]:
    """모듈(@p name 을 주면 그 모듈의 최상위 정의 하나 — 규칙 클래스)이 거쳐서라도 쓰는 최상위 정의의 (파일, 이름) — `list_imported_module_files` 를 파일보다 잘게 본 것이다."""
    return frozenset((get_module_file(owner), used) for owner, used in find_used_definitions([(module, name)]))


@functools.cache
def count_definition_users() -> collections.Counter[tuple[str, str]]:
    """최상위 정의마다 그것을 거쳐서라도 쓰는 규칙 모듈 수(`count_module_users` 와 같은 셈)."""
    return collections.Counter(used for module in {rule_class.__module__ for rule_class in LintRule.__subclasses__()} for used in _list_used_definitions(module))


@functools.cache
def find_changed_definitions(root: Path, path: str) -> frozenset[str]:
    """Scripts 모듈 파일 @p path 의 최상위 정의 가운데 HEAD(병합 중이면 들여오는 커밋도)와 다른 이름. 그 판에 없는 파일이면 모두다."""
    module = path.removeprefix("Scripts/").removesuffix(".py").replace("/", ".")
    new = read_definitions(module, read_text(root / path) or "")
    list_old = [read_definitions(module, text or "") for text in read_parent_texts(root, path)]
    return frozenset(name for old in list_old for name, definition in new.items() if name not in old or old[name].code != definition.code)


def inspect_file(root: Path, path: str, list_rule: Iterable[LintRule]) -> tuple[dict[str, Any], dict[str, float]]:
    """파일 하나를 한 번 읽어 규칙마다 본다 — (규칙 → 찾은 것, 규칙 → 초). 지운 글을 처음 만든 시간은 그것을 처음 쓴 규칙에 든다."""
    text = read_text(root / path, encoding="utf-8-sig")
    if text is None:
        raise FileNotFoundError(f"{path}: 없거나 UTF-8 이 아니다")   # 범위의 파일은 있다 — 건너뛰면 검사 없이 지나간다
    file = SourceFile(path, text)
    map_found: dict[str, Any] = {}
    map_seconds: dict[str, float] = {}
    for rule in list_rule:
        started = time.perf_counter()
        if found := rule.inspect(file):
            map_found[rule.id] = found
        map_seconds[rule.id] = time.perf_counter() - started
    return map_found, map_seconds


def _inspect_job(root: Path, job: tuple[str, tuple[str, ...]]) -> list[tuple[str, dict[str, Any], dict[str, float]]]:
    """풀의 자식이 도는 일 하나(피클하려고 모듈 최상위에 둔다)."""
    path, rule_ids = job
    map_rule = find_rules(root)
    return [(path, *inspect_file(root, path, [map_rule[rule_id] for rule_id in rule_ids]))]


def inspect_files(root: Path, map_scope: Mapping[LintRule, LintScope]) -> tuple[dict[str, dict[str, Any]], collections.Counter[str]]:
    """
    규칙마다의 범위에서 고른 파일을 파일마다 한 번씩 본다 — (규칙 → 경로 순의 찾은 것, 규칙 → 초의 합).
    저장소 전체 범위의 캐시 규칙(`caches_inspect`)은 내용 키가 같은 파일의 결과를 저장(`ResultStore`)에서 꺼내고 나머지만 본다.
    """
    map_store = {rule.id: ResultStore(get_cache_root(root) / f"inspect-{rule.id}", rule.result_version) for rule, scope in map_scope.items() if scope.whole_repo and rule.caches_inspect}
    map_job: dict[str, list[str]] = {}
    map_found: dict[str, dict[str, Any]] = {rule.id: {} for rule in map_scope}
    for rule, scope in map_scope.items():
        store = map_store.get(rule.id)
        for path in scope.list_file:
            if not rule.selects(path):
                continue
            key = get_working_tree_key(root, path) if store is not None else None
            cached = store.find(path, key) if key is not None else None
            if cached is None:
                map_job.setdefault(path, []).append(rule.id)
            elif cached[0]:
                map_found[rule.id][path] = cached[0]
    seconds: collections.Counter[str] = collections.Counter()
    for path, found, file_seconds in flat_map_in_interpreters(functools.partial(_inspect_job, root), [(path, tuple(map_job[path])) for path in sorted(map_job)]):
        for rule_id in map_job[path]:
            if rule_id in found:
                map_found[rule_id][path] = found[rule_id]
            if rule_id in map_store and (key := get_working_tree_key(root, path)) is not None:
                map_store[rule_id].record(path, key, found.get(rule_id))
        seconds.update(file_seconds)
    for store in map_store.values():
        store.save()
    return {rule_id: dict(sorted(found.items())) for rule_id, found in map_found.items()}, seconds


def find_orphan_tables(root: Path) -> list[Problem]:
    """표 폴더(`TABLE_FOLDER`)의 표마다 그것을 읽는 규칙이 꼭 하나인지 — 주인 없는 표는 아무도 읽지 않는 낡은 데이터이고, 둘이 읽으면 규칙 id 하나에 표 하나가 깨진다."""
    map_owner: dict[str, list[str]] = collections.defaultdict(list)
    for rule in find_rules(root).values():
        for table in rule.list_tables():
            map_owner[table].append(rule.id)
    list_problem: list[Problem] = []
    for path in sorted((root / TABLE_FOLDER).glob("*.json")):
        relative = path.relative_to(root).as_posix()
        owners = map_owner.get(relative, [])
        if len(owners) != 1:
            list_problem.append(Problem(f"이 표를 읽는 규칙이 {len(owners)} 개다({', '.join(owners) or '없음'}) — 규칙의 tables 로 하나에 붙이거나 지운다", relative))
    list_problem += [Problem(f"규칙 {', '.join(owners)} 의 표가 없다", table)
                     for table, owners in sorted(map_owner.items()) if table.startswith(TABLE_FOLDER) and not (root / table).is_file()]
    return list_problem


def format_rules(root: Path) -> str:
    """`lint --list` 가 찍는 표 — 갈래 · id · 막는 것 · 예외 파일."""
    list_line: list[str] = []
    group = ""
    for rule in find_rules(root).values():
        if rule.id in COMMAND_RULES:
            continue
        if rule.group != group:
            group = rule.group
            list_line.append(f"\n[{group}]")
        suffix = f"  ({rule.describe_tables()})" if rule.describe_tables() else ""
        list_line.append(f"  {rule.id:<22} {rule.blocks}{suffix}")
        list_line.append(f"  {'':<22} 왜 린트: {rule.why_not_type}")
    return "\n".join(list_line)
