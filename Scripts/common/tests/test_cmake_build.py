"""
cmake 입구(`cmake_build.run_cmake`) — 연결된 워크트리(`.git` 이 파일)에서는 구성 · 빌드를 시작하지 않고 멈춘다. 돌리기 전 증분 빌드(`require_preset_build`)는 지면 오류 줄과 함께 멈춘다.

실행: python -X utf8 Scripts/common/tests/test_cmake_build.py (CTest `Scripts.CmakeBuild`). cmake 를 띄우지 않는다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.run_process import ProcessResult  # noqa: E402

from common.cmake_build import require_preset_build, find_preset_argument, read_preset_names, require_preset, run_cmake  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.project_constants import ALL_PRESETS, CMAKE_PRESETS_FILE, WINDOWS_RELEASE_SERVER_PRESET, WINDOWS_SHIPPING_SERVER_PRESET  # noqa: E402
from common.script_command import CommandError  # noqa: E402


class PresetNameTest(unittest.TestCase):
    def test_every_script_preset_has_configure_and_build_presets(self) -> None:
        root = get_project_root()
        for section in ("configurePresets", "buildPresets"):
            missing = sorted(set(ALL_PRESETS) - read_preset_names(root, section))
            self.assertEqual([], missing, f"CMakePresets.json {section}")

    def test_windows_server_presets_are_limited_to_windows_host(self) -> None:
        """Linux 에서 Windows 서버 프리셋을 고르면 구성이 멈춘다(clang-cl · 유니티 빌드를 물려받는다). Linux 쌍은 `base-linux` 가 한정한다."""
        presets = json.loads((get_project_root() / CMAKE_PRESETS_FILE).read_text(encoding="utf-8"))["configurePresets"]
        conditions = {preset["name"]: preset.get("condition", {}).get("rhs") for preset in presets}
        for name in (WINDOWS_RELEASE_SERVER_PRESET, WINDOWS_SHIPPING_SERVER_PRESET):
            self.assertEqual("Windows", conditions[name], name)

    def test_preset_argument_picks_the_section(self) -> None:
        self.assertEqual(("Web-Shipping", "buildPresets"), find_preset_argument(["--build", "--preset", "Web-Shipping"]))
        self.assertEqual(("Web-Shipping", "configurePresets"), find_preset_argument(["--preset=Web-Shipping", "-DX=1"]))
        self.assertIsNone(find_preset_argument(["--build", "build/x", "--target", "CookAssets"]))

    def test_a_missing_preset_stops_with_its_name(self) -> None:
        with self.assertRaises(CommandError) as raised:
            require_preset("No-Such-Preset", "buildPresets", get_project_root())
        self.assertIn("'No-Such-Preset'", str(raised.exception))


class RunCmakeTest(unittest.TestCase):
    def test_linked_worktree_stops_before_cmake(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").write_text("gitdir: D:/repo/.git/worktrees/w\n", encoding="utf-8")
            with self.assertRaises(CommandError) as raised:
                run_cmake(["--build", "--preset", "Ninja-Release"], cwd=root)
            self.assertIn("워크트리", str(raised.exception))

    def test_a_failed_build_stops_with_the_error_lines(self) -> None:
        failed = ProcessResult(return_code=1, stdout="[1/2] a.cpp\na.cpp(1): error: x\nninja: build stopped\n")
        with unittest.mock.patch("common.cmake_build.run_cmake", return_value=failed) as build, self.assertRaises(CommandError) as raised:
            require_preset_build("Ninja-Release", cwd=Path("."))
        build.assert_called_once_with(["--build", "--preset", "Ninja-Release"], cwd=Path("."))
        self.assertIn("a.cpp(1): error: x", str(raised.exception))
        self.assertNotIn("build stopped", str(raised.exception))
        with unittest.mock.patch("common.cmake_build.run_cmake", return_value=ProcessResult(return_code=0)):
            require_preset_build("Ninja-Release", cwd=Path("."))


if __name__ == "__main__":
    unittest.main()
