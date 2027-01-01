"""
Scripts/verify/merge_branch.py

커밋이 끝냈다고 적은 할 일 줄이 `docs/NEXT.md` 에 그대로 남아 있는지 본다.

작업자는 NEXT 를 고치지 않고 통합이 지운다. 병합이 많으면 지우는 일만 빠져 끝난 줄이 며칠치 쌓였고, 다음 작업자가 이미 끝난 줄을 다시 맡았다.
끝낸 커밋이 꼬리말을 적는다(줄마다 하나, commit-msg 훅은 꼬리말을 보지 않는다):

  NEXT: <줄 앞말> 끝

앞말은 목록 머리 · `[코드]` · 굵은 글씨를 뺀 줄의 처음 낱말들이다(`NEXT: 렌더러 규격 끝`). 기준(`origin/main`)의 줄과 HEAD 의 줄이 글자까지 같을 때만 남은 것이다 —
통합이 지웠거나 남은 몫으로 고쳐 쓴 줄은 지나가고, 꼬리말을 적은 커밋 뒤에 생긴 줄도 지나간다. 앞말이 기준 문서의 두 줄 이상에 맞거나 어디에도 맞지 않으면 알리기만 한다(이미 적힌 커밋은 고칠 수 없다).
묶음 검증이 시작할 때 본다 — 끝에서 보면 줄을 지운 커밋이 검증한 sha 가 아니게 된다.

  py -3 -m Scripts check-next-done [--base origin/main]     # 남은 줄이 있으면 1

통합 담당이 작업자 갈래를 하나씩 합친다: 병합 → Release 증분 빌드 → 개발 셰이더 굽기(실행은 컴파일하지 않는다) → App 기동 확인(`preflight startup-check` 와 같은 함수, 지면 테스트를 돌지 않는다) → 그 갈래가 바꾼 테스트 묶음, 바뀐 소스를 (헤더를 거쳐서라도) 포함하는 테스트 묶음,
에디터 자체 테스트를 돈다. 묶음 끝 전체 검증은 preflight 몫이고, 여기는 갈래마다 "합친 뒤 빌드 · 바뀐 것에 닿는 테스트가 산다" 까지만 본다.
통과한 갈래의 워크트리와 브랜치를 지운다(Integration.md 병합 절).

  py -3 -m Scripts merge-branch w-a w-b          # 차례로 합치고 멈춘 곳에서 끝난다
  py -3 -m Scripts merge-branch @last            # 이미 커밋한 병합(충돌을 손으로 푼 것)을 빌드 · 테스트만
  py -3 -m Scripts merge-branch @since:<커밋>    # 그 커밋 뒤 바뀐 것을 빌드 · 테스트만

묶음 검증이 그 작업 폴더의 잠금(`build/Verify/lock`)을 쥐고 도는 동안은 합치지 않는다.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import re
from typing import Callable, Iterable, Sequence

from common.command_output import Problem, Severity, output, read_log_problems
from common.project_paths import EDITOR_FOLDER, SOURCE_ROOT, TEST_ROOT, UNIT_TEST_ROOT
from common.script_command import Command, CommandError, ScriptContext
from common.run_process import ExitCode, ProcessResult, run_process
from common.git import run_git, run_git_or_raise, list_changed_files
from common.project_constants import NEXT_DOCUMENT, PUSHED_BASE
from common.app_run import flag, make_shader_warm_arguments, option
from common.include_graph import IncludeIndex, make_include_index
from common.key_tables import read_script_time_limit
from verify.verify_record import VERIFY_FOLDER
from verify.affected_tests import DEPENDENT_TEST_LIMIT, DependentSelection, find_dependent_tests, find_include_index_cache, select_nearest


# ------------------------------------------------------------------------------
# check-next-done — 끝났다고 적힌 NEXT 줄
# ------------------------------------------------------------------------------
DONE_LINE = re.compile(r"^NEXT:\s*(\S.*?)\s*끝\.?\s*$", re.M)
LIST_HEAD = re.compile(r"^\s*(?:[-*]|\d+\.)\s+")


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


class NextDoneCommand(Command):
    name = "check-next-done"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--base", default=PUSHED_BASE, help="기준 커밋(검증해 push 한 것)")
        parser.add_argument("--fix", action="store_true", help="남은 줄을 작업 폴더의 docs/NEXT.md 에서 지운다(커밋은 직접). 검증 앞에서는 쓰지 않는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        fields = run_git_or_raise(["log", "--format=%H%x00%B%x00", f"{args.base}..HEAD"], cwd=root).split("\x00")
        commits = [(sha.strip(), message) for sha, message in zip(fields[0::2], fields[1::2])]
        base_text, head_text = _read_next_text(root, args.base), _read_next_text(root, "HEAD")
        list_remaining, list_warning = find_remaining([message for _, message in commits], base_text, head_text)
        list_remaining = keep_written_lines(list_remaining, commits, lambda sha: _read_next_text(root, sha))
        for warning in list_warning:
            output.problem(Problem(f"알림: {warning}", severity=Severity.WARNING))
        if args.fix and list_remaining:
            path = root / NEXT_DOCUMENT
            path.write_text(remove_lines(head_text, list_remaining), encoding="utf-8", newline="")
            for line in list_remaining:
                output.detail(f"[check-next-done] 지움: {line}")
            output.add_summary(f"{NEXT_DOCUMENT} 에서 {len(list_remaining)} 줄을 지웠다 — 커밋한다")
            return ExitCode.PASSED
        for line in list_remaining:
            output.problem(Problem(f"끝났다고 적힌 줄이 그대로다: {line}", str(NEXT_DOCUMENT), fix="지우거나 남은 몫으로 고친다"))
        return ExitCode.FAILURE if list_remaining else ExitCode.PASSED


# ------------------------------------------------------------------------------
# merge-branch — 갈래를 하나씩 합치고 닿는 테스트를 돈다
# ------------------------------------------------------------------------------
SUITE = re.compile(r"SW_TEST_CASE(?:_F)?\(\s*(\w+)\s*,")
BUILD_INPUT_PREFIXES = (SOURCE_ROOT, TEST_ROOT, "cmake/", "CMakeLists")
EDITOR_PREFIXES = (f"{UNIT_TEST_ROOT}{EDITOR_FOLDER}/", f"{SOURCE_ROOT}{EDITOR_FOLDER}/")   # 에디터 케이스는 `--test` 에 없어 `--test-editor` 가 통째로 돈다


def select_suite_list(list_changed: Sequence[str], tree_root: Path, index: IncludeIndex, limit: int = DEPENDENT_TEST_LIMIT) -> tuple[DependentSelection, bool]:
    """돌 테스트 묶음(묶음의 자리는 그 묶음을 정의한 TU 가운데 가장 가까운 것의 `UnitReach.rank`)과, 에디터 자체 테스트를 돌지. 에디터 케이스(`Test/Unit/Editor/`)는 묶음으로 세지 않고 에디터 실행 하나로 돈다."""
    def read_suite_list(name: str) -> list[str]:
        path = tree_root / name
        if name.startswith(EDITOR_PREFIXES) or not path.is_file():
            return []
        return SUITE.findall(path.read_text(encoding="utf-8", errors="replace"))

    map_reach = find_dependent_tests(list_changed, index, tree_root)
    list_changed_suite = [suite for name in list_changed if name.startswith(TEST_ROOT) and Path(name).suffix in (".cpp", ".h") for suite in read_suite_list(name)]
    map_rank: dict[str, tuple[bool, int]] = {}
    for unit, reach in map_reach.items():
        for suite in read_suite_list(unit):
            map_rank[suite] = min(map_rank.get(suite, reach.rank), reach.rank)
    editor = any(name.startswith(EDITOR_PREFIXES) for name in [*list_changed, *map_reach])
    return select_nearest(list_changed_suite, map_rank, limit), editor


def _read_result_line(stdout: str) -> str:
    return next((line for line in reversed(stdout.splitlines()) if "TEST_RESULT=" in line), "TEST_RESULT=?")


def evaluate_run(run: ProcessResult, list_accepted: Sequence[str], seconds: float) -> str | None:
    """진 까닭 한 줄, 통과면 None. 시한을 넘긴 실행은 진다. 시한이 없을 때 기동에서 교착한 App 을 2 시간 반 동안 말없이 기다렸다(2026-12-11)."""
    if run.timed_out:
        return f"FAIL: timed out after {seconds:.0f} s - 멈춘 자리는 덤프로 본다(scenario-debug)"
    line = _read_result_line(run.stdout)
    return None if any(word in line for word in list_accepted) else line


def _report_failures(suite: str, reason: str, stdout: str) -> None:
    """진 테스트 묶음 하나 — 테스트 실행기가 낸 소스 자리(코드가 케이스 이름인 오류 줄), 없으면 까닭."""
    list_found = [problem for line in stdout.splitlines() if (problem := Problem.parse(line)) is not None and problem.severity == Severity.ERROR and problem.code]
    for problem in list_found or [Problem(f"{suite}: {reason}")]:
        output.problem(problem)
    output.detail("\n".join(line for line in stdout.splitlines() if "FAILED" in line))


def _remove_merged_worktree(root: Path, branch: str) -> None:
    """합친 갈래의 워크트리와 브랜치를 지운다. 브랜치는 `-d`(main 에 들어간 것만 지워지는 안전한 삭제)라 합치지 않은 커밋은 잃지 않는다.
    지우지 않으면 갈래마다 저장소 사본(수 GB)이 남아 디스크가 찬다(2026-12-05 워크트리 78 개)."""
    path = None
    for block in run_git_or_raise(["worktree", "list", "--porcelain"], cwd=root).split("\n\n"):
        fields = dict(line.split(" ", 1) for line in block.splitlines() if " " in line)
        if fields.get("branch") == f"refs/heads/{branch}":
            path = fields.get("worktree")
    if path is not None:
        removed = run_git(["worktree", "remove", path], cwd=root)   # 커밋 안 한 변경이 있으면 지지 않고 알린다
        if not removed.succeeded:
            output.problem(Problem(f"[{branch}] 워크트리를 지우지 못했다(커밋 안 한 변경?) — {path}: {removed.stderr.strip()}", severity=Severity.WARNING))
            return
    deleted = run_git(["branch", "-d", branch], cwd=root)
    output.step(f"[{branch}] 워크트리 · 브랜치 정리" + ("" if deleted.succeeded else f" — 브랜치는 남김: {deleted.stderr.strip()}"))


class MergeBranchCommand(Command):
    name = "merge-branch"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("refs", nargs="+", help="합칠 갈래, 또는 @last · @since:<커밋>")
        # 작업자 여럿이 같은 기계에서 돌 때 병렬 8 도 clang 이 메모리 부족으로 죽었다(2026-12-05). 기본은 4.
        parser.add_argument("--jobs", type=int, default=4, help="빌드 병렬 수")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        from verify.preflight import hold_verify_lock   # 묶음 검증의 단계 표를 읽는다 — 이 명령을 고르기만 하는 실행(`--help`)이 import 하지 않게

        # 묶음 검증과 같은 잠금이다 — 겹치면 검증 중인 폴더의 HEAD 를 옮기고 빌드 폴더를 다툰다.
        lock = hold_verify_lock(context.root / VERIFY_FOLDER / "lock")
        if lock is False:
            output.problem(Problem(f"묶음 검증이 이 작업 폴더에서 돌고 있다({VERIFY_FOLDER.as_posix()}/lock)", fix="그것이 끝난 뒤 합친다"))
            return ExitCode.USAGE_ERROR
        with lock:
            return self._merge_refs(context.root, args)

    def _merge_refs(self, root: Path, args: argparse.Namespace) -> int:
        app = root / "build/Ninja-Release/Bin/App.exe"
        log_path = root / "build/Ninja-Release/Testing/Logs/merge-branch.log"
        log_path.parent.mkdir(parents=True, exist_ok=True)
        from verify.preflight import stop_interruptible_stages
        list_stuck = stop_interruptible_stages(root)   # 주기 검증이 Bin 의 실행 파일을 쥐고 있으면 아래 빌드의 링크가 막힌다
        if list_stuck:
            output.problem(Problem(f"떼어 띄운 {' · '.join(list_stuck)} 이 물러나지 않는다(build/Verify/*.lock)", fix="그 프로세스를 확인한 뒤 돌린다"))
            return ExitCode.FAILURE
        for ref in args.refs:
            if ref == "@last" or ref.startswith("@since:"):
                before = run_git_or_raise(["rev-parse", "HEAD^1" if ref == "@last" else ref[len("@since:"):]], cwd=root).strip()
            else:
                before = run_git_or_raise(["rev-parse", "HEAD"], cwd=root).strip()
                merge = run_git(["merge", "--no-edit", ref], cwd=root)
                if not merge.succeeded:
                    list_conflict = [line for line in (merge.stdout + merge.stderr).splitlines() if "CONFLICT" in line or "error" in line.lower()]
                    output.problem(Problem("\n".join([f"[{ref}] 병합 멈춤", *list_conflict]), fix="충돌을 풀어 커밋한 뒤 `merge-branch @last` 로 잇는다"))
                    return ExitCode.FAILURE
            # `-z` 정본(list_changed_files) — 빈칸으로 가르면 빈칸 · 인용(core.quotePath 의 비 ASCII 경로) 든 경로가 깨진다
            list_changed = list_changed_files(root, before, "HEAD")
            # 병합마다 새로 짓는다(앞 병합이 포함을 바꿨다). 캐시는 시각 · 크기가 바뀐 파일만 다시 읽는다
            selection, editor = select_suite_list(list_changed, root, make_include_index(root, find_include_index_cache(root)))
            output.step(f"[{ref}] 바뀐 파일 {len(list_changed)} · 테스트 묶음: {selection.describe()}")
            if any(name.startswith(BUILD_INPUT_PREFIXES) or name.endswith("CMakeLists.txt") for name in list_changed):
                build = run_process(["cmake", "--build", "--preset", "Ninja-Release", "-j", str(args.jobs)], cwd=root, log=log_path)
                if not build.succeeded:
                    list_error = [problem for problem in read_log_problems(log_path) if problem.severity == Severity.ERROR]
                    for problem in list_error or [Problem(f"[{ref}] 빌드 실패", log_path.as_posix())]:
                        output.problem(problem)
                    return ExitCode.FAILURE
                output.step(f"[{ref}] 빌드 통과")
                # 기동 확인의 주 창과 아래 테스트는 구운 셰이더만 쓴다 — 갈래가 셰이더를 바꿨으면 굽기 전에는 출력 패스의 PSO 를 만들지 못해 멈춘다. 캐시가 차 있으면 20 초 안이다.
                warm_log_path = log_path.with_name("merge-branch.shaderwarm.log")   # 빌드 로그(경고)를 덮지 않게 따로
                if not run_process([app, *make_shader_warm_arguments()], cwd=root, log=warm_log_path).succeeded:
                    output.problem(Problem(f"[{ref}] 셰이더 굽기 실패", warm_log_path.as_posix()))
                    return ExitCode.FAILURE
                from verify.shipping_check import run_startup_check   # 기동 확인만 쓰는 모듈(팩 읽기 · 배포 프리셋)을 빌드가 없는 병합이 import 하지 않게
                if run_startup_check(root) != ExitCode.PASSED:
                    output.problem(Problem(f"[{ref}] App 기동 확인 실패 — 테스트를 돌리지 않는다"))
                    return ExitCode.FAILURE
            failed = 0
            seconds = read_script_time_limit("_mergeBranchRunSeconds")
            list_suite = selection.list_run()
            for index, suite in enumerate(list_suite, 1):
                output.progress(index, len(list_suite), f"{suite} …")   # 멈춘 묶음이 로그에서도 보인다
                run = run_process([app, flag("test", "--"), option("test-filter", f"{suite}.*", "--"), flag("unattended")], cwd=app.parent, timeout_seconds=seconds)
                problem = evaluate_run(run, ("PASSED", "NO_TESTS"), seconds)
                if problem is not None:
                    failed += 1
                    _report_failures(suite, problem, run.stdout)
            if editor:
                output.progress(1, 1, "editor …")
                run = run_process([app, flag("test-editor", "--"), flag("unattended")], cwd=app.parent, timeout_seconds=seconds)
                problem = evaluate_run(run, ("PASSED",), seconds)
                output.detail(f"  editor: {problem or _read_result_line(run.stdout)}")
                if problem is not None:
                    failed += 1
                    _report_failures("editor", problem, run.stdout)
            output.step(f"[{ref}] 진 테스트 묶음 {failed}")
            if failed:
                return ExitCode.FAILURE
            if not ref.startswith("@"):
                _remove_merged_worktree(root, ref)
        return ExitCode.PASSED
