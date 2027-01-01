"""
Scripts/verify/stale_next.py

`docs/NEXT.md` 의 낡은 줄 후보를 낸다. `check-next-done` 은 커밋이 꼬리말을 적어야 잡아서, 꼬리말 없이 끝난 일은 남아 같은 일을 다시 맡겼다.
줄을 마지막으로 고친 커밋(blame) 뒤의 이력에서 기계로 확인되는 신호만 본다. 후보일 뿐이라 지우기 전에 코드 · 커밋으로 확인한다.

신호는 과거 NEXT 삭제 260 커밋으로 골랐다(지우기 직전 줄 566 개에서 켜진 수 / 같은 때 남은 줄 531 개에서 켜진 수):
  꼬리말   `NEXT: <줄 앞말> 끝` 커밋이 있다 — check-next-done 의 판정을 커밋마다 쓴다(거기는 push 한 기준 뒤만 본다)
  병합됨   병합 대기 · 도는 중이라 적은 갈래 · 커밋이 HEAD 에 들어왔다     15 / 1
  사라짐   줄이 가리킨 이름 · 경로가 그때는 있었고 지금은 없다            이름 18 / 5, 경로 5 / 0
  커밋     코드 커밋 하나가 줄의 코드 이름 둘 이상 · 절반 이상을 적었다    36 / 8
뺀 것(남은 줄에서도 자주 켜졌다): 적은 갈래가 병합됐다("뒤 남은 일" 줄이 많다), 적은 파일을 누가 고쳤다, 적은 경로가 없다(만들 파일). 적은 보고 파일이 없는 것은 앞으로 만들 산출물이었다.

  py -3 -m Scripts find-stale-next       # 알리기만 한다(늘 0)
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import re
from pathlib import Path
from typing import Callable, Sequence

from common.script_command import Command, ScriptContext
from common.run_process import ExitCode
from common.git import run_git_or_raise, search_tracked_files
from common.project_constants import NEXT_DOCUMENT
from verify.merge_branch import DONE_LINE, LIST_HEAD, find_remaining, is_line_head, keep_written_lines, read_next_text

CODE_SPAN = re.compile(r"`([^`\n]+)`")
CODE_NAME = re.compile(r"[A-Za-z_]\w*(?:(?:::|\.)[A-Za-z_]\w*)*")
FILE_PATH = re.compile(r"([\w./-]+\.(?:cpp|h|inl|py|md|json|xml|hlsl|hlsli|toml|cmake|txt|sh|xxx))(?::\d+(?:-\d+)?)?")
FOLDER_PATH = re.compile(r"([A-Z]\w*(?:/\w+)+)/?")
OUTSIDE_FOLDERS = ("reports/", "LT-wt/")   # 저장소 밖의 작업 보고
PENDING_WORDS = re.compile(r"병합 대기|도는 중|작업 중|합치는 중|착수")
BRANCH_NAME = re.compile(r"(?<![\w/])w\d?-[a-z0-9]+(?:-[a-z0-9]+)*")
MERGED_BRANCH = re.compile(r"^Merge (?:remote-tracking )?branch '([^']+)'")
COMMIT_SHA = re.compile(r"\b(?=[0-9a-f]*[a-f])(?=[0-9a-f]*\d)[0-9a-f]{9,40}\b")
# 이름이 남아 있어도 코드가 아닌 곳: 문서(NEXT 자신) · 옛 이름을 적어 두는 금지 이름 표
CODE_PATHS = (".", ":(exclude)docs", ":(exclude).claude", ":(exclude)*.md", ":(exclude)Scripts/lint/tables/Naming*")


@dataclass(frozen=True)
class Commit:
    sha: str
    message: str

    def describe(self) -> str:
        return f"{self.sha[:11]} {self.message.partition(chr(10))[0]}"


def _read_code_references(line: str) -> tuple[set[str], set[str]]:
    """줄의 백틱 안에서 (코드 이름, 저장소 경로). 이름은 마지막 마디가 5 자 이상이고 대소문자가 섞였거나 밑줄이 든 것만 — 흔한 낱말은 어디에나 있다."""
    set_name: set[str] = set()
    set_path: set[str] = set()
    for span in CODE_SPAN.findall(line):
        path = FILE_PATH.fullmatch(span) or FOLDER_PATH.fullmatch(span)
        if path:
            if not path[1].startswith(OUTSIDE_FOLDERS):
                set_path.add(path[1])
        elif CODE_NAME.fullmatch(span):
            last = re.split(r"::|\.", span)[-1]
            if len(last) >= 5 and (re.search(r"[a-z][A-Z]", last) or "_" in last):
                set_name.add(last)
    return set_name, set_path


def _read_message_words(message: str) -> set[str]:
    """메시지의 식별자 낱말 — ASCII 로 끊어 조사가 붙은 이름(`createNavMesh를`)도 나온다."""
    return set(re.findall(r"\w+", message, re.ASCII))


def _find_history_signals(line: str, list_commit: Sequence[Commit], changes_code: Callable[[str], bool]) -> list[tuple[str, str]]:
    """(근거, 근거 커밋). @p list_commit 은 줄을 마지막으로 고친 뒤의 커밋(새 것부터)이다. 신호마다 가장 새 커밋 하나."""
    set_name, _ = _read_code_references(line)
    pending = PENDING_WORDS.search(line) is not None
    set_branch, list_sha = set(BRANCH_NAME.findall(line)), COMMIT_SHA.findall(line)
    map_signal: dict[str, tuple[str, str]] = {}
    for commit in list_commit:
        if pending:
            merged = MERGED_BRANCH.match(commit.message)
            if merged and merged[1] in set_branch:
                map_signal.setdefault(merged[1], (f"병합됨: {merged[1]}", commit.describe()))
            for sha in list_sha:
                if commit.sha.startswith(sha):
                    map_signal.setdefault(sha, (f"병합됨: {sha}", commit.describe()))
        cited = any(commit.sha.startswith(sha) for sha in list_sha)   # 줄이 인용한 커밋은 줄이 이미 안다
        if not cited and "mention" not in map_signal and len(set_name) >= 2:
            list_hit = sorted(set_name & _read_message_words(commit.message))
            if len(list_hit) >= 2 and len(list_hit) * 2 >= len(set_name) and changes_code(commit.sha):
                map_signal.setdefault("mention", (f"커밋이 적음: {' · '.join(list_hit)}", commit.describe()))
    return list(map_signal.values())


def _find_done_signals(root: Path, list_line: list[tuple[int, str, str]], list_commit: Sequence[Commit]) -> dict[int, list[tuple[str, str]]]:
    """줄 번호 → 그 줄을 끝냈다는 꼬리말 커밋. 앞말이 그 커밋 때 두 줄 이상에 맞았거나, 그 뒤에 지우거나 고쳐 쓴 줄은 check-next-done 처럼 뺀다."""
    map_number = {line: number for number, line, _ in list_line}
    head_text = "\n".join(map_number)
    map_signal: dict[int, list[tuple[str, str]]] = {}
    for commit in list_commit:
        if not any(is_line_head(line, words) for words in DONE_LINE.findall(commit.message) for line in map_number):
            continue
        remaining, _ = find_remaining([commit.message], read_next_text(root, f"{commit.sha}^"), head_text)
        for line in keep_written_lines(remaining, [(commit.sha, commit.message)], lambda sha: read_next_text(root, sha)):
            map_signal.setdefault(map_number[line], [("꼬리말 `NEXT: … 끝`", commit.describe())])
    return map_signal


def _read_line_births(root: Path) -> list[tuple[int, str, str]]:
    """작업 폴더 NEXT 의 목록 줄마다 (줄 번호, 글, 마지막으로 고친 커밋). 커밋하지 않은 줄은 뺀다."""
    list_line: list[tuple[int, str, str]] = []
    sha, number = "", 0
    for row in run_git_or_raise(["blame", "--line-porcelain", "--", NEXT_DOCUMENT], cwd=root).split("\n"):
        header = re.match(r"([0-9a-f]{40}) \d+ (\d+)", row)
        if header:
            sha, number = header[1], int(header[2])
        elif row.startswith("\t") and LIST_HEAD.match(row[1:]) and sha.strip("0"):
            list_line.append((number, row[1:].rstrip(), sha))
    return list_line


def _read_commits(root: Path, list_line: list[tuple[int, str, str]]) -> list[Commit]:
    """신호가 될 수 있는 커밋(새 것부터): 꼬리말 · 병합 · 줄이 인용한 커밋 · 줄의 코드 이름이 든 메시지. git 의 --grep 여러 개는 수백 이름에서 10 초를 넘는다."""
    set_name = {name for _, line, _ in list_line for name in _read_code_references(line)[0]}
    tuple_cited = tuple({sha for _, line, _ in list_line for sha in COMMIT_SHA.findall(line)})
    list_commit: list[Commit] = []
    for block in run_git_or_raise(["log", "-z", "--format=%H%n%B"], cwd=root).split("\0"):
        sha, _, message = block.partition("\n")
        if "NEXT:" in message or message.startswith("Merge ") or (tuple_cited and sha.startswith(tuple_cited)) or not set_name.isdisjoint(_read_message_words(message)):
            list_commit.append(Commit(sha, message))
    return list_commit


def _find_existing_names(root: Path, revision: str, set_name: set[str]) -> set[str]:
    """@p set_name 가운데 @p revision 의 코드 · 데이터에 낱말로 있는 것."""
    if not set_name:
        return set()
    pattern = rf"\b(?:{'|'.join(sorted(set_name))})\b"   # 이름마다 -e 를 주면 수백 이름에서 10 초를 넘는다(PCRE 하나는 2 초)
    return set(search_tracked_files(root, "-h", "-o", "-I", "-P", "-e", pattern, revision, "--", *CODE_PATHS).split())


def _find_tracked_path(list_file: Sequence[str], path: str) -> str | None:
    """@p path(뒤쪽 조각만 적어도 된다)에 맞는 파일 · 폴더의 저장소 경로."""
    for name in list_file:
        position = f"/{name}/".find(f"/{path}/")
        if position >= 0:
            return name[:position + len(path)]
    return None


def _find_gone_signals(root: Path, list_line: list[tuple[int, str, str]]) -> dict[int, list[tuple[str, str]]]:
    """줄 번호 → 그 줄을 고칠 때는 있었고 HEAD 에는 없는 이름 · 경로. 근거 커밋은 그 사이에서 마지막으로 지운 커밋."""
    def read_files(revision: str) -> list[str]:
        return run_git_or_raise(["ls-tree", "-r", "-z", "--name-only", revision], cwd=root).split("\0")

    map_reference = {number: _read_code_references(line) for number, line, _ in list_line}
    set_all_name = {name for set_name, _ in map_reference.values() for name in set_name}
    set_missing_name = set_all_name - _find_existing_names(root, "HEAD", set_all_name)
    head_files = read_files("HEAD")
    set_missing_path = {path for _, set_path in map_reference.values() for path in set_path if _find_tracked_path(head_files, path) is None}

    map_signal: dict[int, list[tuple[str, str]]] = {}
    for born in dict.fromkeys(born for _, _, born in list_line):
        list_number = [number for number, _, sha in list_line if sha == born]
        set_born_name = _find_existing_names(root, born, {name for number in list_number for name in map_reference[number][0] & set_missing_name})
        born_files = read_files(born) if any(map_reference[number][1] & set_missing_path for number in list_number) else []
        for number in list_number:
            set_name, set_path = map_reference[number]
            # (적힌 글, git log 에 줄 찾는 법)
            list_gone = [(name, [f"-S{name}", f"{born}..HEAD", "--", *CODE_PATHS]) for name in sorted(set_name & set_born_name)]
            for path in sorted(set_path & set_missing_path):
                full = _find_tracked_path(born_files, path)
                if full:
                    list_gone.append((path, ["--diff-filter=D", "--no-renames", f"{born}..HEAD", "--", full]))
            for text, query in list_gone:
                commit = run_git_or_raise(["log", "-1", "--format=%H %s", *query], cwd=root).strip()
                if commit:
                    map_signal.setdefault(number, []).append((f"사라짐: {text}", f"{commit[:11]} {commit[41:]}"))
    return map_signal


class StaleNextCommand(Command):
    name = "find-stale-next"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        pass

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        list_line = _read_line_births(root)
        list_commit = _read_commits(root, list_line)
        map_done, map_gone = _find_done_signals(root, list_line, list_commit), _find_gone_signals(root, list_line)
        map_later: dict[str, set[str]] = {}

        def changes_code(sha: str) -> bool:
            list_file = run_git_or_raise(["diff-tree", "-r", "--no-commit-id", "--name-only", "-z", sha], cwd=root).split("\0")
            return any(name and not name.startswith("docs/") for name in list_file)

        count = 0
        for number, line, born in list_line:
            if born not in map_later:
                map_later[born] = set(run_git_or_raise(["rev-list", f"{born}..HEAD"], cwd=root).split())
            list_later = [commit for commit in list_commit if commit.sha in map_later[born]]
            list_signal = map_done.get(number, []) + _find_history_signals(line, list_later, changes_code) + map_gone.get(number, [])
            for reason, commit in list_signal:
                print(f"{NEXT_DOCUMENT}:{number}  {reason}  <- {commit}")
            count += bool(list_signal)
        print(f"[find-stale-next] 목록 {len(list_line)} 줄 가운데 후보 {count} 줄 — 코드 · 커밋으로 확인한 뒤 지우거나 남은 몫으로 고친다")
        return ExitCode.PASSED
