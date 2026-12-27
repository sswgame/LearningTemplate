"""
Scripts/verify/preflight_stages.py

묶음 검증의 단계 — 클래스 하나가 단계 하나이고 적은 차례가 도는 차례다. 단계를 더하고 빼는 일은 클래스 하나를 더하고 빼는 일이다(목록 · 번호가 따로 없다).
단계 표는 `list_stages()` 하나다: `--from` 선택지 · `--help` 의 단계 목록 · 떼어 띄우는 단계의 하위 명령(`preflight <이름> --sha`) · 시한 칸 · 통과 기록 이름 · 단계마다 실행하는 검증 스크립트(`verify_record._read_stage_scripts`)가 모두 여기서 나온다.
단계가 앞 단계에서 받는 것은 `inputs`, 스스로 마련하는 것과 겹쳐 도는 갈래는 `steps` 에만 적는다(만드는 쪽과 받는 쪽을 따로 적는 표가 없다 — 실행기가 `steps` 에서 읽는다).
차례 · 겹침 · 기록 · 실패 처리는 `preflight_run.py`. 시간 판정이 CPU 경합에 흔들리는 일과 그렇지 않은 일을 가른다 — 시나리오는 벽시계 시한 · 프레임에 걸린 그림을
판정하므로 GPU 단계는 혼자 돈다.
"""

from __future__ import annotations

import inspect
import json
import re
import time
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Callable

from verify.changed_tests import CHANGED_RECORD, CHANGED_STAGE, FAILED_ROW_HEAD, LOAD_LABEL, MEASURE_LABEL_REGEX, PERIODIC_RECORD
from verify.stage_scope import GPU_RELEASE_RECORD, GpuPlan
from verify.verify_record import make_ctest_name_regex
from verify.stage_scope import LoadPlan, mark_passed
from verify.preflight_run import BackgroundStage, Job, Prerequisite, Stage
from verify.stage_context import BUILD_RECORD, SCRIPTS, StageContext, StageFailedError, read_lines
from verify.verify_record import VERIFY_FOLDER, VERIFY_TEST_FOLDER, make_one_line
from common.app_run import LINUX_FAILED_TESTS, LINUX_ONLY_OPTION, LINUX_STAGE, LOAD_FAILED_LINE, OVER_BUDGET_LINE, flag, make_shader_warm_arguments, option, read_json_object
from common.config_file import read_json
from common.file_store import replace_text_atomically
from common.key_tables import ReportKey, ReportKind, read_script_time_limit, read_test_report
from common.git import list_changed_files, list_tree_changes, read_head_commit
from common.run_process import ExitCode
from common.verify_config import get_machine_slots, read_verify_number
from common.project_constants import DEBUG_PRESET, FILE_ASSET_REFERENCE_FIELD_TABLE, RELEASE_PRESET, WINDOWS_RELEASE_SERVER_PRESET, WINDOWS_SHIPPING_CLIENT_PRESET, WINDOWS_SHIPPING_SERVER_PRESET

MAX_TREE_LINES = 20
LOG_FOLDER = VERIFY_FOLDER.as_posix()
CHANGED_SHOWN_LINE = r"^(?!(\[\d\d:\d\d:\d\d\] )?\[Changed[^\]]*\] run )"
TIDY_SUMMARY = re.compile(r"^\[tidy\] TU \d+, 진단 (\d+)")   # Scripts/lint/tool_checks.py 끝의 요약 줄
LOAD_REPEAT_COUNT = 2                # 시간이 예산 · 증가율을 넘은 부하 항목을 더 돌리는 횟수 — 첫 실행과 합쳐 세 보고의 중앙값을 본다
LOAD_LABEL_REGEX = f"^{LOAD_LABEL}$"
LOAD_BUDGET_TAIL_LINES = 30
MAX_FAILED_LINES = 20                # 다음 실행의 시작에 찍는 주기 검증의 진 줄 수. 나머지는 그 로그에 있다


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
class CookedPacks(Prerequisite):
    """이 커밋 App 이 구운 `Bin/Packs` — 팩 형식이 바뀐 커밋 뒤 옛 팩이 남으면 그 팩을 스테이징하는 시나리오(`editor.packaging` 의 Skip cook)가 `cook first` 로 진다.
    ctest 는 `Pack.CookedContent` 를 시나리오 앞에 두지만(`SW_CPU_HEAVY_TEST` 의 DEPENDS) changed 는 ctest 를 거치지 않아 그 앞 단계가 없다(`IMPORTED` 와 같은 까닭).
    굽기는 입력이 같으면 건너뛴다(`<빌드>/Intermediate/Cook/Cooked` 스테이징). 그 항목이 없는 구성(Linux)에서는 ctest 가 돌 항목 없이 끝난다.
    build 단계의 갈래(`PackCookJob`)가 굽는다. build 를 건너뛰면 실행기가 changed 앞에서 굽는다."""

    test = "Pack.CookedContent"

    def prepare(self, shell: StageContext) -> None:
        if not shell.run_tests(RELEASE.preset, "cook", "-R", make_ctest_name_regex((self.test,))):
            raise StageFailedError(f"{RELEASE.preset} {self.test}")
        shell.passed_tests.append(self.test)   # 이 커밋에서 통과했다 — 같은 실행의 gpu-release 가 다시 돌지 않는다


@dataclass(frozen=True)
class WarmedShaders(Prerequisite):
    """개발 실행이 쓰는 셰이더 변형을 콘텐츠에서 열거해 네 백엔드의 셰이더 DDC 를 채운다(`-cook-development-shaders`, 언리얼이 에디터 플랫폼의 셰이더를 쿠킹하는 자리).
    실행은 라이브 컴파일하지 않으므로(사용자 결정 2026-12-27, 캐시 미스는 `ShaderNotBaked` 오류) 개발 App 을 띄우는 기동 확인 · 팩 굽기 · changed 보다 먼저다.
    지난 실행의 요청 기록은 굽지 않는다 — 기록에 기대면 캐시를 비운 첫 실행이 진다. 임포트한 머티리얼을 읽으므로 임포트 뒤다. build 를 건너뛰면 실행기가 changed 앞에서 굽는다."""

    record = "shaderwarm"

    def prepare(self, shell: StageContext) -> None:
        logs = f"build/{RELEASE.preset}/Testing/Logs"
        code = shell.run([f"build/{RELEASE.preset}/Bin/App.exe", *make_shader_warm_arguments(), option("log-file", f"{logs}/ShaderWarm.log")], f"{logs}/verify.shaderwarm.log")
        shell.show_matches(f"{logs}/ShaderWarm.log", r"ShaderCooker\.DevelopmentShader")
        shell.write_line(f"shader warm exit={code}")
        if code != 0:
            raise StageFailedError(f"{RELEASE.preset} shader warm")


@dataclass(frozen=True)
class AppStartup(Prerequisite):
    """지은 Release App 이 모듈 형식 등록을 마치고 주 창을 여는지(`preflight startup-check`). 기동이 멈추면 ctest 의 긴 시한까지 기다리지 않고 여기서 멈춘다
    (ecb5684ab8 교착 · 0fec1ee2bf 등록 멈춤). 배포 확인은 정적 링크라 개발 DLL 의 모듈 적재 길을 보지 않는다. 주 창은 엔진 패스의 셰이더를 쓰므로 `WarmedShaders` 뒤다
    (셰이더를 바꾼 묶음에서 굽기 전에 띄우면 출력 패스의 PSO 를 만들지 못해 멈춘다)."""

    record = "startup"

    def prepare(self, shell: StageContext) -> None:
        if shell.run_logged("app startup", [*SCRIPTS, "preflight", "startup-check"], f"{LOG_FOLDER}/startup.log", 4, exit_name="startup-check") != 0:
            raise StageFailedError(f"{RELEASE_PRESET} App 기동")


@dataclass(frozen=True)
class AssetReferenceLint(Prerequisite):
    """빌드가 만든 경로 칸 표로 에셋 참조를 다시 본다. 함께 도는 `lint --all` 은 첫 빌드 전이라 표가 없으면 참조 검사를 건너뛰므로, 빌드 뒤에는 표가 있어야 한다."""

    def prepare(self, shell: StageContext) -> None:
        if not shell.options.dry_run and not (shell.root / FILE_ASSET_REFERENCE_FIELD_TABLE).is_file():
            raise StageFailedError(f"{RELEASE_PRESET} 빌드 뒤에도 {FILE_ASSET_REFERENCE_FIELD_TABLE} 가 없다")
        if shell.run_logged("lint assets", [*SCRIPTS, "lint", "assets", "--all"], f"{LOG_FOLDER}/assets.log", 20, exit_name="lint") != 0:
            raise StageFailedError("lint assets")


RELEASE = PresetBuild(RELEASE_PRESET)
SERVER = PresetBuild(WINDOWS_RELEASE_SERVER_PRESET)
IMPORTED = ImportedAssets()
COOKED_PACKS = CookedPacks()
WARMED_SHADERS = WarmedShaders()
APP_STARTUP = AppStartup()
ASSET_REFERENCES = AssetReferenceLint()


# ------------------------------------------------------------------------------
# 갈래
# ------------------------------------------------------------------------------
class LintJob(Job):
    """커밋 훅은 스테이지된 파일만 본다(Scripts/common/repo_index.py) — 낡은 예외 · 기준선 같은 저장소 전체 판정은 여기서 한 번 낸다."""

    name = "lint --all"

    def run(self, shell: StageContext) -> bool:
        return shell.run_logged("lint --all", [*SCRIPTS, "lint", "--all"], f"{LOG_FOLDER}/lint.log", 20, exit_name="lint") == 0


class CacheEvictJob(Job):
    """개발 캐시 정리(`clean-dev-caches`). 빌드와 겹쳐 돈다(쿠킹 · 임포트가 연 항목은 건너뛴다). 정리가 져도 검증은 그대로라 경고만 찍고 통과로 친다."""

    name = "clean-dev-caches"

    def run(self, shell: StageContext) -> bool:
        log = f"{LOG_FOLDER}/cacheevict.log"
        code = shell.run([*SCRIPTS, "clean-dev-caches"], log)
        shell.show_tail(log, 2)
        if code != 0:
            shell.write_line(f"경고: clean-dev-caches exit={code} - 검증은 잇는다({log})")
        return True


def _run_shipping_check(shell: StageContext, *arguments: str) -> bool:
    """배포 구성의 기동 · 종료(shipping_check.py) — `--skip-build` 면 지어 둔 산출물만 띄운다."""
    return shell.run_logged("shipping-check", [*SCRIPTS, "preflight", "shipping-check", *arguments], f"{LOG_FOLDER}/shipping.log", 8, exit_name="shipping-check") == 0


class ShippingBuildJob(Job):
    """배포 프리셋 둘(shipping-check 가 띄우는 것과 같은 목록, 플레이어 Client 와 전용 Server). 쿠킹이 Content 를 읽으므로 임포트 뒤에 띄운다."""

    name = "shipping build"
    record = "shipping"   # 배포 빌드와 shipping-check 를 한 기록으로 — 기동 확인은 그 빌드 산출물만 띄운다
    # 배포 팩은 호스트 개발 빌드가 굽는다(CookAssets 가 Ninja-Release · Ninja-Release-Server 를 먼저 짓는다 — HostTools.cmake). 같은 폴더를 두 사슬이 동시에 짓지 않게
    # 서버 개발 빌드는 서버 배포와 한 사슬이다. 플레이어 배포의 호스트(Ninja-Release)는 이 갈래보다 먼저 끝나 두 사슬이 겹쳐도 된다.
    chains = ((WINDOWS_SHIPPING_CLIENT_PRESET,), (SERVER.preset, WINDOWS_SHIPPING_SERVER_PRESET))
    provides = (SERVER,)   # cpu 단계의 입력 — build 를 건너뛰면 실행기가 이것만 따로 짓는다

    def run(self, shell: StageContext) -> bool:
        shell.build_chains(*self.chains)
        # 기동 · 종료 확인을 빌드 갈래 끝에서 바로 — 살아 있음 판정이라 다른 빌드와 겹쳐도 되고, 실패가 cpu 단계 끝(2026-11-21 시작 74 분 뒤)이 아니라 배포 빌드 직후에 나온다.
        return _run_shipping_check(shell, "--skip-build")


class DebugBuildJob(Job):
    """Debug 는 짓기만 하고 테스트는 돌리지 않는다. 인라인 · 최적화가 가리는 컴파일 · 링크 오류와 경고는 Debug 빌드에만 나타난다(사용자 결정 2026-12-18)."""

    name = "debug build"
    record = "debug"

    def run(self, shell: StageContext) -> bool:
        try:
            shell.build(DEBUG_PRESET)
        except StageFailedError:
            return False
        return True


class PackCookJob(Job):
    """changed 가 쓸 팩을 빌드와 겹쳐 굽는다. changed 앞에서 혼자 돌 때는 158 초(2026-12-27) 동안 코어가 놀았다. 이 항목이 띄우는 시나리오는 고정 간격 ·
    프레임 시한이고 벽시계로 보는 것은 에셋 대기 60 초뿐이라 빌드와 겹쳐도 된다. 임포트 산출물을 읽으므로 임포트 뒤에 띄운다."""

    name = "cooked packs"
    record = "packs"
    provides = (COOKED_PACKS,)

    def run(self, shell: StageContext) -> bool:
        COOKED_PACKS.prepare(shell)
        return True


class CpuFailedTestsJob(Job):
    """진 테스트 이름을 `cpu.<기록>` 칸에 적는 cpu 갈래 — 앞 실행이 진 이름이 있으면 칸마다 그 이름만 제 거르개로 다시 돈다."""

    @property
    def failed_record(self) -> str:
        return f"{CpuStage.record}.{self.record}"


class ServerUnitJob(CpuFailedTestsJob):
    """서버 Release 단위(Server --test). 보고(--test-report)의 진 케이스 이름을 `cpu.server` 칸에 적고, 다음 실행은 그 케이스만 --test-filter 로 돈다."""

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
        code = shell.run([f"build/{SERVER.preset}/Bin/Server.exe", flag("test", "--"), flag("unattended"), option("test-report", report.as_posix(), "--"),
                          *([option("test-filter", ",".join(list_rerun), "--")] if list_rerun else [])], log)
        shell.write_line(f"server unit exit={code}")
        shell.show_matches(log, "case run")
        shell.show_result_line(log)
        shell.record_failed_tests(self.failed_record, [] if code == 0 else self.list_failed_cases(report))
        if code != 0:
            return False

        # 배포 빌드 · 기동은 build 단계의 ShippingBuildJob 몫이다. build 가 돌았거나 그 통과 기록이 이 커밋을 덮으면 끝났고,
        # --from 이 건너뛰고 기록도 덮지 못했을 때(면제, `skipped_records`)만 여기서 짓고 띄운다.
        return BuildStage.record not in shell.skipped_records or _run_shipping_check(shell)

    @staticmethod
    def list_failed_cases(report: Path) -> list[str]:
        """보고의 진 케이스 이름. 보고가 없거나 읽지 못하면(크래시 · 새니타이저 중단) 빈 것이라 칸을 지워 다음 실행이 전체를 돈다."""
        try:
            list_item = read_test_report(report, ReportKind.UnitTest)[ReportKey.items]
        except (OSError, ValueError, KeyError):
            return []
        return [str(item[ReportKey.name]) for item in list_item if item.get(ReportKey.result) == "Failed" and item.get(ReportKey.name)]


class ExtensionTestsJob(Job):
    """도구 테스트. 실행 인자 GUI(VS Code 확장 Tools/launch-args, 확장이라 JS 다)가 Source 의 매크로 · 인자 표를 읽어서 엔진 쪽 이름 · 형식이 바뀌면 깨진다
    (어디서도 돌지 않아 오래 깨져 있었다, 2026-11-08). 확장 도구가 VS Code 안의 Node 로 돌리므로 따로 깐 node 가 필요 없다. 주석 접기 확장(Tools/comment-fold)과
    GUID 보기 확장(Tools/asset-guid, 저장소의 `.meta` 전부를 푼다), 셰이더 확장(Tools/shader-assist, 저장소의 셰이더 include 전부를 푼다)도 함께 돈다."""

    name = "extension tests"
    record = "extensions"

    def run(self, shell: StageContext) -> bool:
        shell.announce(self.name)
        code = shell.run(["py", "-3", "-m", "Scripts", "vscode-extension", "test", "Tools/launch-args", "Tools/comment-fold", "Tools/asset-guid", "Tools/shader-assist"], f"{LOG_FOLDER}/extensions.log")
        shell.show_matches(f"{LOG_FOLDER}/extensions.log", r"^(\[unit\]|ℹ (pass|fail))")
        if code != 0:
            shell.write_line(f"extension tests exit={code}")
        return code == 0


# ------------------------------------------------------------------------------
# 단계 — 적은 차례로 돈다
# ------------------------------------------------------------------------------
class BuildStage(Stage):
    """lint --all · clean-dev-caches(뒤에서) ‖ Release 빌드 → 에셋 참조 린트 → 임포트 → 겹쳐서 [배포 Client ‖ 서버(Release) → 배포 Server](빌드 · 쿠킹) → shipping-check ‖ Debug 빌드(테스트 없음) ‖ 셰이더 굽기 → App 기동 확인(지면 팩 굽기 · 테스트를 돌리지 않는다) → changed 의 팩 굽기.
    컴파일만 하는 갈래(배포 · Debug)는 굽기 앞에서 띄워 굽는 동안 겹친다(셰이더를 넓게 바꾼 묶음의 굽기는 10 분을 넘는다). 겹친 빌드는 코어 토큰 하나를 나눠 쓴다(`StageContext._share_build_tokens`). 건너뛰면 뒤 단계가 쓸 입력만 증분으로 마련한다 — 배포 프리셋은
    --from 의 cpu 단계 shipping-check 가 직접 짓는다. 단계가 져도 lint 밖의 하위 일은 제 통과 기록(`build.<프리셋>` · `build.startup` · `build.import` · `build.shaderwarm` · `build.shipping` · `build.packs` · `build.debug`)을 남기고,
    다시 부르면 기록이 이 커밋을 덮는 하위 일은 건너뛴다(판정은 단계 기록과 같은 `verify_record.read_skip_decision`). lint 는 빠르니 늘 다시 돈다."""

    name = "build"
    time_limit = "_preflightBuildSeconds"
    last_start = "build"
    record = BUILD_RECORD
    standing_jobs = (LintJob(), CacheEvictJob())   # lint 는 문서 · 스킬도 읽고 캐시는 빌드 밖에서도 쌓이므로 기록으로 건너뛰는 build 에서도 돈다
    steps = (RELEASE, ASSET_REFERENCES, IMPORTED, ShippingBuildJob(), DebugBuildJob(), WARMED_SHADERS, APP_STARTUP, PackCookJob())


class TidyStage(BackgroundStage):
    """바뀐 파일 clang-tidy(tidy 가 마지막으로 통과한 커밋 기준, 기록이 없으면 origin/main. 통과한 TU 는 포함 닫힘 해시로 캐시 — build/Cache/TidyCache). 방금 지은 Release 의 컴파일 DB 를 쓴다(유니티 묶음은 tidy 가 원본 TU 로 펼친다).
    push 를 막는 단계가 모두 통과한 뒤 `preflight tidy --sha <sha>` 를 떼어 띄우고 기다리지 않는다(BackgroundStage). 끝 줄 · WINDOWS_OK · build/Verify/ok 에 들지 않고 묶음 검증이 끝나도 계속 돈다.
    소스는 메인 작업 폴더가 아니라 그 sha 에 고정한 트리(임시 폴더의 떼어 낸 워크트리, `pinned_tree.py`)에서 읽는다 — 도는 동안 메인 작업 폴더가 다음 묶음으로 옮겨 가도 결과는 그 커밋의 것이다.
    빌드 폴더의 생성 헤더는 고정하지 못해, 도는 동안 빌드가 그것을 고쳤으면 결과를 버린다(TIDY_RESULT=STALE — 통과도 실패도 아니고 다음 tidy 가 다시 본다).
    결과는 제 로그 끝 줄 TIDY_RESULT= 와 통과 기록 tidy 에만 남고, 다음 실행이 시작에서 그 줄과 남은 진단을 찍는다(다음 묶음에서 고친다). 그 sha 뒤 바뀐 파일의 진단은 낡은 것이라 가리고 수만 적는다.
    앞 tidy 가 아직 돌면 새 것은 잠금을 못 잡고 곧바로 물러난다(그 커밋은 다음 tidy 가 범위로 덮는다). --from changed|cpu|gpu-release 로도 건너뛰지 않는다."""

    name = "tidy"
    time_limit = "_preflightTidySeconds"
    last_start = "gpu-release"
    record = "tidy"
    inputs = (RELEASE,)
    title = "바뀐 파일 clang-tidy"
    result_prefix = "TIDY_RESULT="
    log = f"build/{RELEASE.preset}/Testing/Logs/verify.tidy.log"
    lock = f"{LOG_FOLDER}/tidy.lock"
    diagnostics = f"{LOG_FOLDER}/tidy.diagnostics.json"   # {"sha", "diagnostics": [{path(저장소 기준) · line · check · message …}]} — 다음 실행의 시작 줄이 읽는다

    def watch_inputs(self, shell: StageContext) -> Callable[[], str]:
        """소스는 고정한 트리라 HEAD 를 보지 않는다. 고정하지 못한 생성 헤더(메인 작업 폴더의 빌드 폴더)가 도는 동안 그대로였는지 본다."""
        before = shell.read_generated_digest(RELEASE.preset)

        def find_moved() -> str:
            try:
                return "" if shell.read_generated_digest(RELEASE.preset) == before else f"도는 중에 빌드가 build/{RELEASE.preset} 의 생성 헤더를 고쳤다"
            except (RuntimeError, OSError, ValueError) as error:   # 다시 구성하는 빌드가 컴파일 DB 를 쓰는 중이다
                return f"도는 중에 빌드가 build/{RELEASE.preset} 의 컴파일 DB 를 고쳤다({make_one_line(str(error))})"

        return find_moved

    def run_body(self, shell: StageContext) -> tuple[int, str]:
        rerun = [*SCRIPTS, "tidy", "--changed", shell.find_scope_base(self.record)]
        diagnostics = shell.root / self.diagnostics
        diagnostics.unlink(missing_ok=True)   # tidy 가 진단을 못 쓰고 죽으면 앞 실행의 것을 이 커밋의 것으로 읽지 않게
        try:
            with shell.hold_pinned_tree(RELEASE.preset) as tree:
                # 로그 · 진단은 메인 작업 폴더에 둔다(절대 경로 — `run` 은 로그를 작업 폴더 기준으로 푼다). 트리는 나갈 때 지워진다.
                code = shell.run([*rerun, "--out", str(diagnostics)], str(shell.root / self.log), folder=str(tree))
                self._write_diagnostics(diagnostics, tree, shell.sha)
        except RuntimeError as error:
            return ExitCode.FAILURE, f"{shell.sha[:10]} 에 고정한 트리를 만들지 못했다: {make_one_line(str(error))}"
        list_count = [match.group(1) for line in read_lines(shell.root / self.log) if (match := TIDY_SUMMARY.match(line))]
        return code, f"진단 {list_count[-1] if list_count else '?'} exit={code} · 다시: {' '.join(rerun)}"

    @staticmethod
    def _write_diagnostics(path: Path, tree: Path, sha: str) -> None:
        """tidy 가 쓴 진단 목록(`--out`, 경로는 고정한 트리 안의 절대 경로)을 저장소 기준 경로와 그 커밋으로 다시 적는다. tidy 가 쓰지 못했으면 파일이 없다."""
        if not path.is_file():
            return
        list_item = read_json(path)
        for item in list_item:
            found = Path(item["path"])
            item["path"] = (found.relative_to(tree) if found.is_relative_to(tree) else found).as_posix()
        replace_text_atomically(path, json.dumps({"sha": sha, "diagnostics": list_item}, ensure_ascii=False, indent=1))

    def list_failed_lines(self, root: Path) -> list[str]:
        """
        지난 tidy 의 진단 가운데 그 커밋 뒤 바뀌지 않은 파일의 것(`MAX_FAILED_LINES` 줄까지)과, 그 앞에 가린 수를 적은 한 줄.
        그 커밋 뒤 바뀐 파일의 진단은 이미 고쳤거나 줄이 밀린 낡은 것이다 — 그대로 알리면 고친 것을 다시 고치게 된다. 그 파일은 다음 tidy 가 범위로 다시 본다.
        진단 파일이 없거나 마지막 결과 줄과 다른 커밋의 것이면(끝 줄 없이 죽은 실행) 빈 것이다.
        """
        record = read_json_object(root / self.diagnostics)
        if record is None or not record.get("diagnostics") or f" sha={record.get('sha')} " not in self.read_last_result(root):
            return []
        sha, list_item = record["sha"], record["diagnostics"]
        try:
            set_changed = set(list_changed_files(root, sha))   # 그 커밋과 지금 작업 트리가 다른 파일(지운 것도 든다)
            list_live = [item for item in list_item if item["path"] not in set_changed]
            head = f"진단 {len(list_item)} 건 가운데 {len(list_item) - len(list_live)} 건은 {sha[:10]} 뒤 바뀐 파일의 것이라 가린다 - 남은 {len(list_live)} 건({self.diagnostics})"
        except RuntimeError:   # 지워진 커밋 — 가르지 못하면 모두 보인다
            list_live, head = list_item, f"진단 {len(list_item)} 건 - {sha[:10]} 과 견주지 못해 가리지 않는다({self.diagnostics})"
        return [head, *(f"{item['path']}:{item['line']} {item['check']} - {item['message']}" for item in list_live[:MAX_FAILED_LINES])]


class ChangedStage(Stage):
    """changed · gpu-release 가 마지막으로 통과한 커밋(없으면 origin/main) 뒤에 들어온 · 바뀐 테스트 · 시나리오와 바뀐 에셋 · 감시 값이 닿는 시나리오 표본(affected_tests.py)만 Release 로 먼저. 없는 골든 · 스냅숏만 쓰고(MissingBaseline) 쓴 것이
    있으면 멈춘다. 지면 cpu · gpu-release 를 시작하지 않는다."""

    name = CHANGED_STAGE   # 자식(`verify-history changed`)이 실패 요약 · 이어 돌기 기록에 적는 이름과 같은 상수다
    time_limit = "_preflightChangedSeconds"
    last_start = name
    record = CHANGED_RECORD
    inputs = (RELEASE, IMPORTED, COOKED_PACKS, WARMED_SHADERS)   # ctest 고정 단계 · DEPENDS 없이 App 을 바로 띄운다 — 팩도 이 커밋 App 이 구운 것이어야 한다
    log = f"{LOG_FOLDER}/changed.log"

    def run(self, shell: StageContext) -> None:
        shell.announce("changed")
        # gpu-release 가 통과한 커밋에서는 Release ctest 전부(범위로 돌았으면 바뀐 것이 닿는 항목 모두 — 나머지는 그 앞 통과 그대로다)가 통과했다. 그 뒤만 먼저 돌면 된다.
        command = [*SCRIPTS, "verify-history", "changed", "--preset", RELEASE.preset, "--base", shell.find_scope_base(self.record, GpuReleaseStage.record)]
        shell.use_rerun(" ".join(command))   # 다시 돌려도 같은 범위 기준이게(TidyStage 와 같다)
        if shell.options.full:
            command.append("--full")   # 앞 실행의 기록을 보지 않고 기준 뒤 전부를 본다(기록이 없으면 어차피 전부다)
        code = shell.run(command, self.log)
        shell.show_matches(self.log, CHANGED_SHOWN_LINE)   # 실행 줄(시각 · 진행 수 · 명령)은 로그에만 둔다
        if code != 0:
            raise StageFailedError("changed")

    def make_failure(self, reason: str, sha: str) -> str:
        return f"CHANGED_FAILED sha={sha} - {self.log} (cpu · gpu-release 를 시작하지 않는다)"


class CpuStage(Stage):
    """시간을 판정하지 않는 CPU 일만 겹친다. 하위 일은 build 처럼 제 통과 기록(`cpu.server` · `cpu.extensions`)을 남기고,
    다시 부르면 기록이 이 커밋을 덮는 하위 일은 건너뛴다. 하나가 져도 통과한 나머지는 다시 돌지 않는다."""

    name = "cpu"
    time_limit = "_preflightCpuSeconds"
    last_start = "cpu"
    record = "cpu"
    inputs = (RELEASE, SERVER, IMPORTED)
    steps = (ServerUnitJob(), ExtensionTestsJob())


class GpuReleaseStage(Stage):
    """Release ctest(재기만 하는 라벨 load · soak 는 뺀다) — 시나리오 그림 · 골든 · 기록 대조의 정본과 여러 프로세스 네트워크(`Net.*`). 다음 묶음의 shader warm 이 읽을 요청 기록을 남긴다.
    기본은 바뀐 것만이다: 마지막 gpu-release 통과 커밋 뒤 바뀐 파일에서 단위 · 임포트 항목과, 바뀐 시나리오 · 골든 · 에셋이 닿는 시나리오의 체인 단계만 돈다(stage_scope.py,
    changed 와 같은 선택 장치). 같은 sha 에서 changed 가 통과시킨 항목 · 시나리오와 체인의 닿지 않은 단계는 뺀다(SW_SCENARIO_SKIP_FILE, 체인의 첫 단계는 남는다).
    --full 이면 전체를 돈다. 진 ctest 이름을 build/Verify/failed_tests.json 의 gpu-release 칸에 적는다. 다음 실행은 그 진 커밋이 이 범위 기준의 자손이면
    진 이름과 그 커밋 뒤 바뀐 것이 닿는 시나리오 항목만 돈다(소스가 바뀌어도 통과한 항목을 다시 돌지 않는다, verify_record.py find_resume_point).
    진 체인은 통과가 유효한 단계(보고가 통과를 확인했거나 앞선 통과가 덮어 뺀 단계)를 같은 칸에 적어, 다음 실행이 진 단계 · 돌지 못한 단계와 그 뒤 바뀐 것이 닿는 단계만 돈다(stage_scope.py merge_pending).
    범위로 도는 실행은 못 끝낸 항목을 시작에서 적고 항목이 통과할 때마다 줄여, 단계 시한에 끊기거나 묶음 검증이 죽어도 다음 실행이 통과한 항목을 다시 돌지 않는다."""

    name = "gpu-release"
    time_limit = "_preflightGpuReleaseSeconds"
    last_start = "gpu-release"
    record = GPU_RELEASE_RECORD
    inputs = (RELEASE,)
    # ctest 의 `Scripts.*` 항목이 이 파일들을 띄운다(Test/Integration/CMakeLists.txt). 테스트가 import 하는 모듈은 적지 않는다 — 그 모듈만 고친 커밋의 자체 테스트는
    # 다음에 이 단계가 시나리오 없는 항목을 모두 돌 때 돈다(훅 · 린트 표와 같은 자리다, Verify.json `_nonInputPaths`). 적으면 검증 스크립트를 고칠 때마다 C++ 단위 테스트까지 다시 돈다.
    # 이 파일들만 바뀐 실행은 그 파일을 띄우는 항목만 돈다(stage_scope.py `decide_scope`).
    script_inputs = (VERIFY_TEST_FOLDER,)

    def run(self, shell: StageContext) -> None:
        options = shell.options
        try:
            base = None if options.full else shell.find_scope_base(self.record)
            resume = None if base is None else shell.find_resume(self.record, base)
            if resume is not None:
                shell.write_line(f"[범위] 앞 실행이 {resume[0][:10]} 에서 진 {len(resume[1])} 개와 그 뒤 바뀐 것만 돈다")
            plan = shell.plan_gpu_release(RELEASE.preset, base if resume is None else resume[0], () if resume is None else resume[1])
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
        filters = ("-LE", MEASURE_LABEL_REGEX) if plan.list_run is None else ("-R", make_ctest_name_regex(plan.list_run), "-LE", MEASURE_LABEL_REGEX)
        exclude = (*(plan.list_excluded if plan.list_run is None else ()), *shell.passed_tests)   # 범위로 돌아도 이 실행이 이미 통과시킨 항목은 뺀다
        skip_scenarios = plan.list_skip_scenario
        list_left = None if plan.list_run is None else [name for name in plan.list_run if name not in exclude]

        def record_left(passed_test: str = "") -> None:
            """못 끝낸 항목을 지금까지로 적는다. 묶음 검증이 도중에 죽어도 다음 실행이 통과한 항목을 다시 돌지 않는다(범위를 모르는 전체 실행은 적지 못한다)."""
            if list_left is not None:
                if passed_test in list_left:
                    list_left.remove(passed_test)
                shell.record_failed_tests(self.record, list_left, skip_scenarios)

        record_left()
        passed = shell.run_tests(RELEASE.preset, "all", *filters, exclude=exclude, skip_scenarios=skip_scenarios, on_passed=record_left)
        shell.record_failed_ctest(self.record, RELEASE.preset, "all", passed, list_left, skip_scenarios)
        if not passed:
            raise StageFailedError(f"{RELEASE.preset} ctest")


class LoadStage(Stage):
    """부하 측정(ctest 라벨 load, 하나씩 RUN_SERIAL) — 묶음마다 gpu-release 뒤에 돈다. Verify.json 의 `_loadBlocksPush` 가 0 이면 push 를 막지 않는다: 차례가 build/Verify/ok · WINDOWS_OK 줄 뒤로
    가고(--no-linux 에서도 돈다) 예산 판정이 져도 경고만 남는다. 재는 데 10 분쯤 걸려 push 가 그만큼 늦었다(사용자 결정 2026-12-28). 항목은 값만 기록하고(`profile.report.json` · `loadbot.report.json`), 판정은
    `load-budget check` 가 예산 표(Scripts/verify/LoadBudgets.json)로 한다. 언리얼 Gauntlet 성능 보고의 예산 문턱 · 유니티 Performance Testing 의 기준선과 같은 자리다.
    모두 돌면 시한을 넘을 수 있다. 첫 측정 몫(`_preflightLoadFirstPassSeconds`)에 드는 시나리오만 돌고 나머지는 다음 묶음으로 미룬다(stage_scope.py).
    --full 이면 단계 시한을 몫으로 주어 전부 돈다.
    진 시나리오는 build/Verify/load_groups.json 에 남아 통과할 때까지 맨 앞에서 돌고, 남아 있으면 이 단계가 진다. 함께 돌았지만 예산 판정을 받지 못한 시나리오는 돈 것으로 치지 않는다.
    시간이 예산 · 증가율을 넘은 항목만 두 번 더 돌려 세 보고의 중앙값으로 다시 본다(한 번의 흔들림으로 지지 않게, docs/agents/Testing.md). 할당 수 · 메모리 · 표 결함은
    다시 돌려도 같아 곧바로 진다. 같은 시나리오의 결함 판정(검증 층 · 교착 탐지)은 gpu-release 의 체인 `Scenario.load_check` 몫이다."""

    name = "load"
    time_limit = "_preflightLoadSeconds"
    first_pass_limit = "_preflightLoadFirstPassSeconds"   # 첫 측정에 쓰는 초. 단계 시한의 나머지는 예산 판정과 다시 돌리기 몫이다
    last_start = "load"
    record = "load"
    inputs = (RELEASE,)
    log = f"{LOG_FOLDER}/loadbudget.log"   # ctest 항목 실패는 run_tests 가 제 로그로 적는다. 단계 줄은 예산 판정에만 남는다
    ctest_name = "load"                    # run_tests 의 이름(다시 돈 것은 `load.rerun`)
    marker = f"build/{RELEASE.preset}/Testing/Logs/verify.ctest.{ctest_name}.log.start"   # run_tests 의 시작 표지. 다시 돈 보고도 이 뒤라 중앙값에 함께 든다

    def run(self, shell: StageContext) -> None:
        if shell.options.dry_run:
            self._measure(shell)
            return
        # 다른 작업자의 C++ 구문 검사가 코어 16 개를 다 쓰는 동안 잰 시나리오 15 개가 예산의 2~6 배로 졌다(2026-12-18). 측정 동안 기계 토큰을 모두 쥔다.
        slots = get_machine_slots()
        started = time.monotonic()
        with slots.hold_all():
            shell.write_line(f"[load] 기계 CPU 토큰 {slots.count} 개를 모두 쥐었다({time.monotonic() - started:.0f} 초 기다림) - 측정이 끝날 때까지 토큰을 쓰는 도구가 기다린다")
            self._run_and_check(shell)

    def is_blocking_push(self, shell: StageContext) -> bool:
        return read_verify_number("_loadBlocksPush", shell.root) != 0

    def _run_and_check(self, shell: StageContext) -> None:
        """`_loadBlocksPush` 가 0 이면 예산 판정이 져도 경고만 남기고 지나간다(사용자 지시 2026-12-27: 리팩토링 뒤 성능 측정 차례까지). 진 묶음은 load_groups.json 에 남는다."""
        try:
            self._measure(shell)
        except StageFailedError as error:
            if self.is_blocking_push(shell):
                raise
            shell.write_line(f"[load] 경고: push 를 막지 않는다(_loadBlocksPush 0) - {error}")

    def _plan(self, shell: StageContext) -> LoadPlan:
        try:
            base = None if shell.options.full else shell.find_scope_base(self.record)
            return shell.plan_load(RELEASE.preset, base, read_script_time_limit(self.time_limit if shell.options.full else self.first_pass_limit))
        except (RuntimeError, OSError, ValueError, KeyError) as error:
            if not shell.options.dry_run:
                raise StageFailedError(f"load 범위를 정하지 못했다: {error}") from error
            return LoadPlan((), (), f"[dry] 범위를 정하지 못해 전부로 찍는다({error})")

    def _measure(self, shell: StageContext) -> None:
        plan = self._plan(shell)
        shell.write_line(f"[범위] {plan.reason}")
        if plan.list_deferred:   # 일부만 돈 실행의 시간은 제 이름으로 쌓아 전부 돈 실행의 p50 을 흐리지 않는다(gpu-release 와 같다)
            shell.record_stage_note(self.record, f"미룬 항목 {len(plan.list_deferred)}", f"{self.record}.scope")
        self._run_plan(shell, plan)
        if not shell.options.dry_run:
            shell.update_load_groups(lambda map_record: mark_passed(map_record, plan))
        if plan.list_failed_left:
            raise StageFailedError(f"앞에서 진 부하 묶음 {len(plan.list_failed_left)} 개가 첫 측정 몫에 들지 않아 남았다 - --from load 로 다시 돌면 이것부터 돈다: {' '.join(plan.list_failed_left)}")

    def _run_plan(self, shell: StageContext, plan: LoadPlan) -> None:
        """@p plan 을 돌고 예산을 본다. 지면 `StageFailedError` 이고 진 시나리오는 그 앞에서 적힌다."""
        scope = ("-R", make_ctest_name_regex(plan.list_run)) if plan.list_deferred else ()
        if not shell.run_load_tests(self.record, RELEASE.preset, self.ctest_name, "-L", LOAD_LABEL_REGEX, *scope):
            raise StageFailedError(f"{RELEASE.preset} ctest load")
        list_regressed = self._validate_budget(shell, plan)
        if not list_regressed:
            return
        shell.write_line(f"[load] 시간이 예산 · 증가율을 넘은 {len(list_regressed)} 개를 {LOAD_REPEAT_COUNT} 번 더 돌려 중앙값으로 다시 본다: {' '.join(list_regressed)}")
        if not shell.run_load_tests(self.record, RELEASE.preset, f"{self.ctest_name}.rerun", "-L", LOAD_LABEL_REGEX, "-R", make_ctest_name_regex(list_regressed), "--repeat", f"until-fail:{LOAD_REPEAT_COUNT}"):
            raise StageFailedError(f"{RELEASE.preset} ctest load.rerun")
        if self._validate_budget(shell, plan):
            raise StageFailedError(f"부하 예산 퇴행 - {self.log}")

    def _validate_budget(self, shell: StageContext, plan: LoadPlan) -> list[str]:
        """`load-budget check` — 통과면 빈 목록, 시간만 넘었으면 다시 돌릴 ctest 항목(끝 줄 LOAD_OVER_BUDGET=). 그 줄 없이 지면 다시 돌려도 같은 결함이라 여기서 진다.
        진 시나리오를 적는다. 판정이 이름을 대지 못하고 끊겼으면 이번에 돈 것 모두다."""
        shell.announce("load budget")
        deferred = ["--deferred", ",".join(plan.list_deferred)] if plan.list_deferred else []
        code = shell.run([*SCRIPTS, "load-budget", "check", "--since", self.marker, *deferred], self.log)   # 보고를 읽는 프리셋은 명령의 기본값(Release)과 같다
        shell.show_tail(self.log, LOAD_BUDGET_TAIL_LINES)
        shell.write_line(f"load-budget exit={code}")
        if code == 0:
            return []
        list_line = read_lines(shell.root / self.log)
        list_test, list_group = (next((line[len(head):].split() for line in reversed(list_line) if line.startswith(head)), None) for head in (OVER_BUDGET_LINE, LOAD_FAILED_LINE))
        shell.record_failed_load(self.record, next((names for names in (list_test, list_group) if names is not None), plan.list_run))
        if not list_test:
            raise StageFailedError(f"부하 예산 표 · 보고 결함 - {self.log}")
        return list_test


class FlakyStage(Stage):
    """흔들림 판정 — 최근 검증 커밋에서 같은 커밋에 통과 · 실패가 함께 있는 (테스트, 백엔드)가 격리 표 밖에서 문턱(Verify.json)을 넘으면 진다. 끝 줄 FLAKY=."""

    name = "flaky"
    time_limit = "_preflightFlakySeconds"
    last_start = "linux"
    log = f"{LOG_FOLDER}/flaky.log"

    def run(self, shell: StageContext) -> None:
        if shell.run_logged("flaky", [*SCRIPTS, "verify-history", "flaky"], self.log, 20) != 0:
            raise StageFailedError(f"흔들림이 문턱을 넘었다 - {self.log}")


class TreeStage(Stage):
    """HEAD 가 시작 때 그대로이고 트리가 깨끗한가 — 빌드 · 테스트가 커밋되는 파일을 고치면 여기서 진다."""

    name = "tree"
    time_limit = None   # git 만 묻고 자식을 띄우지 않는다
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


class LinuxStage(Stage):
    """Linux 빌드 · 단위 · 체인(`linux-verify all`) — 묶음마다가 아니라 모아서 돈다(--no-linux). 끝의 LINUX_FAILED_TESTS= 줄(진 일 · 체인 이름)을 linux 칸에 적고,
    다음 실행은 빌드 뒤 그 일 · 체인만 돈다(`all --only=`)."""

    name = LINUX_STAGE
    time_limit = "_preflightLinuxSeconds"
    last_start = "linux"
    record = "linux"
    needs_linux = True
    log = f"{LOG_FOLDER}/linux.log"

    def is_blocking_push(self, shell: StageContext) -> bool:
        return False

    def is_pass_recorded(self, shell: StageContext) -> bool:
        return not shell.options.record   # 기록 실행은 골든을 새로 뜬 것이라 Linux 통과가 아니다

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


class PeriodicStage(BackgroundStage):
    """주기 검증 — 묶음 끝이 범위로 좁혀 돌지 않는 나머지를 push 를 막지 않고 돈다: 시나리오 전부를 모든 백엔드에서(체인 · 쌍 · 여러 프로세스 항목, 검증 층은 항목의 것 그대로), 사진을 찍는 시나리오 전부의 결정성, 부하 항목 전부와 예산 판정.
    상용 CI 의 presubmit / nightly 나누기와 같다(언리얼 Horde 의 제출 전 검사와 야간 전체 실행, 크로미움의 CQ 와 CI). 묶음 끝의 changed 가 새 시나리오를 체인의 나누기대로만 도는 것은 이 층이 나머지 백엔드를 덮기 때문이다.
    WINDOWS_OK 뒤 단계(linux)까지 끝난 뒤 `preflight periodic --sha <sha>` 를 떼어 띄우고 기다리지 않는다. 끝 줄 · WINDOWS_OK · build/Verify/ok 에 들지 않는다. 결과는 제 로그 끝 줄 PERIODIC_RESULT= 와 통과 기록 periodic 에만 남고,
    다음 실행이 시작에서 그 줄과 진 줄을 찍는다. 다음 묶음 검증 · merge-branch 가 시작하면 물러난다(INTERRUPTED — Bin 의 실행 파일과 GPU 를 내준다). 통과한 항목은 입력의 해시와 함께 남아(`item_inputs.py`) 다시 띄운 실행이
    잇고, 마지막 주기 통과 뒤 들어온 · 바뀐 시나리오부터 돈다. 부하에서 진 묶음은 묶음 끝의 load 와 같은 기록(build/Verify/load_groups.json)에 남아 다음 load 가 맨 앞에서 다시 잰다. --from cpu 뒤로는 띄우지 않는다(changed 의 입력을 그대로 쓴다).
    메인 작업 폴더의 App · Content 를 그대로 읽으므로 고정한 트리를 쓰지 못한다(에셋 1.4 GB 와 지은 바이너리). 도는 동안 HEAD 가 옮겨 가 입력이 바뀌었으면 결과 줄은 STALE 이고 통과 기록을 옮기지 않으며 진 줄을 알리지 않는다
    (`BackgroundStage.watch_inputs`). 항목마다의 통과는 실행 앞뒤 입력 해시가 같을 때만 적혀(`item_inputs.PassedItems.record`) 그대로 유효하다."""

    name = "periodic"
    time_limit = "_preflightPeriodicSeconds"
    stop_time_limit = "_preflightPeriodicStopSeconds"
    last_start = ChangedStage.last_start
    record = PERIODIC_RECORD
    # changed 의 나머지 입력(임포트 · 팩 · 셰이더)은 적지 않는다. 이 단계가 골라지는 실행에서는 changed 가 돌아 마련했거나 그 통과 기록이 이 커밋을 덮는다(그 뒤 바뀐 것이
    # changed 의 입력이 아니다). 적으면 기록으로 건너뛴 build 가 이 단계만을 위해 그것들을 다시 마련해 묶음 끝이 길어진다.
    inputs = (RELEASE,)
    title = "시나리오 전부 × 모든 백엔드 · 결정성 전부 · 부하 전부"
    result_prefix = "PERIODIC_RESULT="
    log = f"{LOG_FOLDER}/periodic.log"
    lock = f"{LOG_FOLDER}/periodic.lock"

    def run_body(self, shell: StageContext) -> tuple[int, str]:
        command = [*SCRIPTS, "verify-history", "changed", "--preset", RELEASE.preset, "--base", shell.find_scope_base(self.record), "--every-scenario"]
        list_failed = [] if shell.run(command, self.log) == 0 else [f"시나리오({self.log} · 다시: {' '.join(command)})"]
        if not shell.is_interrupted:   # 부하는 측정이라 물러나는 중에 띄우지 않는다
            shell.options = replace(shell.options, full=True)   # 첫 측정 몫으로 미루지 않고 부하 항목 전부
            try:
                LoadStage().run(shell)
            except StageFailedError as failed:
                list_failed.append(f"부하({failed})")
        return (1 if list_failed else 0), " · ".join(list_failed) or "진 것 없음"

    def list_failed_lines(self, root: Path) -> list[str]:
        return [line for line in read_lines(root / self.log) if line.startswith(FAILED_ROW_HEAD)][:MAX_FAILED_LINES]


def list_stages() -> list[Stage]:
    """이 파일에 적은 차례 그대로의 단계."""
    return [value() for value in globals().values() if inspect.isclass(value) and issubclass(value, Stage) and value.__module__ == __name__]
