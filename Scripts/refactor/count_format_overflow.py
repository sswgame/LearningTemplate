#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/refactor/count_format_overflow.py

길이를 모르는 글을 넘치면 멈추는 고정 버퍼 서식(`fixed_string::assignFormat`)에 쓰는 자리를 세고, 표시 · 로그 · 보고 글 자리를 자르는 이름으로 옮긴다.

분류는 컴파일러가 본 인자 형식이다. `assignFormat` 은 길이를 형식만으로 아는 인자(수 · 열거 · 글자 상수, `FormatString::isKnownLengthArgument`)만 받고
`fixed_string` 에는 `appendFormat` 이 없다(앞 글 길이가 데이터라 이어 붙이기는 늘 길이를 모른다). 그래서 clang-cl `-fsyntax-only` 오류 자리가 곧 길이를 모르는 자리다.

  no matching member function for call to 'assignFormat'          → 모름(인자 형식은 뒤 note 의 [with Args = <…>])
  no member named 'appendFormat' in 'sw::basic_fixed_string<…>'   → 모름

오류가 나지 않은 `assignFormat` 자리는 앎이다. 모름은 쓰임으로 다시 가른다.
  (a) 넘치면 안 되는 글(키 · 경로 · 와이어 글): 손으로 `tryAssignFormat` 결과를 처리하거나 `StringBuilder` 로 옮긴다. `--keep 경로:줄` 로 남긴다.
  (b) 표시 · 로그 · 보고 글: `--write` 가 `assignFormatTruncated` · `appendFormatTruncated`(잘라 표지를 붙인다)로 바꾼다.
TU 는 Windows Release 컴파일 DB 의 것이다(`syntax` 명령과 같은 명령 · 가드). 그 구성이 짓지 않는 파일의 자리는 "보지 못함" 으로 따로 낸다.

  py -3 -m Scripts count-format-overflow                              # 컴파일해 세고 결과를 --census 파일에 쓴다
  py -3 -m Scripts count-format-overflow --reuse --list               # 지난 결과로 모름 · 보지 못함 자리를 하나씩 찍는다
  py -3 -m Scripts count-format-overflow --reuse --write --keep A.cpp:12 …   # 모름 가운데 --keep 이 아닌 자리를 (b) 이름으로 바꾼다
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import tempfile
from dataclasses import asdict, dataclass, field, replace
from pathlib import Path

from common.script_command import Command, CommandError, ScriptContext
from common.compile_database import BUILT_CXX_FOLDERS, HEADER_EXTENSIONS, SOURCE_EXTENSIONS, lower_priority, read_database
from common.cpp_text import strip_comments_and_strings
from common.exit_code import ExitCode
from common.parallel import map_in_threads
from common.project_constants import RELEASE_PRESET
from common.run_process import run_process
from common.verify_config import MemoryAdmission
from refactor.convert_format_calls import find_close
from verify.cpp_syntax_check import (CONFIG_HEADER_FOLDER_NAME, SyntaxUnit, add_first_include, find_including_sources, get_tree_guard_dir, has_target_rule_change, make_include_index,
                           make_units, split_command, write_tree_config_headers, write_tree_guards)

CALL = re.compile(r"(?:\.|->)\s*(?P<method>assignFormat|appendFormat)\s*\(")
DIAGNOSTIC = re.compile(r"^(?P<path>.+?)\((?P<line>\d+),\d+\): (?P<level>fatal error|error|note): (?P<message>.*)$")
ASSIGN_ERROR = "no matching member function for call to 'assignFormat'"
APPEND_ERROR = re.compile(r"^no member named 'appendFormat' in '(?:const )?sw::basic_fixed_string<")
ARGUMENT_TYPES = re.compile(r"\[with Args = <(?P<types>.*)>\]")
TRUNCATED_NAME = {"assignFormat": "assignFormatTruncated", "appendFormat": "appendFormatTruncated"}
KNOWN, UNKNOWN, UNSEEN, OTHER = "앎", "모름", "보지 못함", "fixed_string 아님"
DEFAULT_JOBS = 6


@dataclass
class CallSite:
    """서식 호출 한 자리 — @p path 는 저장소 기준 `/` 경로, @p line 은 이름 낱말의 줄(1 부터)."""

    path: str
    line: int
    method: str
    text: str
    kind: str = ""
    types: str = ""


@dataclass
class Census:
    """한 번 센 결과 — 자리 목록과 짝 없는 진단(매크로 펼침 등), 다른 오류로 진 TU."""

    list_site: list[CallSite] = field(default_factory=list)
    list_unmatched: list[str] = field(default_factory=list)
    list_broken_unit: list[str] = field(default_factory=list)


def find_call_sites(relative: str, text: str) -> list[CallSite]:
    """@p text 의 `.assignFormat(` · `->appendFormat(` 꼴 호출. 주석 · 글자 상수 안은 뺀다. @p text 는 서식 인자까지 담아 둔다."""
    code = strip_comments_and_strings(text)
    list_site: list[CallSite] = []
    for match in CALL.finditer(code):
        start = text.rfind("\n", 0, match.start()) + 1
        try:
            end = find_close(text, match.end() - 1) + 1
        except (ValueError, IndexError):
            end = text.find("\n", match.end())
        call = " ".join(text[start:end].split())
        list_site.append(CallSite(relative, code.count("\n", 0, match.start("method")) + 1, match.group("method"), call))
    return list_site


def parse_diagnostics(output: str, tree_root: Path) -> tuple[dict[tuple[str, int], tuple[str, str]], list[str]]:
    """clang-cl 출력에서 (경로, 줄) → (메서드, 인자 형식) 과, 이 분류와 상관없는 오류 줄. 경로는 @p tree_root 기준 소문자 `/` 경로이고 밖이면 그대로다."""
    root = tree_root.resolve().as_posix().lower() + "/"
    map_found: dict[tuple[str, int], tuple[str, str]] = {}
    list_other: list[str] = []
    last_key: tuple[str, int] | None = None
    for line in output.splitlines():
        match = DIAGNOSTIC.match(line.strip())
        if match is None:
            continue
        message = match.group("message")
        if match.group("level") == "note":
            types = ARGUMENT_TYPES.search(message)
            if last_key is not None and types is not None and not map_found[last_key][1]:
                map_found[last_key] = (map_found[last_key][0], types.group("types"))
            continue
        path = os.path.normpath(match.group("path")).replace("\\", "/").lower()
        key = (path[len(root):] if path.startswith(root) else path, int(match.group("line")))
        if message == ASSIGN_ERROR:
            map_found.setdefault(key, ("assignFormat", ""))
            last_key = key
        elif APPEND_ERROR.match(message):
            map_found.setdefault(key, ("appendFormat", ""))
            last_key = key
        else:
            list_other.append(line.strip())
            last_key = None
    return map_found, list_other


def classify(list_site: list[CallSite], map_found: dict[tuple[str, int], tuple[str, str]], set_seen: set[str]) -> list[str]:
    """자리마다 분류를 채운다. 돌려주는 것은 자리와 짝짓지 못한 진단(매크로 펼침 · 줄이 다른 호출)이다."""
    set_matched: set[tuple[str, int]] = set()
    for site in list_site:
        key = (site.path.lower(), site.line)
        if key in map_found and map_found[key][0] == site.method:
            site.kind, site.types = UNKNOWN, map_found[key][1]
            set_matched.add(key)
        elif site.path.lower() not in set_seen:
            site.kind = UNSEEN
        else:
            site.kind = KNOWN if site.method == "assignFormat" else OTHER
    return [f"{path}:{line} {method}" for (path, line), (method, _) in map_found.items() if (path, line) not in set_matched]


def rewrite_line(line: str, method: str) -> str:
    """줄 하나의 `.method(` · `->method(` 을 자르는 이름으로 바꾼다. 주석 · 글자 상수 안은 두지 않는다(그런 자리는 고르지 않았다)."""
    return re.sub(rf"((?:\.|->)\s*){method}(\s*\()", rf"\g<1>{TRUNCATED_NAME[method]}\g<2>", line)


def apply_truncated_names(tree_root: Path, list_site: list[CallSite]) -> int:
    """@p list_site(모름 · (b))의 이름을 자르는 이름으로 바꾼다. 줄 끝(CRLF · LF)을 지킨다. 바꾼 자리 수를 돌려준다."""
    map_by_file: dict[str, list[CallSite]] = {}
    for site in list_site:
        map_by_file.setdefault(site.path, []).append(site)
    changed = 0
    for relative, list_file_site in map_by_file.items():
        path = tree_root / relative
        list_line = path.read_bytes().decode("utf-8").split("\n")
        for site in list_file_site:
            index = site.line - 1
            rewritten = rewrite_line(list_line[index], site.method)
            if rewritten == list_line[index]:
                raise CommandError(f"{relative}:{site.line} 에 {site.method} 호출이 없다 — 센 뒤 파일이 바뀌었다(--reuse 없이 다시 센다)")
            list_line[index] = rewritten
            changed += 1
        path.write_bytes("\n".join(list_line).encode("utf-8"))
    return changed


def get_census_path(tree_root: Path) -> Path:
    """트리마다 하나인 결과 파일(시스템 임시 폴더)."""
    return Path(tempfile.gettempdir()) / "sw-format-overflow" / f"{hashlib.sha256(tree_root.resolve().as_posix().lower().encode('utf-8')).hexdigest()[:8]}.json"


class FormatOverflowCommand(Command):
    name = "count-format-overflow"
    help = "길이를 모르는 글을 넘치면 멈추는 fixed_string 서식에 쓰는 자리를 컴파일러 인자 형식으로 세고, --write 로 표시 글 자리를 *Truncated 로 옮긴다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--reuse", action="store_true", help="지난 결과 파일을 읽는다(컴파일하지 않는다)")
        parser.add_argument("--list", action="store_true", help="모름 · 보지 못함 자리를 하나씩 찍는다")
        parser.add_argument("--write", action="store_true", help="모름 자리 가운데 --keep 이 아닌 것을 *Truncated 로 바꾼다")
        parser.add_argument("--keep", nargs="*", default=[], metavar="경로:줄", help="(a) 자리 — 바꾸지 않고 손으로 처리한다")
        parser.add_argument("--jobs", type=int, default=DEFAULT_JOBS, help=f"동시 수 상한(기본 {DEFAULT_JOBS})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        census_path = get_census_path(context.root)
        if args.reuse:
            if not census_path.is_file():
                raise CommandError(f"{census_path} 가 없다 — --reuse 없이 먼저 센다")
            data = json.loads(census_path.read_text(encoding="utf-8"))
            census = Census([CallSite(**item) for item in data["list_site"]], data["list_unmatched"], data["list_broken_unit"])
        else:
            census = self._count(context, args.jobs)
            census_path.parent.mkdir(parents=True, exist_ok=True)
            census_path.write_text(json.dumps({**asdict(census), "list_site": [asdict(site) for site in census.list_site]}, ensure_ascii=False, indent=1), encoding="utf-8")

        set_keep = {item.replace("\\", "/") for item in args.keep}
        list_unknown = [site for site in census.list_site if site.kind == UNKNOWN]
        list_kept = [site for site in list_unknown if f"{site.path}:{site.line}" in set_keep]
        list_unseen = [site for site in census.list_site if site.kind == UNSEEN]
        if args.list:
            for site in [*list_unknown, *list_unseen]:
                mark = "(a) " if site in list_kept else ""
                print(f"[count-format-overflow] {site.kind} {mark}{site.path}:{site.line} {site.text}" + (f"  <{site.types}>" if site.types else ""))
            for line in census.list_unmatched:
                print(f"[count-format-overflow] 짝 없는 진단: {line}")
        for line in census.list_broken_unit:
            print(f"[count-format-overflow] 다른 오류로 진 TU(그 TU 의 자리는 덜 셌을 수 있다): {line}")
        count_assign = sum(site.method == "assignFormat" for site in census.list_site)
        count_known = sum(site.kind == KNOWN for site in census.list_site)
        missing = set_keep - {f"{site.path}:{site.line}" for site in list_unknown}
        if missing:
            raise CommandError(f"--keep 가운데 모름 자리가 아닌 것: {', '.join(sorted(missing))}")
        print(f"[count-format-overflow] assignFormat {count_assign} 곳 — 앎 {count_known} · 모름 {sum(site.method == 'assignFormat' for site in list_unknown)} · 보지 못함 "
              f"{sum(site.method == 'assignFormat' for site in list_unseen)}, fixed_string::appendFormat 모름 {sum(site.method == 'appendFormat' for site in list_unknown)} · "
              f"모름 가운데 (a) {len(list_kept)} · (b) {len(list_unknown) - len(list_kept)}, 짝 없는 진단 {len(census.list_unmatched)}")
        if args.write:
            moved = apply_truncated_names(context.root, [site for site in list_unknown if site not in list_kept])
            print(f"[count-format-overflow] (b) {moved} 곳을 *Truncated 로 옮겼다 — (a) {len(list_kept)} 곳은 손으로 처리한다")
        return ExitCode.PASSED

    @staticmethod
    def _count(context: ScriptContext, jobs: int) -> Census:
        """자리를 글로 찾고, 그 자리를 담은 TU 를 컴파일해 분류한다."""
        tree_root, main_root = context.root, context.main_root
        list_site: list[CallSite] = []
        for folder in BUILT_CXX_FOLDERS:
            for path in sorted((tree_root / folder).rglob("*")):
                if path.suffix.lower() in SOURCE_EXTENSIONS | HEADER_EXTENSIONS | {".inl"} and path.is_file():
                    text = path.read_bytes().decode("utf-8", errors="replace")
                    if "Format" in text:
                        list_site += find_call_sites(path.relative_to(tree_root).as_posix(), text)
        print(f"[count-format-overflow] 글로 찾은 서식 호출 {len(list_site)} 곳 · 파일 {len({site.path for site in list_site})} 개", flush=True)

        tree_guard_dir = None if main_root.resolve() == tree_root.resolve() else get_tree_guard_dir(tree_root)
        rebuild_target_guards = tree_guard_dir is not None and has_target_rule_change(tree_root)
        units = make_units(read_database(main_root, RELEASE_PRESET), main_root, tree_root, tree_guard_dir, rebuild_target_guards)
        if tree_guard_dir is not None:
            write_tree_guards(tree_guard_dir, rebuild_target_guards)
            config_dir = tree_guard_dir / CONFIG_HEADER_FOLDER_NAME
            list_config_error = write_tree_config_headers(config_dir)
            if list_config_error:
                raise CommandError("configure 생성기: " + " · ".join(list_config_error))
            units = {key: replace(unit, arguments=add_first_include(unit.arguments, config_dir)) for key, unit in units.items()}

        # 자리가 있는 .cpp 는 그대로, 헤더는 포함하는 TU 하나로 본다(헤더 몸의 오류는 그 TU 에서 난다).
        selected: dict[str, SyntaxUnit] = {}
        set_seen: set[str] = set()
        index = make_include_index(tree_root)
        for relative in sorted({site.path for site in list_site}):
            if Path(relative).suffix.lower() in SOURCE_EXTENSIONS:
                if relative.lower() in units:
                    selected[relative.lower()] = units[relative.lower()]
                    set_seen.add(relative.lower())
                continue
            including = next((source for source in find_including_sources(relative, index, tree_root) if source.lower() in units), None)
            if including is not None:
                selected.setdefault(including.lower(), units[including.lower()])
                set_seen.add(relative.lower())

        def run_unit(unit: SyntaxUnit) -> str:
            result = run_process([*split_command(unit.arguments), "-fsyntax-only", "/clang:-ferror-limit=0", "--", str(unit.file)], cwd=Path(unit.directory))
            return result.stdout + result.stderr

        lower_priority()
        admission = MemoryAdmission("syntax", jobs, tree_root)
        print(f"[count-format-overflow] TU {len(selected)} 개를 컴파일한다(동시 상한 {admission.cpu_limit})", flush=True)
        map_found: dict[tuple[str, int], tuple[str, str]] = {}
        census = Census(list_site)
        for done, (key, output) in enumerate(zip(selected, map_in_threads(lambda unit: admission.run(run_unit, unit), selected.values(), admission.cpu_limit)), start=1):
            found, list_other = parse_diagnostics(output, tree_root)
            for site_key, value in found.items():
                map_found.setdefault(site_key, value)
            if list_other:
                census.list_broken_unit.append(f"{key}: {list_other[0]}" + (f" 외 {len(list_other) - 1} 줄" if len(list_other) > 1 else ""))
            if done % 100 == 0:
                print(f"[count-format-overflow] {done}/{len(selected)}", flush=True)
        census.list_unmatched = classify(list_site, map_found, set_seen)
        return census
