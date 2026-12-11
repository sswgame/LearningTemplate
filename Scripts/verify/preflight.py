"""
묶음 끝 전체 검증: Windows(린트, Release · ASan · 서버 · 배포 빌드, 단위 · ctest)가 모두 통과한 뒤에만 Linux 를 돌린다. 입구는 `bash Scripts/verify/preflight.sh` 하나다.

단계는 `preflight_stages.py` 의 클래스 하나씩이고(`--help` 끝에 차례대로 찍힌다), 돌릴 명령의 차례는 `--dry-run` 이 찍는다.

- 로그는 build/<프리셋>/Testing/Logs/verify.* · build/verify.*.log.
- 시작에 작업 트리가 깨끗해야 하고(검증한 것이 커밋 그 자체), 끝에 HEAD 가 그대로이고 추적 파일이 바뀌지 않았어야 한다. Windows 가 모두 통과하면 build/verify.ok 에 sha 를 적고
  끝 줄 WINDOWS_OK=<sha> 를 찍는다 — git pre-push 훅(`verify-history pre-push`)이 main 으로 가는 sha 가 그것인지 본다. Linux 까지 돌면 VERIFIED=<sha> 가 마지막 줄이다.
  실제 실행은 시작에서 git 훅을 다시 깐다(`setup` 이 까는 것과 같다) — 훅이 부르는 명령 이름이 바뀌어도 이 검증 뒤의 push 는 새 꼴의 훅으로 간다.
- 하위 명령 `startup-check`: 지어 둔 Ninja-Release App 을 짧은 시한으로 띄워 모듈 형식 등록을 마치고 주 창을 여는지 본다. build 단계가 Release 빌드 바로 뒤에 부르고, 지면 뒤 빌드 · 테스트를 돌리지 않는다.
- 하위 명령 `shipping-check [--skip-build]`: 배포 구성 기동 · 종료 확인(`shipping_check.py`) 하나만 돈다. build 단계가 자식으로 이것을 부른다.
- 하위 명령 `tidy --sha <sha>`: 바뀐 파일 clang-tidy 하나만 돌고 결과를 제 로그 끝 줄(TIDY_RESULT=) · 통과 기록(tidy)에만 남긴다. 묶음 검증이 ASan 빌드 뒤 떼어 띄우고 기다리지 않는다.
  다음 실행이 시작에서 그 끝 줄을 찍는다(판정 · 끝 줄에 넣지 않는다).
- 지면 끝 줄은 WINDOWS_FAILED · CHANGED_FAILED(뒤 단계를 시작하지 않는다), WINDOWS_OK 뒤에는 LOAD_FAILED · LINUX_FAILED · SANITIZE_FAILED(나머지를 돌고 끝에서 진다)다.
- gpu-release 는 바뀐 것만 돈다(`gpu_scope.py`). --full 이면 Release ctest 전부다.
- --from 은 앞 단계를 건너뛴다. 앞 단계가 통과한 뒤 바뀐 것이 그 단계에 영향을 주지 않을 때만 쓴다(실패한 단계부터 다시 돌린다 — linux 는 Windows 가 이미 통과했고 그 뒤 고친 것이
  Linux 쪽 스크립트 · 환경뿐일 때). 끝 줄에 어디서 시작했는지 적는다. build 를 건너뛰어도 뒤 단계가 쓸 프리셋은 증분 빌드한다.
- --rerun-failed 는 직전 실행에서 진 테스트 이름(build/verify.failed_tests.json)을 적은 칸 가운데 단계 차례에서 가장 앞의 단계를 골라 그 단계부터 돈다. 그 단계의 칸은 모두 함께 좁힌다:
  cpu.nogpu(ASan nogpu ctest, 그 이름만 -R) · cpu.server(Server --test 의 진 케이스, 그 이름만 --test-filter. cpu 의 다른 하위 일은 진 커밋에서 통과했으면 건너뛴다), gpu-release(Release ctest, 그 이름만 -R),
  linux(`linux-verify all --only=` 로 빌드 뒤 진 일 · 체인만, --no-linux 면 고르지 않는다). 진 커밋에서 앞 단계가 통과했거나
  진 실행이 --from 으로 면제했고(진 기록의 skipped) 그 뒤 바뀐 파일이 모두 _nonInputPaths 나 _rerunFailedPaths(시나리오 · 골든 · 테스트 폴더 · 세션 스크립트) 안일 때만 받는다. 아니면 까닭을 찍고 멈춘다(단계 전체를 돌린다).
  모두 통과하면 그 단계 기록을 HEAD 로 잇고 남은 단계는 평소대로 돈다.
- 단계 기록: 단계가 통과하면 그 sha 를 build/verify.stages.json 에 적고, 다음 실행에서 그 sha 뒤 바뀐 파일이 모두 입력이 아닌 경로(Config/Dev/Verify.json 의 _nonInputPaths — 문서 ·
  스킬)면 그 단계를 건너뛴다. 거꾸로 적는 목록이라 빠뜨리면 더 돌 뿐이다. lint --all 은 문서 · 스킬도 읽어 build 범위면 늘 돈다.
- 이력(Saved/TestHistory/history.sqlite): ctest 보고는 단계 시작 표지 뒤의 것만 이 sha · 검증 실행(verify)으로 쌓고, 단계마다 걸린 시간을 쌓아 시작 줄의 예상 시간(p50)으로 쓴다.
- ctest 는 격리 표(Config/Rules/TestSelection/Quarantine.json)를 -E 로 빼고 돈다(만료가 지났으면 처음에 진다). 슬롯 수는 Config/Dev/Verify.json 의 _ctestJobs 를 상한으로, 남은 커밋 메모리에 들어가는 만큼이다(_jobMegabytes).
- Debug 는 짓지 않는다 — 단언 · 검사는 SW_DO_CHECKS 로 Release 에 있고, CPU 단위는 ASan(Release + clang-cl ASan)이 돈다(사용자 결정 2026-11-18).
- 체인(부하 측정 제외)은 그래픽 API 검증 층(-rhi-validation) · 교착 탐지(-deadlock-detection) · bindless 죽은 번호 검사를 켠다 — 검증 층 오류 · 경고는 로그 게이트에서 진다.
"""

from __future__ import annotations

import argparse
import datetime
import inspect
import os
import sys
from typing import IO

from common.command import Command, ScriptContext
from common.exit_code import ExitCode
from common.git import read_head_commit
from common.host_platform import is_windows_host
from verify.history_store import make_ctest_exclude, read_quarantine
from verify.preflight_run import PreflightParams, PreflightRun, StageContext, list_start_names, list_tree_changes, make_windows_failure
from verify.preflight_stages import MAX_TREE_LINES, RELEASE, SANITIZER, SERVER, TidyStage, list_records_before, list_rerun_targets, list_stages
from verify.verify_record import VerifyFailure, plan_rerun, reset_failures
from common.verify_config import count_memory_jobs, read_verify_number
from setup.git_hooks import install_pre_commit_hook


def hold_verify_lock(path) -> IO[bytes] | bool:
    """잠금 파일을 열어 프로세스가 끝날 때까지 배타 잠금을 쥡니다. 다른 프로세스가 쥐고 있으면 False 입니다(돌려준 파일을 닫지 않고 쥔다)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    handle = open(path, "a+b")
    try:
        if is_windows_host():
            import msvcrt
            handle.seek(0)
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        handle.close()
        return False
    return handle


def report_last_tidy(shell: StageContext) -> None:
    """앞 실행이 떼어 띄운 tidy 의 결과를 찍기만 한다 — 판정 · 끝 줄 · build/verify.ok 에 넣지 않는다."""
    lock = hold_verify_lock(shell.root / TidyStage.lock)
    if lock is False:
        shell.write_line(f"[tidy] 앞 실행의 tidy 가 아직 돈다({TidyStage.lock}) - 기다리지 않는다. 이번 tidy 는 잠금을 못 잡고 물러난다")
        return
    lock.close()
    shell.write_line(f"[tidy] 지난 결과: {TidyStage().read_last_result(shell.root) or f'없음({TidyStage.log})'}")


class PreflightCommand(Command):
    name = "preflight"
    help = "묶음 끝 검증(입구는 bash Scripts/verify/preflight.sh 하나) — 린트 · 빌드 · 단위 · 바뀐 것이 닿는 체인 · Linux, 끝 줄 WINDOWS_OK=<sha> · VERIFIED=<sha>(--from · --rerun-failed · --full · --no-linux · --record · --show · --dry-run)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.prog = "bash Scripts/verify/preflight.sh"
        parser.allow_abbrev = False
        list_stage = list_stages()
        parser.epilog = f"{parser.epilog}\n단계(도는 차례):\n" + "\n".join(f"  {stage.name:<12} {inspect.cleandoc(type(stage).__doc__)}" for stage in list_stage)
        list_name = list_start_names(list_stage)
        parser.add_argument("--from", dest="start", choices=list_name, default=list_name[0], help="앞 단계를 건너뛰고 이 단계부터")
        parser.add_argument("--rerun-failed", action="store_true",
                            help="직전 실행에서 진 테스트(build/verify.failed_tests.json 의 cpu.nogpu · cpu.server · gpu-release · linux 칸 가운데 가장 앞 단계의 것)만 그 단계부터 다시. 그 뒤 바뀐 파일이 테스트 · 스크립트 범위(Verify.json _rerunFailedPaths)를 벗어나면 거절")
        parser.add_argument("--full", action="store_true", help="gpu-release 가 바뀐 것만 대신 Release ctest 전부를 돈다(참조 표에 없는 에셋 · 빌드 밖 입력을 바꿨을 때)")
        parser.add_argument("--no-linux", action="store_true", help="Windows 까지만(Linux 골든이 곧 바뀌는 묶음 사이)")
        parser.add_argument("--record", action="store_true", help="Linux 골든을 기록한다(linux-verify all --record — 통과 기록을 남기지 않는다)")
        parser.add_argument("--show", action="store_true", help="게임 · 에디터 테스트 창을 화면에 띄우고 테스트를 하나씩 돌린다(사람이 지켜볼 때 — 판정 · 골든은 같다)")
        parser.add_argument("--dry-run", action="store_true", help="돌릴 명령만 차례대로 찍는다")
        sub = parser.add_subparsers(dest="mode", metavar="startup-check | shipping-check | tidy")
        sub.add_parser("startup-check", help="지어 둔 Ninja-Release App 을 띄워 모듈 형식 등록을 마치고 주 창을 여는지 본다(시한 TimeLimits.json _appStartupSeconds, build 단계 · merge-branch 가 부른다)")
        shipping = sub.add_parser("shipping-check", help="배포 프리셋 둘(클라이언트 · 서버 · 개발 인자 거절)을 빌드하고 산출물의 기동 · 종료만 본다(build 단계가 부른다)")
        shipping.add_argument("--skip-build", action="store_true", help="빌드를 건너뛰고 지어 둔 산출물만 띄운다")
        tidy = sub.add_parser("tidy", help="바뀐 파일 clang-tidy 를 돌고 결과를 제 로그 끝 줄(TIDY_RESULT=) · 통과 기록 tidy 에만 남긴다(묶음 검증이 떼어 띄운다)")
        tidy.add_argument("--sha", required=True, help="검증하는 커밋 — 통과 기록 · 단계 시간을 이 sha 로 적는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        sys.stdout.reconfigure(newline="\n")   # 끝 줄을 읽는 쪽(셸 · 감시)이 CR 을 떼지 않아도 되게
        root = context.root
        if args.mode is not None and (args.dry_run or args.no_linux or args.record or args.show or args.rerun_failed or args.full
                                      or args.start != self.parser.get_default("start")):
            self.parser.error(f"{args.mode} 는 --from · --rerun-failed · --full · --no-linux · --record · --show · --dry-run 을 받지 않는다")
        if args.mode == "startup-check":
            from verify.shipping_check import run_startup_check
            return run_startup_check(root)
        if args.mode == "shipping-check":
            from verify.shipping_check import run_shipping_check   # 배포 확인만 쓰는 모듈(팩 읽기 · 시한 설정)을 묶음 검증이 import 하지 않게
            return run_shipping_check(root, args.skip_build)
        if args.mode == "tidy":
            lock = hold_verify_lock(root / TidyStage.lock)
            if lock is False:
                print(f"앞 tidy 가 아직 돈다({TidyStage.lock}) - 물러난다")
                return ExitCode.USAGE_ERROR
            return TidyStage().run_detached(StageContext(root, args.sha, PreflightParams(TidyStage.last_start, 1), ""))
        if args.rerun_failed and (args.start != self.parser.get_default("start") or args.full):
            self.parser.error("--rerun-failed 는 --from · --full 을 받지 않는다(진 기록 칸을 적은 단계부터 진 것만 돈다)")
        try:
            ctest_jobs = int(read_verify_number("_ctestJobs", root))
            for preset in (RELEASE, SANITIZER, SERVER):   # 메모리 추정치가 빠졌으면 갈래 안이 아니라 시작에서 멈춘다
                count_memory_jobs(preset.preset, ctest_jobs, root)
        except SystemExit as error:
            print(error)
            return ExitCode.USAGE_ERROR
        # 빌드 · 구성 · ctest 는 메인 작업 폴더 하나에서만(공용 vcpkg · 디스크, 사용자 지시 2026-11-12) — 연결된 워크트리는 .git 이 파일이다.
        if (root / ".git").is_file() and not args.dry_run:
            print(f"워크트리({root})에서 묶음 검증을 시작하지 않는다 — 메인 작업 폴더에서 돌린다(--dry-run 은 된다)")
            return ExitCode.USAGE_ERROR
        # 같은 작업 폴더에서 두 검증이 겹치면 구성 · ctest · Changed 결과 폴더를 서로 덮어 가짜 실패가 난다(2026-11-26). OS 파일 잠금이라 프로세스가 죽으면 풀린다.
        lock_file = None if args.dry_run else hold_verify_lock(root / "build" / "verify.lock")
        if lock_file is False:
            print("다른 묶음 검증이 이 작업 폴더에서 돌고 있다(build/verify.lock) — 그것이 끝난 뒤 돌린다")
            return ExitCode.USAGE_ERROR
        if args.show:
            os.environ["SW_SHOW_WINDOWS"] = "1"   # 무인 실행의 창 숨김만 끈다(App 이 본다)
            ctest_jobs = 1
        sha = read_head_commit(root)
        list_change = list_tree_changes(root)
        if list_change and not args.dry_run:
            print("작업 트리가 깨끗하지 않다 — 커밋한 뒤 돌린다(검증한 SHA 와 트리가 달라진다):", *list_change[:MAX_TREE_LINES], sep="\n")
            return ExitCode.USAGE_ERROR
        if list_change:
            print("[dry] 작업 트리가 깨끗하지 않다 — 실제 실행은 여기서 멈춘다", flush=True)
        if not args.dry_run:
            install_pre_commit_hook(root)

        start, map_rerun, rerun_base = args.start, {}, ""
        if args.rerun_failed:
            list_target = list_rerun_targets(args.no_linux)
            map_rerun, rerun_base, reason = plan_rerun(root, sha, [(list_record, list_records_before(stage)) for stage, list_record in list_target])
            print(f"[RerunFailed] {reason}", flush=True)
            if not map_rerun:
                return ExitCode.USAGE_ERROR
            start = next(stage for stage, list_record in list_target if set(map_rerun) <= set(list_record))
        shell = StageContext(root, sha, PreflightParams(start, ctest_jobs, args.dry_run, args.no_linux, args.record, map_rerun, rerun_base, args.full), "")
        report_last_tidy(shell)
        # 끝났다고 적힌 할 일 줄(커밋 꼬리말 `NEXT: <줄 앞말> 끝`)이 docs/NEXT.md 에 남아 있으면 여기서 멈춘다 — 줄을 지운 커밋이 검증할 sha 여야 한다.
        if not shell.run_record_command("next-done") and not args.dry_run:
            return ExitCode.USAGE_ERROR
        # 강제로 끝난 git 의 찌꺼기 잠금을 먼저 알린다 — 검증이 끝난 뒤의 커밋 · 병합이 거기서 멈춘다. 검증 자체는 막지 않는다.
        if not shell.run_record_command("git-locks"):
            shell.write_line("git 잠금 파일이 남아 있다(위 줄) - 도는 git 이 없으면 py -3 -m Scripts git-locks --remove")
        # 격리 표의 테스트를 ctest -E 로 뺀다. 만료가 지났거나 칸이 빠진 표는 검증 실패다(격리가 말없이 늘어지지 않게).
        list_quarantine, list_problem = read_quarantine(root, datetime.date.today())
        if list_problem:
            for problem in list_problem:
                shell.write_line(f"  - {problem}")
            if not args.dry_run:   # 실행기(PreflightRun)가 요약을 비우기 전에 멈추므로 여기서 비우고 적는다
                reset_failures(root)
                shell.record_failures(VerifyFailure.from_quarantine_problems("quarantine", list_problem))
            shell.write_line(make_windows_failure("quarantine table", sha))
            return ExitCode.FAILURE
        shell.quarantine_exclude = make_ctest_exclude(list_quarantine)
        if shell.quarantine_exclude:
            shell.write_line(f"격리로 뺀다: {shell.quarantine_exclude}")
        return PreflightRun(shell, list_stages()).run()
