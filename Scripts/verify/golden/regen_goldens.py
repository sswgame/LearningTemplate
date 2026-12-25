"""
허용치를 넘어 진 골든만 다시 뜬다(py -3 -m Scripts regen-goldens <체인> [--backend X] [--preset Ninja-Release]).

  1. 체인을 기록 없이 돌려 `differs from its golden: <찍은 것> vs <골든>.ppm:` 줄의 골든을 모은다.
  2. 그 골든의 `.ppm` 만 지운다. `.golden.json`(시나리오가 덮은 허용치 · 기록 정보)은 남긴다.
  3. `-scenario-record-missing-golden` 으로 다시 돌려 지운 것만 새로 뜬다. 원래 없던 골든을 이 실행이 썼으면 지우고 알린다(뜨려던 것이 아니다).
  4. 1 로 돌아가 어긋남이 없으면 끝(최대 --rounds 번). 새로 뜬 그림은 사람이 보고 커밋한다.

`-scenario-update-golden`(모든 골든을 다시 씀)은 쓰지 않는다. 지지 않은 골든까지 흔들림만큼 바뀌어 리뷰할 diff 가 커진다.
보고 · 로그는 `build/<프리셋>/Bin/Automation/RegenGoldens/<체인>/round<N>.<check|record>/` 에 남는다.
"""

from __future__ import annotations

import argparse
import shutil
from pathlib import Path
from typing import Callable

from common import app_arguments
from common.project_constants import DIR_AUTOMATION, RELEASE_PRESET
from common.script_command import Command, ScriptContext
from common.golden_names import GOLDEN_ROOT, IMAGE_SUFFIX, make_golden_path, parse_mismatched_goldens, parse_recorded_goldens
from common.project_paths import get_build_dir
from common.run_process import run_process


class RegenGoldensCommand(Command):
    name = "regen-goldens"
    help = "체인을 돌려 허용치를 넘은 골든의 .ppm 만 지우고 -scenario-record-missing-golden 으로 다시 뜬다(.golden.json 은 둔다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('chain', help='ctest 체인 이름에서 `Scenario.` 뒤(예: hub.shooter3d)')
        parser.add_argument('--backend', help='이 백엔드 하나에서만 돈다(나누기를 빼고 모든 단계를). 없으면 체인 명령 그대로')
        parser.add_argument('--preset', default=RELEASE_PRESET)
        parser.add_argument('--rounds', type=int, default=3, help='확인 · 다시 뜨기를 되풀이할 최대 횟수')

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        build_dir = get_build_dir(args.preset)
        chain_command = app_arguments.find_chain_command(build_dir, args.chain)
        output_root = build_dir / 'Bin' / DIR_AUTOMATION / 'RegenGoldens' / args.chain

        def run_chain(round_number: int, record: bool) -> tuple[int, str]:
            folder = output_root / f'round{round_number}.{"record" if record else "check"}'
            shutil.rmtree(folder, ignore_errors=True)
            command = make_regen_command(chain_command, args.backend, folder, record)
            result = run_process(command, cwd=build_dir / 'Bin', log=folder / 'console.out')
            return result.return_code, _read_folder_text(folder)

        return record_mismatched_goldens(run_chain, context.root, args.rounds)


def make_regen_command(chain_command: list[str], backend: str | None, folder: Path, record: bool) -> list[str]:
    """체인 명령에 보고 · 로그를 @p folder 로 돌리고 이어 가기(뒤 단계의 골든도 한 번에 모은다)를 붙인다. @p backend 를 주면 그 백엔드 하나에서 모든 단계를 돈다."""
    stages = app_arguments.read_chain_stages(chain_command)
    if backend is not None:
        command = app_arguments.make_stage_run_command(chain_command, stages, backend, report=folder / 'report.json', log_file=folder / 'chain.log')
    else:
        command = app_arguments.without(chain_command, 'scenario-keep-going', 'scenario-report', 'log-file')
        command += [app_arguments.flag('scenario-keep-going'), app_arguments.option('scenario-report', folder / 'report.json'),
                    app_arguments.option('log-file', folder / 'chain.log')]
    return [*command, app_arguments.flag('scenario-record-missing-golden')] if record else command


def _read_folder_text(folder: Path) -> str:
    """실행 폴더의 콘솔 출력과 로그(부모 · 백엔드별 `chain.<백엔드>.log`)를 합친다."""
    return ''.join(path.read_text(encoding='utf-8', errors='replace') for path in sorted(folder.glob('*')) if path.is_file() and path.suffix in ('.log', '.out'))


def resolve_golden(root: Path, golden_id: str) -> Path:
    """로그에서 읽은 골든 id 를 저장소 골든 뿌리 아래 그림 파일로. 골든 폴더의 `.ppm` 이 아니거나 그 뿌리 밖이면 멈춘다(로그 글로 다른 파일을 지우지 않게)."""
    relative = make_golden_path(root, golden_id)
    path = (root / relative).resolve() if relative is not None else None
    if path is None or not golden_id.endswith(IMAGE_SUFFIX) or not path.is_relative_to((root / GOLDEN_ROOT).resolve()):
        raise SystemExit(f'[regen-goldens] 골든 그림이 아니다: {golden_id}')
    return path


def record_mismatched_goldens(run_chain: Callable[[int, bool], tuple[int, str]], root: Path, rounds: int) -> int:
    """
    확인 → 진 골든 지우기 → 없는 것만 기록을 어긋남이 없을 때까지(최대 @p rounds 번)되풀이하고 다시 뜬 골든 목록을 낸다.
    @p run_chain 은 (회차, 기록 여부) → (종료 코드, 출력 · 로그 글)이다. 어긋남이 없어도 체인이 졌으면(크래시 · 골든 밖 실패) 끝이 아니다.
    """
    regenerated: set[str] = set()
    for round_number in range(1, rounds + 1):
        exit_code, text = run_chain(round_number, False)
        mismatched = parse_mismatched_goldens(text)
        print(f'[regen-goldens] {round_number} 회: 허용치를 넘은 골든 {len(mismatched)} 개 (종료 코드 {exit_code})', flush=True)
        if not mismatched:
            for golden in sorted(regenerated):
                print(f'  다시 뜸: {golden}')
            if exit_code != 0:
                print(f'[regen-goldens] 골든 어긋남은 없지만 체인이 졌다(종료 코드 {exit_code}) — 보고 폴더의 다른 실패를 본다', flush=True)
                return 1
            print(f'[regen-goldens] 끝: 다시 뜬 골든 {len(regenerated)} 개. 그림을 보고 커밋한다', flush=True)
            return 0
        for golden in sorted(mismatched):
            resolve_golden(root, golden).unlink(missing_ok=True)
        _, text = run_chain(round_number, True)
        recorded = parse_recorded_goldens(text)
        for golden in sorted(recorded - mismatched):
            resolve_golden(root, golden).unlink(missing_ok=True)
            print(f'  원래 없던 골든이라 지움(이 명령은 진 것만 뜬다): {golden}')
        for golden in sorted(mismatched - recorded):
            print(f'  지웠지만 다시 뜨지 않음(그 단계가 돌지 않았다, git checkout -- {make_golden_path(root, golden)} 로 되살린다): {golden}')
        regenerated |= mismatched & recorded
    print(f'[regen-goldens] {rounds} 회 뒤에도 어긋남이 남았다 — 흔들리는 골든이면 scenario-bisect --golden-margins 로 여유를 본다', flush=True)
    return 1
