"""
Scripts/verify/merge_branch.py

통합 담당이 작업자 갈래를 하나씩 합친다: 병합 → Release 증분 빌드 → 그 갈래가 바꾼 테스트 묶음과 에디터 자체 테스트만 돈다.
묶음 끝 전체 검증은 preflight 몫이고, 여기는 갈래마다 "합친 뒤 빌드 · 바뀐 테스트가 산다" 까지만 보고, 통과한 갈래의 워크트리와 브랜치를 지운다(Integration.md 병합 절).

  py -3 -m Scripts merge-branch w-a w-b          # 차례로 합치고 멈춘 곳에서 끝난다
  py -3 -m Scripts merge-branch @last            # 이미 커밋한 병합(충돌을 손으로 푼 것)을 빌드 · 테스트만
  py -3 -m Scripts merge-branch @since:<커밋>    # 그 커밋 뒤 바뀐 것을 빌드 · 테스트만
"""

from __future__ import annotations

import argparse
import re
from common.command import Command, ScriptContext
from common.exit_code import ExitCode
from common.git import run_git, run_git_or_raise
from common.run_process import run_process

SUITE = re.compile(r"SW_TEST_CASE(?:_F)?\(\s*(\w+)\s*,")
BUILD_INPUT_PREFIXES = ("Source/", "Test/", "cmake/", "CMakeLists")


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
    help = "작업자 갈래를 하나씩 합치고 Release 증분 빌드 뒤 그 갈래가 바꾼 테스트 묶음만 돈다(@last · @since:<커밋> 은 합치지 않고 빌드 · 테스트만) — 통합 담당용"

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
            suites: set[str] = set()
            for name in list_changed:
                path = root / name
                if name.startswith("Test/") and path.suffix in (".cpp", ".h") and path.exists():
                    suites.update(SUITE.findall(path.read_text(encoding="utf-8", errors="replace")))
            print(f"[{ref}] 바뀐 파일 {len(list_changed)}, 테스트 묶음 {len(suites)}")
            if any(name.startswith(BUILD_INPUT_PREFIXES) or name.endswith("CMakeLists.txt") for name in list_changed):
                build = run_process(["cmake", "--build", "--preset", "Ninja-Release", "-j", str(args.jobs)], cwd=root, capture=False, log=log_path)
                if not build.succeeded:
                    print(f"[{ref}] 빌드 실패 — {log_path}")
                    return ExitCode.FAILURE
                print(f"[{ref}] 빌드 통과")
            failed = 0
            for suite in sorted(suites):
                run = run_process([app, "--test", f"--test-filter={suite}.*", "-unattended"], cwd=app.parent)
                line = read_result_line(run.stdout)
                if "PASSED" not in line and "NO_TESTS" not in line:
                    failed += 1
                    print(f"  {suite}: {line}")
                    report_failures(run.stdout)
            if any(name.startswith(("Test/Unit/Editor/", "Source/Editor/")) for name in list_changed):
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
