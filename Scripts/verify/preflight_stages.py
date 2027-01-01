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
import shutil
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from verify.changed_tests import CHANGED_RECORD, CHANGED_STAGE, FAILED_ROW_HEAD, PERIODIC_RECORD
from verify.ctest_items import LOAD_LABEL_REGEX, MEASURE_LABEL_REGEX
from verify.stage_scope import GPU_RELEASE_RECORD, GpuPlan
from verify.verify_record import make_ctest_name_regex
from verify.preflight_run import BackgroundStage, Job, Prerequisite, Stage
from verify.stage_context import BUILD_RECORD, SCRIPTS, StageContext, StageFailedError, list_failed_cases, read_lines
from verify.verify_record import VERIFY_FOLDER, VERIFY_TEST_FOLDER, make_one_line
from common.command_output import Problem, Severity, read_log_problems
from common.app_run import LINUX_FAILED_TESTS, LINUX_ONLY_OPTION, LINUX_STAGE, OVER_BUDGET_LINE, flag, make_shader_warm_arguments, option, read_json_object
from common.config_file import read_json
from common.file_store import replace_text_atomically
from common.git import list_changed_files, list_tree_changes, read_head_commit
from common.run_process import ExitCode
from common.script_command import CommandError, read_preset_variables
from common.tool_download import load_search_paths
from common.verify_config import get_machine_slots
from assets.asset_reference_scan import find_field_table
from common.project_constants import DEBUG_PRESET, FILE_ASSET_REFERENCE_FIELD_TABLE, RELEASE_PRESET, WEB_SHIPPING_PRESET, WINDOWS_RELEASE_SERVER_PRESET, WINDOWS_SHIPPING_CLIENT_PRESET, WINDOWS_SHIPPING_SERVER_PRESET

MAX_TREE_LINES = 20
LOG_FOLDER = VERIFY_FOLDER.as_posix()
TIDY_SUMMARY = re.compile(r"^\[tidy\] TU \d+, 진단 (\d+)")   # Scripts/lint/tool_checks.py 끝의 요약 줄
LOAD_REPEAT_COUNT = 2                # 시간이 예산 · 증가율을 넘은 부하 항목을 더 돌리는 횟수 — 첫 실행과 합쳐 세 보고의 중앙값을 본다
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

    def is_ready(self, shell: StageContext) -> bool:
        return self.preset in shell.built_presets


RELEASE = PresetBuild(RELEASE_PRESET)
SERVER = PresetBuild(WINDOWS_RELEASE_SERVER_PRESET)


@dataclass(frozen=True)
class ImportedAssets(Prerequisite):
    """임포트 산출물 — 낡은 산출물을 Content 에 다시 쓰는 일이라 배포 빌드의 쿠킹이 그 파일을 읽는 동안 돌지 않게 먼저 끝낸다(ctest 의 고정 단계 ImportedAssets 는 그 뒤 곧바로
    끝난다). 최적화 App 으로 임포트한다 — Debug 의 BC7 · BC6H 압축기는 큰 텍스처 하나에 몇 분이다(AssetImportEntry.TextureImportDebugBuild). 산출물은 구성과 무관하게 Content 하나다."""

    record = "import"
    inputs = (RELEASE,)
    is_gate = True   # ctest 의 고정 단계가 같은 임포트를 다시 해, 이것이 지면 시나리오도 돌지 못한다

    def prepare(self, shell: StageContext) -> None:
        if not shell.run_tests(RELEASE.preset, "import", "-L", "import"):
            raise StageFailedError(f"{RELEASE.preset} import")


IMPORTED = ImportedAssets()


@dataclass(frozen=True)
class WarmedShaders(Prerequisite):
    """개발 실행이 쓰는 셰이더 변형을 콘텐츠에서 열거해 네 백엔드의 셰이더 DDC 를 채운다(`-cook-development-shaders`, 언리얼이 에디터 플랫폼의 셰이더를 쿠킹하는 자리).
    실행은 라이브 컴파일하지 않으므로(사용자 결정 2026-12-27, 캐시 미스는 `ShaderNotBaked` 오류) 개발 App 을 띄우는 기동 확인 · 팩 굽기 · changed 보다 먼저다.
    지난 실행의 요청 기록은 굽지 않는다 — 기록에 기대면 캐시를 비운 첫 실행이 진다. 임포트한 머티리얼을 읽으므로 임포트 뒤다. build 를 건너뛰면 실행기가 이것을 입력으로 적은 단계 앞에서 굽는다."""

    record = "shaderwarm"
    inputs = (RELEASE, IMPORTED)
    is_gate = True   # 굽지 못한 셰이더는 실행마다 오류라 시나리오가 같은 까닭으로 진다

    def prepare(self, shell: StageContext) -> None:
        logs = f"build/{RELEASE.preset}/Testing/Logs"
        code = shell.run([f"build/{RELEASE.preset}/Bin/App.exe", *make_shader_warm_arguments(), option("log-file", f"{logs}/ShaderWarm.log")], f"{logs}/verify.shaderwarm.log")
        shell.show_matches(f"{logs}/ShaderWarm.log", r"ShaderCooker\.DevelopmentShader")
        shell.write_line(f"shader warm exit={code}")
        if code != 0:
            raise StageFailedError(f"{RELEASE.preset} shader warm")


WARMED_SHADERS = WarmedShaders()


@dataclass(frozen=True)
class CookedPacks(Prerequisite):
    """이 커밋 App 이 구운 `Bin/Packs` — 팩 형식이 바뀐 커밋 뒤 옛 팩이 남으면 그 팩을 스테이징하는 시나리오(`editor.packaging` 의 Skip cook)가 `cook first` 로 진다.
    ctest 는 `Pack.CookedContent` 를 시나리오 앞에 두지만(`SW_CPU_HEAVY_TEST` 의 DEPENDS) changed 는 ctest 를 거치지 않아 그 앞 단계가 없다(`IMPORTED` 와 같은 까닭).
    굽기는 입력이 같으면 건너뛴다(`<빌드>/Intermediate/Cook/Cooked` 스테이징). 그 항목이 없는 구성(Linux)에서는 ctest 가 돌 항목 없이 끝난다.
    build 단계의 갈래(`PackCookJob`)가 굽는다. build 를 건너뛰면 실행기가 이것을 입력으로 적은 단계 앞에서 굽는다."""

    test = "Pack.CookedContent"
    inputs = (RELEASE, IMPORTED, WARMED_SHADERS)

    def prepare(self, shell: StageContext) -> None:
        if not shell.run_tests(RELEASE.preset, "cook", "-R", make_ctest_name_regex((self.test,))):
            raise StageFailedError(f"{RELEASE.preset} {self.test}")
        shell.passed_tests.append(self.test)   # 이 커밋에서 통과했다 — 같은 실행의 gpu-release 가 다시 돌지 않는다


COOKED_PACKS = CookedPacks()


@dataclass(frozen=True)
class AppStartup(Prerequisite):
    """지은 Release App 이 모듈 형식 등록을 마치고 주 창을 여는지(`preflight startup-check`). 기동이 멈추면 ctest 의 긴 시한까지 기다리지 않고 여기서 멈춘다
    (ecb5684ab8 교착 · 0fec1ee2bf 등록 멈춤). 배포 확인은 정적 링크라 개발 DLL 의 모듈 적재 길을 보지 않는다. 주 창은 엔진 패스의 셰이더를 쓰므로 `WarmedShaders` 뒤다
    (셰이더를 바꾼 묶음에서 굽기 전에 띄우면 출력 패스의 PSO 를 만들지 못해 멈춘다)."""

    record = "startup"
    inputs = (RELEASE, WARMED_SHADERS)
    is_gate = True

    def prepare(self, shell: StageContext) -> None:
        if shell.run_logged("app startup", [*SCRIPTS, "preflight", "startup-check"], f"{LOG_FOLDER}/startup.log", 4, exit_name="startup-check") != 0:
            raise StageFailedError(f"{RELEASE_PRESET} App 기동")


APP_STARTUP = AppStartup()


def _run_content_check(shell: StageContext, log: str) -> bool:
    """콘텐츠 폴더 규칙(`check_content.py`)을 저장소 전체로 본다."""
    return shell.run_logged("check-content", [*SCRIPTS, "check-content"], f"{LOG_FOLDER}/{log}", 20, exit_name="check-content") == 0


@dataclass(frozen=True)
class CheckedContent(Prerequisite):
    """빌드가 만든 경로 칸 표로 콘텐츠를 다시 본다. 단계와 함께 뜨는 `ContentCheckJob` 은 첫 빌드 전이라 표가 없거나 옛 꼴이면 참조 검사를 건너뛰므로, 빌드 뒤에는 표가 있어야 한다."""

    inputs = (RELEASE,)

    def prepare(self, shell: StageContext) -> None:
        if not shell.options.dry_run and find_field_table(shell.root) is None:
            raise StageFailedError(f"{RELEASE_PRESET} 빌드 뒤에도 {FILE_ASSET_REFERENCE_FIELD_TABLE} 가 없거나 옛 꼴이다")
        if not _run_content_check(shell, "content.log"):
            raise StageFailedError("check-content")


CHECKED_CONTENT = CheckedContent()


# ------------------------------------------------------------------------------
# 갈래
# ------------------------------------------------------------------------------
class LintJob(Job):
    """커밋 훅은 스테이지된 파일만 본다(Scripts/common/repo_index.py) — 낡은 예외 · 기준선 같은 저장소 전체 판정은 여기서 한 번 낸다."""

    name = "lint --all"

    def run(self, shell: StageContext) -> bool:
        return shell.run_logged("lint --all", [*SCRIPTS, "lint", "--all"], f"{LOG_FOLDER}/lint.log", 20, exit_name="lint") == 0


class ContentCheckJob(Job):
    """콘텐츠만 바꾼 묶음은 build 를 건너뛰므로 린트처럼 늘 돈다. 표를 빌드한 뒤의 검사는 `CheckedContent` 가 한다."""

    name = "check-content"

    def run(self, shell: StageContext) -> bool:
        return _run_content_check(shell, "content-standing.log")


class CacheEvictJob(Job):
    """개발 캐시 정리(`clean-dev-caches`). 빌드와 겹쳐 돈다(쿠킹 · 임포트가 연 항목은 건너뛴다). 정리가 져도 검증은 그대로라 경고만 찍고 통과로 친다."""

    name = "clean-dev-caches"

    def run(self, shell: StageContext) -> bool:
        log = f"{LOG_FOLDER}/cacheevict.log"
        code = shell.run([*SCRIPTS, "clean-dev-caches"], log)
        shell.show_tail(log, 2)
        if code != 0:
            shell.write_problems([Problem(f"clean-dev-caches 종료 코드 {code} - 검증은 잇는다", log, severity=Severity.WARNING)])
        return True


def _run_shipping_check(shell: StageContext, *arguments: str) -> bool:
    """배포 구성의 기동 · 종료(shipping_check.py) — `--skip-build` 면 지어 둔 산출물만 띄운다."""
    return shell.run_logged("shipping-check", [*SCRIPTS, "preflight", "shipping-check", *arguments], f"{LOG_FOLDER}/shipping.log", 8, exit_name="shipping-check") == 0


class ShippingBuildJob(Job):
    """배포 프리셋 둘(shipping-check 가 띄우는 것과 같은 목록, 플레이어 Client 와 전용 Server). 쿠킹이 Content 를 읽으므로 임포트 뒤에 띄운다."""

    name = "shipping build"
    inputs = (RELEASE, IMPORTED)
    record = "shipping"   # 배포 빌드와 shipping-check 를 한 기록으로 — 기동 확인은 그 빌드 산출물만 띄운다
    # 배포 팩은 호스트 개발 빌드가 굽는다(CookAssets 가 Ninja-Release · Ninja-Release-Server 를 먼저 짓는다 — HostTools.cmake). 같은 폴더를 두 사슬이 동시에 짓지 않게
    # 서버 개발 빌드는 서버 배포와 한 사슬이다. 플레이어 배포의 호스트(Ninja-Release)는 이 갈래보다 먼저 끝나 두 사슬이 겹쳐도 된다.
    chains = ((WINDOWS_SHIPPING_CLIENT_PRESET,), (SERVER.preset, WINDOWS_SHIPPING_SERVER_PRESET))
    provides = (SERVER,)   # cpu 단계의 입력 — build 를 건너뛰면 실행기가 이것만 따로 짓는다

    def run(self, shell: StageContext) -> bool:
        shell.build_chains(*self.chains)
        # 기동 · 종료 확인을 빌드 갈래 끝에서 바로 — 살아 있음 판정이라 다른 빌드와 겹쳐도 되고, 실패가 cpu 단계 끝(2026-11-21 시작 74 분 뒤)이 아니라 배포 빌드 직후에 나온다.
        return _run_shipping_check(shell, "--skip-build")


class SeparateCompileJob(Job):
    """Release 에서 바뀐 소스를 유니티 묶음 밖에서 하나씩 컴파일해 본다(`StageContext.compile_separate_sources`). 다른 프리셋은 짓는 갈래가 이어서 본다(`build_chains`). Release 산출물을 기다리는 일과 겹치고,
    져도 그 산출물은 쓸 수 있어 뒤의 일을 막지 않는다."""

    name = "separate compile"
    inputs = (RELEASE,)
    record = "separate"

    def run(self, shell: StageContext) -> bool:
        shell.compile_separate_sources(RELEASE.preset)
        return True


class DebugBuildJob(Job):
    """Debug 는 짓기만 하고 테스트는 돌리지 않는다. 인라인 · 최적화가 가리는 컴파일 · 링크 오류와 경고는 Debug 빌드에만 나타난다(사용자 결정 2026-12-18)."""

    name = "debug build"
    record = "debug"

    def run(self, shell: StageContext) -> bool:
        shell.build_chains((DEBUG_PRESET,))
        return True


class PackCookJob(Job):
    """changed 가 쓸 팩을 빌드와 겹쳐 굽는다. changed 앞에서 혼자 돌 때는 158 초(2026-12-27) 동안 코어가 놀았다. 이 항목이 띄우는 시나리오는 고정 간격 ·
    프레임 시한이고 벽시계로 보는 것은 에셋 대기 60 초뿐이라 빌드와 겹쳐도 된다. 임포트 산출물을 읽으므로 임포트 뒤에 띄운다."""

    name = "cooked packs"
    record = "packs"
    inputs = COOKED_PACKS.inputs
    provides = (COOKED_PACKS,)

    def run(self, shell: StageContext) -> bool:
        COOKED_PACKS.prepare(shell)
        return True


class WgslSampleCookJob(Job):
    """개발 셰이더 굽기(`WarmedShaders`, 데스크톱 네 백엔드)와 데스크톱 배포 빌드가 내지 않는 형식인 WGSL 을 표본만 쿠킹해 본다 — SPIR-V → WGSL(Tint) 변환 실패 · WebGPU 의
    단계 한도 위반을 웹 단계(`WebStage`)의 빌드보다 먼저, 짧게 드러낸다. 표본은 소스 · 진입점 · 스테이지 · 퍼뮤테이션 define 의 값마다 요청 하나다(`Config/Dev/DevConfig.json:_shaderCookSample`).
    표본 쿠킹은 빈 스테이징만 받으므로 지우고 굽는다(바이너리는 함께 쓰는 셰이더 DDC 에서 온다). 임포트한 머티리얼의 셰이더도 요청이라 임포트 뒤다."""

    name = "wgsl sample cook"
    record = "wgslsample"
    inputs = (RELEASE, IMPORTED)
    cooked_folder = f"build/{RELEASE.preset}/Testing/WgslSample/Cooked"

    def run(self, shell: StageContext) -> bool:
        cooked = shell.root / self.cooked_folder
        if not shell.options.dry_run:
            shutil.rmtree(cooked, ignore_errors=True)   # 못 지우면 쿠커가 빈 폴더가 아니라며 진다
        logs = f"build/{RELEASE.preset}/Testing/Logs"
        code = shell.run([f"build/{RELEASE.preset}/Bin/App.exe", flag("cook-shaders", "--"), flag("cook-shaders-sample"), flag("wgpu"), option("cooked-dir", cooked.as_posix()), flag("unattended"),
                          option("log-file", f"{logs}/WgslSample.log")], f"{logs}/verify.wgslsample.log")
        shell.show_matches(f"{logs}/WgslSample.log", r"ShaderCooker\.SampleSelected")
        shell.write_line(f"wgsl sample cook exit={code}")
        if code != 0:
            raise StageFailedError(f"{RELEASE.preset} wgsl sample cook - {logs}/WgslSample.log")
        return True


class CpuFailedTestsJob(Job):
    """진 테스트 이름을 `cpu.<기록>` 칸에 적는 cpu 갈래 — 앞 실행이 진 이름이 있으면 칸마다 그 이름만 제 거르개로 다시 돈다."""

    @property
    def failed_record(self) -> str:
        return f"{CpuStage.record}.{self.record}"


class ServerUnitJob(CpuFailedTestsJob):
    """서버 Release 단위(Server --test). App 의 `UnitTests.<i>` 처럼 케이스를 몫으로 나눠 프로세스를 겹쳐 돈다(몫의 수는 같은 프리셋 값 `SW_UNIT_TEST_SHARDS`).
    보고(--test-report)의 진 케이스 이름을 `cpu.server` 칸에 적고, 다음 실행은 그 케이스만 --test-filter 로 한 프로세스에서 돈다(거르면 빈 몫이 생기고 빈 실행은 진다)."""

    name = "server unit · shipping"
    record = "server"

    @staticmethod
    def make_report_path(root: Path, shard: str) -> Path:
        """몫 @p shard(`i/n`)의 보고 자리."""
        return root / f"build/{SERVER.preset}/Testing/Reports/verify.unit.{shard.partition('/')[0]}.json"

    def run(self, shell: StageContext) -> bool:
        list_rerun = shell.find_rerun_tests(self.failed_record)
        shard_count = 1 if list_rerun else int(read_preset_variables(shell.root, SERVER.preset)["SW_UNIT_TEST_SHARDS"])
        shell.announce(f"server unit · 몫 {shard_count}")

        def run_shard(shard: str) -> list[str] | None:
            """몫 하나의 진 케이스 이름(통과면 빈 것), 졌는데 이름을 모르면 None."""
            log = f"build/{SERVER.preset}/Testing/Logs/verify.unit.{shard.partition('/')[0]}.log"
            report = self.make_report_path(shell.root, shard)
            if not shell.options.dry_run:
                report.unlink(missing_ok=True)   # 크래시로 보고를 못 쓰면 앞 실행의 진 케이스를 읽지 않게
            # 보고 경로는 절대 경로로 — 상대 경로는 서버의 작업 폴더 기준이라 이 프로세스의 작업 폴더와 다를 수 있다
            code = shell.run([f"build/{SERVER.preset}/Bin/Server.exe", flag("test", "--"), flag("unattended"), option("test-report", report.as_posix(), "--"),
                              option("test-filter", ",".join(list_rerun), "--") if list_rerun else option("test-shard", shard, "--")], log)
            shell.write_line(f"server unit {shard} exit={code}")
            shell.show_matches(log, "case run")
            shell.show_result_line(log)
            return [] if code == 0 else list_failed_cases(report) or None   # 이름이 없으면 칸을 지워 다음 실행이 전체를 돈다

        results = shell.run_together(run_shard, [f"{index}/{shard_count}" for index in range(shard_count)], min(shard_count, shell.count_ctest_jobs(SERVER.preset)))
        # 이름을 모르는 진 몫이 하나라도 있으면 칸을 비운다 — 아는 이름만 적으면 다음 실행이 그 몫을 돌지 않는다
        shell.record_failed_tests(self.failed_record, [] if None in results else [case for result in results if result is not None for case in result])
        for index, result in enumerate(results):   # 실패 요약에 케이스 이름을 — 적지 않으면 "갈래가 졌다" 한 줄뿐이라 로그 넷을 열어야 안다
            for case in [f"server unit 몫 {index}(보고 없이 졌다)"] if result is None else result:
                shell.record_failure(case, "UnitTest", "서버 단위 테스트가 졌다", log=f"build/{SERVER.preset}/Testing/Logs/verify.unit.{index}.log")
        if any(result != [] for result in results):
            return False

        # 배포 빌드 · 기동은 build 단계의 ShippingBuildJob 몫이다. build 가 돌았거나 그 통과 기록이 이 커밋을 덮으면 끝났고,
        # --from 이 건너뛰고 기록도 덮지 못했을 때(면제, `skipped_records`)만 여기서 짓고 띄운다.
        return BuildStage.record not in shell.skipped_records or _run_shipping_check(shell)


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
    """lint --all · check-content · clean-dev-caches(뒤에서) ‖ Release 빌드 → 바뀐 소스의 묶음 밖 컴파일(뒤에서) · 콘텐츠 검사 → 임포트 → 겹쳐서 [배포 Client ‖ 서버(Release) → 배포 Server](빌드 · 쿠킹) → shipping-check ‖ Debug 빌드(테스트 없음) ‖ 셰이더 굽기 → App 기동 확인(임포트 · 굽기 · 기동이 지면 Release App 으로 도는 것을 돌리지 않는다) → changed 의 팩 굽기 ‖ WGSL 표본 쿠킹.
    컴파일만 하는 갈래(배포 · Debug)는 굽기 앞에서 띄워 굽는 동안 겹친다(셰이더를 넓게 바꾼 묶음의 굽기는 10 분을 넘는다). 겹친 빌드는 코어 토큰 하나를 나눠 쓴다(`StageContext._share_build_tokens`). 건너뛰면 뒤 단계가 쓸 입력만 증분으로 마련한다 — 배포 프리셋은
    --from 의 cpu 단계 shipping-check 가 직접 짓는다. 단계가 져도 lint 밖의 하위 일은 제 통과 기록(`build.<프리셋>` · `build.separate` · `build.startup` · `build.import` · `build.shaderwarm` · `build.shipping` · `build.packs` · `build.wgslsample` · `build.debug`)을 남기고,
    다시 부르면 기록이 이 커밋을 덮는 하위 일은 건너뛴다(판정은 단계 기록과 같은 `verify_record.read_skip_decision`). lint 는 빠르니 늘 다시 돈다."""

    name = "build"
    time_limit = "_preflightBuildSeconds"
    last_start = "build"
    record = BUILD_RECORD
    standing_jobs = (LintJob(), ContentCheckJob(), CacheEvictJob())   # lint 와 콘텐츠 검사는 문서 · 스킬도 읽고 캐시는 빌드 밖에서도 쌓이므로 기록으로 건너뛰는 build 에서도 돈다
    steps = (RELEASE, SeparateCompileJob(), CHECKED_CONTENT, IMPORTED, ShippingBuildJob(), DebugBuildJob(), WARMED_SHADERS, APP_STARTUP, PackCookJob(), WgslSampleCookJob())


class WebStage(Stage):
    """웹(WebGPU) 배포 빌드 `Web-Shipping` — Emscripten 컴파일 · wasm 링크 · WGSL 팩 쿠킹까지다. 브라우저로 띄우는 확인(`web-package-check`)은 돌지 않는다.
    교차 빌드의 쿠킹이 호스트 Release 빌드 폴더를 다시 짓고(ninja 는 폴더 잠금이 없다) 텍스처 변형을 Content 에 쓰므로 build 단계의 갈래와 겹치지 않게 혼자 돈다
    (언리얼 BuildGraph 의 플랫폼 노드 자리). --from changed|cpu|gpu-release 로도 건너뛰지 않고, 통과 기록이 이 커밋을 덮을 때만 돌지 않는다.
    emsdk 가 없거나 고정한 판(SearchPaths `emsdk_version`)이 아니면 건너뛰지 않고 진다."""

    name = "web"
    time_limit = "_preflightWebSeconds"
    last_start = "gpu-release"
    record = "web"
    inputs = (RELEASE, IMPORTED)   # 호스트 Release 의 ReflectionParser · 쿠커를 쓴다(cmake/Modules/Build/HostTools.cmake)
    toolchain_file = "upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake"   # emsdk 폴더 기준 — 프리셋 Web-Shipping 이 vcpkg 에 넘기는 파일
    version_file = "upstream/emscripten/emscripten-version.txt"   # 따옴표를 두른 판 — emscripten 이 제 판으로 읽는 파일(tools/utils.py set_version_globals)

    def run(self, shell: StageContext) -> None:
        if not shell.options.dry_run:
            self._require_toolchain(shell.root)
        shell.build(WEB_SHIPPING_PRESET)

    def _require_toolchain(self, root: Path) -> None:
        """툴체인이 있고 설치한 판이 고정한 판인가 — 판을 올린 커밋 뒤 옛 emsdk 로 지은 결과를 통과로 적지 않는다."""
        search = load_search_paths()
        emsdk, pinned = root / search["emsdk_tools_subdir"], search["emsdk_version"]
        version = emsdk / self.version_file
        installed = version.read_text(encoding="utf-8").strip().strip('"') if version.is_file() and (emsdk / self.toolchain_file).is_file() else "없음"
        if installed != pinned:
            raise StageFailedError(f"Emscripten 설치 판 {installed}, 고정 판 {pinned}({emsdk.as_posix()}) - `py -3 -m Scripts setup --platform web` 로 설치한 뒤 다시 돌린다")


class TidyStage(BackgroundStage):
    """바뀐 파일 clang-tidy(tidy 가 마지막으로 통과한 커밋 기준, 기록이 없으면 origin/main. 통과한 TU 는 포함 닫힘 해시로 캐시 — build/Cache/TidyCache). 방금 지은 Release 의 컴파일 DB 를 쓴다(유니티 묶음은 tidy 가 원본 TU 로 펼친다).
    묶음 검증은 띄우지 않는다(사용자 결정 2026-12-31). 사용자가 시킬 때 `preflight tidy --sha <sha>` 로 돌리고, 끝 줄 · WINDOWS_OK · build/Verify/ok 에 들지 않는다.
    소스는 메인 작업 폴더가 아니라 그 sha 에 고정한 트리(임시 폴더의 떼어 낸 워크트리, `pinned_tree.py`)에서 읽는다 — 도는 동안 메인 작업 폴더가 다음 묶음으로 옮겨 가도 결과는 그 커밋의 것이다.
    빌드 폴더의 생성 헤더는 그 트리에 사본을 둔다. 트리를 맞추는 사이 HEAD 가 옮겨 가면 사본이 다른 커밋의 것일 수 있어 돌지 않고 버린다(TIDY_RESULT=STALE — 통과도 실패도 아니고 다음 tidy 가 다시 본다).
    결과는 제 로그 끝 줄 TIDY_RESULT= 와 통과 기록 tidy 에만 남고, 다음 실행이 시작에서 그 줄과 남은 진단을 찍는다(다음 묶음에서 고친다). 그 sha 뒤 바뀐 파일의 진단은 낡은 것이라 가리고 수만 적는다.
    앞 tidy 가 아직 돌면 새 것은 잠금을 못 잡고 곧바로 물러난다(그 커밋은 다음 tidy 가 범위로 덮는다). --from changed|cpu|gpu-release 로도 건너뛰지 않는다."""

    name = "tidy"
    is_on_request = True
    time_limit = "_preflightTidySeconds"
    last_start = "gpu-release"
    record = "tidy"
    inputs = (RELEASE,)
    title = "바뀐 파일 clang-tidy"
    result_prefix = "TIDY_RESULT="
    log = f"build/{RELEASE.preset}/Testing/Logs/verify.tidy.log"
    lock = f"{LOG_FOLDER}/tidy.lock"
    diagnostics = f"{LOG_FOLDER}/tidy.diagnostics.json"   # {"sha", "diagnostics": [{path(저장소 기준) · line · check · message …}]} — 다음 실행의 시작 줄이 읽는다

    _copy_drift = ""   # 트리를 맞춘 직후의 `find_head_drift` — 생성 헤더 사본이 이 커밋의 것인지

    def watch_inputs(self, shell: StageContext) -> Callable[[], str]:
        """읽는 것은 모두 고정한 트리라 도는 동안 HEAD 를 보지 않는다. 사본을 뜨는 사이에 옮겨 갔는지만 본다(`run_body`)."""
        return lambda: self._copy_drift

    def run_body(self, shell: StageContext) -> tuple[int, str]:
        rerun = [*SCRIPTS, "tidy", "--changed", shell.find_scope_base(self.record, gates_push=False)]
        diagnostics = shell.root / self.diagnostics
        diagnostics.unlink(missing_ok=True)   # tidy 가 진단을 못 쓰고 죽으면 앞 실행의 것을 이 커밋의 것으로 읽지 않게
        try:
            tree = shell.prepare_pinned_tree(RELEASE.preset)
        except (RuntimeError, OSError, ValueError) as error:
            return ExitCode.FAILURE, f"{shell.sha[:10]} 에 고정한 트리를 만들지 못했다: {make_one_line(str(error))}"
        self._copy_drift = shell.find_head_drift(self.record)
        if self._copy_drift:
            return ExitCode.PASSED, f"tidy 를 돌지 않았다 · 다시: {' '.join(rerun)}"
        # 로그 · 진단은 메인 작업 폴더에 둔다(절대 경로 — `run` 은 로그를 작업 폴더 기준으로 푼다).
        code = shell.run([*rerun, "--out", str(diagnostics)], str(shell.root / self.log), folder=str(tree))
        self._write_diagnostics(diagnostics, tree, shell.sha)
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
    있으면 진다. 져도 cpu · gpu-release 는 돈다(같은 실행에서 나머지 실패도 드러나게).
    이어 도는 gpu-release 의 범위에 든 시나리오가 묶음 하나(Verify.json `_changedScenarioBatch`)를 넘게 골라지면 그것은 gpu-release 에 맡기고 단위 · 골든을 처음 쓰는 시나리오 · 결정성만 돈다
    (`changed_tests._select_deferred`). 같은 체인을 두 단계가 따로 띄우던 큰 묶음의 기동을 한 번으로 줄인다. gpu-release 가 돌지 않는 실행(--until changed|cpu, 기록으로 건너뜀)과 --full 은 모두 여기서 돈다."""

    name = CHANGED_STAGE   # 자식(`verify-history changed`)이 실패 요약 · 이어 돌기 기록에 적는 이름과 같은 상수다
    time_limit = "_preflightChangedSeconds"
    last_start = name
    record = CHANGED_RECORD
    inputs = (RELEASE, IMPORTED, COOKED_PACKS, WARMED_SHADERS)   # ctest 고정 단계 · DEPENDS 없이 App 을 바로 띄운다 — 팩도 이 커밋 App 이 구운 것이어야 한다
    log = f"{LOG_FOLDER}/changed.log"
    gpu_scenarios = f"{LOG_FOLDER}/gpu_release_scenarios.txt"   # 이어 도는 gpu-release 가 돌 시나리오(줄마다 하나)

    def run(self, shell: StageContext) -> None:
        shell.announce("changed")
        # gpu-release 가 통과한 커밋에서는 Release ctest 전부(범위로 돌았으면 바뀐 것이 닿는 항목 모두 — 나머지는 그 앞 통과 그대로다)가 통과했다. 그 뒤만 먼저 돌면 된다.
        command = [*SCRIPTS, "verify-history", "changed", "--preset", RELEASE.preset, "--base", shell.find_scope_base(self.record, GpuReleaseStage.record)]
        shell.use_rerun(" ".join(command))   # 다시 돌려도 같은 범위 기준이게(TidyStage 와 같다)
        if shell.options.full:
            command.append("--full")   # 앞 실행의 기록을 보지 않고 기준 뒤 전부를 본다(기록이 없으면 어차피 전부다)
        elif GpuReleaseStage.name in shell.planned_stages:
            command += self._write_gpu_scenarios(shell)   # 다시 돌릴 명령(위)에는 넣지 않는다 — 혼자 돈 실행 뒤에는 gpu-release 가 없다
        code = shell.run(command, self.log)
        if code != 0:
            shell.write_problems(problem for problem in read_log_problems(shell.root / self.log) if problem.severity == Severity.ERROR)
            raise StageFailedError("changed")

    def _write_gpu_scenarios(self, shell: StageContext) -> list[str]:
        """이어 도는 gpu-release 가 돌 시나리오를 파일에 적고 그것을 넘기는 인자를 돌려준다. 범위를 정하지 못하면 맡기지 않는다(gpu-release 가 같은 까닭으로 진다)."""
        try:
            plan = GpuReleaseStage.select_plan(shell)
        except GpuReleaseStage.plan_errors as error:
            shell.write_line(f"[범위] gpu-release 의 범위를 정하지 못해 고른 것을 모두 여기서 돈다: {error}")
            return []
        if not shell.options.dry_run:
            path = shell.root / self.gpu_scenarios
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("".join(f"{scenario}\n" for scenario in plan.list_scenario), encoding="utf-8")
        shell.write_line(f"[범위] 이어 도는 gpu-release 가 돌 시나리오 {len(plan.list_scenario)} 개")
        return ["--gpu-release-scenarios", self.gpu_scenarios]

    def make_failure(self, reason: str, sha: str) -> str:
        return f"CHANGED_FAILED sha={sha} - {self.log}"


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
    """Release ctest(재기만 하는 라벨 load · soak 는 뺀다) — 시나리오 그림 · 골든 · 기록 대조의 정본과 여러 프로세스 네트워크(`Net.*`).
    기본은 바뀐 것만이다: 마지막 gpu-release 통과 커밋 뒤 바뀐 파일에서 단위 · 임포트 항목과, 바뀐 시나리오 · 골든 · 에셋이 닿는 시나리오의 체인 단계만 돈다(stage_scope.py,
    changed 와 같은 선택 장치). 같은 sha 에서 changed 가 통과시킨 항목 · 시나리오와 체인의 닿지 않은 단계는 뺀다(SW_SCENARIO_SKIP_FILE, 체인의 첫 단계는 남는다). 큰 묶음의 바뀐 시나리오는 changed 가 돌지 않고 여기 맡긴다.
    --full 이면 전체를 돈다. 진 ctest 이름을 build/Verify/failed_tests.json 의 gpu-release 칸에 적는다. 다음 실행은 그 진 커밋이 이 범위 기준의 자손이면
    진 이름과 그 커밋 뒤 바뀐 것이 닿는 시나리오 항목만 돈다(소스가 바뀌어도 통과한 항목을 다시 돌지 않는다, verify_record.py find_resume_point).
    진 체인은 통과가 유효한 단계(보고가 통과를 확인했거나 앞선 통과가 덮어 뺀 단계)를 같은 칸에 적어, 다음 실행이 진 단계 · 돌지 못한 단계와 그 뒤 바뀐 것이 닿는 단계만 돈다(stage_scope.py merge_pending).
    범위로 도는 실행은 못 끝낸 항목을 시작에서 적고 항목이 통과할 때마다 줄여, 단계 시한에 끊기거나 묶음 검증이 죽어도 다음 실행이 통과한 항목을 다시 돌지 않는다."""

    name = "gpu-release"
    time_limit = "_preflightGpuReleaseSeconds"
    last_start = "gpu-release"
    record = GPU_RELEASE_RECORD
    # ctest 는 임포트만 고정 단계로 스스로 돌린다. 셰이더는 굽지 않고, 범위로 돌면 `editor.packaging` 이 읽는 팩(`Pack.CookedContent`)도 빠질 수 있다.
    inputs = (RELEASE, IMPORTED, COOKED_PACKS, WARMED_SHADERS)
    # ctest 의 `Scripts.*` 항목이 이 파일들을 띄운다(Test/Integration/CMakeLists.txt). 테스트가 import 하는 모듈은 적지 않는다 — 그 모듈만 고친 커밋의 자체 테스트는
    # 다음에 이 단계가 시나리오 없는 항목을 모두 돌 때 돈다(훅 · 린트 표와 같은 자리다, Verify.json `_nonInputPaths`). 적으면 검증 스크립트를 고칠 때마다 C++ 단위 테스트까지 다시 돈다.
    # 이 파일들만 바뀐 실행은 그 파일을 띄우는 항목만 돈다(stage_scope.py `decide_scope`).
    script_inputs = (VERIFY_TEST_FOLDER,)
    plan_errors = (CommandError, RuntimeError, OSError, ValueError, KeyError)   # `select_plan` 이 범위를 정하지 못한 까닭

    @classmethod
    def select_plan(cls, shell: StageContext) -> GpuPlan:
        """이 단계가 돌 것. changed 도 맡길 시나리오를 여기서 고른다."""
        base = None if shell.options.full else shell.find_scope_base(cls.record)
        resume = None if base is None else shell.find_resume(cls.record, base)
        if resume is not None:
            shell.write_line(f"[범위] 앞 실행이 {resume[0][:10]} 에서 진 {len(resume[1])} 개와 그 뒤 바뀐 것만 돈다")
        return shell.plan_gpu_release(RELEASE.preset, base if resume is None else resume[0], () if resume is None else resume[1])

    def run(self, shell: StageContext) -> None:
        try:
            plan = self.select_plan(shell)
        except self.plan_errors as error:
            if not shell.options.dry_run:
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
    """부하 측정(ctest 라벨 load, 하나씩 RUN_SERIAL)과 예산 판정 — 성능 최적화 때만 돈다(사용자 결정 2026-12-28). 기본 실행에 없고 `--from load` 나 `--until load` 로 고를 때만 gpu-release 뒤에서
    부하 항목 전부를 돈다(측정만 볼 때는 `--from load --until load`). 재는 데 16 분쯤 걸려(부하 항목 81 개의 합 975 초) 묶음마다 돌면 push 가 그만큼 늦는다. 상용 CI 도 성능 측정은
    제출 검사와 따로 돈다(언리얼 Gauntlet 성능 테스트 · 유니티 Performance Testing 의 전용 작업). 항목은 값만 기록하고(`profile.report.json` · `loadbot.report.json`), 판정은
    `load-budget check` 가 예산 표(Scripts/verify/LoadBudgets.json)로 한다. 시간이 예산 · 증가율을 넘은 항목만 두 번 더 돌려 세 보고의 중앙값으로 다시 본다(한 번의 흔들림으로 지지 않게,
    docs/agents/Testing.md). 할당 수 · 메모리 · 표 결함은 다시 돌려도 같아 곧바로 진다. 같은 시나리오의 결함 판정(검증 층 · 교착 탐지)은 gpu-release 의 체인 `Scenario.load_check` 몫이다."""

    name = "load"
    is_on_request = True
    time_limit = "_preflightLoadSeconds"
    last_start = "load"
    record = "load"
    inputs = (RELEASE, IMPORTED, WARMED_SHADERS)   # 부하 시나리오는 임포트 산출물을 읽고 셰이더를 컴파일하지 않는다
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
            self._measure(shell)

    def _measure(self, shell: StageContext) -> None:
        """부하 항목 전부를 돌고 예산을 본다. 창은 숨긴다 — 화면에 내보내는 시간이 예산을 흔든다."""
        if not shell.run_tests(RELEASE.preset, self.ctest_name, "-L", LOAD_LABEL_REGEX, hides_windows=True):
            raise StageFailedError(f"{RELEASE.preset} ctest load")
        list_regressed = self._validate_budget(shell)
        if not list_regressed:
            return
        shell.write_line(f"[load] 시간이 예산 · 증가율을 넘은 {len(list_regressed)} 개를 {LOAD_REPEAT_COUNT} 번 더 돌려 중앙값으로 다시 본다: {' '.join(list_regressed)}")
        if not shell.run_tests(RELEASE.preset, f"{self.ctest_name}.rerun", "-L", LOAD_LABEL_REGEX, "-R", make_ctest_name_regex(list_regressed), "--repeat", f"until-fail:{LOAD_REPEAT_COUNT}",
                               hides_windows=True):
            raise StageFailedError(f"{RELEASE.preset} ctest load.rerun")
        if self._validate_budget(shell):
            raise StageFailedError(f"부하 예산 퇴행 - {self.log}")

    def _validate_budget(self, shell: StageContext) -> list[str]:
        """`load-budget check` — 통과면 빈 목록, 시간만 넘었으면 다시 돌릴 ctest 항목(끝 줄 LOAD_OVER_BUDGET=). 그 줄 없이 지면 다시 돌려도 같은 결함이라 여기서 진다."""
        shell.announce("load budget")
        code = shell.run([*SCRIPTS, "load-budget", "check", "--since", self.marker], self.log)   # 보고를 읽는 프리셋은 명령의 기본값(Release)과 같다
        shell.show_tail(self.log, LOAD_BUDGET_TAIL_LINES)
        shell.write_line(f"load-budget exit={code}")
        if code == 0:
            return []
        list_test = next((line[len(OVER_BUDGET_LINE):].split() for line in reversed(read_lines(shell.root / self.log)) if line.startswith(OVER_BUDGET_LINE)), [])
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
            raise StageFailedError(f"검증 중에 추적 파일이 바뀌었다(빌드 · 테스트가 소스 트리를 고쳤다): {' · '.join(list_change[:MAX_TREE_LINES])}")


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
    """주기 검증 — 묶음 끝이 범위로 좁혀 돌지 않는 나머지를 push 를 막지 않고 돈다: 시나리오 전부를 모든 백엔드에서(체인 · 쌍 · 여러 프로세스 항목, 검증 층은 항목의 것 그대로), 사진을 찍는 시나리오 전부의 결정성.
    부하 측정은 돌지 않는다(성능 최적화 때 load 단계를 골라 돈다).
    상용 CI 의 presubmit / nightly 나누기와 같다(언리얼 Horde 의 제출 전 검사와 야간 전체 실행, 크로미움의 CQ 와 CI). 묶음 끝의 changed 가 새 시나리오를 체인의 나누기대로만 도는 것은 이 층이 나머지 백엔드를 덮기 때문이다.
    WINDOWS_OK 뒤 단계(linux)까지 끝난 뒤 `preflight periodic --sha <sha>` 를 떼어 띄우고 기다리지 않는다. 끝 줄 · WINDOWS_OK · build/Verify/ok 에 들지 않는다. 결과는 제 로그 끝 줄 PERIODIC_RESULT= 와 통과 기록 periodic 에만 남고,
    다음 실행이 시작에서 그 줄과 진 줄을 찍는다. 다음 묶음 검증 · merge-branch 가 시작하면 물러난다(INTERRUPTED — Bin 의 실행 파일과 GPU 를 내준다). 통과한 항목은 입력의 해시와 함께 남아(`item_inputs.py`) 다시 띄운 실행이
    잇고, 마지막 주기 통과 뒤 들어온 · 바뀐 시나리오부터 돈다. --from cpu 뒤로는 띄우지 않는다(changed 의 입력을 그대로 쓴다).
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
    title = "시나리오 전부 × 모든 백엔드 · 결정성 전부"
    result_prefix = "PERIODIC_RESULT="
    log = f"{LOG_FOLDER}/periodic.log"
    lock = f"{LOG_FOLDER}/periodic.lock"

    def run_body(self, shell: StageContext) -> tuple[int, str]:
        command = [*SCRIPTS, "verify-history", "changed", "--preset", RELEASE.preset, "--base", shell.find_scope_base(self.record, gates_push=False), "--every-scenario"]
        if shell.run(command, self.log) == 0:
            return 0, "진 것 없음"
        return 1, f"시나리오({self.log} · 다시: {' '.join(command)})"

    def list_failed_lines(self, root: Path) -> list[str]:
        return [line for line in read_lines(root / self.log) if line.startswith(FAILED_ROW_HEAD)][:MAX_FAILED_LINES]


def list_stages() -> list[Stage]:
    """이 파일에 적은 차례 그대로의 단계."""
    return [value() for value in globals().values() if inspect.isclass(value) and issubclass(value, Stage) and value.__module__ == __name__]
