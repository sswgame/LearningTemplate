"""
Scripts/verify/merge_branch.py

통합 담당이 작업자 갈래를 하나씩 합친다: 병합 → Release 증분 빌드 → 그 갈래가 바꾼 테스트 묶음, 바뀐 소스를 (헤더를 거쳐서라도) 포함하는 테스트 묶음,
에디터 자체 테스트를 돈다. 묶음 끝 전체 검증은 preflight 몫이고, 여기는 갈래마다 "합친 뒤 빌드 · 바뀐 것에 닿는 테스트가 산다" 까지만 본다.
통과한 갈래의 워크트리와 브랜치를 지운다(Integration.md 병합 절).

  py -3 -m Scripts merge-branch w-a w-b          # 차례로 합치고 멈춘 곳에서 끝난다
  py -3 -m Scripts merge-branch @last            # 이미 커밋한 병합(충돌을 손으로 푼 것)을 빌드 · 테스트만
  py -3 -m Scripts merge-branch @since:<커밋>    # 그 커밋 뒤 바뀐 것을 빌드 · 테스트만
"""

from __future__ import annotations

import argparse
import re
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

from common.command import Command, ScriptContext
from common.compile_database import HEADER_EXTENSIONS, SOURCE_EXTENSIONS, IncludeIndex
from common.exit_code import ExitCode
from common.git import run_git, run_git_or_raise
from common.paths import is_test_path
from common.run_process import run_process
from verify.syntax import find_including_sources, make_include_index

SUITE = re.compile(r"SW_TEST_CASE(?:_F)?\(\s*(\w+)\s*,")
BUILD_INPUT_PREFIXES = ("Source/", "Test/", "cmake/", "CMakeLists")
EDITOR_PREFIXES = ("Test/Unit/Editor/", "Source/Editor/")   # 에디터 케이스는 `--test` 에 없어 `--test-editor` 가 통째로 돈다
# 닿는 테스트 묶음 상한. 묶음마다 App 을 한 번 띄우고(기동 · 케이스 몇 초) 60 이면 몇 분이다. 더 넓게 닿는 공용 헤더 변경은 전체 실행과 같아 preflight 에 맡긴다.
DEPENDENT_SUITE_LIMIT = 60


@dataclass(frozen=True)
class SuiteSelection:
    changed: list[str]     # 바뀐 테스트 파일의 묶음
    dependent: list[str]   # 바뀐 소스에 기대는 테스트 TU 의 묶음(바뀐 묶음은 빼고 찾은 차례)
    limit: int

    def list_run(self) -> list[str]:
        return [*self.changed, *self.dependent[:self.limit]]

    def count_dropped(self) -> int:
        return max(0, len(self.dependent) - self.limit)


def find_dependent_tests(list_changed: Sequence[str], index: IncludeIndex, tree_root: Path) -> list[str]:
    """바뀐 Source 파일을 다른 헤더를 거쳐서라도 포함하는 테스트 TU(`Test/…` .cpp, 찾은 차례). 닿음은 구문 확인과 같은 `find_including_sources` 다.
    .cpp 는 링크로 닿는 테스트를 짝 헤더(같은 폴더 · 같은 이름, tidy `select_entries` 와 같은 짝)의 포함으로 읽는다. 바뀐 파일 자신은 뺀다."""
    list_found: list[str] = []
    for name in list_changed:
        path = Path(name)
        suffix = path.suffix.lower()
        if not name.startswith("Source/"):
            continue
        if suffix in HEADER_EXTENSIONS | {".inl"}:
            list_root = [name]
        elif suffix in SOURCE_EXTENSIONS:
            list_root = [path.with_suffix(ext).as_posix() for ext in sorted(HEADER_EXTENSIONS) if (tree_root / path.with_suffix(ext)).is_file()]
        else:
            continue
        for root in list_root:
            list_found += [source for source in find_including_sources(root, index, tree_root) if is_test_path(source)]
    set_changed = set(list_changed)
    return [source for source in dict.fromkeys(list_found) if source not in set_changed]


def select_suite_list(list_changed: Sequence[str], tree_root: Path, index: IncludeIndex, limit: int = DEPENDENT_SUITE_LIMIT) -> tuple[SuiteSelection, bool]:
    """돌 테스트 묶음과, 에디터 자체 테스트를 돌지. 에디터 케이스(`Test/Unit/Editor/`)는 묶음으로 세지 않고 에디터 실행 하나로 돈다."""
    def read_suite_list(list_path: Sequence[str]) -> list[str]:
        return [suite for name in list_path if not name.startswith(EDITOR_PREFIXES) and (tree_root / name).is_file()
                for suite in SUITE.findall((tree_root / name).read_text(encoding="utf-8", errors="replace"))]

    list_changed_test = [name for name in list_changed if name.startswith("Test/") and Path(name).suffix in (".cpp", ".h")]
    list_dependent_test = find_dependent_tests(list_changed, index, tree_root)
    changed = list(dict.fromkeys(read_suite_list(list_changed_test)))
    dependent = [suite for suite in dict.fromkeys(read_suite_list(list_dependent_test)) if suite not in changed]
    editor = any(name.startswith(EDITOR_PREFIXES) for name in [*list_changed, *list_dependent_test])
    return SuiteSelection(changed, dependent, limit), editor


def read_result_line(stdout: str) -> str:
    return next((line for line in reversed(stdout.splitlines()) if "TEST_RESULT=" in line), "TEST_RESULT=?")


def report_failures(stdout: str) -> None:
    print("\n".join(line for line in stdout.splitlines() if "FAILED" in line or "error:" in line)[:2000])


def remove_merged_worktree(root, branch: str) -> None:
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
            print(f"[{branch}] 워크트리를 지우지 못했다(커밋 안 한 변경?) — {path}: {removed.stderr.strip()}")
            return
    deleted = run_git(["branch", "-d", branch], cwd=root)
    print(f"[{branch}] 워크트리 · 브랜치 정리" + ("" if deleted.succeeded else f" — 브랜치는 남김: {deleted.stderr.strip()}"))


class MergeBranchCommand(Command):
    name = "merge-branch"
    help = ("작업자 갈래를 하나씩 합치고 Release 증분 빌드 뒤 바뀐 테스트 묶음과 바뀐 소스를 포함하는 테스트 묶음을 돈다"
            "(@last · @since:<커밋> 은 합치지 않고 빌드 · 테스트만) — 통합 담당용")

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("refs", nargs="+", help="합칠 갈래, 또는 @last · @since:<커밋>")
        # 작업자 여럿이 같은 기계에서 돌 때 병렬 8 도 clang 이 메모리 부족으로 죽었다(2026-12-05). 기본은 4.
        parser.add_argument("--jobs", type=int, default=4, help="빌드 병렬 수")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        app = root / "build/Ninja-Release/Bin/App.exe"
        log_path = root / "build/Ninja-Release/Testing/Logs/merge-branch.log"
        log_path.parent.mkdir(parents=True, exist_ok=True)
        for ref in args.refs:
            if ref == "@last" or ref.startswith("@since:"):
                before = run_git_or_raise(["rev-parse", "HEAD^1" if ref == "@last" else ref[len("@since:"):]], cwd=root).strip()
            else:
                before = run_git_or_raise(["rev-parse", "HEAD"], cwd=root).strip()
                merge = run_git(["merge", "--no-edit", ref], cwd=root)
                if not merge.succeeded:
                    print(f"[{ref}] 병합 멈춤 — 충돌을 풀어 커밋한 뒤 `merge-branch @last` 로 잇는다:")
                    print("\n".join(line for line in (merge.stdout + merge.stderr).splitlines() if "CONFLICT" in line or "error" in line.lower()))
                    return ExitCode.FAILURE
            list_changed = run_git_or_raise(["diff", "--name-only", before, "HEAD"], cwd=root).split()
            selection, editor = select_suite_list(list_changed, root, make_include_index(root))   # 병합마다 새로 짓는다(앞 병합이 포함을 바꿨다)
            print(f"[{ref}] 바뀐 파일 {len(list_changed)} · 바뀐 테스트 {len(selection.changed)} · 닿는 테스트 {len(selection.dependent)} · "
                  f"뺀 것 {selection.count_dropped()}(묶음 수, 상한 {selection.limit} 넘은 것은 preflight 가 돈다)")
            if any(name.startswith(BUILD_INPUT_PREFIXES) or name.endswith("CMakeLists.txt") for name in list_changed):
                build = run_process(["cmake", "--build", "--preset", "Ninja-Release", "-j", str(args.jobs)], cwd=root, capture=False, log=log_path)
                if not build.succeeded:
                    print(f"[{ref}] 빌드 실패 — {log_path}")
                    return ExitCode.FAILURE
                print(f"[{ref}] 빌드 통과")
            failed = 0
            for suite in selection.list_run():
                run = run_process([app, "--test", f"--test-filter={suite}.*", "-unattended"], cwd=app.parent)
                line = read_result_line(run.stdout)
                if "PASSED" not in line and "NO_TESTS" not in line:
                    failed += 1
                    print(f"  {suite}: {line}")
                    report_failures(run.stdout)
            if editor:
                run = run_process([app, "--test-editor", "-unattended"], cwd=app.parent)
                line = read_result_line(run.stdout)
                print(f"  editor: {line}")
                if "PASSED" not in line:
                    failed += 1
                    report_failures(run.stdout)
            print(f"[{ref}] 진 테스트 묶음 {failed}")
            if failed:
                return ExitCode.FAILURE
            if not ref.startswith("@"):
                remove_merged_worktree(root, ref)
        return ExitCode.PASSED
