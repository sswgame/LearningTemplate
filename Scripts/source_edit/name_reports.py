"""
Scripts/source_edit/name_reports.py

이름 검토용 보고 — 저장소의 모든 이름을 낱말로 세거나 규칙과 견줘 개명 표로 내기(`naming-census`), 묶음이 새로 들인 API 이름 모으기(`new-api-names`).
"""

from __future__ import annotations

import argparse
import json
import re
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

from common.command_output import Problem, output
from common.git import run_git_or_raise, search_tracked_files
from common.project_paths import SOURCE_FOLDER
from common.repo_index import list_repo_files, make_whole_scope
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from lint.source_facts import DECLARATION_TYPES, is_external_name, iterate_names, split_lower_words, split_words
from lint.lint_rule import read_rule_table
from source_edit.name_audit import audit_names, write_audit


# ------------------------------------------------------------------------------
# `Source` 의 모든 선언 이름(`NamingCensusCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


def make_census(list_name: Iterable[tuple[str, str, str]]) -> dict[str, dict[str, tuple[str, str]]]:
    """(종류, 이름, 파일) → 낱말 → 이름 → (종류, 첫 파일)."""
    census: dict[str, dict[str, tuple[str, str]]] = defaultdict(dict)
    for category, name, path in list_name:
        for word in split_lower_words(name, category):
            census[word].setdefault(name, (category, path))
    return census


def count_concepts(census: dict[str, dict[str, tuple[str, str]]], concepts: dict) -> list[tuple[str, str, str, list[str]]]:
    """(개념, 고른 낱말, 동의어, 그 동의어가 든 이름) — 한 낱말 동의어는 그 낱말의 이름, 여러 낱말(`LiveReload`)은 낱말이 이어 나오는 이름.""" # keep-old-name
    map_name_words: dict[str, list[str]] | None = None   # 이름 → 낮춘 낱말. 여러 낱말 동의어가 처음 나올 때 한 번만 쪼갠다(동의어마다 쪼개면 이름 수 × 동의어 수다)
    list_row: list[tuple[str, str, str, list[str]]] = []
    for concept, entry in concepts.items():
        for synonym in entry["synonyms"]:
            words = [word.lower() for word in split_words(synonym)]
            if len(words) == 1:
                names = sorted(census.get(words[0], {}))
            else:
                if map_name_words is None:
                    map_name_words = {name: [word.lower() for word in split_words(name)] for names in census.values() for name in names}
                names = sorted(name for name, lowered in map_name_words.items()
                               if any(lowered[index:index + len(words)] == words for index in range(len(lowered))))
            list_row.append((concept, entry["word"], synonym, names))
    return list_row


def _write_census(out_dir: Path, census: dict[str, dict[str, tuple[str, str]]], table: dict) -> int:
    word_class = {word: "a" for word in table["_words"]["a"]} | {word: "b" for word in table["_words"]["b"]} | {word: "scoped" for word in table["_scopedWords"]}
    externals = [re.compile(pattern) for pattern in table["_externalPatterns"]]
    out_dir.mkdir(parents=True, exist_ok=True)
    lines = ["word\tclass\tnames\t" + "\t".join(DECLARATION_TYPES) + "\texternal\tsamples\tsampleFile"]
    for word in sorted(census, key=lambda key: (-len(census[key]), key)):
        names = census[word]
        per_type = {category: 0 for category in DECLARATION_TYPES}
        for category, _ in names.values():
            per_type[category] += 1
        external = sum(1 for name in names if is_external_name(name, externals))
        samples = sorted(names, key=len)[:4]
        lines.append(f"{word}\t{word_class.get(word, 'c')}\t{len(names)}\t" + "\t".join(str(per_type[category]) for category in DECLARATION_TYPES)
                     + f"\t{external}\t{' '.join(samples)}\t{names[samples[0]][1]}")
    (out_dir / "words.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    data = {word: {name: list(where) for name, where in sorted(names.items())} for word, names in sorted(census.items())}
    (out_dir / "words.json").write_text(json.dumps(data, ensure_ascii=False, indent=0), encoding="utf-8", newline="\n")
    concept_lines = ["concept\tword\tsynonym\tnames\tsamples"] + [f"{concept}\t{word}\t{synonym}\t{len(names)}\t{' '.join(sorted(names, key=len)[:4])}"
                                                                for concept, word, synonym, names in count_concepts(census, table["_concepts"])]
    (out_dir / "concepts.tsv").write_text("\n".join(concept_lines) + "\n", encoding="utf-8", newline="\n")
    return len(census)


class NamingCensusCommand(Command):
    """
    `Source` 의 모든 선언 이름(형식 · 열거자 · 별칭 · 함수 · 멤버 · 상수 · 변수 · 매크로)과 파일 · 폴더 이름을 낱말로 쪼개 낱말마다
    종류별 이름 수 · 대표 이름 · 대표 파일을 낸다 — 이름 점검을 눈에 띈 것이 아니라 전수로 하려고 쓴다(`walk` · `aim` 이 멤버 · 파일 이름 가운데로 새어 들었다).
    쪼개기와 선언 모으기는 `lint/rules/naming_rules.py` 와 같은 함수다(린트의 `_words` 판정과 같은 낱말을 센다).

    `py -3 -m Scripts naming-census --out <폴더> [--only-unknown]`
    - `words.tsv`  : 낱말 · 표 분류(a 업계 · b 게임 · scoped 경로 한정 · c 표에 없음) · 이름 수 · 종류별 수 · 바깥 이름 수 · 대표 이름 · 대표 파일
    - `words.json` : 낱말 → 이름 → [종류, 첫 파일] (판정 · 개명 목록을 만들 때 읽는다)
    - `concepts.tsv`: 개념표(`_concepts`)의 개념 · 고른 낱말 · 동의어 · 동의어가 든 이름 수 · 대표 이름 — 수가 기준선보다 늘면 린트(naming-words 기준선)가 멈춘다

    `--audit` 는 C++ 선언(형식 · 함수 · 변수)과 소스 파일 · 폴더 이름을 이름 규칙과 견줘 개명 표를 낸다(`source_edit/name_audit.py`): `violations-*.tsv`(기계가 판정한 위반) · `candidates-<묶음>-*.tsv`(사람이 정할 것) ·
    `summary.tsv`(묶음마다 수와 예). 새 이름 칸을 채워 `rename-symbol --pairs <표>.tsv --dry-run` 으로 넘긴다(파일 · 폴더 줄의 옛 이름은 경로이고 이름 줄과 한 표에 섞는다).
    `--group` · `--paths` 로 거르고 `--rows` 로 표 하나의 줄 수를 정한다.
    """

    name = "naming-census"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--out", required=True, help="결과 폴더(words.tsv · words.json · concepts.tsv, --audit 면 개명 표)")
        parser.add_argument("--audit", action="store_true", help="낱말을 세는 대신 이름 규칙을 어긴 선언 · 파일 · 폴더와 사람이 정할 후보를 개명 표로 낸다")
        parser.add_argument("--group", action="append", default=[], help="이 말로 시작하는 묶음만(type-prefix · verb · suffix · file · folder …, 되풀이 가능)")
        parser.add_argument("--paths", action="append", default=[], help="이 폴더 · 파일에서 선언한 이름과 그 아래 파일 · 폴더 이름만(되풀이 가능)")
        parser.add_argument("--rows", type=int, default=400, help="표 하나의 줄 수(기본 400)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        project_root = context.root
        if args.audit:
            return self._audit(project_root, args)
        census = make_census(iterate_names(project_root, make_whole_scope(project_root)))
        count = _write_census(Path(args.out), census, read_rule_table(project_root, "naming-words"))
        output.add_summary(f"낱말 {count}개 → {args.out}")
        return ExitCode.PASSED

    def _audit(self, project_root: Path, args: argparse.Namespace) -> int:
        if args.rows < 1:
            self.parser.error("--rows 는 1 이상이다")
        list_row = audit_names(project_root, list_repo_files(project_root), args.paths, args.group, read_rule_table(project_root, "naming-words")["_predicateWords"])
        out_dir = Path(args.out)
        for stem, count, file_count in write_audit(out_dir, list_row, args.rows):
            output.data(f"{stem}: {count} 줄, 표 {file_count} 개")
        output.add_summary(f"묶음마다 수와 예: {(out_dir / 'summary.tsv').as_posix()}")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 묶음이 새로 들인 함수 이름(`ApiDiffCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


DECLARATION = re.compile(r"^\+\s*(?:\[\[nodiscard\]\]\s*)?(?:(?:static|virtual|inline|constexpr|explicit|SW_\w+)\s+)*[\w:<>,\s\*&]+?\b([a-z][A-Za-z0-9]*)\s*\([^;{]*\)\s*(?:const\s*)?(?:(?:override|final|noexcept)\s*)*(?:=\s*0\s*)?[;{]")
MEMBER = re.compile(r"^\+\s*(?:(?:static|inline|constexpr|mutable|const)\s+)*[\w:<>,\*&\s]+?[\s\*&>](_[A-Za-z]\w*)\s*(?:\{[^;]*\}|=[^;]*)?;")
REGISTRATION = re.compile(r'^\+(?!\s*#\s*define).*?\bSW_[A-Z0-9_]+\(\s*\w+\s*,\s*"([^"]+)"')
CONFIG_KEY = re.compile(r'^\+\s*"(_\w+)"\s*:')
#: .cpp 안의 리플렉션 형식(`<이름>.cpp.gen.inl`)은 헤더 없이 이름을 밖(데이터 · 스크립트)에 낸다 — 바로 앞 줄이 이 표식인 멤버 · 함수만 그 이름이다
#: (.cpp 의 다른 선언 · 대입 줄은 바깥 이름이 아니다). 칸 없는 상태 선언(`PROPERTY( NoSave )` · `PROPERTY( CustomSave )`, `cpp_text.STATE_ONLY_PROPERTY`)은 이름을 내지 않는다.
REFLECTED_MARK = re.compile(r"^\+\s*(PROPERTY|FUNCTION)\s*\((?!\s*(?:NoSave|CustomSave)\s*\))")
CALL_LIKE = re.compile(r"\b([a-z][A-Za-z0-9]*)\s*\(")
REMOVED_WORD = re.compile(r'\b_?[A-Za-z]\w*|"[^"]+"')
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "static_cast", "decltype", "alignof", "catch"}
PER_FILE_TYPE = {"member", "config"}   # 같은 파일 안에서만 겹친다(다른 형식의 `_count` 는 겹침이 아니다)


@dataclass(frozen=True)
class NewName:
    """diff 가 새로 더한 이름 하나 — 종류(function · member · registration · config), 이름, 처음 보인 파일."""
    _category: str
    _name: str
    _path: str

    def get_overlap_key(self) -> tuple[str, str, str]:
        return (self._category, self._name, self._path if self._category in PER_FILE_TYPE else "")


def parse_new_names(diff: str) -> list[NewName]:
    """통합 diff 글에서 더한 이름을 모은다. 지운 줄에 있던 이름(옮기거나 고친 것)은 뺀다 — 함수는 헤더에서 지운 호출 모양만 본다."""
    list_removed: set[str] = set()
    list_removed_function: set[str] = set()
    added: dict[tuple[str, str, str], NewName] = {}
    path = ""
    old_path = ""
    previous_mark = ""   # 바로 앞에 더한 줄의 리플렉션 표식(PROPERTY · FUNCTION) — .cpp 의 리플렉션 칸 · 함수를 고른다
    for line in diff.splitlines():
        if line.startswith("+++ "):
            path = line[6:]
            previous_mark = ""
            continue
        if line.startswith("--- "):
            old_path = line[6:]   # 지운 파일은 `+++ /dev/null` 이라 지운 줄의 종류는 옛 경로로 본다
            continue
        if line.startswith("-"):
            list_removed.update(word.strip('"') for word in REMOVED_WORD.findall(line))
            if old_path.endswith(".h"):
                list_removed_function.update(CALL_LIKE.findall(line))
            previous_mark = ""
            continue
        if not line.startswith("+"):
            previous_mark = ""
            continue
        list_found: list[tuple[str, str]] = []
        mark = previous_mark
        mark_match = REFLECTED_MARK.match(line)
        previous_mark = mark_match.group(1) if mark_match else ""
        if path.endswith(".json"):
            list_found += [("config", match) for match in CONFIG_KEY.findall(line)]
        else:
            list_found += [("registration", match) for match in REGISTRATION.findall(line)]
            if path.endswith(".h"):
                declaration = DECLARATION.match(line)
                if declaration and declaration.group(1) not in KEYWORDS:
                    list_found.append(("function", declaration.group(1)))
                member = MEMBER.match(line)
                if member:
                    list_found.append(("member", member.group(1)))
            elif path.endswith(".cpp") and mark:
                declaration = DECLARATION.match(line) if mark == "FUNCTION" else None
                member = MEMBER.match(line) if mark == "PROPERTY" else None
                if declaration and declaration.group(1) not in KEYWORDS:
                    list_found.append(("function", declaration.group(1)))
                if member:
                    list_found.append(("member", member.group(1)))
        for category, name in list_found:
            new_name = NewName(category, name, path)
            added.setdefault(new_name.get_overlap_key(), new_name)
    return [new_name for new_name in added.values() if new_name._name not in (list_removed_function if new_name._category == "function" else list_removed)]


def _collect_new_names(project_root: Path, base: str, ref: str | None) -> list[NewName]:
    """@p base 에서 @p ref(없으면 작업 트리)까지 소스 · Config 에 더한 이름."""
    diff_range = [base] if ref is None else [f"{base}...{ref}"]
    return parse_new_names(run_git_or_raise(["diff", *diff_range, "--", "Source/*.h", "Source/*.cpp", "Config/*.json"], cwd=project_root))


def find_overlaps(map_ref_names: dict[str, list[NewName]]) -> dict[tuple[str, str, str], list[tuple[str, str]]]:
    """두 갈래 이상이 새로 더한 같은 이름 → [(갈래, 파일) …]."""
    map_owner: dict[tuple[str, str, str], list[tuple[str, str]]] = {}
    for ref, list_name in map_ref_names.items():
        for new_name in list_name:
            map_owner.setdefault(new_name.get_overlap_key(), []).append((ref, new_name._path))
    return {key: owners for key, owners in map_owner.items() if len({ref for ref, _ in owners}) >= 2}


def _collect_existing_names(project_root: Path, base: str) -> set[str]:
    text = search_tracked_files(project_root, "-ohE", r"\b[a-z][A-Za-z0-9]*\s*\(", base, "--", SOURCE_FOLDER)
    return {re.sub(r"^[^:]*:", "", line).split("(")[0].strip() for line in text.splitlines()}


class ApiDiffCommand(Command):
    """
    묶음이 새로 들인 함수 이름(헤더 선언과 .cpp 안 리플렉션 형식의 PROPERTY · FUNCTION)을 모아 사람이 검토할 목록으로 내고, 두 갈래 이상이 같은 이름을 새로 더했으면 따로 낸다 — 통합 때 `code-review-and-quality` 와 함께 본다.

    왜 게이트가 아니라 목록인가. `naming-words` 는 함수의 앞 단어(동사)만 표와 대조한다. `allowsOneMore` · `finishGraceFind` 처럼 동사는 흔하고
    이름 전체가 무엇을 하는지 말하지 않는 것은 낱말 표로 가릴 수 없다(`Peak` · `Extra` 는 업계에서도 쓰는 말이라 낱말을 막으면 맞는 이름까지 막힌다,
    2026-11-08). 그래서 기계는 새 이름만 빠짐없이 모으고, 판정(언리얼 · 유니티 · Godot 의 같은 일 이름과 대조)은 통합 담당이 한다. 바꾼 옛 이름은
    이름 이력 표(`Scripts/lint/tables/NamingWordsBannedNames.json`)의 `_bannedNames` 에 올려 다른 브랜치가 되살리지 못하게 한다.

    갈래 사이 겹침. 갈래 여럿이 같은 함수 · 멤버 · 등록 이름(감시 값 · 단계 · 차단 조건 — `SW_…( id, "이름"` 의 이름) · Config 키를 각자 더하면
    병합은 글자 충돌 없이 지나가고 빌드 · 기동에서야 겹침이 드러났다(통합 묶음 5 — `RenderStabilitySample` · `EngineConfig::_renderStability`).
    멤버 · Config 키는 같은 파일 안에서, 함수 · 등록 이름은 저장소 전체에서 같으면 겹침이다. 겹침이 있으면 실패로 끝난다 — 병합 전에 한 갈래로 모은다.

    `py -3 -m Scripts new-api-names --base <묶음 시작 커밋> [브랜치 …]` — 브랜치가 없으면 지금 작업 트리를 본다. 묶음 시작 전에도 있던 함수 이름은 뺀다.
    """

    name = "new-api-names"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--base", required=True, help="묶음 시작 커밋")
        parser.add_argument("refs", nargs="*", help="볼 브랜치(없으면 작업 트리)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        project_root = context.root
        existing = _collect_existing_names(project_root, args.base)
        map_ref_names = {ref or "(작업 트리)": _collect_new_names(project_root, args.base, ref) for ref in args.refs or [None]}
        list_row = sorted({(ref, new_name._path, new_name._name) for ref, list_name in map_ref_names.items() for new_name in list_name
                           if new_name._category == "function" and new_name._name not in existing})
        for ref, where, name in list_row:
            output.data(f"{ref}  {where}  {name}")
        output.add_summary(f"새 함수 이름 {len({row[2] for row in list_row})}개 — 업계 이름과 대조해 검토한다")
        overlaps = find_overlaps(map_ref_names)
        for (category, name, _), owners in sorted(overlaps.items()):
            output.problem(Problem(f"겹침 {category} '{name}': " + ", ".join(f"{ref} ({where})" for ref, where in owners)))
        if overlaps:
            output.add_summary(f"갈래 사이 같은 새 이름 {len(overlaps)}개 — 병합 전에 한 갈래로 모은다")
            return ExitCode.FAILURE
        return ExitCode.PASSED
