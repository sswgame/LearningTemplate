"""
Scripts/verify/next_doc.py

할 일 문서 `docs/NEXT.md` 를 다루는 명령 `next-doc` 하나다: 줄 더하기(`add`), 끝났다고 적힌 줄 보기(`check-done`), 낡은 줄 후보 찾기(`find-stale`).

check-done — 작업자는 NEXT 를 고치지 않고 통합이 지운다. 병합이 많으면 지우는 일만 빠져 끝난 줄이 며칠치 쌓였고, 다음 작업자가 이미 끝난 줄을 다시 맡았다.
끝낸 커밋이 꼬리말을 적는다(줄마다 하나, commit-msg 훅은 꼬리말을 보지 않는다):

  NEXT: <줄 앞말> 끝

앞말은 목록 머리 · `[코드]` · 굵은 글씨를 뺀 줄의 처음 낱말들이다(`NEXT: 렌더러 규격 끝`). 기준(`origin/main`)의 줄과 HEAD 의 줄이 글자까지 같을 때만 남은 것이다 —
통합이 지웠거나 남은 몫으로 고쳐 쓴 줄은 지나가고, 꼬리말을 적은 커밋 뒤에 생긴 줄도 지나간다. 앞말이 기준 문서의 두 줄 이상에 맞거나 어디에도 맞지 않으면 알리기만 한다(이미 적힌 커밋은 고칠 수 없다).
묶음 검증이 시작할 때 본다 — 끝에서 보면 줄을 지운 커밋이 검증한 sha 가 아니게 된다.

find-stale — check-done 은 커밋이 꼬리말을 적어야 잡아서, 꼬리말 없이 끝난 일은 남아 같은 일을 다시 맡겼다.
줄을 마지막으로 고친 커밋(blame) 뒤의 이력에서 기계로 확인되는 신호만 본다. 후보일 뿐이라 지우기 전에 코드 · 커밋으로 확인한다.
신호는 과거 NEXT 삭제 260 커밋으로 골랐다(지우기 직전 줄 566 개에서 켜진 수 / 같은 때 남은 줄 531 개에서 켜진 수):
  꼬리말   `NEXT: <줄 앞말> 끝` 커밋이 있다 — check-done 의 판정을 커밋마다 쓴다(거기는 push 한 기준 뒤만 본다)
  병합됨   병합 대기 · 도는 중이라 적은 갈래 · 커밋이 HEAD 에 들어왔다     15 / 1
  사라짐   줄이 가리킨 이름 · 경로가 그때는 있었고 지금은 없다            이름 18 / 5, 경로 5 / 0
  커밋     코드 커밋 하나가 줄의 코드 이름 둘 이상 · 절반 이상을 적었다    36 / 8
뺀 것(남은 줄에서도 자주 켜졌다): 적은 갈래가 병합됐다("뒤 남은 일" 줄이 많다), 적은 파일을 누가 고쳤다, 적은 경로가 없다(만들 파일). 적은 보고 파일이 없는 것은 앞으로 만들 산출물이었다.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import re
import textwrap
from pathlib import Path
from typing import Callable, Iterable, Sequence

from common.command_output import Problem, Severity, output
from common.comment_text import CODE_SPAN
from common.script_command import Command, CommandError, ScriptContext
from common.run_process import MAX_PROCESS_WORKERS, ExitCode, map_in_threads
from common.git import list_tree_changes, read_blobs, run_git, run_git_or_raise, search_tracked_files
from common.project_constants import NEXT_DOCUMENT, PUSHED_BASE
from common.repo_index import make_file_scope
from environment_setup.commit_message import LINE_LIMIT, find_problems
from lint.rules.file_rules import DocsShapeRule
from verify.verify_record import VERIFY_FOLDER

DONE_LINE = re.compile(r"^NEXT:\s*(\S.*?)\s*끝\.?\s*$", re.M)
LIST_HEAD = re.compile(r"^\s*(?:[-*]|\d+\.)\s+")
HEADING = re.compile(r"^#{2,}\s+(.*?)\s*$")


def _normalize(text: str) -> str:
    """견줄 글 — 목록 머리 · `[코드]` 표 · 굵은 글씨 · 코드 표시를 뺀다."""
    return LIST_HEAD.sub("", text).replace("`[코드]`", "").replace("[코드]", "").replace("**", "").replace("`", "").strip()


def _list_items(next_text: str) -> list[str]:
    """할 일 줄(목록 줄)만."""
    return [line.rstrip() for line in next_text.splitlines() if LIST_HEAD.match(line)]


def _is_line_head(line: str, words: str) -> bool:
    """정규화한 줄이 정규화한 앞말 @p words 로 시작하고 그 뒤가 낱말 경계인가(`물리` 가 `물리학:` 줄에 맞지 않게). 한글도 낱말 글자다."""
    text, head = _normalize(line), _normalize(words)
    if not text.startswith(head):
        return False
    rest = text[len(head):]
    return rest == "" or not (rest[0].isalnum() or rest[0] == "_")


# ------------------------------------------------------------------------------
# check-done — 끝났다고 적힌 NEXT 줄
# ------------------------------------------------------------------------------
def find_remaining(messages: Iterable[str], base_text: str, head_text: str) -> tuple[list[str], list[str]]:
    """(남은 줄, 알림). `base_text` · `head_text` 는 기준과 HEAD 의 NEXT 글이다."""
    list_base = _list_items(base_text)
    set_head = set(_list_items(head_text))
    list_remaining: list[str] = []
    list_warning: list[str] = []
    for words in dict.fromkeys(match for message in messages for match in DONE_LINE.findall(message)):
        list_match = [line for line in list_base if _is_line_head(line, words)]
        if not list_match:
            # 기준 뒤에 더한 줄을 같은 묶음에서 끝낸 경우 — 기준 문서에는 없고 HEAD 에만 있다(2026-11-28 0.2 여섯 줄이 이렇게 남았다).
            list_match = [line for line in set_head if _is_line_head(line, words)]
        if len(list_match) != 1:
            list_warning.append(f"'NEXT: {words} 끝' 이 기준 문서의 줄 {len(list_match)} 개에 맞는다 — 손으로 본다")
        elif list_match[0] in set_head:
            list_remaining.append(list_match[0])
    return list_remaining, list_warning


def keep_written_lines(list_remaining: list[str], commits: list[tuple[str, str]], read_next: Callable[[str], str]) -> list[str]:
    """꼬리말을 적은 커밋의 NEXT 에 이미 있던 줄만 남긴다. `commits` 는 (sha, 메시지), `read_next` 는 sha → 그 커밋의 NEXT 글이다.

    커밋 뒤에 적은 줄은 그 커밋이 끝낸 줄이 아니다. 첫 낱말만 같은 새 줄이 옛 꼬리말에 걸렸다(2026-12-27 `NEXT: 서버 끝`).
    """
    return [line for line in list_remaining
            if any(line in _list_items(read_next(sha)) for sha, message in commits
                   if any(_is_line_head(line, words) for words in DONE_LINE.findall(message)))]


def remove_lines(head_text: str, list_remove: list[str]) -> str:
    """HEAD 의 NEXT 글에서 `list_remove` 줄(글자까지 같은 것)을 한 번씩 뺀다."""
    list_left = list(list_remove)
    list_kept: list[str] = []
    for line in head_text.splitlines(keepends=True):
        if line.rstrip() in list_left:
            list_left.remove(line.rstrip())
            continue
        list_kept.append(line)
    return "".join(list_kept)


def _read_next_text(root: Path, revision: str) -> str:
    """@p revision 의 NEXT 글. 읽지 못하면(모르는 기준 · 문서가 없는 커밋) 멈춘다 — 빈 글로 보면 남은 줄이 없다고 통과했다."""
    result = run_git(["show", f"{revision}:{NEXT_DOCUMENT}"], cwd=root)
    if not result.succeeded:
        raise CommandError(f"git show {revision}:{NEXT_DOCUMENT} 실패: {(result.stderr or result.stdout).strip()}")
    return result.stdout


def _report_done_lines(root: Path, base: str, fix: bool) -> int:
    fields = run_git_or_raise(["log", "--format=%H%x00%B%x00", f"{base}..HEAD"], cwd=root).split("\x00")
    commits = [(sha.strip(), message) for sha, message in zip(fields[0::2], fields[1::2])]
    base_text, head_text = _read_next_text(root, base), _read_next_text(root, "HEAD")
    list_remaining, list_warning = find_remaining([message for _, message in commits], base_text, head_text)
    list_remaining = keep_written_lines(list_remaining, commits, lambda sha: _read_next_text(root, sha))
    for warning in list_warning:
        output.problem(Problem(f"알림: {warning}", severity=Severity.WARNING))
    if fix and list_remaining:
        (root / NEXT_DOCUMENT).write_text(remove_lines(head_text, list_remaining), encoding="utf-8", newline="")
        for line in list_remaining:
            output.detail(f"지움: {line}")
        output.add_summary(f"{NEXT_DOCUMENT} 에서 {len(list_remaining)} 줄을 지웠다 — 커밋한다")
        return ExitCode.PASSED
    for line in list_remaining:
        output.problem(Problem(f"끝났다고 적힌 줄이 그대로다: {line}", str(NEXT_DOCUMENT), fix="지우거나 남은 몫으로 고친다"))
    return ExitCode.FAILURE if list_remaining else ExitCode.PASSED


# ------------------------------------------------------------------------------
# find-stale — 낡은 줄 후보
# ------------------------------------------------------------------------------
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
    seen_by: int = 0   # 비트 i: i 번째 줄 작성 커밋에 이미 든 커밋(그 커밋과 조상)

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
    """줄 번호 → 그 줄을 끝냈다는 꼬리말 커밋. 앞말이 그 커밋 때 두 줄 이상에 맞았거나, 그 뒤에 지우거나 고쳐 쓴 줄은 check-done 처럼 뺀다."""
    map_number = {line: number for number, line, _ in list_line}
    head_text = "\n".join(map_number)
    list_done = [commit for commit in list_commit if any(_is_line_head(line, words) for words in DONE_LINE.findall(commit.message) for line in map_number)]
    # 커밋마다 `git show` 를 띄우면 수십 번이 몇 초다 — 한 프로세스로 읽는다.
    map_blob = read_blobs(root, [f"{commit.sha}{parent}:{NEXT_DOCUMENT}" for commit in list_done for parent in ("^", "")])

    def read_next(revision: str) -> str:
        blob = map_blob[f"{revision}:{NEXT_DOCUMENT}"]
        if blob is None:
            raise CommandError(f"{revision} 에 {NEXT_DOCUMENT} 가 없다")
        return blob.decode("utf-8", "replace")

    map_signal: dict[int, list[tuple[str, str]]] = {}
    for commit in list_done:
        remaining, _ = find_remaining([commit.message], read_next(f"{commit.sha}^"), head_text)
        for line in keep_written_lines(remaining, [(commit.sha, commit.message)], read_next):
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


def _read_commits(root: Path, list_line: list[tuple[int, str, str]], map_bit: dict[str, int]) -> list[Commit]:
    """신호가 될 수 있는 커밋(새 것부터): 꼬리말 · 병합 · 줄이 인용한 커밋 · 줄의 코드 이름이 든 메시지. git 의 --grep 여러 개는 수백 이름에서 10 초를 넘는다.
    작성 커밋(@p map_bit)의 조상 여부도 이 한 번의 이력에서 낸다 — 작성 커밋마다 `rev-list` 를 띄우면 100 번이 3 ~ 9 초다."""
    set_name = {name for _, line, _ in list_line for name in _read_code_references(line)[0]}
    tuple_cited = tuple({sha for _, line, _ in list_line for sha in COMMIT_SHA.findall(line)})
    list_commit: list[Commit] = []
    map_seen: dict[str, int] = {}
    # --date-order 는 자식을 모두 낸 뒤에 부모를 낸다 — 비트를 부모로 한 번씩만 내려보내면 된다.
    for block in run_git_or_raise(["log", "-z", "--date-order", "--format=%H %P%n%B"], cwd=root).split("\0"):
        head, _, message = block.partition("\n")
        if not head:
            continue
        sha, *list_parent = head.split()
        seen_by = map_seen.pop(sha, 0) | map_bit.get(sha, 0)
        for parent in list_parent:
            map_seen[parent] = map_seen.get(parent, 0) | seen_by
        if "NEXT:" in message or message.startswith("Merge ") or (tuple_cited and sha.startswith(tuple_cited)) or not set_name.isdisjoint(_read_message_words(message)):
            list_commit.append(Commit(sha, message, seen_by))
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
    map_born: dict[str, list[int]] = {}
    for number, _, born in list_line:
        map_born.setdefault(born, []).append(number)

    def read_born(born: str) -> tuple[set[str], list[str]]:
        list_number = map_born[born]
        set_born_name = _find_existing_names(root, born, {name for number in list_number for name in map_reference[number][0] & set_missing_name})
        return set_born_name, read_files(born) if any(map_reference[number][1] & set_missing_path for number in list_number) else []

    map_signal: dict[int, list[tuple[str, str]]] = {}
    list_born_fact = list(map_in_threads(read_born, map_born, MAX_PROCESS_WORKERS))   # 옛 트리 훑기는 서로 기대지 않는다
    for (born, list_number), (set_born_name, born_files) in zip(map_born.items(), list_born_fact):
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


def _find_stale(root: Path) -> int:
    list_line = _read_line_births(root)
    map_bit = {born: 1 << index for index, born in enumerate(dict.fromkeys(born for _, _, born in list_line))}
    list_commit = _read_commits(root, list_line, map_bit)
    map_done, map_gone = _find_done_signals(root, list_line, list_commit), _find_gone_signals(root, list_line)

    def changes_code(sha: str) -> bool:
        list_file = run_git_or_raise(["diff-tree", "-r", "--no-commit-id", "--name-only", "-z", sha], cwd=root).split("\0")
        return any(name and not name.startswith("docs/") for name in list_file)

    count = 0
    for number, line, born in list_line:
        list_later = [commit for commit in list_commit if not commit.seen_by & map_bit[born]]
        list_signal = map_done.get(number, []) + _find_history_signals(line, list_later, changes_code) + map_gone.get(number, [])
        for reason, commit in list_signal:
            output.data(f"{NEXT_DOCUMENT}:{number}  {reason}  <- {commit}")
        count += bool(list_signal)
    output.add_summary(f"목록 {len(list_line)} 줄 가운데 후보 {count} 줄 — 코드 · 커밋으로 확인한 뒤 지우거나 남은 몫으로 고친다")
    return ExitCode.PASSED


# ------------------------------------------------------------------------------
# add — 줄 하나를 넣거나 덧붙이고 린트 · 커밋 · 병합 대기열까지 한 번에
# ------------------------------------------------------------------------------
def insert_line(text: str, section: str, item: str) -> tuple[str, str]:
    """(새 글, 절 머리). @p section 절의 마지막 글 뒤(다음 머리 앞)에 목록 줄 @p item 을 넣는다. 줄바꿈 꼴은 @p text 를 따른다."""
    lines = text.splitlines(keepends=True)
    map_heading = {index: match[1] for index, line in enumerate(lines) if (match := HEADING.match(line.rstrip("\r\n")))}
    # 머리 전체 → 번호(`00` 이 `000.` 에 맞지 않게 뒤의 `.` · 빈칸까지) → 머리 속 글. 앞에서 맞으면 뒤는 보지 않는다.
    for matches in (lambda name: name == section, lambda name: name.startswith((f"{section}.", f"{section} ")), lambda name: section in name):
        list_found = [index for index, name in map_heading.items() if matches(name)]
        if list_found:
            break
    if len(list_found) != 1:
        raise CommandError(f"절 '{section}' 에 맞는 머리가 {len(list_found)} 개다 — 있는 절: {' / '.join(map_heading.values())}")
    start = list_found[0]
    end = min((index for index in map_heading if index > start), default=len(lines))
    last = max(index for index in range(start, end) if lines[index].strip())
    newline = "\r\n" if "\r\n" in text else "\n"
    if not lines[last].endswith("\n"):
        lines[last] += newline
    gap = [] if LIST_HEAD.match(lines[last]) or lines[last][0] in " \t" else [newline]   # 머리 · 문단 바로 뒤에는 빈 줄
    lines[last + 1:last + 1] = [*gap, (item if LIST_HEAD.match(item) else f"- {item}") + newline]
    return "".join(lines), map_heading[start]


def extend_line(text: str, words: str, addition: str) -> str:
    """앞말 @p words 로 시작하는 목록 줄 하나의 끝에 @p addition 을 덧붙인다."""
    lines = text.splitlines(keepends=True)
    list_found = [index for index, line in enumerate(lines) if LIST_HEAD.match(line) and _is_line_head(line, words)]
    if len(list_found) != 1:
        raise CommandError(f"앞말 '{words}' 에 맞는 줄이 {len(list_found)} 개다 — 하나만 맞게 더 길게 적는다")
    line = lines[list_found[0]]
    body = line.rstrip("\r\n")
    lines[list_found[0]] = f"{body.rstrip()} {addition}{line[len(body):]}"
    return "".join(lines)


def _add(root: Path, args: argparse.Namespace) -> int:
    if len(args.text.strip().splitlines()) != 1:
        raise CommandError("더할 글은 비지 않은 한 줄이다")
    if list_tree_changes(root, NEXT_DOCUMENT):
        raise CommandError(f"{NEXT_DOCUMENT} 에 커밋하지 않은 변경이 있다 — 그 변경이 커밋에 섞인다. 먼저 커밋하거나 되돌린다")
    branch = ""
    if args.queue is not None:   # 커밋한 뒤에 막히지 않게 먼저 본다
        branch = run_git_or_raise(["branch", "--show-current"], cwd=root).strip()
        if not args.queue.is_file() or not branch:
            raise CommandError(f"병합 대기열 파일({args.queue})이 없거나 갈래 위가 아니다")

    path = root / NEXT_DOCUMENT
    original = path.read_bytes()
    if args.section is not None:
        edited, heading = insert_line(original.decode("utf-8"), args.section, args.text.strip())
        action = f"\"{heading}\" 절에 한 줄을 더했다."
    else:
        edited = extend_line(original.decode("utf-8"), args.to, args.text.strip())
        action = f"\"{args.to}\" 줄에 덧붙였다."
    subject = f"docs(next): {args.summary}"
    body = "\n".join([f"작업자: {args.worker}", "",
                      "원인:", *(f"- {reason}" for reason in args.reason),
                      "조치:", textwrap.fill(f"- {action}", width=LINE_LIMIT, subsequent_indent="  "),   # 절 머리 · 앞말이 길어도 막히지 않게 접는다
                      "결과:", *(f"- {result}" for result in args.result or ["문서만 바뀐다."]),
                      "같은 결함:", "- 해당 없음"])
    list_paragraph = [subject, body, *(["\n".join(args.trailer)] if args.trailer else [])]
    list_problem = find_problems("\n\n".join(list_paragraph))
    if list_problem:
        raise CommandError(f"커밋 메시지 양식: {' / '.join(list_problem)}")

    committed = False
    path.write_bytes(edited.encode("utf-8"))
    try:
        list_problem = DocsShapeRule(root).list_problems(make_file_scope(root, [NEXT_DOCUMENT]))
        if list_problem:
            for problem in list_problem:
                output.problem(problem)
            raise CommandError("린트 docs-shape 가 져서 되돌렸다")
        # 경로를 준 커밋은 그 파일만 담는다 — 다른 파일의 스테이지된 변경은 색인에 남는다.
        result = run_git(["commit", *(part for paragraph in list_paragraph for part in ("-m", paragraph)), "--", NEXT_DOCUMENT], cwd=root)
        if not result.succeeded:
            raise CommandError(f"커밋이 져서 되돌렸다\n{result.stdout.strip()}\n{result.stderr.strip()}")
        committed = True
    finally:
        if not committed:
            path.write_bytes(original)

    sha = run_git_or_raise(["rev-parse", "--short=11", "HEAD"], cwd=root).strip()
    output.step(f"{sha} {subject}")
    if args.queue is not None:
        queued = args.queue.read_bytes()
        newline = b"\r\n" if b"\r\n" in queued else b"\n"
        lead = newline if queued and not queued.endswith(b"\n") else b""
        row = f"- {branch} {sha} ({args.summary})"
        with args.queue.open("ab") as stream:
            stream.write(lead + row.encode("utf-8") + newline)
        output.step(f"{args.queue}: {row}")
    return ExitCode.PASSED


class NextDocCommand(Command):
    """
    할 일 문서 docs/NEXT.md 의 줄을 다룬다.

      py -3 -m Scripts next-doc add --section 00 "<글>" --worker "<작업자>" --summary "<요약>" --reason "<원인>" [--trailer "Co-Authored-By: …"] [--queue <대기열 파일>]
      py -3 -m Scripts next-doc add --to "<줄 앞말>" "<덧붙일 글>" --worker … --summary … --reason …
      py -3 -m Scripts next-doc check-done [--base origin/main] [--fix]   # 남은 줄이 있으면 1
      py -3 -m Scripts next-doc find-stale                               # 알리기만 한다(늘 0)
    """

    name = "next-doc"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        sub = parser.add_subparsers(dest="action", required=True)
        add = sub.add_parser("add", help="줄을 넣거나 있는 줄에 덧붙이고 린트 · 커밋한다(지면 되돌린다)")
        target = add.add_mutually_exclusive_group(required=True)
        target.add_argument("--section", help="새 줄을 넣을 절(머리 글 · 번호 `00` · 머리 속 글)")
        target.add_argument("--to", help="덧붙일 줄의 앞말(꼬리말 `NEXT: <앞말> 끝` 과 같은 꼴)")
        add.add_argument("text", help="더할 글 한 줄(목록 머리 `- ` 는 없으면 붙인다)")
        add.add_argument("--worker", required=True, help="커밋 `작업자:`(담당 종류와 모델, 예: 메인 세션)")
        add.add_argument("--summary", required=True, help="커밋 첫 줄의 `docs(next): ` 뒤")
        add.add_argument("--reason", required=True, action="append", help="커밋 `원인:` 항목(여러 번, 한 항목에 사실 하나)")
        add.add_argument("--result", action="append", help="커밋 `결과:` 항목(여러 번, 기본: 문서만 바뀐다.)")
        add.add_argument("--trailer", action="append", default=[], help="커밋 꼬리말 줄(여러 번)")
        add.add_argument("--queue", type=Path, help="커밋 뒤 이 병합 대기열 파일에 `- <갈래> <sha> (<요약>)` 한 줄을 더한다")
        done = sub.add_parser("check-done", help="커밋 꼬리말 `NEXT: <줄 앞말> 끝` 이 가리킨 줄이 그대로 남아 있는지 본다")
        done.add_argument("--base", default=PUSHED_BASE, help="기준 커밋(검증해 push 한 것)")
        done.add_argument("--fix", action="store_true", help="남은 줄을 작업 폴더의 NEXT 에서 지운다(커밋은 직접). 검증 앞에서는 쓰지 않는다")
        sub.add_parser("find-stale", help="낡은 줄 후보를 줄 번호 · 근거 · 근거 커밋으로 낸다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.action == "add":
            from verify.preflight import hold_verify_lock   # 묶음 검증의 단계 표를 읽는다 — 다른 일(`check-done`)은 import 하지 않게

            # 묶음 검증과 같은 잠금이다. 검증 중인 폴더에 커밋하면 HEAD 가 옮겨져 그 검증이 무효가 된다.
            lock = hold_verify_lock(context.root / VERIFY_FOLDER / "lock")
            if lock is False:
                raise CommandError(f"묶음 검증이 이 작업 폴더에서 돌고 있다({VERIFY_FOLDER.as_posix()}/lock) — 문서 갈래의 워크트리에서 적는다(docs/agents/Integration.md)")
            with lock:
                return _add(context.root, args)
        if args.action == "check-done":
            return _report_done_lines(context.root, args.base, args.fix)
        return _find_stale(context.root)
