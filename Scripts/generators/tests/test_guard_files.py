"""
가드 파일 쓰기(`generators/guard_files.py`) 회귀 검사 — 규칙에서 빠진 가드가 지워지고, 바뀐 것이 없으면 폴더를 훑지 않는다. 빌드 폴더가 저장소 뿌리면 쓰기 전에 멈춘다.

실행: python -X utf8 Scripts/generators/tests/test_guard_files.py (CTest `Scripts.GuardFiles`). 임시 폴더에만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_constants import DIR_BUILD  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.generator_output import GeneratorError, require_build_output_dir  # noqa: E402
from generators.guard_files import HEADER_TOKEN, write_guard_files, write_guard_set  # noqa: E402


class GeneratorOutputDirTest(unittest.TestCase):
    """빌드 폴더가 저장소 뿌리(`cmake -P` 로 뿌리 CMakeLists 를 돌린 꼴)면 쓰기 전에 멈춘다 — 추적 경로에 가드 파일 7 만여 장이 섞였다."""

    def test_tracked_path_stops(self) -> None:
        root = get_project_root()
        for output_dir in (root / "generated", root / "Source" / "generated"):
            with self.subTest(output_dir=output_dir), self.assertRaises(GeneratorError):
                require_build_output_dir(output_dir)

    def test_build_folder_and_outside_folder_pass(self) -> None:
        require_build_output_dir(get_project_root() / DIR_BUILD / "Ninja-Release" / "generated" / "sw" / "config")
        with tempfile.TemporaryDirectory() as folder:
            require_build_output_dir(Path(folder) / "generated")


class GuardFileTest(unittest.TestCase):
    """규칙에서 빠진 가드가 지워진다 — 스탬프 목록이 폴더와 어긋나도(쓰다 멈춘 configure), 가드 폴더 하나가 통째로 빠져도 남은 `#error` 가 빌드를 막지 않게."""

    def test_guard_content_names_its_header(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            write_guard_files(Path(folder), "layer1", ["A/B.h"], f"#include \"S/{HEADER_TOKEN}\"\n")
            self.assertEqual('#include "S/A/B.h"\n', (Path(folder) / "layer1" / "A" / "B.h").read_text(encoding="utf-8"))

    def test_unlisted_header_file_is_removed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h"], "#error\n")
            original_write = Path.write_text

            def stop_after_widgets(path: Path, *args, **kwargs) -> int:  # noqa: ANN002, ANN003 — Path.write_text 와 같은 인자
                written = original_write(path, *args, **kwargs)
                if path.name == "Widgets.h":
                    raise OSError("configure 가 쓰다 멈췄다")
                return written

            with mock.patch.object(Path, "write_text", stop_after_widgets), self.assertRaises(OSError):
                write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h", "Editor/Widgets.h", "Editor/Z.h"], "#error\n")
            write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h"], "#error\n")
            self.assertFalse((guard_dir / "EditorModelViewGuards" / "Editor" / "Widgets.h").exists(), "쓰다 멈춘 폴더는 스탬프가 없어 다시 훑는다")
            self.assertTrue((guard_dir / "EditorModelViewGuards" / "Editor" / "A.h").exists())

    def test_changed_list_needs_no_folder_scan(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_files(guard_dir, "layer1", ["A/B.h"], "#error\n")
            with mock.patch.object(Path, "rglob", side_effect=AssertionError("스탬프의 목록 대신 폴더를 훑었다")):
                write_guard_files(guard_dir, "layer1", ["A/B.h"], "#error\n")
                write_guard_files(guard_dir, "layer1", ["A/C.h", "D.h"], "#error\n")
            self.assertEqual(["A/C.h", "D.h"], sorted(path.relative_to(guard_dir / "layer1").as_posix() for path in (guard_dir / "layer1").rglob("*") if path.is_file()))
            (guard_dir / "layer1.stamp").write_text("옛 꼴 스탬프\n", encoding="utf-8")   # 목록을 모르면 폴더째 다시 쓴다
            write_guard_files(guard_dir, "layer1", ["E.h"], "#error\n")
            self.assertEqual(["E.h"], sorted(path.relative_to(guard_dir / "layer1").as_posix() for path in (guard_dir / "layer1").rglob("*") if path.is_file()))

    def test_guard_folder_dropped_from_rules_is_removed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            (guard_dir / "config").mkdir()   # generated/sw 의 다른 생성물은 건드리지 않는다
            write_guard_set(guard_dir, {"EngineLayerGuards/layer1": (["Engine/B.h"], "#error\n"), "EngineLayerGuards/layer2": ([], "#error\n")})
            write_guard_set(guard_dir, {"EngineLayerGuards/layer2": ([], "#error\n"), "EditorModelViewGuards": (["Editor/A.h"], "#error\n")})   # 바로 밑 가드가 섞여도
            self.assertFalse((guard_dir / "EngineLayerGuards" / "layer1").exists())
            self.assertFalse((guard_dir / "EngineLayerGuards" / "layer1.stamp").exists())
            self.assertTrue((guard_dir / "EngineLayerGuards" / "layer2").is_dir())
            self.assertTrue((guard_dir / "config").is_dir())

    def test_state_files_go_to_given_folder(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir, stamp_dir = Path(folder) / "sw", Path(folder) / "stamps"
            write_guard_set(guard_dir, {"Layers/layer1": (["B.h"], "#error\n"), "Layers/layer2": ([], "#error\n")}, stamp_dir=stamp_dir)
            self.assertTrue((stamp_dir / "Layers" / "layer1.stamp").is_file())
            write_guard_set(guard_dir, {"Layers/layer2": ([], "#error\n")}, stamp_dir=stamp_dir)
            self.assertFalse((guard_dir / "Layers" / "layer1").exists())
            self.assertFalse((stamp_dir / "Layers" / "layer1.stamp").exists())
            self.assertEqual([], list(guard_dir.rglob("*.stamp")))


if __name__ == "__main__":
    unittest.main()
