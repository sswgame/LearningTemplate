"""
시나리오 하나가 앞서 무엇이 돌았든 같은 사진을 내는지 본다 — 혼자 · 앞 단계 하나 · 두 번 이어 돌려 찍은 사진을 바이트로 견준다.

  py -3 -m Scripts scenario-bisect <체인> <단계> --determinism [--backend dx12] [--preset Ninja-Release]

골든 비교는 상한(`Config/Dev/DevConfig.json:_goldenImage`) 안의 차이를 통과시키므로, 로딩 길이 · 핸들 번호 · 앞 단계에 달린 값은 우연히 상한을 넘는 날에야 보인다
(wild_west_mount 의 먼 캐릭터 갱신 시점이 그랬다). 같은 백엔드 · 같은 프로세스 모양의 사진은 바이트까지 같아야 한다. 묶음 검증의 changed 단계는 새 시나리오에 이것을 쓴다.
"""

from __future__ import annotations

from pathlib import Path
from typing import Callable, Iterable, NamedTuple, Sequence

from common.file_store import file_sha256
from common.key_tables import read_script_time_limit  # noqa: E402

#: 묶음 하나(단계 둘까지)의 시한 — 단일 시나리오 프로세스 시한(`key_tables.get_chain_kill_seconds( 1 )`)의 두 배에 기동 여유(그보다 긴지는 생성기 time_limits 가 본다).
SEQUENCE_TIMEOUT_SECONDS = int(read_script_time_limit("_sequenceCtestSeconds"))
IMAGE_SUFFIXES = frozenset({".ppm", ".png"})


class SequenceResult(NamedTuple):
    """묶음 실행 하나의 판정. `problem` 은 진 까닭(통과면 빈 글), `skip_reason` 은 대상 단계가 모두 건너뛴 까닭(`<SkipUnless>` · 백엔드 없음, 돌았으면 빈 글)."""
    problem: str = ""
    skip_reason: str = ""


class DeterminismResult(NamedTuple):
    """시나리오 하나의 결정성 판정. `problems` 가 비면 통과이고, `note` 는 통과 줄에 적을 말이다(건너뛰었으면 그 까닭)."""
    problems: list[str]
    note: str = "통과"


#: (돌릴 단계 경로들) → 실행 판정.
SequenceRunner = Callable[[Sequence[str]], SequenceResult]


def make_stage_runs(list_path: Sequence[str], target_index: int) -> tuple[list[str], list[str]]:
    """
    (한 프로세스로 돌릴 단계들, 대상 단계가 나올 때마다의 이름). 대상 → 대상 → 앞 단계 → 대상 차례라 새 프로세스의 첫 단계 · 자기 뒤 · 앞 단계 뒤를 한 번 기동으로 본다.
    앞 단계는 체인에서 바로 앞, 첫 단계면 바로 뒤의 것이다. 체인에 하나뿐이면 앞 단계 몫이 없다. 단계마다 세션이 게임을 새로 세우므로(`startStage`) 셋을 따로 띄울 까닭이 없다.
    """
    target = list_path[target_index]
    list_neighbor = [path for path in (list_path[target_index - 1:target_index] or list_path[target_index + 1:target_index + 2]) if path != target]
    if list_neighbor:
        return [target, target, list_neighbor[0], target], ["혼자", "두 번 이어", "앞 단계 하나"]
    return [target, target], ["혼자", "두 번 이어"]


def _list_output_folders(automation_dir: Path, scenario_name: str) -> set[Path]:
    """시나리오 산출물 폴더들(`Automation/<이름>/<프로세스>…`) — 실행 하나에 하나씩 생긴다(`AutomationRunner` 의 `makeOutputFolder`)."""
    root = automation_dir / scenario_name
    return {path for path in root.iterdir() if path.is_dir() and not path.name.startswith("per-backend-")} if root.is_dir() else set()


def _read_images(folder: Path) -> dict[str, str]:
    """폴더의 사진(상대 경로 → 내용 해시)."""
    return {path.relative_to(folder).as_posix(): file_sha256(path)
            for path in sorted(folder.rglob("*")) if path.suffix.lower() in IMAGE_SUFFIXES}


def _describe_differences(list_run: Iterable[tuple[str, dict[str, str]]]) -> list[str]:
    """첫 실행의 사진과 다른 실행의 것이 다르면 한 줄씩."""
    list_difference: list[str] = []
    baseline: tuple[str, dict[str, str]] | None = None
    for run_name, images in list_run:
        if baseline is None:
            baseline = (run_name, images)
            continue
        for name in sorted(baseline[1].keys() | images.keys()):
            if baseline[1].get(name) == images.get(name):
                continue
            if name not in images:
                list_difference.append(f"{name}: '{run_name}' 실행에 없다")
            elif name not in baseline[1]:
                list_difference.append(f"{name}: '{baseline[0]}' 실행에 없다")
            else:
                list_difference.append(f"{name}: '{baseline[0]}' 와 '{run_name}' 의 바이트가 다르다")
    return list_difference


def make_sequence_command(chain_command: Sequence[str], list_stage: Sequence[str], backend: str, report: Path, log_file: Path) -> list[str]:
    """체인 명령을 단계 묶음 하나로(`app_run.make_stage_run_command`). `<Launch>` 값은 App 이 첫 시나리오에서 읽는다."""
    from common.app_run import make_stage_run_command
    return make_stage_run_command(chain_command, list_stage, backend, report=report, log_file=log_file)


def make_runner(chain_command: Sequence[str], target_name: str, backend: str, run_dir: Path, working_directory: Path) -> SequenceRunner:
    """
    실제 앱으로 묶음을 돌리는 실행기 — 판정은 보고 폴더 @p run_dir 의 단계 보고다(`scenario_bisect` 와 같다).
    @p run_dir 는 부르는 쪽이 이 판정 하나에만 주는 빈 폴더다. 단계 수로 이름을 지은 폴더를 함께 쓰면 겹쳐 도는 판정이 서로의 보고를 지운다.
    """
    from common.run_process import run_process
    from verify.history_store import read_reports
    from verify.scenario_reports import describe_stage_failures, describe_stage_skip, stage_failed_in_reports

    def run(list_stage: Sequence[str]) -> SequenceResult:
        command = make_sequence_command(chain_command, list_stage, backend, run_dir / "report.json", run_dir / "parent.log")
        run_process(command, cwd=working_directory, timeout_seconds=SEQUENCE_TIMEOUT_SECONDS * ((len(list_stage) + 1) // 2))   # 시한은 두 단계 몫이다
        list_report = read_reports([run_dir])
        if stage_failed_in_reports(list_report, target_name):
            return SequenceResult(problem=describe_stage_failures(list_report, target_name))
        return SequenceResult(skip_reason=describe_stage_skip(list_report, target_name))

    return run


def find_determinism_problems(list_path: Sequence[str], target_index: int, scenario_name: str, automation_dir: Path, run: SequenceRunner) -> DeterminismResult:
    """
    시나리오 하나의 판정. 진 실행은 문제다. 대상 단계가 모두 건너뛰었으면(이 기기 · 백엔드가 받지 않는다) 견줄 것이 없어 통과로 두고 까닭을 남긴다.
    돌았는데 사진이 하나도 없으면 문제다 — 사진 단계가 있는 시나리오만 여기 오므로(`_run_new_scenario_determinism`) 사진이 빠진 것은 거짓 통과다.
    대상의 산출물 폴더(@p automation_dir 아래 @p scenario_name)에 도는 사이 생긴 것을 이 실행의 것으로 센다. 같은 시나리오를 도는 다른 실행과 겹치면 수가 어긋나므로
    부르는 쪽이 단계가 겹치는 판정을 함께 돌리지 않는다(changed 의 `DeterminismRun.item` 잠금).
    """
    list_stage, list_name = make_stage_runs(list_path, target_index)
    before = _list_output_folders(automation_dir, scenario_name)
    result = run(list_stage)
    if result.problem:
        return DeterminismResult([f"'{' → '.join(list_name)}' 실행이 졌다: {result.problem}"])
    if result.skip_reason:
        return DeterminismResult([], f"건너뜀(견줄 사진 없음): {result.skip_reason}")
    list_folder = sorted(_list_output_folders(automation_dir, scenario_name) - before, key=lambda path: (path.stat().st_mtime_ns, len(path.name), path.name))
    if len(list_folder) != len(list_name):
        return DeterminismResult([f"실행의 산출물 폴더가 {len(list_folder)} 개다(대상 단계 {len(list_name)} 번, {automation_dir / scenario_name})"])
    list_run = [(name, _read_images(folder)) for name, folder in zip(list_name, list_folder)]
    if not any(images for _, images in list_run):
        return DeterminismResult(["돌았는데 사진을 하나도 남기지 않았다 — 견줄 것이 없다"])
    return DeterminismResult(_describe_differences(list_run))
