"""
clangd-db 검사: 프리셋 DB 의 유니티 묶음을 펼쳐 build/compile_commands.json 에 원자 교체로 쓰고, 같으면 쓰지 않으며, 빈 프리셋은 거절한다.

실행: python -X utf8 Scripts/environment_setup/tests/test_clangd_db.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.script_command import CommandError, ScriptContext  # noqa: E402
from environment_setup import clangd_db  # noqa: E402
from environment_setup.clangd_db import ClangdDbCommand, find_missing_sources, write_worktree_database  # noqa: E402


def _write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


def _make_main_tree(root: Path) -> Path:
    """묶음 TU 하나(원본 둘)만 든 프리셋 X 의 DB 와, DB 에 없는 .cpp 둘(하나는 다른 플랫폼 폴더)을 둔다. 원본 a 를 돌려준다."""
    source_a, source_b = _write(root / "Source/Engine/A.cpp"), _write(root / "Source/Engine/B.cpp")
    _write(root / "Source/Engine/Missing.cpp")
    _write(root / "Source/Engine/Android/Only.cpp")
    unity = _write(root / "build/X/Unity/unity_0_cxx.cxx", f'#include "{source_a.as_posix()}"\n#include "{source_b.as_posix()}"\n')
    _write(root / "build/X/compile_commands.json", json.dumps([{"directory": "d", "file": unity.as_posix(), "command": f"cl -c -- {unity.as_posix()}"}]))
    return source_a


class ClangdDbTest(unittest.TestCase):
    def run_command(self, root: Path, preset: str) -> str:
        output = io.StringIO()
        with mock.patch("common.script_command.get_main_working_tree", return_value=root), mock.patch.object(clangd_db, "list_worktree_roots", return_value=[root]), \
                mock.patch.object(clangd_db, "read_other_platform_folders", return_value={"Android"}), contextlib.redirect_stdout(output):
            ClangdDbCommand().run(ScriptContext(root), argparse.Namespace(preset=preset, worktree=None))
        return output.getvalue()

    def test_expanded_database_replaces_the_old_copy_atomically(self) -> None:
        """옛 묶음 사본을 펼친 DB 로 바꾸고 임시 파일을 남기지 않는다. 같은 내용이면 다시 쓰지 않는다(clangd 가 DB 를 다시 읽지 않게)."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            source_a = _make_main_tree(root)
            target = _write(root / "build/compile_commands.json", "[]\n")
            output = self.run_command(root, "X")
            list_entry = json.loads(target.read_text(encoding="utf-8"))
            self.assertEqual([Path(entry["file"]).name for entry in list_entry], ["A.cpp", "B.cpp"])
            self.assertEqual(list_entry[0]["command"], f"cl -c -- {source_a.as_posix()}")
            self.assertEqual(sorted(path.name for path in target.parent.iterdir() if path.is_file()), ["compile_commands.json"])
            self.assertIn("항목 1 → 2", output)
            self.assertIn("DB 에 없는 것 1 개", output)
            with mock.patch("generators.generator_output.replace_text_atomically") as replace:
                self.run_command(root, "X")
            replace.assert_not_called()

    def test_worktree_database_points_at_its_own_sources_and_the_main_build(self) -> None:
        """워크트리 DB 는 소스 · include 는 그 트리, 생성 헤더(build)는 본 트리를 가리키고, 부모에 배경 색인을 끄는 설정을 둔다. 본 트리 자신은 건너뛴다."""
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary).resolve()
            main_root, tree_root = base / "main", base / "trees" / "side"
            tree_root.mkdir(parents=True)
            source = f"{main_root.as_posix()}/Source/A.cpp"
            command = f"cl -I{main_root.as_posix()}/Source -I{main_root.as_posix()}/build/X/Intermediate/Generated -c -- {source}"
            count = write_worktree_database(main_root, [{"directory": "d", "file": source, "command": command}], [main_root, tree_root])
            self.assertEqual(count, 1)
            entry = json.loads((tree_root / "build/compile_commands.json").read_text(encoding="utf-8"))[0]
            self.assertEqual(entry["file"], f"{tree_root.as_posix()}/Source/A.cpp")
            self.assertEqual(entry["command"], f"cl -I{tree_root.as_posix()}/Source -I{main_root.as_posix()}/build/X/Intermediate/Generated -c -- {entry['file']}")
            self.assertIn("Background: Skip", (tree_root.parent / ".clangd").read_text(encoding="utf-8"))
            self.assertFalse((main_root / "build").exists())

    def test_empty_preset_stops(self) -> None:
        """빈 프리셋은 build/compile_commands.json(이 명령의 출력)을 다시 읽게 되므로 거절한다."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            _make_main_tree(root)
            with self.assertRaisesRegex(CommandError, "--preset"):
                self.run_command(root, "")

    def test_missing_sources_leave_out_other_platform_folders(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            source_a = _make_main_tree(root)
            with mock.patch.object(clangd_db, "read_other_platform_folders", return_value={"Android"}):
                list_missing = find_missing_sources(root, [{"file": str(source_a)}])
            self.assertEqual(list_missing, ["Source/Engine/B.cpp", "Source/Engine/Missing.cpp"])


if __name__ == "__main__":
    unittest.main()
