"""
RenderDoc 캡처(.rdc)를 RenderDoc 파이썬 API 로 읽어 패스(마커) 이름 · 드로우 수 · 이벤트 목록을 찍고, 마지막 드로우의 첫 렌더 타깃을 PNG 로 낸다.
`--vertices` 는 패스마다 읽은 정점 바이트를 잰다(정점 셰이더 호출 수 × 그 PSO 가 읽는 정점 버퍼의 보폭 합. 인스턴스 스트림은 빼고 센다).

  py -3 -m Scripts render-doc-inspect                     # 가장 최근 캡처(메인 작업 폴더 build/*/Bin/RenderDoc/capture_frame*.rdc, --preset 으로 좁힌다)
  py -3 -m Scripts render-doc-inspect <캡처.rdc>
  py -3 -m Scripts render-doc-inspect --events --png out.png
  py -3 -m Scripts render-doc-inspect --vertices          # 깊이 · 그림자 패스가 위치 스트림(정점당 12 B)만 읽는가

캡처는 App 을 `-renderdoc` 로 띄워 `renderdoc.capture` 개발 명령으로 뜬다(`RenderDocCapture` 가 `<바이너리>/RenderDoc/capture` 를 경로 틀로 준다).
RenderDoc 배포판에는 바깥 파이썬이 import 하는 renderdoc 모듈이 없다(모듈은 그것을 지은 파이썬 판에서만 읽힌다). 그래서 qrenderdoc 의 내장
파이썬(3.8)에서 `qrenderdoc --py <스크립트>` 로 돈다. qrenderdoc 은 리플레이를 초기화한 뒤 UI 를 띄우기 전에 스크립트를 돌리고, 스크립트가
sys.exit 하면 UI 없이 끝난다. renderdoccmd 에는 파이썬을 돌리는 하위 명령이 없다(capture · convert · replay · thumb 등).
출처(RenderDoc v1.47):
  https://renderdoc.org/docs/python_api/python_module.html (모듈을 배포하지 않는다)
  https://renderdoc.org/docs/python_api/faq.html#can-i-run-python-scripts-from-the-command-line (--py)
  https://github.com/baldurk/renderdoc/blob/v1.47/qrenderdoc/Code/qrenderdoc.cpp (InitialiseReplay 뒤 --py, SystemExit 만 UI 를 건너뛴다)
  https://renderdoc.org/docs/python_api/renderdoc/counters.html (GPUCounter.VSInvocations · CounterResult)
  https://renderdoc.org/docs/python_api/renderdoc/pipelines/common.html (GetVertexInputs · GetVBuffers)
  https://github.com/baldurk/renderdoc/blob/v1.47/renderdoc/driver/d3d12/d3d12_counters.cpp (VSInvocations 는 8 바이트 정수)
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import tempfile
from pathlib import Path
from typing import Any

from common.exit_code import ExitCode
from common.host_platform import is_windows_host
from common.run_process import run_process
from common.script_command import Command, CommandError, ScriptContext
from common.toolchain_config import load_search_paths

REQUEST_VARIABLE = "SW_RENDERDOC_REQUEST"   # 요청 JSON 경로. qrenderdoc 이 위치 인자를 캡처 파일로 먹어 스크립트 인자를 넘길 자리가 없다
CAPTURE_GLOB = "capture_frame*.rdc"       # RenderDocCapture::makeCaptureFilePathTemplate 의 `capture` 뒤에 RenderDoc 이 `_frame<N>.rdc` 를 붙인다

# qrenderdoc 의 내장 파이썬 3.8 에서 돈다. 3.9 뒤 문법(`X | Y` 형식 · removeprefix · match)을 쓰지 않는다.
# 리플레이는 qrenderdoc 이 이미 초기화했으므로 InitialiseReplay · ShutdownReplay 를 부르지 않는다(다시 초기화할 수 없다).
# SystemExit 아닌 예외가 밖으로 나가면 qrenderdoc 이 UI 를 띄워 기다리므로, 몸통은 모든 예외를 결과 JSON 의 error 로 옮기고 늘 sys.exit 한다.
REPLAY_SCRIPT = r'''
import json
import os
import sys
import traceback

rd = None   # main 이 try 안에서 import 한다 — import 실패도 결과 JSON 의 error 로 남긴다


def find_vertex_invocations(controller):
    """드로우 이벤트마다 정점 셰이더 호출 수. 이 GPU · API 가 세지 못하면 멈춘다."""
    counter = rd.GPUCounter.VSInvocations
    if counter not in controller.EnumerateCounters():
        raise RuntimeError("이 GPU · API 의 리플레이는 정점 셰이더 호출 수를 세지 못한다")
    return {entry.eventId: entry.value.u64 for entry in controller.FetchCounters([counter])}


def measure_vertex_read(controller, action, state):
    """드로우 하나의 [정점 셰이더 호출 수, 읽은 정점 바이트]. 카운터가 값을 주지 않은 드로우는 세지 않고 그 수를 남긴다."""
    invocations = state["invocations"].get(action.eventId)
    if invocations is None:
        state["uncounted_draw"] += 1
        return 0, 0
    if invocations == 0:
        return 0, 0
    controller.SetFrameEvent(action.eventId, False)
    pipeline = controller.GetPipelineState()
    slots = {entry.vertexBuffer for entry in pipeline.GetVertexInputs() if entry.used and not entry.perInstance}
    buffers = pipeline.GetVBuffers()
    return invocations, invocations * sum(buffers[slot].byteStride for slot in slots)


def collect_actions(controller, list_action, depth, structured, state):
    """액션 트리를 차례로 돌며 액션 · 마커를 모으고 이 줄 아래 [드로우 수, 정점 수, 정점 바이트] 를 돌려준다."""
    total = [0, 0, 0]
    for action in list_action:
        name = action.GetName(structured)
        state["list_action"].append([action.eventId, depth, name])
        state["event_count"] = max(state["event_count"], action.eventId)
        marker = None
        if action.flags & rd.ActionFlags.PushMarker:
            marker = [action.eventId, depth, name, 0, 0, 0]
            state["list_marker"].append(marker)
        if action.flags & rd.ActionFlags.Drawcall:
            total[0] += 1
            state["last_draw"] = action
            if state["invocations"] is not None:
                vertices, vertex_bytes = measure_vertex_read(controller, action, state)
                total[1] += vertices
                total[2] += vertex_bytes
        child_total = collect_actions(controller, action.children, depth + 1, structured, state)
        if marker is not None:
            marker[3:] = child_total
        total = [mine + below for mine, below in zip(total, child_total)]
    return total


def save_png(controller, action, path, result):
    """action 직후의 첫 색 출력을 PNG 로 쓴다. 못 쓰면 png_error 에 까닭을 남긴다."""
    if action is None:
        result["png_error"] = "캡처에 드로우가 없다"
        return
    resource = action.outputs[0]
    if resource == rd.ResourceId.Null():
        result["png_error"] = "마지막 드로우에 색 출력이 없다"
        return
    controller.SetFrameEvent(action.eventId, True)
    save = rd.TextureSave()
    save.resourceId = resource
    save.mip = 0
    save.slice.sliceIndex = 0
    save.alpha = rd.AlphaMapping.Preserve
    save.destType = rd.FileType.PNG
    saved = controller.SaveTexture(save, path)
    if saved != rd.ResultCode.Succeeded:
        result["png_error"] = str(saved)
        return
    result["png"] = path


def read_capture(request, result):
    capture = rd.OpenCaptureFile()
    controller = None
    try:
        opened = capture.OpenFile(request["capture"], "", None)
        if opened != rd.ResultCode.Succeeded:
            raise RuntimeError("캡처를 열지 못했다: " + str(opened))
        if capture.LocalReplaySupport() == rd.ReplaySupport.Unsupported:
            raise RuntimeError("이 기계에서 리플레이할 수 없는 캡처다(그래픽 API · GPU 를 본다)")
        replayed, controller = capture.OpenCapture(rd.ReplayOptions(), None)
        if replayed != rd.ResultCode.Succeeded:
            raise RuntimeError("리플레이를 시작하지 못했다: " + str(replayed))
        structured = controller.GetStructuredFile()
        state = {"list_action": [], "list_marker": [], "event_count": 0, "last_draw": None, "uncounted_draw": 0,
                 "invocations": find_vertex_invocations(controller) if request["vertices"] else None}
        result["draw_count"] = collect_actions(controller, controller.GetRootActions(), 0, structured, state)[0]
        result["api"] = str(controller.GetAPIProperties().pipelineType)
        for key in ("list_action", "list_marker", "event_count", "uncounted_draw"):
            result[key] = state[key]
        last = state["last_draw"]
        result["last_draw"] = None if last is None else [last.eventId, last.GetName(structured)]
        if request["png"]:
            save_png(controller, last, request["png"], result)
    finally:
        if controller is not None:
            controller.Shutdown()
        capture.Shutdown()


def main():
    global rd
    with open(os.environ["SW_RENDERDOC_REQUEST"], encoding="utf-8") as stream:
        request = json.load(stream)
    result = {"error": None, "png": None, "png_error": None}
    try:
        import renderdoc as rd
        read_capture(request, result)
    except Exception:
        result["error"] = traceback.format_exc()
    with open(request["result"], "w", encoding="utf-8") as stream:
        json.dump(result, stream, ensure_ascii=False)


try:
    main()
finally:
    sys.exit(0)
'''


def find_replay_program(main_root: Path) -> Path:
    """
    qrenderdoc 실행 파일. Windows 는 `setup --install` 이 받는 `Tools/RenderDoc`(gitignore 라 워크트리에는 없어 메인 작업 폴더에서 찾는다),
    다른 OS 는 배포판 꾸러미가 PATH 에 둔 것. 없으면 멈춘다.
    """
    if is_windows_host():
        path = main_root / load_search_paths()["renderdoc_tools_subdir"] / "qrenderdoc.exe"
        if not path.is_file():
            raise CommandError(f"{path} 가 없다. `py -3 -m Scripts setup --install` 로 RenderDoc 을 받는다")
        return path
    found = shutil.which("qrenderdoc")
    if found is None:
        raise CommandError("PATH 에 qrenderdoc 이 없다. 배포판 꾸러미(renderdoc)를 깐다")
    return Path(found)


def find_latest_capture(main_root: Path, preset: str | None) -> Path:
    """
    메인 작업 폴더 `build/<프리셋>/Bin/RenderDoc/capture_frame*.rdc` 가운데 가장 최근 것. @p preset 이 없으면 모든 프리셋에서 고른다
    (단독 재현은 Debug, 체인은 Release 에서 돈다). 없으면 멈춘다.
    """
    pattern = f"{preset or '*'}/Bin/RenderDoc/{CAPTURE_GLOB}"   # get_build_dir 의 `build/<프리셋>` 자리
    list_found = [path for path in (main_root / "build").glob(pattern) if path.is_file()]
    if not list_found:
        raise CommandError(f"{main_root / 'build' / pattern} 가 없다. App 을 -renderdoc 로 띄워 renderdoc.capture 로 뜨거나 캡처 경로를 준다")
    return max(list_found, key=lambda path: path.stat().st_mtime)


def run_replay(qrenderdoc: Path, capture: Path, png: Path | None, vertices: bool, timeout_seconds: float) -> dict[str, Any]:
    """qrenderdoc 내장 파이썬으로 캡처를 읽은 결과. 스크립트가 결과를 남기지 못했거나 오류를 적었으면 멈춘다."""
    with tempfile.TemporaryDirectory(prefix="render-doc-inspect-") as folder:
        work = Path(folder)
        script = work / "replay.py"
        script.write_text(REPLAY_SCRIPT, encoding="utf-8")
        request = work / "request.json"
        result_path = work / "result.json"
        request.write_text(json.dumps({"capture": str(capture), "png": str(png) if png else "", "vertices": vertices, "result": str(result_path)}), encoding="utf-8")
        environment = {**os.environ, REQUEST_VARIABLE: str(request)}
        process = run_process([qrenderdoc, "--py", script], cwd=work, timeout_seconds=timeout_seconds, environment=environment)
        if process.timed_out:
            # shortcut: 분석 동의 창을 미리 알아내지 않는다(사용자 설정 폴더를 읽고 쓰지 않는다), 무인 체인에 넣을 때 설정을 넘기는 길을 찾는다
            raise CommandError(f"qrenderdoc 이 {timeout_seconds:g} 초 안에 끝나지 않았다. 처음 띄운 qrenderdoc 의 분석 동의 창 같은 UI 창이 기다리고 있을 수 있다. "
                               f"{qrenderdoc} 를 한 번 열어 창에 답한 뒤 다시 돌린다")
        if not process.launched:
            raise CommandError(process.stderr)
        if not result_path.is_file():
            raise CommandError(f"qrenderdoc 이 결과를 남기지 않았다(종료 코드 {process.return_code}). 스크립트가 돌기 전에 멈췄다")
        result = json.loads(result_path.read_text(encoding="utf-8"))
    if result["error"]:
        raise CommandError(f"캡처를 읽지 못했다: {capture}\n{result['error']}")
    return result


def format_report(capture: Path, result: dict[str, Any], show_events: bool, show_vertices: bool) -> list[str]:
    """찍을 줄. 마커는 깊이대로 들여 쓰고 그 아래 드로우 수(@p show_vertices 면 읽은 정점 바이트도)를 붙인다."""
    def format_vertices(vertices: int, vertex_bytes: int) -> str:
        return f" · 정점 {vertices} · {vertex_bytes} B · 정점당 {vertex_bytes / vertices:.1f} B" if show_vertices and vertices else ""
    list_line = [f"[render-doc-inspect] {capture}",
                 f"  API {result['api']} · 이벤트 {result['event_count']} · 액션 {len(result['list_action'])} · 드로우 {result['draw_count']}",
                 f"패스(마커) {len(result['list_marker'])}"]
    list_line.extend(f"  {'  ' * depth}{event_id}: {name} (드로우 {draws}{format_vertices(vertices, vertex_bytes)})"
                     for event_id, depth, name, draws, vertices, vertex_bytes in result["list_marker"])
    if show_vertices:
        list_line.append(f"정점 수를 세지 못한 드로우 {result['uncounted_draw']}")
    if show_events:
        list_line.append("액션")
        list_line.extend(f"  {'  ' * depth}{event_id}: {name}" for event_id, depth, name in result["list_action"])
    last = result["last_draw"]
    list_line.append(f"마지막 드로우 {last[0]}: {last[1]}" if last else "마지막 드로우 없음")
    if result["png"]:
        list_line.append(f"PNG {result['png']}")
    return list_line


class RenderDocInspectCommand(Command):
    name = "render-doc-inspect"
    help = "RenderDoc 캡처(.rdc)를 qrenderdoc 내장 파이썬으로 읽어 패스(마커) · 드로우 수 · 이벤트 목록을 찍고 마지막 드로우의 렌더 타깃을 PNG 로 낸다(--events · --vertices · --png)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("capture", nargs="?", type=Path, help="읽을 .rdc. 없으면 메인 작업 폴더 build/*/Bin/RenderDoc 의 가장 최근 캡처")
        parser.add_argument("--preset", help="capture 를 주지 않았을 때 이 빌드 프리셋의 캡처만 본다")
        parser.add_argument("--events", action="store_true", help="모든 액션(이벤트 id · 이름)을 트리대로 찍는다")
        parser.add_argument("--vertices", action="store_true", help="마커마다 정점 셰이더 호출 수와 읽은 정점 바이트(호출 수 × 읽는 정점 버퍼의 보폭 합)를 붙인다. 드로우마다 리플레이해 느리다")
        parser.add_argument("--png", type=Path, help="마지막 드로우 직후의 첫 렌더 타깃을 쓸 PNG")
        parser.add_argument("--timeout", type=float, default=300.0, help="qrenderdoc 을 기다릴 초(큰 캡처는 리플레이를 여는 데 오래 걸린다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.timeout <= 0:
            self.parser.error("--timeout 은 0 보다 커야 한다")
        if args.png is not None and args.png.suffix.lower() != ".png":
            self.parser.error(f"--png 는 .png 파일이어야 한다: {args.png}")
        qrenderdoc = find_replay_program(context.main_root)
        if args.capture is None:
            capture = find_latest_capture(context.main_root, args.preset)
        elif args.capture.is_file():
            capture = args.capture.resolve()
        else:
            raise CommandError(f"캡처 파일이 없다: {args.capture}")
        png = args.png.resolve() if args.png is not None else None
        if png is not None:
            png.parent.mkdir(parents=True, exist_ok=True)
        result = run_replay(qrenderdoc, capture, png, args.vertices, args.timeout)
        for line in format_report(capture, result, args.events, args.vertices):
            print(line)
        if png is not None and not result["png"]:
            raise CommandError(f"PNG 를 쓰지 못했다: {result['png_error']}")
        return ExitCode.PASSED
