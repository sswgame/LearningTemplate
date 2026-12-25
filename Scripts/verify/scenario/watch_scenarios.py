"""사람이 보면서 시나리오를 돌린다(py -3 -m Scripts watch-scenarios [--preset 프리셋] [--backend 백엔드] [--stages a,b] [--speed N] [체인…]).

`Scenario.<체인>` 의 ctest 명령에서 -unattended 를 뺀다 — 창이 뜨고, 단계 판정은 무인 실행과 같다. 시나리오 실행은 VSync 를 끄고 돈다(`-vsync` 를 적지 않으면).
--speed N 은 그린 프레임 N 개마다 하나만 화면에 내보낸다(`gv_scenarioPresentInterval` — 그리기 · 사진 · 판정은 매 프레임 그대로라 결과는 같고 내보내기 대기만 준다).
숨긴 창은 검증(`preflight.sh`)이 맡고, 이 명령은 눈으로 볼 때 쓴다. 입력은 시나리오가 잡으므로(input="exclusive") 마우스를 움직여도 판정이 바뀌지 않는다.
돌리기 전에 프리셋을 증분 빌드한다(고친 코드 대신 옛 바이너리가 뜨지 않게). 기본: Ninja-Release, dx12, editor. --stages 는 편집기 체인(automation/engine/editor)의 단계 이름 묶음이다.
"""

from __future__ import annotations

import argparse

from common.golden_names import find_editor_stage_id
from common.project_constants import RELEASE_PRESET
from common.script_command import Command, ScriptContext
from common.run_process import run_process
from common import app_arguments
from common.project_paths import get_build_dir
from common.cmake_build import require_preset_build


class WatchScenariosCommand(Command):
    name = "watch-scenarios"
    help = "사람이 보면서 시나리오를 돌린다(창을 띄운다 — 판정은 무인 실행과 같다). --stages 는 편집기 체인(automation/engine/editor)의 단계 이름 묶음"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('--preset', default=RELEASE_PRESET)
        parser.add_argument('--backend', default='dx12')
        parser.add_argument('--stages')
        parser.add_argument('--speed', type=int, default=1, help='그린 프레임 N 개마다 하나를 내보낸다(1 = 매 프레임)')
        parser.add_argument('chains', nargs='*', default=['editor'])

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.speed < 1:
            self.parser.error('--speed 는 1 이상이다')
        require_preset_build(args.preset, cwd=context.root)   # 옛 바이너리를 눈으로 보지 않게
        build_dir = get_build_dir(args.preset)
        code = 0
        for chain in args.chains if args.stages is None else ['editor']:
            chain_command = app_arguments.without(app_arguments.find_chain_command(build_dir, chain), 'unattended')
            stage_paths = (app_arguments.read_chain_stages(chain_command) if args.stages is None
                           else [find_editor_stage_id(context.root, n) for n in args.stages.split(',')])
            log = build_dir / 'Testing' / 'Logs' / f'Watch.{chain}.log'
            command = [*app_arguments.make_stage_run_command(chain_command, stage_paths, args.backend, log_file=log), app_arguments.variable('gv_scenarioPresentInterval', args.speed)]
            print(f'{chain}: {args.preset} {args.backend} x{args.speed}', flush=True)
            rc = run_process(command, cwd=build_dir / 'Bin', capture=False).return_code
            print(f'{chain} rc={rc} 로그 {log}', flush=True)
            code = code or rc
        return code
