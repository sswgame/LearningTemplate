"""핫 리로드 뒤 디버거 브레이크포인트가 새 모듈에서 잡히는지 자동으로 본다(py -3 -m Scripts hot-reload-debug-check [--preset 프리셋] [--variant code|layout]).

lldb(Tools/LLVM — `Scripts/environment_setup/llvm.py` 가 둔다) 아래에서 Hub 의 확인 시나리오(`dev/game/automation/testbed/debugger/hot_reload_<변형>.scenario.xml`)를 띄우고:
1. `HotReloadTestComponent::computeVersion` 브레이크포인트가 처음 멈추면(리로드 전 모듈) 소스를 바꿔 SWGame 만 다시 짓는다 — 디버거가 PDB 를 쥔 채 링크가 되는지.
   변형 code 는 판 숫자만, layout 은 클래스에 PROPERTY 칸 하나와 그 생성자 값 7 을 더한다(리로드가 리플렉션 칸으로 상태를 옮기는지 — 시나리오가 본다).
2. 이어서 시나리오가 `module.reload SWGame` 을 하고, 같은 브레이크포인트가 다른 모듈 파일(새 섀도 복사본)에서 멈추고 소스 줄이 풀리는지 본다.
3. 시나리오 종료 코드(0 = 통과)를 함께 보고, 끝나면 소스를 되돌려 다시 짓는다.
바꾼 소스는 띄우기 전에 여기서 만든다. 표지 줄이 없거나 둘 이상이면 아무것도 짓지 않고 멈춘다(확인 컴포넌트를 옮기면 바꿀 자리를 조용히 놓쳐 엉뚱한 까닭으로 진다).
VS 의 vsdbg 는 DAP 시작 때 핸드셰이크 서명을 요구하고 "VS Code · Visual Studio 와 함께만" 이라는 라이선스라 쓰지 않는다.
"""
from __future__ import annotations

import argparse
import json

from common.project_constants import DEBUG_PRESET, DIR_AUTOMATION, DIR_SOURCE_GAMES, GAME_NAME, TARGET_GAME_MODULE
from common.script_command import Command, CommandError, ScriptContext
from common import app_arguments
from common.project_paths import get_bin_dir, get_build_dir, get_project_root
from common.run_process import run_process
from common.time_limits import read_script_time_limit

from common.cmake_build import run_cmake

REPO = get_project_root()
# 확인 컴포넌트는 헤더 없이 .cpp 하나다(8dcefee8c2 가 헤더를 접었다). 클래스 · 생성자 · 판 상수가 모두 이 파일에 있다.
PROBE = REPO / DIR_SOURCE_GAMES / GAME_NAME / 'Dev/ScenarioTest/HotReloadTestComponent.cpp'
FUNCTION = 'sw::HotReloadTestComponent::computeVersion'
GAME_TARGET = f'{TARGET_GAME_MODULE}_{GAME_NAME}'   # 게임 모듈 타깃은 `SWGame_<게임>`, 산출물은 `SWGame`(ModuleTargets.cmake)
RESULT_PREFIX = 'HOTRELOAD_RESULT '

#: 변형마다 (표지, 바꾼 글). 표지는 파일에 꼭 한 번 있어야 한다.
PATCH_CODE = (('kTestVersion = 100;', 'kTestVersion = 101;'),)
PATCH_LAYOUT = (*PATCH_CODE,
                ('        // HOTRELOAD-LAYOUT\n',
                 '        PROPERTY( Category = "Probe", Tooltip = "Field the layout check adds" )\n        int32 _addedValue;\n        // HOTRELOAD-LAYOUT\n'),
                ('    // HOTRELOAD-LAYOUT-INIT\n', '        : _addedValue{ 7 }\n    // HOTRELOAD-LAYOUT-INIT\n'),
                ('return 0; // HOTRELOAD-LAYOUT-READ', 'return _addedValue; // HOTRELOAD-LAYOUT-READ'))
PATCHES = {'code': PATCH_CODE, 'layout': PATCH_LAYOUT}

# lldb 안에서 도는 쪽(lldb 의 Python — 임베드 3.10). 결과는 JSON 한 줄로 낸다.
LLDB_SCRIPT = r'''
import json, os, subprocess, lldb
cfg = json.loads(CONFIG)
dbg = lldb.debugger
dbg.SetAsync(False)
target = dbg.CreateTarget(cfg["app"])
bp = target.BreakpointCreateByName(cfg["function"])
info = lldb.SBLaunchInfo(cfg["args"])
info.SetWorkingDirectory(cfg["bin"])
# 새 SBLaunchInfo 는 환경이 비어 있다 — SystemRoot 등이 없으면 D3D · COM(XAudio2)이 올라오지 않는다. lldb 의 환경(곧 이 스크립트의 부모)을 그대로 넘긴다.
info.SetEnvironmentEntries([f"{key}={value}" for key, value in os.environ.items()], False)
error = lldb.SBError()
process = target.Launch(info, error)
result = {"launch_error": error.GetCString(), "hits": [], "build_rc": None, "exit_code": None}
while process.IsValid() and process.GetState() == lldb.eStateStopped:
    for thread in process:
        if thread.GetStopReason() != lldb.eStopReasonBreakpoint:
            continue
        frame = thread.GetFrameAtIndex(0)
        line = frame.GetLineEntry()
        result["hits"].append({"module": frame.GetModule().GetFileSpec().fullpath, "file": line.GetFileSpec().fullpath, "line": line.GetLine()})
        if len(result["hits"]) == 1:
            with open(cfg["probe"], "w", encoding="utf-8", newline="") as probe:
                probe.write(cfg["patched"])
            result["build_rc"] = subprocess.run(cfg["build"], cwd=cfg["repo"]).returncode
    process.Continue()
if process.IsValid() and process.GetState() == lldb.eStateExited:
    result["exit_code"] = process.GetExitStatus()
print("HOTRELOAD_RESULT " + json.dumps(result))
'''


def make_patched_probe(text: str, variant: str) -> str:
    """변형 @p variant 로 바꾼 확인 컴포넌트 글. 표지가 꼭 한 번씩 있지 않으면 CommandError — `str.replace` 는 없는 표지를 조용히 넘긴다."""
    for marker, replacement in PATCHES[variant]:
        count = text.count(marker)
        if count != 1:
            raise CommandError(f'{PROBE.name} 에 표지 {marker.strip()!r} 가 {count} 번 있다(한 번이어야 한다) - 확인 컴포넌트를 옮겼으면 이 스크립트의 PATCHES 를 맞춘다')
        text = text.replace(marker, replacement)
    return text


class HotReloadDebugCheckCommand(Command):
    name = "hot-reload-debug-check"
    help = "핫 리로드 디버그 확인 — 디버거(lldb)가 붙은 채 모듈을 다시 지어 올리고 중단점이 새 모듈에서 멈추는지 본다(--variant code · layout)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('--preset', default=DEBUG_PRESET)
        parser.add_argument('--variant', choices=tuple(PATCHES), default='code')

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        bin_dir = get_bin_dir(args.preset)
        lldb = REPO / 'Tools/LLVM/bin/lldb.exe'
        if not lldb.is_file():
            raise CommandError(f'{lldb} 이 없다 — py -3 -m Scripts setup --install 로 둔다')
        original = PROBE.read_bytes()
        patched = make_patched_probe(original.decode('utf-8'), args.variant)   # 표지가 어긋나면 짓기 전에 멈춘다
        scenario = 'dev/game/automation/testbed/debugger/hot_reload_breakpoint.scenario.xml' if args.variant == 'code' else 'dev/game/automation/testbed/debugger/hot_reload_layout.scenario.xml'
        log_path = get_build_dir(args.preset) / 'Testing' / 'Logs' / f'HotReloadDebug.{args.variant}.log'
        build = ['cmake', '--build', '--preset', args.preset, '--target', GAME_TARGET]
        # 리로드 전 모듈이 지금 소스와 같아야 한다(확인 컴포넌트가 없는 옛 SWGame 으로 띄우면 씬이 읽히지 않는다).
        if run_cmake(build[1:], cwd=REPO, capture=False).return_code != 0:
            raise CommandError(f'{GAME_TARGET} 을 짓지 못했다')
        config = {
            'app': str(bin_dir / 'App.exe'), 'bin': str(bin_dir), 'repo': str(REPO), 'function': FUNCTION,
            'args': [app_arguments.option('scenario', scenario), app_arguments.flag('unattended'), app_arguments.option('log-file', log_path)],
            'build': build, 'probe': str(PROBE), 'patched': patched,
        }
        script_path = bin_dir / DIR_AUTOMATION / 'HotReloadDebug' / 'HotReloadDebugScript.py'
        script_path.parent.mkdir(parents=True, exist_ok=True)
        script_path.write_text(f'CONFIG = {json.dumps(json.dumps(config))}\n' + LLDB_SCRIPT, encoding='utf-8')
        # lldb 안에서 SWGame 을 다시 짓고 시나리오를 끝까지 돈다 — 멈춘 대상(놓친 중단점 · 교착)이 이 명령을 끝없이 잡지 않게 시한을 둔다(시한이 지나면 lldb 와 대상 트리를 끝낸다).
        seconds = read_script_time_limit('_hotReloadDebugSeconds')
        try:
            run = run_process([lldb, '--batch', '-o', f'command script import "{script_path}"'], timeout_seconds=seconds)
        finally:
            PROBE.write_bytes(original)
            restore = run_cmake(build[1:], cwd=REPO, capture=False).return_code
        if run.timed_out:
            raise CommandError(f'lldb 가 {seconds:g} 초 안에 끝나지 않았다(Config/Dev/TimeLimits.json _hotReloadDebugSeconds) — 로그 {log_path}')
        line = next((l for l in run.stdout.splitlines() if l.startswith(RESULT_PREFIX)), None)
        if line is None:
            print(run.stdout[-4000:], run.stderr[-4000:])
            raise CommandError('lldb 가 결과를 내지 않았다')
        result = json.loads(line[len(RESULT_PREFIX):])
        hits = result['hits']
        checks = {
            '링크(디버거가 PDB 를 쥔 채)': result['build_rc'] == 0,
            '리로드 전 멈춤': len(hits) >= 1,
            '리로드 뒤 새 모듈에서 멈춤': len(hits) >= 2 and hits[-1]['module'] != hits[0]['module'],
            '소스 줄이 풀림': bool(hits) and all(h['file'].replace('\\', '/').endswith(PROBE.name) for h in hits),
            '시나리오 통과': result['exit_code'] == 0,
            '원래 소스로 다시 지음': restore == 0,
        }
        print(json.dumps(result, ensure_ascii=False, indent=1))
        for name, ok in checks.items():
            print(f"{'OK  ' if ok else 'FAIL'} {name}")
        print(f'로그 {log_path}')
        return 0 if all(checks.values()) else 1
