"""
지다 만 ninja 재압축 보정 검사 — 옛 기록이 사라졌으면 .recompact 를 제자리로, 새로 열린 .ninja_log 면 완성본을 뒤에 잇고, 남은 .recompact 는 지운다
(cmake/Modules/Build/NinjaBuildLogs.cmake 를 `cmake -P` 로 부른다).

실행: python -X utf8 Test/Scripts/environment_setup/test_ninja_build_logs.py (CTest `Scripts.NinjaBuildLogs` 와 같은 입구, cmake 는 PATH 에서 찾는다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.script_command import find_cmake  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import run_process  # noqa: E402

ROOT = get_project_root()

MODULE_FILE = ROOT / "cmake/Modules/Build/NinjaBuildLogs.cmake"


def _restore(binary_dir: Path) -> None:
    script = binary_dir / "Probe.cmake"
    script.write_text(f'include("{MODULE_FILE.as_posix()}")\nsw_restore_ninja_build_logs_internal("{binary_dir.as_posix()}")\n', encoding="utf-8")
    result = run_process([find_cmake(), "-P", script])
    if result.succeeded is False:
        raise AssertionError(f"cmake -P failed ({result.return_code}):\n{result.stderr}")


class NinjaBuildLogsTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.addCleanup(self._folder.cleanup)
        self.binary_dir = Path(self._folder.name)

    def write(self, name: str, data: bytes) -> Path:
        path = self.binary_dir / name
        path.write_bytes(data)
        return path

    def test_missing_logs_come_back(self) -> None:
        self.write(".ninja_deps.recompact", b"\x00binary;[deps]")
        self.write(".ninja_log.recompact", b"# ninja log v6\n1\t2\t3\ta.obj\tff\n")
        _restore(self.binary_dir)
        self.assertEqual((self.binary_dir / ".ninja_deps").read_bytes(), b"\x00binary;[deps]")
        self.assertTrue((self.binary_dir / ".ninja_log").read_bytes().startswith(b"# ninja log v6"))
        self.assertEqual(list(self.binary_dir.glob("*.recompact")), [])

    def test_new_log_takes_complete_lines(self) -> None:
        self.write(".ninja_log", b"# ninja log v6\n0\t1\t2\tglobs.stamp\taa\n")
        self.write(".ninja_log.recompact", b"# ninja log v6\n" + b"1\t2\t3\tdir;x/[a].obj\tff\n" * 20)
        _restore(self.binary_dir)
        lines = (self.binary_dir / ".ninja_log").read_text(encoding="utf-8").splitlines()
        self.assertIn("0\t1\t2\tglobs.stamp\taa", lines)
        self.assertEqual(lines.count("1\t2\t3\tdir;x/[a].obj\tff"), 20)
        self.assertEqual(list(self.binary_dir.glob("*.recompact")), [])

    def test_leftover_beside_a_live_log_is_dropped(self) -> None:
        self.write(".ninja_deps", b"live deps that are longer")
        self.write(".ninja_deps.recompact", b"old")
        self.write(".ninja_log", b"# ninja log v6\n" + b"1\t2\t3\ta.obj\tff\n" * 5)
        self.write(".ninja_log.recompact", b"# ninja")
        _restore(self.binary_dir)
        self.assertEqual((self.binary_dir / ".ninja_deps").read_bytes(), b"live deps that are longer")
        self.assertEqual((self.binary_dir / ".ninja_log").read_bytes().count(b"a.obj"), 5)
        self.assertEqual(list(self.binary_dir.glob("*.recompact")), [])


if __name__ == "__main__":
    unittest.main()
