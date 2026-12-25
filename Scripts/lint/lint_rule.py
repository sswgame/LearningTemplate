"""
Scripts/lint/lint_rule.py

린트 규칙의 기반 — 규칙 하나 = `LintRule` 하위 클래스 하나 = `rules/<규칙>/` 폴더 하나(+ 표). 폴더를 더하면 규칙이 생기고 지우면 사라진다(clang-tidy 의 check 등록과 같은 자리).

린트는 형식 · 빌드로 막지 못하는 틈에만 둔다(CLAUDE.md 원칙 1). 규칙을 더하기 전에 형식 · API · 빌드 경계(`Config/Build/Layers/*.toml` 의 층
`#error` 가드)로 막을 수 없는지 먼저 본다 — `why_not_type` 을 한 줄로 채우지 못하면 린트가 아니다.

도는 길은 둘로 나뉜다(맵 · 리듀스):
- `inspect(file)` 은 파일 하나만 보고 찾은 것(피클할 수 있는 값)을 돌려준다. 파일마다 한 번 읽고 한 번 지운 글(`SourceFile.code`)을 고른 규칙 모두가 나눠 쓰고,
  저장소 전체면 프로세스 풀이 파일을 나눠 맡는다(`inspect_files`). 예전에는 규칙마다 저장소를 돌아, 글 캐시보다 파일이 많은 `--all` 은 같은 파일을 규칙 수만큼 다시 읽고 지웠다.
- `evaluate(scope, found)` 는 모은 것으로 위반 줄을 낸다 — 예외 표 · 기준선 · 여러 파일의 관계. `inspect` 를 쓰지 않는 규칙(경로만 보는 것, 색인 `index_cache` 로 저장소 전체를
  보는 것)은 `evaluate` 만 쓴다.
"""

from __future__ import annotations

import abc
import collections
import functools
import hashlib
import importlib
import json
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Iterable, Mapping, Sequence

from common.cpp_text import blank_preprocessor, strip_comments_and_strings
from common.project_paths import is_test_path
from common.script_command import CommandError
from lint.lint_scope import LintScope, list_repo_files, make_file_scope, make_whole_scope, read_parent_texts, read_text
from lint.module_imports import get_module_file, list_imported_module_files
from common.parallel import flat_map_in_processes
from lint.index_cache import ResultStore, digest_file, get_working_tree_key, remember_result
from lint.rule_tables import RULE_FOLDER, TABLE_FOLDER, Baseline, ExceptionTable, get_table_path, read_rule_table

RULES_FOLDER = Path(__file__).resolve().parent / "rules"   # 규칙마다 폴더(규칙 · 그 규칙만 쓰는 도우미 · 표). 함께 쓰는 도우미 · 명령은 lint/ 에 남는다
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

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[str]:
        raise NotImplementedError(f"{self.id}.{self.key}: evaluate 를 채운다")

    def self_check(self) -> None:
        """갈래의 자체 검사(assert)."""

    def load_exceptions(self, *sections: str) -> ExceptionTable:
        return self.rule.load_exceptions(*sections)

    def remember(self, scope: LintScope, list_input: Sequence[object], evaluate: Callable[[], list[Any]]) -> list[Any]:
        """이 갈래의 판정을 입력 지문으로 기억한다(`LintRule.remember`)."""
        return self.rule.remember(scope, self.key, list_input, evaluate)

    def read_table(self, kind: str = "") -> dict:
        return self.rule.read_table(kind)


class LintRule(abc.ABC):
    id: str             # `py -3 -m Scripts lint <id>`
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
    baseline_comment: str = ""               # 기준선(`tables` 의 `Baseline`)을 처음 만들 때의 머리 글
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

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[str]:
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

    def read_table(self, kind: str = "") -> dict:
        return read_rule_table(self.root, self.id, kind)

    def get_table(self, kind: str = "") -> str:
        return get_table_path(self.id, kind)

    def remember(self, scope: LintScope, part: str, list_input: Sequence[object], evaluate: Callable[[], list[Any]]) -> list[Any]:
        """
        저장소 전체의 사실로 내는 판정 @p evaluate 를 입력 지문으로 기억한다(`index_cache.remember_result`) — 커밋 훅이 include 그래프 · 호출 범위 판정을 커밋마다 되풀이하지 않는다.
        @p list_input 은 판정이 읽는 것의 지문이다(요약 지문 `Facts.digest` · 저장소 목록 `get_repo_digest` · 기준선 글). 규칙의 판(`result_version` — 규칙 코드와
        기준선 밖 표)은 늘 열쇠에 든다. git 의 무시 목록처럼 지문을 낼 수 없는 입력은 @p evaluate 밖에서 읽는다. 저장소 전체 실행은 기억을 쓰지 않는다 —
        @p list_input 이 빠뜨린 입력이 있어도 묶음 검증에서 드러난다. 결과는 JSON 으로 두므로 튜플은 기억에서 꺼내면 리스트다.
        """
        if scope.whole_repo or not scope.remembers:
            return evaluate()
        return remember_result(self.root, f"{self.id}-{part}" if part else self.id, (self.result_version, *list_input), evaluate)

    def list_problems(self, scope: LintScope) -> list[str]:
        """이 규칙 하나만 — 단독 실행의 길."""
        found, _ = inspect_files(self.root, {self: scope})
        return self.evaluate(scope, found[self.id])

    def describe_tables(self) -> str:
        """`--list` · 실패 줄이 찍는 표."""
        return " · ".join([*(self.get_table(kind) for kind in self.tables), *([self.exceptions] if self.exceptions else [])])

    def list_tables(self) -> list[str]:
        """규칙이 읽는 표 — 린트 표, 예외 파일과 입력 표(파일 · 폴더)."""
        return [*(self.get_table(kind) for kind in self.tables), *([self.exceptions.split()[0]] if self.exceptions else []), *self.inputs]

    @functools.cached_property
    def result_version(self) -> str:
        """`inspect` 결과 캐시의 판 — 파이썬 판, 규칙 모듈의 import 닫힘(`SourceFile` 을 짓는 `lint_rule` · `cpp_text` 포함), 기준선 밖 표와 `result_inputs` 의 바이트. 판정 기억(`remember`)의 열쇠에도 든다."""
        baseline = self.get_table("Baseline")
        list_input = sorted({*list_imported_module_files(type(self).__module__), *(table for table in self.list_tables() if table != baseline), *self.result_inputs})
        digest = hashlib.sha1(sys.version.encode("utf-8"))
        for relative in list_input:
            path = self.root / relative
            for file in sorted(path.rglob("*")) if path.is_dir() else [path]:
                digest.update(f"\0{file.relative_to(self.root).as_posix()}\0".encode("utf-8"))
                digest.update(digest_file(file) if file.is_file() else b"-")
        return digest.hexdigest()

    def list_own_inputs(self) -> list[str]:
        """스테이지에 있으면 이 규칙을 저장소 전체로 돌릴 파일 · 폴더 — 규칙 모듈, 이 규칙만 import 하는 도우미, 표."""
        module = type(self).__module__
        map_user_count = _count_module_users()
        return [*(path for path in list_imported_module_files(module) if path == get_module_file(module) or map_user_count[path] == 1), *self.list_tables()]

    def list_inputs(self) -> list[str]:
        """스테이지에 있으면 이 규칙의 자체 검사를 돌릴 파일 · 폴더 — 규칙 모듈과 그것이 import 하는 모든 모듈, 표."""
        return [*list_imported_module_files(type(self).__module__), *self.list_tables()]

    # 모듈은 모두 Scripts/ 아래다. 스테이지에 Scripts/ 가 없으면 import 분석(규칙 모듈 AST, 약 300 ms)을 하지 않고 표만 본다 — 커밋 훅이 이 둘로만 묻는다.
    def touches_own_inputs(self, scope: LintScope) -> bool:
        return scope.touches(roots=self.list_tables()) or (scope.touches(roots=("Scripts/",)) and scope.touches(roots=self.list_own_inputs()))

    def touches_inputs(self, scope: LintScope) -> bool:
        return scope.touches(roots=self.list_tables()) or (scope.touches(roots=("Scripts/",)) and scope.touches(roots=self.list_inputs()))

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
        set_repo = set(list_repo_files(self.root))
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
        """스테이지에 있는 자기 입력(`list_own_inputs`)이 바꾸는 판정의 파일 — 규칙 모듈이 바뀌었거나 줄 단위로 가를 수 없는 표가 바뀌었으면 None(저장소 전체)."""
        list_table = self.list_tables()
        if scope.touches(roots=("Scripts/",)) and scope.touches(roots=[path for path in self.list_own_inputs() if path not in list_table]):
            return None
        list_path: list[str] = []
        for table in list_table:
            if scope.touches(roots=(table,)):
                list_reach = self.find_table_reach(table)
                if list_reach is None:
                    return None
                list_path += list_reach
        return list_path


def import_rule_classes(list_module: Sequence[str]) -> list[type[LintRule]]:
    """
    규칙 모듈마다 import 해 그 모듈이 정의한 `LintRule` 하위 클래스를 모은다. 하나가 아닌 모듈은 멈춘다(규칙 하나 = 파일 하나).
    글 모양(`(LintRule):`)으로 고르면 `class X(lint_rule.LintRule):` · 규칙을 물려받은 클래스가 조용히 빠진다 — 모듈 속성의 형식으로 본다.
    """
    list_rule_class: list[type[LintRule]] = []
    list_bad: list[str] = []
    for module_name in list_module:
        module = importlib.import_module(module_name)
        list_class = [value for value in vars(module).values()
                      if isinstance(value, type) and issubclass(value, LintRule) and value.__module__ == module_name]
        if len(list_class) != 1:
            list_bad.append(f"{module_name}({len(list_class)} 개)")
        list_rule_class += list_class
    if list_bad:
        sys.exit(f"[lint] 규칙 모듈은 LintRule 하위 클래스를 하나 둔다(도우미는 다른 파일에 둔다): {', '.join(list_bad)}")
    return list_rule_class


@functools.cache
def find_rules(root: Path) -> dict[str, LintRule]:
    """id → 규칙. `Scripts/lint/rules/<폴더>/<폴더>.py` 의 `LintRule` 하위 클래스를 모은다(차례는 갈래 · id). 갈래가 표에 없거나 id 가 폴더 이름과 다르면 멈춘다."""
    list_folder = sorted(path.stem for path in RULES_FOLDER.glob("*/*.py") if path.stem == path.parent.name)
    list_rule = [rule_class(root) for rule_class in import_rule_classes([f"lint.rules.{name}.{name}" for name in list_folder])]
    list_bad = [rule.id for rule in list_rule if rule.group not in GROUPS]
    # 표 경로는 id 로 짓는다(`get_table_path`) — id 가 폴더와 다르면 남의 폴더를 읽는다. 폴더 이름이 겹치지 않으니 id 도 겹치지 않는다.
    list_bad += [rule.id for rule in list_rule if type(rule).__module__.rsplit(".", 1)[1] != rule.id.replace("-", "_")]
    if list_bad:
        sys.exit(f"[lint] 규칙 {', '.join(list_bad)}: 갈래가 {' · '.join(GROUPS)} 밖이거나 id 가 폴더 이름과 다르다")
    return {rule.id: rule for rule in sorted(list_rule, key=lambda rule: (GROUPS.index(rule.group), rule.id))}


@functools.cache
def _count_module_users() -> collections.Counter[str]:
    """모듈 파일마다 그것을 (거쳐서라도) import 하는 규칙 수 — 1 이면 그 규칙의 것, 2 이상이면 함께 쓰는 도우미다."""
    return collections.Counter(path for rule_class in LintRule.__subclasses__() for path in list_imported_module_files(rule_class.__module__))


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
    map_store = {rule.id: ResultStore(root, f"inspect-{rule.id}", rule.result_version) for rule, scope in map_scope.items() if scope.whole_repo and rule.caches_inspect}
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
    for path, found, file_seconds in flat_map_in_processes(functools.partial(_inspect_job, root), [(path, tuple(map_job[path])) for path in sorted(map_job)]):
        for rule_id in map_job[path]:
            if rule_id in found:
                map_found[rule_id][path] = found[rule_id]
            if rule_id in map_store and (key := get_working_tree_key(root, path)) is not None:
                map_store[rule_id].record(path, key, found.get(rule_id))
        seconds.update(file_seconds)
    for store in map_store.values():
        store.save()
    return {rule_id: dict(sorted(found.items())) for rule_id, found in map_found.items()}, seconds


def find_orphan_tables(root: Path) -> list[str]:
    """`Config/Lint/` · 규칙 폴더의 표마다 그것을 읽는 규칙이 꼭 하나인지 — 주인 없는 표는 아무도 읽지 않는 낡은 데이터이고, 둘이 읽으면 규칙 id 하나에 표 하나가 깨진다."""
    map_owner: dict[str, list[str]] = collections.defaultdict(list)
    for rule in find_rules(root).values():
        for table in rule.list_tables():
            map_owner[table].append(rule.id)
    list_problem: list[str] = []
    for path in sorted([*(root / TABLE_FOLDER).glob("*.json"), *(root / RULE_FOLDER).glob("*/*.json")]):
        relative = path.relative_to(root).as_posix()
        owners = map_owner.get(relative, [])
        if len(owners) != 1:
            list_problem.append(f"{relative}: 이 표를 읽는 규칙이 {len(owners)} 개다({', '.join(owners) or '없음'}) — 규칙의 tables 로 하나에 붙이거나 지운다")
    list_problem += [f"{table}: 규칙 {', '.join(owners)} 의 표가 없다"
                     for table, owners in sorted(map_owner.items()) if table.startswith((TABLE_FOLDER, RULE_FOLDER)) and not (root / table).is_file()]
    return list_problem


def format_rules(root: Path) -> str:
    """`lint --list` 가 찍는 표 — 갈래 · id · 막는 것 · 예외 파일."""
    list_line: list[str] = []
    group = ""
    for rule in find_rules(root).values():
        if rule.group != group:
            group = rule.group
            list_line.append(f"\n[{group}]")
        suffix = f"  ({rule.describe_tables()})" if rule.describe_tables() else ""
        list_line.append(f"  {rule.id:<22} {rule.blocks}{suffix}")
        list_line.append(f"  {'':<22} 왜 린트: {rule.why_not_type}")
    return "\n".join(list_line)
