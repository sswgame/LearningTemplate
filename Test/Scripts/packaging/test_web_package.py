"""
웹 패키징 검사 — 빌드 산출물이 없으면 멈추고, 페이지가 캔버스 · 로더 · App.js 를 그 순서로 싣고, 서버가 교차 출처 격리 헤더를 준다.
웹 확인(web-package-check)의 확인 페이지가 보고 스크립트를 Module 뒤 · App.js 앞에 싣고, 판정이 오류 줄 · 빠진 보고를 실패로 센다.
file_packager · 브라우저는 부르지 않는다.

실행: python -X utf8 Test/Scripts/packaging/test_web_package.py (CTest `Scripts.WebPackage`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from verify.web_package_check import RunReport, evaluate_run, evaluate_scenario, AUDIO_STARTED_LINE, PROBE_PATH, write_check_page, write_scenario_page  # noqa: E402
from assets.pack_files import NOTICE_FILE_NAME  # noqa: E402
from packaging.web_package_builder import FILE_PACKAGER_PATH, IsolatedRequestHandler, WebPackageError, INDEX_HTML, PACK_LOADER_NAME, make_web_package  # noqa: E402
from common.content_layout import make_scenario_path  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402

PROJECT_ROOT = get_project_root()


class WebPackageTest(unittest.TestCase):
    def test_missing_build_output_stops(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaises(WebPackageError) as context:
                make_web_package("Hub", root / "build", root / "packs", root / "out", PROJECT_ROOT, include_automation=False)
            self.assertIn("App.js", str(context.exception))
            self.assertFalse((root / "out").exists())  # 멈춘 묶음은 폴더를 남기지 않는다

    def test_package_holds_the_license_notice(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in (root / "build/Bin/App.js", root / "build/Bin/App.wasm", root / "build/Bin" / NOTICE_FILE_NAME, root / FILE_PACKAGER_PATH):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(path.name, encoding="utf-8")
            with mock.patch("packaging.web_package_builder.select_staged_packs", return_value=[]), \
                    mock.patch("packaging.web_package_builder.run_process", return_value=SimpleNamespace(succeeded=True)):
                out_dir = make_web_package("Hub", root / "build", root / "packs", root / "out", root, include_automation=False)
            self.assertEqual(NOTICE_FILE_NAME, (out_dir / NOTICE_FILE_NAME).read_text(encoding="utf-8"))

    def test_page_loads_canvas_then_loader_then_app(self) -> None:
        page = INDEX_HTML.format(title="Hub", loader=PACK_LOADER_NAME, reporter="")
        self.assertIn('<canvas id="canvas"', page)  # WebWindow::kCanvasSelector
        self.assertLess(page.index("var Module"), page.index(PACK_LOADER_NAME))
        self.assertLess(page.index(PACK_LOADER_NAME), page.index('"App.js"'))
        # SIMD 가 없는 브라우저는 로더 · App.js 를 붙이기 전에 안내를 받는다(빌드가 -msimd128).
        self.assertLess(page.index("WebAssembly.validate"), page.index(f'"{PACK_LOADER_NAME}"'))
        self.assertIn("0, 97, 115, 109", page)
        self.assertNotIn("{simd_probe}", page)

    def test_server_sends_isolation_headers(self) -> None:
        sent: list[tuple[str, str]] = []
        handler = IsolatedRequestHandler.__new__(IsolatedRequestHandler)
        handler.send_header = lambda key, value: sent.append((key, value))  # type: ignore[method-assign]
        handler._headers_buffer = []  # type: ignore[attr-defined]
        handler.request_version = "HTTP/1.1"
        handler.wfile = type("Sink", (), {"write": lambda self, data: None, "flush": lambda self: None})()
        handler.end_headers()
        self.assertIn(("Cross-Origin-Opener-Policy", "same-origin"), sent)
        self.assertIn(("Cross-Origin-Embedder-Policy", "require-corp"), sent)

    def test_check_page_reports_between_module_and_app(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            write_check_page(Path(folder), "Hub", "abc123")
            page = (Path(folder) / "check.html").read_text(encoding="utf-8")
        self.assertLess(page.index("var Module"), page.index("__swcheck/"))
        self.assertLess(page.index("__swcheck/"), page.index('"App.js"'))
        self.assertIn('"abc123"', page)
        self.assertIn(PROBE_PATH, page)

    def test_evaluate_counts_errors_and_missing_reports(self) -> None:
        report = RunReport(list_line=["O booted", AUDIO_STARTED_LINE], gpu="yes", adapter="yes")
        report.done.set()
        self.assertEqual([], evaluate_run("run1", report))
        report.list_line.append("E WebGPU: device lost")
        report.exit = "abort oom"
        self.assertEqual(2, len(evaluate_run("run1", report)))
        self.assertEqual(3, len(evaluate_run("run2", RunReport())))  # 끝나지 않았다 + GPU 보고 없음 + 오디오 시작 줄 없음
        silent = RunReport(list_line=["O booted"], gpu="yes", adapter="yes")
        silent.done.set()
        self.assertEqual(1, len(evaluate_run("run3", silent)))  # 워클릿이 링을 당기지 않으면 진다

    def test_scenario_page_passes_arguments_and_exit_code_decides(self) -> None:
        scenario = "dev/game/automation/testbed/web/dom_input.scenario.xml"
        self.assertTrue((PROJECT_ROOT / make_scenario_path(scenario)).is_file())
        with tempfile.TemporaryDirectory() as folder:
            write_scenario_page(Path(folder), "Hub", scenario)
            page = (Path(folder) / "check.html").read_text(encoding="utf-8")
        self.assertIn(f'"-scenario={scenario}"', page)
        self.assertLess(page.index("Module.arguments"), page.index('"App.js"'))
        report = RunReport(gpu="yes", adapter="yes", exit="exit 0")
        report.done.set()
        self.assertEqual([], evaluate_scenario(report))
        report.exit = "exit 13"  # 웹에서 건너뛴 시나리오는 본 것이 없다
        self.assertEqual(1, len(evaluate_scenario(report)))
        self.assertEqual(3, len(evaluate_scenario(RunReport())))


if __name__ == "__main__":
    unittest.main()
