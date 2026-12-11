"""
Scripts/verify/preflight_stages.py

묶음 검증의 단계 — 클래스 하나가 단계 하나이고 적은 차례가 도는 차례다. 단계를 더하고 빼는 일은 클래스 하나를 더하고 빼는 일이다(목록 · 번호가 따로 없다).
차례 · 겹침 · 기록 · 실패 처리는 `preflight_run.py`. 시간 판정이 CPU 경합에 흔들리는 일과 그렇지 않은 일을 가른다 — 시나리오는 벽시계 시한 · 프레임에 걸린 그림을
판정하므로 GPU 단계는 혼자 돈다.
"""

from __future__ import annotations

import inspect
import re
import time
from dataclasses import dataclass
from pathlib import Path

from verify.gpu_scope import GpuPlan
from verify.history_store import make_ctest_name_regex
from verify.linux_verify import LINUX_FAILED_TESTS, LINUX_ONLY_OPTION
from verify.preflight_run import SCRIPTS, BackgroundStage, Prerequisite, Job, PreflightParams, StageContext, Stage, StageFailedError, list_tree_changes, read_lines
from common.automation_report_keys import ReportKey, ReportKind, read_test_report
from common.git import read_head_commit
from common.project_constants import RELEASE_PRESET, RELEASE_SERVER_PRESET, SANITIZER_PRESET, SHIPPING_CLIENT_PRESET, SHIPPING_SERVER_PRESET, STD_CONTAINER_PRESET

MAX_TREE_LINES = 20
CHANGED_SHOWN_LINE = r"^(?!(\[\d\d:\d\d:\d\d\] )?\[Changed[^\]]*\] run )"
TIDY_SUMMARY = re.compile(r"^\[tidy\] TU \d+, 진단 (\d+)")   # Scripts/lint/tidy.py 끝의 요약 줄
TIDY_RESULT = "TIDY_RESULT="   # 떼어 낸 tidy 가 제 로그 끝에 덧붙이는 결과 줄


# ------------------------------------------------------------------------------
# 입력
# ------------------------------------------------------------------------------
@dataclass(frozen=True)
class PresetBuild(Prerequisite):
    """증분 빌드한 프리셋 — 짓지 않으면 고친 커밋 대신 옛 바이너리가 돌아 고친 테스트가 다시 진다(2026-11-13 --from cpu 의 Release 단위). 바뀐 것이 없으면 몇 초다."""

    preset: str

    @property
    def record(self) -> str:
        return self.preset

    def prepare(self, shell: StageContext) -> None:
        shell.build(self.preset)


@dataclass(frozen=True)
class ImportedAssets(Prerequisite):
    """임포트 산출물 — 낡은 산출물을 Content 에 다시 쓰는 일이라 배포 빌드의 쿠킹이 그 파일을 읽는 동안 돌지 않게 먼저 끝낸다(ctest 의 고정 단계 ImportedAssets 는 그 뒤 곧바로
    끝난다). 최적화 App 으로 임포트한다 — Debug 의 BC7 · BC6H 압축기는 큰 텍스처 하나에 몇 분이다(AssetImportEntry.TextureImportDebugBuild). 산출물은 구성과 무관하게 Content 하나다."""

    record = "import"

    def prepare(self, shell: StageContext) -> None:
        if not shell.run_tests(RELEASE.preset, "import", "-L", "import"):
            raise StageFailedError(f"{RELEASE.preset} import")


@dataclass(frozen=True)
class AppStartup(Prerequisite):
    """지은 Release App 이 모듈 형식 등록을 마치고 주 창을 여는지(`preflight startup-check`). 기동이 멈추면 ctest 의 긴 시한까지 기다리지 않고 여기서 멈춘다
    (ecb5684ab8 교착 · 0fec1ee2bf 등록 멈춤). 배포 확인은 정적 링크라 개발 DLL 의 모듈 적재 길을 보지 않는다."""

    record = "startup"

    def prepare(self, shell: StageContext) -> None:
        if shell.run_logged("app startup", [*SCRIPTS, "preflight", "startup-check"], "build/verify.startup.log", 4, exit_name="startup-check") != 0:
            raise StageFailedError(f"{RELEASE_PRESET} App 기동")


RELEASE = PresetBuild(RELEASE_PRESET)
SANITIZER = PresetBuild(SANITIZER_PRESET)
SERVER = PresetBuild(RELEASE_SERVER_PRESET)
IMPORTED = ImportedAssets()
APP_STARTUP = AppStartup()


# ------------------------------------------------------------------------------
# 갈래
# ------------------------------------------------------------------------------
class LintJob(Job):
    """커밋 훅은 스테이지된 파일만 본다(Scripts/lint/lint_scope.py) — 낡은 예외 · 기준선 같은 저장소 전체 판정은 여기서 한 번 낸다."""

    name = "lint --all"

    def run(self, shell: StageContext) -> bool:
        return shell.run_logged("lint --all", [*SCRIPTS, "lint", "--all"], "build/verify.lint.log", 20, exit_name="lint") == 0


class CacheEvictJob(Job):
    """개발 캐시 정리(`cache-evict`). 빌드와 겹쳐 돈다(쿠킹 · 임포트가 연 항목은 건너뛴다). 정리가 져도 검증은 그대로라 경고만 찍고 통과로 친다."""

    name = "cache-evict"

    def run(self, shell: StageContext) -> bool:
        log = "build/verify.cacheevict.log"
        code = shell.run([*SCRIPTS, "cache-evict"], log)
        shell.show_tail(log, 2)
        if code != 0:
            shell.write_line(f"경고: cache-evict exit={code} - 검증은 잇는다({log})")
        return True


def run_shipping_check(shell: StageContext, *arguments: str) -> bool:
    """배포 구성의 기동 · 종료(shipping_check.py) — `--skip-build` 면 지어 둔 산출물만 띄운다."""
    return shell.run_logged("shipping-check", [*SCRIPTS, "preflight", "shipping-check", *arguments], "build/verify.shipping.log", 8, exit_name="shipping-check") == 0


class ShippingBuildJob(Job):
    """배포 프리셋 둘(shipping-check 가 띄우는 것과 같은 목록, 플레이어 Client 와 전용 Server). 쿠킹이 Content 를 읽으므로 임포트 뒤에 띄운다."""

    name = "shipping build"
    record = "shipping"   # 배포 빌드와 shipping-check 를 한 기록으로 — 기동 확인은 그 빌드 산출물만 띄운다
    # 배포 팩은 호스트 개발 빌드가 굽는다(CookAssets 가 Ninja-Release · Ninja-Release-Server 를 먼저 짓는다 — HostTools.cmake). 같은 폴더를 다른 갈래가 동시에 짓지 않게
    # 서버 개발 빌드도 이 갈래가 서버 배포 앞에서 짓는다(Ninja-Release 는 이 갈래보다 먼저 끝났다).
    presets = (SHIPPING_CLIENT_PRESET, SERVER.preset, SHIPPING_SERVER_PRESET)

    def run(self, shell: StageContext) -> bool:
        for preset in self.presets:
            shell.build(preset)
        # 기동 · 종료 확인을 빌드 갈래 끝에서 바로 — 살아 있음 판정이라 다른 빌드와 겹쳐도 되고, 실패가 cpu 단계 끝(2026-11-21 시작 74 분 뒤)이 아니라 배포 빌드 직후에 나온다.
        return run_shipping_check(shell, "--skip-build")


class StdContainerBuildJob(Job):
    """컨테이너 저장을 std 로 바꾼 구성(SW_ENABLE_STL_CONTAINER)을 증분 빌드한다. 그 구성의 테스트는 돌리지 않는다."""

    name = "std container build"
    preset = STD_CONTAINER_PRESET
    record = preset

    def run(self, shell: StageContext) -> bool:
        shell.build(self.preset)
        return True


class CpuFailedTestsJob(Job):
    """진 테스트 이름을 `cpu.<기록>` 칸에 적는 cpu 갈래 — --rerun-failed 가 cpu 를 고르면 칸마다 그 이름만 제 거르개로 다시 돈다(`list_rerun_targets` 가 모은다)."""

    @property
    def failed_record(self) -> str:
        return f"{CpuStage.record}.{self.record}"


class SanitizerCpuJob(CpuFailedTestsJob):
    """ASan ctest -L nogpu — 단위 · 에디터 단위 · 셰이더 다시 굽기 · 파서. 진 ctest 이름을 `cpu.nogpu` 칸에 적고, --rerun-failed 가 그 칸을 고르면 그 이름만 -R 로 돈다."""

    name = "ASan nogpu"
    record = "nogpu"

    def run(self, shell: StageContext) -> bool:
        list_rerun = shell.find_rerun_tests(self.failed_record)
        passed = shell.run_tests(SANITIZER.preset, "nogpu", *(("-R", make_ctest_name_regex(list_rerun)) if list_rerun else ("-L", "nogpu")))
        shell.record_failed_ctest(self.failed_record, SANITIZER.preset, "nogpu", passed)
        if not passed:
            return False
        if not shell.options.dry_run:
            self._report_case_counts(shell)
        return True

    @staticmethod
    def _report_case_counts(shell: StageContext) -> None:
        """App --test 의 케이스 수(보고에 적는다) — 보고 JSON 에서 읽는다(엔진 로그 파일에는 요약 줄이 없다). 판정을 바꾸지 않는다. 단위 테스트는 몫(`UnitTests.<i>`,
        SW_UNIT_TEST_SHARDS)으로 나눠 돌므로 몫 보고를 모두 더한다(이름 붙은 항목 `UnitTests.Editor` · `UnitTests.OnlineKits` 는 뺀다)."""
        # 지금 빌드한 앱보다 앞선 보고는 뺀다 — 몫 수를 바꾸면 옛 몫 · 몫 없는 `UnitTests.json` 이 남아 이름만으로는 이번 실행 것을 못 가린다.
        try:
            built = (shell.root / f"build/{SANITIZER.preset}/Bin/App.exe").stat().st_mtime
            list_path = [path for path in (shell.root / f"build/{SANITIZER.preset}/Testing/Reports").glob("UnitTests*.json")
                         if (path.name == "UnitTests.json" or path.name[len("UnitTests."):-len(".json")].isdigit()) and path.stat().st_mtime >= built]
            list_run = [read_test_report(path, ReportKind.UnitTest)[ReportKey.run] for path in list_path]   # 옛 앱의 보고는 StaleReportError — 까닭 줄에 "다시 돌린다" 가 나온다
            run, failed = (sum(report[key] for report in list_run) for key in (ReportKey.runCount, ReportKey.failedCount))
        except (OSError, ValueError, KeyError) as error:
            shell.write_line(f"App --test: 보고를 읽지 못했다({error})")
            return
        skipped = sum(report.get(ReportKey.skippedCount, 0) for report in list_run)
        shell.write_line(f"App --test: {run} case run(s), {failed} failed, {skipped} skipped ({len(list_run)} report(s))")


class ServerUnitJob(CpuFailedTestsJob):
    """서버 Release 단위(Server --test). 보고(--test-report)의 진 케이스 이름을 `cpu.server` 칸에 적고, --rerun-failed 가 그 칸을 고르면 그 케이스만 --test-filter 로 돈다."""

    name = "server unit · shipping"
    record = "server"
    report = f"build/{SERVER.preset}/Testing/Reports/verify.unit.json"

    def run(self, shell: StageContext) -> bool:
        log = f"build/{SERVER.preset}/Testing/Logs/verify.unit.log"
        report = shell.root / self.report
        list_rerun = shell.find_rerun_tests(self.failed_record)
        shell.announce("server unit")
        if not shell.options.dry_run:
            report.unlink(missing_ok=True)   # 크래시로 보고를 못 쓰면 앞 실행의 진 케이스를 읽지 않게
        # 보고 경로는 절대 경로로 — 상대 경로는 서버의 작업 폴더 기준이라 이 프로세스의 작업 폴더와 다를 수 있다
        code = shell.run([f"build/{SERVER.preset}/Bin/Server.exe", "--test", "-unattended", f"--test-report={report.as_posix()}",
                          *([f"--test-filter={','.join(list_rerun)}"] if list_rerun else [])], log)
        shell.write_line(f"server unit exit={code}")
        shell.show_matches(log, "case run")
        shell.show_result_line(log)
        shell.record_failed_tests(self.failed_record, [] if code == 0 else self.list_failed_cases(report))
        if code != 0:
            return False

        # 배포 빌드 · 기동은 build 단계의 ShippingBuildJob 몫이다. build 가 돌았거나 그 통과 기록이 이 커밋을 덮으면 끝났고,
        # --from 이 건너뛰고 기록도 덮지 못했을 때(면제, `skipped_records`)만 여기서 짓고 띄운다.
        return BuildStage.record not in shell.skipped_records or run_shipping_check(shell)

    @staticmethod
    def list_failed_cases(report: Path) -> list[str]:
        """보고의 진 케이스 이름. 보고가 없거나 읽지 못하면(크래시 · 새니타이저 중단) 빈 것이라 칸을 지워 다음 --rerun-failed 가 전체를 돈다."""
        try:
            list_item = read_test_report(report, ReportKind.UnitTest)[ReportKey.items]
        except (OSError, ValueError, KeyError):
            return []
        return [str(item[ReportKey.name]) for item in list_item if item.get(ReportKey.result) == "Failed" and item.get(ReportKey.name)]


class ExtensionTestsJob(Job):
    """도구 테스트. 실행 인자 GUI(VS Code 확장 Tools/launch-args, 확장이라 JS 다)가 Source 의 매크로 · 인자 표를 읽어서 엔진 쪽 이름 · 형식이 바뀌면 깨진다
    (어디서도 돌지 않아 오래 깨져 있었다, 2026-11-08). 확장 도구가 VS Code 안의 Node 로 돌리므로 따로 깐 node 가 필요 없다. 주석 접기 확장(Tools/comment-fold)도 함께 돈다."""

    name = "extension tests"
    record = "extensions"

    def run(self, shell: StageContext) -> bool:
        shell.announce(self.name)
        code = shell.run(["py", "-3", "-m", "Scripts", "vscode-extension", "test", "Tools/launch-args", "Tools/comment-fold"], "build/verify.extensions.log")
        shell.show_matches("build/verify.extensions.log", r"^(\[unit\]|ℹ (pass|fail))")
        if code != 0:
            shell.write_line(f"extension tests exit={code}")
        return code == 0


class ShaderWarmJob(Job):
    """지난 Release 체인의 셰이더 요청 기록(체인 자식마다 하나 — Test/Integration/Scenario/CMakeLists.txt 의 `-shader-request-log`)만 컴파일해 그 빌드 폴더의 셰이더 DDC 를 네 백엔드 모두 데운다
    (언리얼 Shader Pipeline Cache 의 미리 컴파일 자리). 셰이더 · 공용 hlsli 를 고친 묶음도 GPU 단계가 캐시 미스 컴파일을 떠안지 않는다(2026-11-19: dx11 empty 체인 19 분 중
    FXC 559 개 — 캐시가 차면 74 초). 전체 굽기는 5 만 개를 넘어 넣지 않는다."""

    name = "shader warm"
    record = "shaderwarm"
    folder = f"build/{RELEASE.preset}/Testing/ShaderRequests"

    def run(self, shell: StageContext) -> bool:
        logs = f"build/{RELEASE.preset}/Testing/Logs"
        shell.announce(self.name)
        if not shell.options.dry_run and not any((shell.root / self.folder).glob("*.shaderrequests")):
            shell.write_line(f"shader warm: {self.folder} 에 요청 기록이 없다(첫 실행) - 할 일이 없다")
            return True
        code = shell.run([f"build/{RELEASE.preset}/Bin/App.exe", "--cook-shaders", f"-shader-request-dir={self.folder}", "-unattended", f"-log-file={logs}/ShaderWarm.log"],
                         f"{logs}/verify.shaderwarm.log")
        shell.show_matches(f"{logs}/ShaderWarm.log", r"ShaderRequestLog\.(Warmed|NothingToWarm|ReadFailed)")
        shell.write_line(f"shader warm exit={code}")
        return code == 0


# ------------------------------------------------------------------------------
# 단계 — 적은 차례로 돈다
# ------------------------------------------------------------------------------
class BuildStage(Stage):
    """lint --all · cache-evict(뒤에서) ‖ Release 빌드 → App 기동 확인(지면 뒤 빌드 · 테스트를 돌리지 않는다) → 임포트 → (ASan 빌드 ‖ 배포 Client → 서버(Release) → 배포 Server 빌드 · 쿠킹 → shipping-check ‖ std 컨테이너 빌드).
    배포 빌드는 증분 빌드의 링크 꼬리에 비는 코어를 쓴다(2026-11-13: CPU 단계 11.5 분 중 9 분이 배포 빌드였다). 건너뛰면 뒤 단계가 쓸 입력만 증분으로 마련한다 — 배포 프리셋은
    --from 의 cpu 단계 shipping-check 가 직접 짓는다. 단계가 져도 lint 밖의 하위 일은 제 통과 기록(`build.<프리셋>` · `build.startup` · `build.import` · `build.shipping`)을 남기고,
    다시 부르면 기록이 이 커밋을 덮는 하위 일은 건너뛴다(판정은 단계 기록과 같은 `_nonInputPaths`). lint 는 빠르니 늘 다시 돈다."""

    name = "build"
    last_start = "build"
    record = "build"
    standing_jobs = (LintJob(), CacheEvictJob())   # lint 는 문서 · 스킬도 읽고 캐시는 빌드 밖에서도 쌓이므로 기록으로 건너뛰는 build 에서도 돈다
    steps = (RELEASE, APP_STARTUP, IMPORTED, ShippingBuildJob(), StdContainerBuildJob(), SANITIZER)
    prepares = (RELEASE, SANITIZER, SERVER, IMPORTED)


class TidyStage(BackgroundStage):
    """바뀐 파일 clang-tidy(tidy 가 마지막으로 통과한 커밋 기준, 기록이 없으면 origin/main. 통과한 TU 는 포함 닫힘 해시로 캐시 — Saved/TidyCache). 방금 지은 ASan 의 컴파일 DB 를 쓴다(유니티를 끈 구성이라 원본 TU 가 DB 에 있다).
    ASan 빌드 직후 `preflight tidy --sha <sha>` 를 떼어 띄우고 기다리지 않는다(BackgroundStage). 끝 줄 · WINDOWS_OK · build/verify.ok 에 들지 않고 묶음 검증이 끝나도 계속 돈다.
    결과는 제 로그 끝 줄 TIDY_RESULT= 와 통과 기록 tidy 에만 남고, 다음 실행이 시작에서 그 줄을 찍는다(진단이 있으면 다음 묶음에서 고친다). 앞 tidy 가 아직 돌면 새 것은 잠금을
    못 잡고 곧바로 물러난다(그 커밋은 다음 tidy 가 범위로 덮는다). 낮은 우선순위라 겹친 테스트가 CPU 를 먼저 받는다. --from changed|cpu|gpu-release 로도 건너뛰지 않는다."""

    name = "tidy"
    last_start = "gpu-release"
    record = "tidy"
    inputs = (SANITIZER,)
    title = "clang-tidy"
    log = f"build/{SANITIZER.preset}/Testing/Logs/verify.tidy.log"
    lock = "build/verify.tidy.lock"   # 떼어 낸 tidy 가 끝날 때까지 쥔다 — 둘이 같은 로그 · 캐시에 쓰지 않게

    def make_command(self, sha: str) -> list[str]:
        return [*SCRIPTS, "preflight", "tidy", "--sha", sha]

    def run_detached(self, shell: StageContext) -> int:
        """떼어 낸 프로세스(`preflight tidy`)의 몸통 — 로그 끝에 TIDY_RESULT= 줄을 덧붙이고, 통과하면 기록을 이 커밋으로 옮기고, 단계 시간을 쌓는다."""
        started = time.monotonic()
        command = [*SCRIPTS, "tidy", "--changed", shell.find_scope_base(self.record)]
        code = shell.run(command, self.log)
        list_count = [match.group(1) for line in read_lines(shell.root / self.log) if (match := TIDY_SUMMARY.match(line))]
        result = "passed" if code == 0 else "failed"
        with open(shell.root / self.log, "a", encoding="utf-8", newline="\n") as stream:
            stream.write(f"{TIDY_RESULT}{result.upper()} sha={shell.sha} 진단 {list_count[-1] if list_count else '?'} exit={code} · 다시: {' '.join(command)}\n")
        if code == 0:
            shell.run_record_command("verify-history", "pass", self.record, shell.sha)
        shell.run_record_command("verify-history", "stage", self.record, "--commit", shell.sha, "--result", result, "--seconds", str(int(time.monotonic() - started)))
        return code

    def read_last_result(self, root: Path) -> str:
        """앞 tidy 가 남긴 마지막 TIDY_RESULT= 줄(없으면 빈 글)."""
        return next((line for line in reversed(read_lines(root / self.log)) if line.startswith(TIDY_RESULT)), "")


class ChangedStage(Stage):
    """changed · gpu-release 가 마지막으로 통과한 커밋(없으면 origin/main) 뒤에 들어온 · 바뀐 테스트 · 시나리오와 바뀐 에셋 · 감시 값이 닿는 시나리오 표본(affected_scenarios.py)만 Release 로 먼저. 없는 골든 · 스냅숏만 쓰고(MissingBaseline) 쓴 것이
    있으면 멈춘다. 지면 cpu · gpu-release 를 시작하지 않는다."""

    name = "changed"
    last_start = "changed"
    record = "changed"
    inputs = (RELEASE, IMPORTED)   # ctest 고정 단계 없이 App 을 바로 띄운다
    log = "build/verify.changed.log"

    def run(self, shell: StageContext) -> None:
        shell.announce("changed")
        # gpu-release 가 통과한 커밋에서는 Release ctest 전부(범위로 돌았으면 바뀐 것이 닿는 항목 모두 — 나머지는 그 앞 통과 그대로다)가 통과했다. 그 뒤만 먼저 돌면 된다.
        command = [*SCRIPTS, "verify-history", "changed", "--preset", RELEASE.preset, "--base", shell.find_scope_base(self.record, GpuReleaseStage.record)]
        shell.use_rerun(" ".join(command))   # 다시 돌려도 같은 범위 기준이게(TidyStage 와 같다)
        code = shell.run(command, self.log)
        shell.show_matches(self.log, CHANGED_SHOWN_LINE)   # 실행 줄(시각 · 진행 수 · 명령)은 로그에만 둔다
        if code != 0:
            raise StageFailedError("changed")

    def make_failure(self, reason: str, sha: str) -> str:
        return f"CHANGED_FAILED sha={sha} - {self.log} (cpu · gpu-release 를 시작하지 않는다)"


class CpuStage(Stage):
    """시간을 판정하지 않는 CPU 일만 겹친다. 하위 일은 build 처럼 제 통과 기록(`cpu.nogpu` · `cpu.server` · `cpu.extensions` · `cpu.shaderwarm`)을 남기고,
    다시 부르면 기록이 이 커밋을 덮는 하위 일은 건너뛴다. 하나가 져도 통과한 나머지는 다시 돌지 않는다."""

    name = "cpu"
    last_start = "cpu"
    record = "cpu"
    inputs = (RELEASE, SANITIZER, SERVER, IMPORTED)
    steps = (SanitizerCpuJob(), ServerUnitJob(), ExtensionTestsJob(), ShaderWarmJob())


class GpuReleaseStage(Stage):
    """Release ctest(부하 측정 라벨 load 는 뺀다) — 시나리오 그림 · 골든 · 기록 대조의 정본과 여러 프로세스 네트워크(`Net.*`). 다음 묶음의 shader warm 이 읽을 요청 기록을 남긴다.
    기본은 바뀐 것만이다: 마지막 gpu-release 통과 커밋 뒤 바뀐 파일에서 단위 · 임포트 항목과, 바뀐 시나리오 · 골든 · 에셋이 닿는 시나리오의 체인 단계만 돈다(gpu_scope.py,
    changed 와 같은 선택 장치). 같은 sha 에서 changed 가 통과시킨 항목 · 시나리오와 체인의 닿지 않은 단계는 뺀다(SW_SCENARIO_SKIP_FILE, 체인의 첫 단계는 남는다).
    --full 이면 전체를 돈다. 진 ctest 이름을 build/verify.failed_tests.json 의 gpu-release 칸에 적고, --rerun-failed 가 그 칸을 고르면 그 이름만 -R 로 돈다
    (고르는 조건은 verify_record.py decide_rerun)."""

    name = "gpu-release"
    last_start = "gpu-release"
    record = "gpu-release"
    inputs = (RELEASE,)

    def run(self, shell: StageContext) -> None:
        options = shell.options
        list_rerun = shell.find_rerun_tests(self.record)
        filters: tuple[str, ...] = ("-R", make_ctest_name_regex(list_rerun))
        exclude: tuple[str, ...] = ()
        skip_scenarios: tuple[str, ...] = ()
        if not list_rerun:
            try:
                plan = shell.plan_gpu_release(RELEASE.preset, None if options.full else shell.find_scope_base(self.record))
            except (RuntimeError, OSError, ValueError, KeyError) as error:
                if not options.dry_run:
                    raise StageFailedError(f"gpu-release 범위를 정하지 못했다: {error}") from error
                plan = GpuPlan(None, (), f"[dry] 범위를 정하지 못해 전체로 찍는다({error})")
            shell.record_stage_note(self.record, plan.describe(), "" if plan.list_run is None else f"{self.record}.scope")
            shell.write_line(f"[범위] {plan.reason}")
            if plan.list_run == ():
                shell.write_line("돌 항목이 없다 - 범위 항목이 없거나 changed 가 모두 통과시켰다")
                shell.record_failed_tests(self.record, [])
                return
            filters = ("-LE", "^load$") if plan.list_run is None else ("-R", make_ctest_name_regex(plan.list_run), "-LE", "^load$")
            exclude = plan.list_excluded if plan.list_run is None else ()
            skip_scenarios = plan.list_skip_scenario
        passed = shell.run_tests(RELEASE.preset, "all", *filters, exclude=exclude, skip_scenarios=skip_scenarios)
        shell.record_failed_ctest(self.record, RELEASE.preset, "all", passed)
        if not passed:
            raise StageFailedError(f"{RELEASE.preset} ctest")


class FlakyStage(Stage):
    """흔들림 판정 — 최근 검증 커밋에서 같은 커밋에 통과 · 실패가 함께 있는 (테스트, 백엔드)가 격리 표 밖에서 문턱(Verify.json)을 넘으면 진다. 끝 줄 FLAKY=."""

    name = "flaky"
    last_start = "linux"
    log = "build/verify.flaky.log"

    def run(self, shell: StageContext) -> None:
        if shell.run_logged("flaky", [*SCRIPTS, "verify-history", "flaky"], self.log, 20) != 0:
            raise StageFailedError(f"흔들림이 문턱을 넘었다 - {self.log}")


class TreeStage(Stage):
    """HEAD 가 시작 때 그대로이고 트리가 깨끗한가 — 빌드 · 테스트가 커밋되는 파일을 고치면(예: 리플렉션 생성의 AssetReferenceFields.generated.json) 여기서 진다."""

    name = "tree"
    last_start = "linux"

    def run(self, shell: StageContext) -> None:
        if shell.options.dry_run:
            return
        head = read_head_commit(shell.root)
        if head != shell.sha:
            raise StageFailedError(f"HEAD 가 검증 중에 바뀌었다 {shell.sha} -> {head}")
        list_change = list_tree_changes(shell.root)
        if list_change:
            shell.write_line("\n".join(list_change[:MAX_TREE_LINES]))
            raise StageFailedError("검증 중에 추적 파일이 바뀌었다(빌드 · 테스트가 소스 트리를 고쳤다)")


class LoadStage(Stage):
    """부하 측정 시나리오(16 개 약 6 분) — 묶음마다가 아니라 Linux 와 함께 모아서 돈다. 측정은 조절 값 · 퇴행 확인만이라 WINDOWS_OK 를 막지 않는다(VERIFIED 는 막는다).
    바뀐 부하 시나리오는 changed 가 그대로 돈다."""

    name = "load"
    last_start = "linux"
    runs_with = "linux"
    blocks_push = False
    log = f"build/{RELEASE.preset}/Testing/Logs/verify.ctest.load.log"

    def run(self, shell: StageContext) -> None:
        if not shell.run_tests(RELEASE.preset, "load", "-L", "^load$"):
            raise StageFailedError("load")

    def make_failure(self, reason: str, sha: str) -> str:
        return f"LOAD_FAILED sha={sha} - {self.log}"


class LinuxStage(Stage):
    """Linux 빌드 · 단위 · 체인(`linux-verify all`) — 묶음마다가 아니라 모아서 돈다(--no-linux). 끝의 LINUX_FAILED_TESTS= 줄(진 일 · 체인 이름)을 linux 칸에 적고,
    --rerun-failed 가 그 칸을 고르면 빌드 뒤 그 일 · 체인만 돈다(`all --only=`)."""

    name = "linux"
    last_start = "linux"
    record = "linux"
    blocks_push = False
    log = "build/verify.linux.log"

    def run(self, shell: StageContext) -> None:
        shell.announce("linux 시작")
        list_rerun = shell.find_rerun_tests(self.record)
        code = shell.run([*SCRIPTS, "linux-verify", "all", *(["--record"] if shell.options.record else []), *([f"{LINUX_ONLY_OPTION}{','.join(list_rerun)}"] if list_rerun else [])],
                         self.log, utf8=True)
        shell.show_tail(self.log, 40)
        list_line = [] if code == 0 or shell.options.dry_run else read_lines(shell.root / self.log)
        shell.record_failed_tests(self.record, next((line[len(LINUX_FAILED_TESTS):].split() for line in reversed(list_line) if line.startswith(LINUX_FAILED_TESTS)), []))
        if code != 0:
            raise StageFailedError("linux")

    def make_failure(self, reason: str, sha: str) -> str:
        return f"LINUX_FAILED sha={sha}"

    def make_rerun(self) -> str:
        return "py -3 -m Scripts linux-verify all"


class SanitizeStage(Stage):
    """새니타이저(ASan + UBSan, Linux-Debug-ASan 단위 테스트) — 묶음마다 한 번(linux-verify 스킬). 체인과 CPU 를 다투지 않게 all 뒤에 차례로 돈다."""

    name = "sanitize"
    last_start = "linux"
    record = "linux"
    blocks_push = False

    def make_skip_note(self, options: PreflightParams) -> str | None:
        # sanitize 도 클론을 HEAD 로 되돌려(reset --hard · clean) 아직 옮기지 않은 기록 골든을 지운다.
        return "--record — goldens 로 옮긴 뒤 linux_verify.py sanitize 를 따로 돌린다" if options.record else None

    log = "build/verify.sanitize.log"

    def run(self, shell: StageContext) -> None:
        shell.announce("sanitize address")
        code = shell.run([*SCRIPTS, "linux-verify", "sanitize", "address"], self.log, utf8=True)
        shell.show_tail(self.log, 20)
        if code != 0:
            raise StageFailedError("address")

    def make_failure(self, reason: str, sha: str) -> str:
        return f"SANITIZE_FAILED ({reason}) sha={sha} - {self.log}"

    def make_rerun(self) -> str:
        return "py -3 -m Scripts linux-verify sanitize address"


def list_stages() -> list[Stage]:
    """이 파일에 적은 차례 그대로의 단계."""
    return [value() for value in globals().values() if inspect.isclass(value) and issubclass(value, Stage) and value.__module__ == __name__]


def list_rerun_targets(no_linux: bool = False) -> list[tuple[str, tuple[str, ...]]]:
    """--rerun-failed 가 고를 수 있는 (단계, 그 단계가 진 이름을 적는 기록 칸들) — 단계 차례대로. cpu 칸은 `CpuFailedTestsJob` 갈래에서 모은다. --no-linux 면 linux 는 고르지 않는다."""
    list_cpu = tuple(step.failed_record for step in CpuStage.steps if isinstance(step, CpuFailedTestsJob))
    return [(CpuStage.name, list_cpu), (GpuReleaseStage.name, (GpuReleaseStage.record,)), *([] if no_linux else [(LinuxStage.name, (LinuxStage.record,))])]


def list_records_before(name: str) -> list[str]:
    """`name` 앞에서 차례로 도는 단계의 통과 기록 이름(떼어 띄우는 단계는 뺀다 — --from 으로도 제 기록을 따로 본다)."""
    list_stage = list_stages()
    index = [stage.name for stage in list_stage].index(name)
    return [stage.record for stage in list_stage[:index] if stage.record is not None and not isinstance(stage, BackgroundStage)]
