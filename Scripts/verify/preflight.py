"""
묶음 끝 전체 검증: Windows(린트, Release · 서버 · 배포 빌드, 웹 배포 빌드, 단위 · ctest)가 모두 통과한 뒤에만 Linux 를 돌린다. 입구는 `bash Scripts/verify/preflight.sh` 하나다.

단계는 `preflight_stages.py` 의 클래스 하나씩이고(`--help` 끝에 차례대로 찍힌다), 돌릴 명령의 차례는 `--dry-run` 이 찍는다.

- 로그는 build/<프리셋>/Testing/Logs/verify.* · build/Verify/*.log.
- 시작에 작업 트리가 깨끗해야 하고(검증한 것이 커밋 그 자체), 끝에 HEAD 가 그대로이고 추적 파일이 바뀌지 않았어야 한다. Windows 가 모두 통과하면 build/Verify/ok 에 sha 를 적고
  끝 줄 WINDOWS_OK=<sha> 를 찍는다 — git pre-push 훅(`verify-history pre-push`)이 main 으로 가는 sha 가 그것인지 본다. Linux 까지 돌면 VERIFIED=<sha> 가 마지막 줄이다.
  실제 실행은 시작에서 git 훅을 다시 깐다(`setup` 이 까는 것과 같다) — 훅이 부르는 명령 이름이 바뀌어도 이 검증 뒤의 push 는 새 꼴의 훅으로 간다.
- 하위 명령 `startup-check`: 지어 둔 Ninja-Release App 을 짧은 시한으로 띄워 모듈 형식 등록을 마치고 주 창을 여는지 본다. build 단계가 셰이더를 구운 뒤에 부르고, 지면 팩 굽기 · 테스트를 돌리지 않는다.
- 하위 명령 `shipping-check [--skip-build]`: 배포 구성 기동 · 종료 확인(`shipping_check.py`) 하나만 돈다. build 단계가 자식으로 이것을 부른다.
- 하위 명령 `tidy --sha <sha>`: 바뀐 파일 clang-tidy 하나만 돌고 결과를 제 로그 끝 줄(TIDY_RESULT=) · 통과 기록(tidy)에만 남긴다. 묶음 검증은 띄우지 않고 사용자가 시킬 때 돌린다(사용자 결정 2026-12-31).
  다음 실행이 시작에서 그 끝 줄을 찍는다(판정 · 끝 줄에 넣지 않는다). 떼어 띄우는 단계(`BackgroundStage`)마다 이 꼴의 하위 명령이 단계 표에서 생긴다.
  떼어 띄운 단계가 도는 동안 메인 작업 폴더는 다음 묶음으로 옮겨 간다. tidy 는 그 sha 에 고정한 트리(임시 폴더의 떼어 낸 워크트리)를 읽고, 진단은 build/Verify/tidy.diagnostics.json 에 남겨
  다음 실행이 그 sha 뒤 바뀐 파일의 것을 가리고 찍는다. 도는 동안 읽는 것이 바뀐 실행의 결과 줄은 STALE 이다(tidy 는 생성 헤더 사본을 뜨는 사이 옮겨 간 HEAD, 주기 검증은 도는 동안 옮겨 간 HEAD — 버린 결과라 통과도 실패도 아니다).
- 하위 명령 `periodic --sha <sha>`: 주기 검증(시나리오 전부 × 모든 백엔드 · 결정성 전부). 묶음 검증이 Linux 까지 끝낸 뒤 떼어 띄우고 기다리지 않는다. 결과 줄은 PERIODIC_RESULT= 이고
  다음 실행이 시작에서 그 줄과 진 줄을 찍는다. App 을 띄우는 단계라 다음 묶음 검증 · merge-branch 가 시작하면 물러난다(build/Verify/periodic.lock.stop, 결과 INTERRUPTED). 통과한 항목은 남아 다시 띄운 실행이 잇는다.
- 지면 끝 줄은 WINDOWS_FAILED · CHANGED_FAILED, WINDOWS_OK 뒤에는 LINUX_FAILED 다. 하나가 져도 입력이 마련된 나머지는 끝까지 돌고, 끝 줄에 진 단계마다 한 줄과 입력이 없어 돌지 않은 단계를 찍는다.
- load(부하 측정)는 성능 최적화 때만 돈다(사용자 결정 2026-12-28). 기본 실행과 주기 검증에 없고 `--from load` 나 `--until load` 로 고를 때만 gpu-release 뒤에서 부하 항목 전부를 돈다
  (측정만 볼 때는 `--from load --until load`). 부하 시나리오의 profile.report.json 을 `load-budget check` 가 Scripts/verify/LoadBudgets.json 과 견준다(규모마다의 예산 · 증가율 · 메모리 기울기).
- changed 는 새 · 바뀐 · 옮긴 시나리오를 체인의 백엔드 나누기대로 돈다(`changed_tests.py` — 판정이 백엔드에 달린 시나리오는 나누기에서도 모든 백엔드다). 나머지 백엔드는 주기 검증이 돈다. --full 이면 모두 네 백엔드다.
- gpu-release 는 바뀐 것만 돈다(`stage_scope.py`). --full 이면 Release ctest 전부다.
- --until 은 그 단계까지만 돌고 멈춘다(끝 줄 `UNTIL_OK=<sha>`). 돈 단계의 통과 기록은 남기고 push 표지(build/Verify/ok) · WINDOWS_OK 는 남기지 않는다 — 병합 담당이 갈래 몇 개마다
  빌드부터 changed 까지만 볼 때 쓰고, push 앞에는 --until 없이 돌린다(남긴 기록이 이 커밋을 덮는 단계는 건너뛴다).
- --from 은 앞 단계를 건너뛴다. 앞 단계가 통과한 뒤 바뀐 것이 그 단계에 영향을 주지 않을 때만 쓴다(실패한 단계부터 다시 돌린다 — linux 는 Windows 가 이미 통과했고 그 뒤 고친 것이
  Linux 쪽 스크립트 · 환경뿐일 때). 끝 줄에 어디서 시작했는지 적는다. build 를 건너뛰어도 뒤 단계가 쓸 프리셋은 증분 빌드하고
  그 빌드 기록(`build.<프리셋>`)을 이 커밋으로 옮긴다.
- 이어 돌기: 단계가 지면 진 이름(`changed` 는 못 끝낸 몫을 고른 파일)을 build/Verify/failed_tests.json 에 적고, 다음 실행은 같은 단계에서 진 이름과 진 커밋 뒤 바뀐 것만 돈다(`verify_record.find_resume_point`).
  changed(못 끝낸 몫 + 그 뒤 바뀐 파일이 닿는 항목. 도중에 끊긴 실행도 같고, 입력이 같은 통과 항목은 `item_inputs.py` 가 더 뺀다) · cpu.server(그 케이스만 --test-filter. cpu 의 다른 하위 일은 진 커밋에서 통과했으면 건너뛴다) ·
  gpu-release(진 항목 + 그 뒤 바뀐 것이 닿는 시나리오 항목. 진 체인은 통과가 유효한 단계를 함께 적어 진 단계 · 돌지 못한 단계 · 그 뒤 바뀐 것이 닿는 단계만 돈다. 범위로 도는 실행은 못 끝낸 항목을 돌면서 적어, 단계 시한에 끊기거나 죽어도 통과한 항목을 다시 돌지 않는다) · linux(`linux-verify all --only=` 로 빌드 뒤 진 일 · 체인만)가 같은 기록 하나를 쓴다. 소스가 바뀌어도 통과한 항목은 다시 돌지 않고,
  진 커밋이 그 단계의 범위 기준(마지막 통과 커밋)의 자손이 아니면 잇지 않는다. --full 은 기록을 보지 않는다.
- 단계 기록: 단계가 통과하면 그 sha 를 build/Verify/stages.json 에 적고, 다음 실행에서 그 sha 뒤 바뀐 파일이 모두 입력이 아닌 경로(Scripts/verify/Verify.json 의 _nonInputPaths — 문서 ·
  스킬)면 그 단계를 건너뛴다. 거꾸로 적는 목록이라 빠뜨리면 더 돌 뿐이다. lint --all 은 문서 · 스킬도 읽어 build 범위면 늘 돈다.
  `_stageNonInputPaths` 는 경로마다 그것을 읽지 않는 단계만 건너뛰게 한다(LoadBudgets.json 만 바뀌면 build · changed · cpu 는 건너뛰고 gpu-release 는 돈다).
  검증 스크립트(Scripts/verify 의 .py)만 바뀌면 그 스크립트를 실행하는 단계만 돈다(`verify_record._read_stage_scripts` — load 단계만 고치면 build · cpu · gpu-release 는 건너뛴다).
- 이력(build/State/TestHistory/history.sqlite): ctest 보고는 단계 시작 표지 뒤의 것만 이 sha · 검증 실행(verify)으로 쌓고, 단계마다 걸린 시간을 쌓아 시작 줄의 예상 시간(p50)으로 쓴다.
  changed 의 시나리오 묶음도 verify 로 쌓이고, 새 시나리오의 결정성 실행은 일부러 되풀이한 것이라 rerun 으로 쌓인다(`changed_tests.py` — 흔들림 판정은 verify 만 센다).
- 빌드 시간: 프리셋 빌드가 통과할 때마다 `.ninja_log` 를 요약해(타깃 · TU 상위, 앞 커밋과의 차이) 같은 이력과 build/<프리셋>/Testing/Logs/verify.buildtime.log 에 남기고 합계 한 줄을 찍는다. 판정에 들지 않는다.
- ctest 는 격리 표(Scripts/verify/Quarantine.json)를 -E 로 빼고 돈다(만료가 지났으면 처음에 진다). 슬롯 수는 Scripts/verify/Verify.json 의 _ctestJobs 를 상한으로, 남은 커밋 메모리에 들어가는 만큼이다(_jobMegabytes).
- 시한: 단계마다 Config/Dev/TimeLimits.json `_scripts` 의 `_preflight<단계>Seconds` 가 그 단계와 갈래가 띄우는 자식 전체의 시한이다. 넘기면 그 단계가 띄운 자식 트리만 pid 로 끝내고
  실패 요약에 Timeout 으로 적는다. 시한 칸이 없는 단계는 자식을 띄우지 못한다(tree 뿐).
- Debug 는 build 단계 끝에서 짓기만 한다(컴파일 · 링크 오류와 경고용, 사용자 결정 2026-12-18). 테스트는 돌리지 않는다 — 단언 · 검사는 SW_DO_CHECKS 로 Release 에 있고, CPU 단위는 gpu-release 의 Release ctest 가 돈다. 새니타이저는 묶음 검증에 없다(지시 2026-12-13) — `linux-verify sanitize` 로 따로 돌린다.
- 체인(부하 측정 항목은 제외 — 같은 부하 시나리오를 재지 않고 도는 `Scenario.load_check` 는 든다)은 그래픽 API 검증 층(-rhi-validation) · 교착 탐지(-deadlock-detection) · bindless 죽은 번호 검사를 켠다 — 검증 층 오류 · 경고는 로그 게이트에서 진다.
"""

from __future__ import annotations

import argparse
import datetime
import inspect
import os
from pathlib import Path
from typing import IO

from common.command_output import Problem, Severity, output
from common.script_command import Command, ScriptContext
from common.run_process import ExitCode, wait_until
from common.git import list_tree_changes, read_head_commit
from common.host_platform import is_windows_host
from common.key_tables import read_script_time_limit
from verify.verify_record import make_ctest_exclude, read_quarantine
from verify.preflight_run import STOP_POLL_SECONDS, BackgroundStage, PreflightRun, list_start_names
from verify.stage_context import SHOW_WINDOWS_VARIABLE, PreflightParams, StageContext, make_windows_failure
from verify.preflight_stages import MAX_TREE_LINES, RELEASE, SERVER, list_stages
from verify.verify_record import QUARANTINE_TABLE, VERIFY_FOLDER, VerifyFailure, reset_failures
from common.verify_config import count_memory_jobs, read_verify_number
from environment_setup.setup import install_pre_commit_hook


def hold_verify_lock(path: Path) -> IO[bytes] | bool:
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


def _list_background_stages() -> list[BackgroundStage]:
    return [stage for stage in list_stages() if isinstance(stage, BackgroundStage)]


def _is_unlocked(path: Path) -> bool:
    """잠금 파일을 쥔 프로세스가 없나(잡아 보고 곧바로 놓는다)."""
    lock = hold_verify_lock(path)
    if lock is False:
        return False
    lock.close()
    return True


def stop_interruptible_stages(root: Path) -> list[str]:
    """
    App 을 띄우는 떼어 낸 단계(`BackgroundStage.stop_time_limit` — 주기 검증)가 돌고 있으면 물러나게 하고 그 잠금이 풀릴 때까지 기다린다. 시한 안에 못 물러난 단계 이름을 돌려준다.
    Release 를 짓거나 그 App 을 띄우기 전에 부른다(묶음 검증 · merge-branch). 그 단계가 `Bin/` 의 실행 파일을 쥐고 있으면 링크가 막히고, GPU 를 다투면 시간 판정이 흔들린다.
    표지는 돌고 있지 않아도 만들고 지우지 않는다. 방금 떠서 아직 잠금을 못 잡은 프로세스도 보고 물러나며, 다음에 그 단계를 띄우는 실행이 지운다(`BackgroundStage.stop_request`).
    """
    list_stuck: list[str] = []
    for stage in _list_background_stages():
        if stage.stop_time_limit is None:
            continue
        request = root / stage.stop_request
        request.parent.mkdir(parents=True, exist_ok=True)
        request.touch()
        if not wait_until(lambda: _is_unlocked(root / stage.lock), read_script_time_limit(stage.stop_time_limit), poll_seconds=STOP_POLL_SECONDS):
            list_stuck.append(stage.name)
    return list_stuck


def report_last_background(shell: StageContext) -> None:
    """앞 실행이 떼어 띄운 단계의 결과와 진 줄을 찍기만 한다 — 판정 · 끝 줄 · build/Verify/ok 에 넣지 않는다."""
    for stage in _list_background_stages():
        if not _is_unlocked(shell.root / stage.lock):
            shell.write_line(f"[{stage.name}] 앞 실행의 것이 아직 돈다({stage.lock}) - 기다리지 않는다. 이번 것은 잠금을 못 잡고 물러난다")
            continue
        last = stage.read_last_result(shell.root)
        # 진 결과는 화면에도 낸다 — 기다리는 사람이 없어 여기서 놓치면 다음 실행까지 모른다
        write = shell.write_step if last.startswith(f"{stage.result_prefix}FAILED ") else shell.write_line
        write(f"[{stage.name}] 지난 결과: {last or f'없음({stage.log})'}")
        # 버린 결과(STALE)의 진 줄은 두 커밋이 섞인 트리의 것이라 찍지 않는다 — 이번 실행이 그 단계를 다시 띄운다.
        for line in () if stage.is_stale(last) else stage.list_failed_lines(shell.root):
            write(f"[{stage.name}] {line}")


class PreflightCommand(Command):
    name = "preflight"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.prog = "bash Scripts/verify/preflight.sh"
        parser.allow_abbrev = False
        list_stage = list_stages()
        parser.epilog = f"{parser.epilog}\n단계(도는 차례):\n" + "\n".join(f"  {stage.name:<12} {inspect.cleandoc(type(stage).__doc__)}" for stage in list_stage)
        list_name = list_start_names(list_stage)
        on_request = " · ".join(stage.name for stage in list_stage if stage.is_on_request and not isinstance(stage, BackgroundStage))
        parser.add_argument("--from", dest="start", choices=list_name, default=list_name[0], help=f"앞 단계를 건너뛰고 이 단계부터({on_request} 는 여기나 --until 로 고를 때만 돈다)")
        parser.add_argument("--until", choices=[stage.name for stage in list_stage if not isinstance(stage, BackgroundStage) and not stage.needs_linux],
                            help="이 단계까지만 돌고 멈춘다(끝 줄 UNTIL_OK=<sha>). push 표지 · WINDOWS_OK 를 남기지 않아 push 할 수 없다 — 병합 담당이 빌드부터 changed 까지만 볼 때 쓴다")
        parser.add_argument("--full", action="store_true", help="앞 실행의 진 기록을 잇지 않고 changed · cpu · gpu-release · linux 가 기준 뒤 전부를 돈다(gpu-release 는 Release ctest 전부, changed 는 모두 네 백엔드 — 참조 표에 없는 에셋 · 빌드 밖 입력을 바꿨을 때)")
        parser.add_argument("--no-linux", action="store_true", help="Windows 까지만(Linux 골든이 곧 바뀌는 묶음 사이)")
        parser.add_argument("--record", action="store_true", help="Linux 골든을 기록한다(linux-verify all --record — 통과 기록을 남기지 않는다)")
        parser.add_argument("--show", action="store_true", help="테스트를 하나씩 돌리며 창을 화면에 띄운다(창만 띄우는 것은 Verify.json `_showWindows` — 판정 · 골든은 같다)")
        parser.add_argument("--dry-run", action="store_true", help="돌릴 명령만 차례대로 찍는다")
        list_background = _list_background_stages()
        sub = parser.add_subparsers(dest="mode", metavar=" | ".join(["startup-check", "shipping-check", *(stage.name for stage in list_background)]))
        sub.add_parser("startup-check", help="지어 둔 Ninja-Release App 을 띄워 모듈 형식 등록을 마치고 주 창을 여는지 본다(시한 TimeLimits.json _appStartupSeconds, build 단계 · merge-branch 가 부른다)")
        shipping = sub.add_parser("shipping-check", help="배포 프리셋 둘(클라이언트 · 서버 · 개발 인자 거절)을 빌드하고 산출물의 기동 · 종료만 본다(build 단계가 부른다)")
        shipping.add_argument("--skip-build", action="store_true", help="빌드를 건너뛰고 지어 둔 산출물만 띄운다")
        for stage in list_background:   # 떼어 띄우는 단계마다 그 단계 하나만 도는 하위 명령(`BackgroundStage.make_command` 이 부르는 꼴)
            detached = sub.add_parser(stage.name, help=f"{stage.title} 하나만 돌고 결과를 제 로그 끝 줄({stage.result_prefix}) · 통과 기록 {stage.record} 에만 남긴다({'시킬 때 돌린다' if stage.is_on_request else '묶음 검증이 떼어 띄운다'})")
            detached.add_argument("--sha", required=True, help="검증하는 커밋 — 통과 기록 · 단계 시간을 이 sha 로 적는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        if args.mode is not None and (args.dry_run or args.no_linux or args.record or args.show or args.full or args.until
                                      or args.start != self.parser.get_default("start")):
            self.parser.error(f"{args.mode} 는 --from · --until · --full · --no-linux · --record · --show · --dry-run 을 받지 않는다")
        if args.mode == "startup-check":
            from verify.shipping_check import run_startup_check
            return run_startup_check(root)
        if args.mode == "shipping-check":
            from verify.shipping_check import run_shipping_check   # 배포 확인만 쓰는 모듈(팩 읽기 · 시한 설정)을 묶음 검증이 import 하지 않게
            return run_shipping_check(root, args.skip_build)
        for stage in _list_background_stages():
            if args.mode != stage.name:
                continue
            lock = hold_verify_lock(root / stage.lock)
            if lock is False:
                output.problem(Problem(f"앞 {stage.name} 이 아직 돈다({stage.lock}) - 물러난다"))
                return ExitCode.USAGE_ERROR
            # 떼어 낸 단계가 ctest 를 돌면 묶음 검증과 같은 슬롯 수 · 격리 표를 쓴다. 표의 문제(지난 만료)는 다음 묶음 검증이 시작에서 알린다.
            options = PreflightParams(stage.last_start, int(read_verify_number("_ctestJobs", root)))
            return stage.run_detached(StageContext(root, args.sha, options, make_ctest_exclude(read_quarantine(root, datetime.date.today())[0])))
        try:
            ctest_jobs = int(read_verify_number("_ctestJobs", root))
            for preset in (RELEASE, SERVER):   # 메모리 추정치가 빠졌으면 갈래 안이 아니라 시작에서 멈춘다
                count_memory_jobs(preset.preset, ctest_jobs, root)
        except SystemExit as error:
            output.problem(Problem(str(error)))
            return ExitCode.USAGE_ERROR
        # 빌드 · 구성 · ctest 는 메인 작업 폴더 하나에서만(공용 vcpkg · 디스크, 사용자 지시 2026-11-12) — 연결된 워크트리는 .git 이 파일이다.
        if (root / ".git").is_file() and not args.dry_run:
            output.problem(Problem(f"워크트리({root})에서 묶음 검증을 시작하지 않는다", fix="메인 작업 폴더에서 돌린다(--dry-run 은 된다)"))
            return ExitCode.USAGE_ERROR
        # 같은 작업 폴더에서 두 검증이 겹치면 구성 · ctest · Changed 결과 폴더를 서로 덮어 가짜 실패가 난다(2026-11-26). OS 파일 잠금이라 프로세스가 죽으면 풀린다.
        lock_file = None if args.dry_run else hold_verify_lock(root / VERIFY_FOLDER / "lock")
        if lock_file is False:
            output.problem(Problem(f"다른 묶음 검증이 이 작업 폴더에서 돌고 있다({VERIFY_FOLDER.as_posix()}/lock)", fix="그것이 끝난 뒤 돌린다"))
            return ExitCode.USAGE_ERROR
        if args.show or read_verify_number("_showWindows", root) != 0:
            os.environ[SHOW_WINDOWS_VARIABLE] = "1"   # 무인 실행의 창 숨김만 끈다(App 의 `MainWindowSubsystem::shouldRenderOffScreen`)
        if args.show:
            ctest_jobs = 1
        sha = read_head_commit(root)
        list_change = list_tree_changes(root)
        if list_change and not args.dry_run:
            output.problem(Problem("\n".join(["작업 트리가 깨끗하지 않다(검증한 SHA 와 트리가 달라진다)", *list_change[:MAX_TREE_LINES]]), fix="커밋한 뒤 돌린다"))
            return ExitCode.USAGE_ERROR
        if list_change:
            output.data("[dry] 작업 트리가 깨끗하지 않다 — 실제 실행은 여기서 멈춘다")
        if not args.dry_run:
            install_pre_commit_hook(root)
            list_stuck = stop_interruptible_stages(root)
            if list_stuck:
                output.problem(Problem(f"앞 실행이 떼어 띄운 {' · '.join(list_stuck)} 이 물러나지 않는다(build/Verify/*.lock)", fix="그 프로세스를 확인한 뒤 돌린다"))
                return ExitCode.USAGE_ERROR

        shell = StageContext(root, sha, PreflightParams(args.start, ctest_jobs, args.dry_run, args.no_linux, args.record, args.full, args.until), "")
        report_last_background(shell)
        # 끝났다고 적힌 할 일 줄(커밋 꼬리말 `NEXT: <줄 앞말> 끝`)이 docs/NEXT.md 에 남아 있으면 여기서 멈춘다 — 줄을 지운 커밋이 검증할 sha 여야 한다.
        if not shell.run_record_command("next-doc", "check-done") and not args.dry_run:
            return ExitCode.USAGE_ERROR
        # 강제로 끝난 git 의 찌꺼기 잠금을 먼저 알린다 — 검증이 끝난 뒤의 커밋 · 병합이 거기서 멈춘다. 검증 자체는 막지 않는다.
        if not shell.run_record_command("find-git-locks"):
            shell.write_problems([Problem("git 잠금 파일이 남아 있다", severity=Severity.WARNING, fix="도는 git 이 없으면 py -3 -m Scripts find-git-locks --remove")])
        # 격리 표의 테스트를 ctest -E 로 뺀다. 만료가 지났거나 칸이 빠진 표는 검증 실패다(격리가 말없이 늘어지지 않게).
        list_quarantine, list_problem = read_quarantine(root, datetime.date.today())
        if list_problem:
            if args.dry_run:
                shell.write_problems(Problem(problem, QUARANTINE_TABLE) for problem in list_problem)
            else:   # 실행기(PreflightRun)가 요약을 비우기 전에 멈추므로 여기서 비우고 적는다
                reset_failures(root)
                shell.record_failures(VerifyFailure.from_quarantine_problems("quarantine", list_problem))
            shell.write_result(make_windows_failure("quarantine table", sha))
            return ExitCode.FAILURE
        shell.quarantine_exclude = make_ctest_exclude(list_quarantine)
        if shell.quarantine_exclude:
            shell.write_line(f"격리로 뺀다: {shell.quarantine_exclude}")
        return PreflightRun(shell, list_stages()).run()
