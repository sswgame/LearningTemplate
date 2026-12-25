"""
`render-doc-inspect` 회귀 검사. 인자 오류, qrenderdoc · 캡처가 없을 때, 시간 초과 · 결과 없음 · 스크립트 오류에서 멈추는지, 결과를 줄로 찍는지,
qrenderdoc 안에서 도는 리플레이 스크립트가 액션 트리를 모으고 PNG 를 쓰는지(가짜 renderdoc 모듈).

실행: python -X utf8 Scripts/verify/golden/tests/test_render_doc_inspect.py. 임시 폴더만 쓰고 qrenderdoc 을 띄우지 않는다.
"""

from __future__ import annotations

import ast
import enum
import io
import json
import os
import sys
import tempfile
import types
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from common.exit_code import ExitCode  # noqa: E402
from common.run_process import ProcessResult  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from verify.golden import render_doc_inspect as inspect_module  # noqa: E402
from verify.golden.render_doc_inspect import REPLAY_SCRIPT, REQUEST_VARIABLE, RenderDocInspectCommand, find_latest_capture, find_replay_program, format_report, run_replay  # noqa: E402

RESULT = {"error": None, "png": None, "png_error": None, "api": "GraphicsAPI.D3D12", "event_count": 9, "draw_count": 2,
          "list_action": [[1, 0, "Frame"], [4, 1, "Draw"], [9, 1, "Draw"]], "list_marker": [[1, 0, "Frame", 2, 100, 1200]],
          "uncounted_draw": 1, "last_draw": [9, "Draw"]}


class ActionFlags(enum.IntFlag):
    NoFlags = 0
    Drawcall = 1
    PushMarker = 2


def _make_action(event_id: int, name: str, flags: ActionFlags, children: list[types.SimpleNamespace] | None = None, output: str = "rt") -> types.SimpleNamespace:
    """`ActionDescription` 흉내 — 칸과 메서드 이름은 RenderDoc API 철자다."""
    return types.SimpleNamespace(eventId=event_id, flags=flags, children=children or [], outputs=(output,), GetName=lambda structured: name)


def _make_controller(list_action: list[types.SimpleNamespace]) -> mock.MagicMock:
    """`ReplayController` 흉내. SaveTexture 는 받은 경로에 파일을 쓴다."""
    controller = mock.MagicMock()
    controller.GetRootActions.return_value = list_action
    controller.GetAPIProperties.return_value = types.SimpleNamespace(pipelineType="GraphicsAPI.Vulkan")
    controller.SaveTexture.side_effect = lambda save, path: (Path(path).write_bytes(b"png"), "Succeeded")[1]
    return controller


def _make_fake_module(controller: mock.MagicMock) -> types.ModuleType:
    """리플레이 스크립트가 쓰는 만큼만 흉내 낸 renderdoc 모듈."""
    module = types.ModuleType("renderdoc")
    capture = mock.MagicMock()
    capture.OpenFile.return_value = "Succeeded"
    capture.LocalReplaySupport.return_value = "Supported"
    capture.OpenCapture.return_value = ("Succeeded", controller)
    module.OpenCaptureFile = lambda: capture
    module.ActionFlags = ActionFlags
    module.ResultCode = types.SimpleNamespace(Succeeded="Succeeded")
    module.ReplaySupport = types.SimpleNamespace(Unsupported="Unsupported")
    module.ResourceId = types.SimpleNamespace(Null=lambda: "null")
    module.ReplayOptions = object
    module.TextureSave = lambda: types.SimpleNamespace(slice=types.SimpleNamespace())
    module.AlphaMapping = types.SimpleNamespace(Preserve="Preserve")
    module.GPUCounter = types.SimpleNamespace(VSInvocations="VSInvocations")
    module.FileType = types.SimpleNamespace(PNG="PNG")
    return module


class RenderDocInspectTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self._root = Path(folder.name)

    def _run_command(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err), mock.patch("common.script_command.get_project_root", return_value=self._root), \
                mock.patch("common.script_command.get_main_working_tree", return_value=self._root):
            code = RenderDocInspectCommand.main(argv)
        return code, out.getvalue(), err.getvalue()

    def test_bad_arguments_stop(self) -> None:
        for argv in (["--timeout", "0"], ["--png", "out.jpg"]):
            with self.assertRaises(SystemExit, msg=argv), redirect_stderr(io.StringIO()):
                RenderDocInspectCommand.main(argv)

    def test_missing_replay_program_stops(self) -> None:
        with mock.patch.object(inspect_module, "is_windows_host", return_value=True), \
                mock.patch.object(inspect_module, "load_search_paths", return_value={"renderdoc_tools_subdir": "Tools/RenderDoc"}):
            with self.assertRaisesRegex(CommandError, "setup --install"):
                find_replay_program(self._root)
        with mock.patch.object(inspect_module, "is_windows_host", return_value=False), mock.patch.object(inspect_module.shutil, "which", return_value=None):
            with self.assertRaisesRegex(CommandError, "PATH"):
                find_replay_program(self._root)

    def test_latest_capture_over_presets(self) -> None:
        with self.assertRaisesRegex(CommandError, "-renderdoc"):
            find_latest_capture(self._root, None)
        release = self._root / "build" / "Ninja-Release" / "Bin" / "RenderDoc"
        debug = self._root / "build" / "Ninja-Debug" / "Bin" / "RenderDoc"
        old, new = release / "capture_frame10.rdc", debug / "capture_frame20.rdc"
        for path, when in ((old, 1000), (new, 2000)):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"")
            os.utime(path, (when, when))
        (debug / "other.rdc").write_bytes(b"")
        self.assertEqual(find_latest_capture(self._root, None), new)
        self.assertEqual(find_latest_capture(self._root, "Ninja-Release"), old)
        with self.assertRaisesRegex(CommandError, "Ninja-Shipping"):
            find_latest_capture(self._root, "Ninja-Shipping")

    def test_missing_capture_file_stops(self) -> None:
        with mock.patch.object(inspect_module, "find_replay_program", return_value=self._root / "qrenderdoc.exe"):
            code, _, err = self._run_command([str(self._root / "none.rdc")])
        self.assertEqual(code, ExitCode.FAILURE)
        self.assertIn("캡처 파일이 없다", err)

    def _replay_with(self, process: ProcessResult, result: dict | None) -> dict:
        def fake_run(command: list, **kwargs: object) -> ProcessResult:
            request = json.loads(Path(kwargs["environment"][REQUEST_VARIABLE]).read_text(encoding="utf-8"))
            self.assertEqual(command[1], "--py")
            self.assertTrue(Path(command[2]).is_file())
            if result is not None:
                Path(request["result"]).write_text(json.dumps(result), encoding="utf-8")
            return process
        with mock.patch.object(inspect_module, "run_process", fake_run):
            return run_replay(self._root / "qrenderdoc.exe", self._root / "a.rdc", None, False, 5)

    def test_replay_failures_stop(self) -> None:
        with self.assertRaisesRegex(CommandError, "분석 동의 창 같은 UI 창"):
            self._replay_with(ProcessResult(return_code=-1, timed_out=True), None)
        with self.assertRaisesRegex(CommandError, "띄우지 못했다"):
            self._replay_with(ProcessResult(return_code=-1, stderr="실행 파일을 띄우지 못했다", launched=False), None)
        with self.assertRaisesRegex(CommandError, "결과를 남기지 않았다"):
            self._replay_with(ProcessResult(return_code=0), None)
        with self.assertRaisesRegex(CommandError, "RuntimeError"):
            self._replay_with(ProcessResult(return_code=0), {**RESULT, "error": "Traceback\nRuntimeError: 캡처를 열지 못했다"})
        self.assertEqual(self._replay_with(ProcessResult(return_code=0), RESULT)["draw_count"], 2)

    def test_report_lines(self) -> None:
        lines = format_report(Path("a.rdc"), RESULT, show_events=True, show_vertices=False)
        self.assertIn("  API GraphicsAPI.D3D12 · 이벤트 9 · 액션 3 · 드로우 2", lines)
        self.assertIn("  1: Frame (드로우 2)", lines)
        self.assertIn("    9: Draw", lines)
        self.assertEqual(lines[-1], "마지막 드로우 9: Draw")
        self.assertNotIn("액션", format_report(Path("a.rdc"), RESULT, show_events=False, show_vertices=False))
        with_vertices = format_report(Path("a.rdc"), RESULT, show_events=False, show_vertices=True)
        self.assertIn("  1: Frame (드로우 2 · 정점 100 · 1200 B · 정점당 12.0 B)", with_vertices)
        self.assertIn("정점 수를 세지 못한 드로우 1", with_vertices)

    def test_replay_script_parses_as_python_3_8(self) -> None:
        ast.parse(REPLAY_SCRIPT, feature_version=(3, 8))   # qrenderdoc 내장 파이썬 판

    def _exec_replay_script(self, controller: mock.MagicMock | None, png: str, vertices: bool = False) -> dict:
        """controller 가 None 이면 renderdoc 모듈을 import 하지 못하는 qrenderdoc 이다."""
        request = self._root / "request.json"
        result = self._root / "result.json"
        request.write_text(json.dumps({"capture": "a.rdc", "png": png, "vertices": vertices, "result": str(result)}), encoding="utf-8")
        module = _make_fake_module(controller) if controller is not None else None   # sys.modules 의 None 은 import 를 ImportError 로 막는다
        with mock.patch.dict(sys.modules, {"renderdoc": module}), mock.patch.dict(os.environ, {REQUEST_VARIABLE: str(request)}):
            with self.assertRaises(SystemExit) as stop:
                exec(compile(REPLAY_SCRIPT, "replay.py", "exec"), {"__name__": "__main__"})
        self.assertEqual(stop.exception.code, 0)
        return json.loads(result.read_text(encoding="utf-8"))

    def test_replay_script_reads_tree_and_saves_png(self) -> None:
        tree = [_make_action(1, "Frame", ActionFlags.PushMarker, [
            _make_action(2, "Shadow", ActionFlags.PushMarker, [_make_action(3, "Draw", ActionFlags.Drawcall)]),
            _make_action(5, "Draw", ActionFlags.Drawcall),
            _make_action(7, "Clear", ActionFlags.NoFlags)])]
        controller = _make_controller(tree)
        png = self._root / "out.png"
        result = self._exec_replay_script(controller, str(png))
        self.assertIsNone(result["error"])
        self.assertEqual(result["draw_count"], 2)
        self.assertEqual(result["event_count"], 7)
        self.assertEqual(result["list_marker"], [[1, 0, "Frame", 2, 0, 0], [2, 1, "Shadow", 1, 0, 0]])
        self.assertEqual(result["last_draw"], [5, "Draw"])
        controller.SetFrameEvent.assert_called_once_with(5, True)
        controller.Shutdown.assert_called_once_with()
        self.assertEqual(result["png"], str(png))
        self.assertTrue(png.is_file())

    def test_replay_script_measures_vertex_bytes(self) -> None:
        """그림자 드로우는 위치 스트림만, 본 패스 드로우는 속성 스트림까지 읽는다. 인스턴스 스트림(슬롯 1)과 카운터가 없는 드로우는 세지 않는다."""
        controller = _make_controller([
            _make_action(1, "Shadow", ActionFlags.PushMarker, [_make_action(2, "Draw", ActionFlags.Drawcall)]),
            _make_action(3, "Main", ActionFlags.PushMarker, [_make_action(4, "Draw", ActionFlags.Drawcall), _make_action(5, "Draw", ActionFlags.Drawcall)])])

        def make_input(slot: int, used: bool = True) -> types.SimpleNamespace:
            return types.SimpleNamespace(vertexBuffer=slot, used=used, perInstance=slot == 1)
        inputs = {2: [make_input(0), make_input(1), make_input(2, used=False)], 4: [make_input(0), make_input(1), make_input(2), make_input(2)]}
        pipeline = mock.MagicMock()
        pipeline.GetVBuffers.return_value = [types.SimpleNamespace(byteStride=stride) for stride in (12, 4, 24)]
        controller.GetPipelineState.return_value = pipeline
        controller.SetFrameEvent.side_effect = lambda event_id, force: setattr(pipeline.GetVertexInputs, "return_value", inputs[event_id])
        controller.EnumerateCounters.return_value = ["VSInvocations"]
        controller.FetchCounters.return_value = [types.SimpleNamespace(eventId=event_id, value=types.SimpleNamespace(u64=100)) for event_id in (2, 4)]
        result = self._exec_replay_script(controller, "", vertices=True)
        self.assertIsNone(result["error"])
        self.assertEqual(result["list_marker"], [[1, 0, "Shadow", 1, 100, 1200], [3, 0, "Main", 2, 100, 3600]])
        self.assertEqual(result["uncounted_draw"], 1)
        controller.EnumerateCounters.return_value = []
        self.assertIn("세지 못한다", self._exec_replay_script(controller, "", vertices=True)["error"])

    def test_replay_script_reports_errors_and_exits(self) -> None:
        result = self._exec_replay_script(_make_controller([_make_action(1, "Draw", ActionFlags.Drawcall, output="null")]), str(self._root / "out.png"))
        self.assertIsNone(result["png"])
        self.assertIn("색 출력이 없다", result["png_error"])
        broken = _make_controller([])
        broken.GetRootActions.side_effect = RuntimeError("부서짐")
        self.assertIn("부서짐", self._exec_replay_script(broken, "")["error"])
        broken.Shutdown.assert_called_once_with()
        self.assertIn("import of renderdoc", self._exec_replay_script(None, "")["error"])


if __name__ == "__main__":
    unittest.main()
