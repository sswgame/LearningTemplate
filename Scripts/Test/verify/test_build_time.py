"""
빌드 시간 요약(`build_time.py`) — `.ninja_log` 요약과 이력 · 앞 측정과의 차이, `.ninja_deps` 읽기와 헤더마다 다시 짓는 양, `build-time` 명령의 화면 · 파일 출력.

실행: python -X utf8 Scripts/Test/verify/test_build_time.py. ninja · 빌드를 띄우지 않는다.
"""

from __future__ import annotations

import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.project_constants import DEBUG_PRESET, RELEASE_PRESET  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from verify import build_time  # noqa: E402
from verify.build_time import BuildTimeCommand, compute_header_fanout, format_fanout, parse_header_commits, read_build_edges, read_ninja_deps, summarize_build, write_build_time  # noqa: E402

BUILD = Path("C:/repo/build/P")
OBJECT_A = "Source/Core/CMakeFiles/Core.dir/A.cpp.obj"
OBJECT_TEST = "Source/Core/CMakeFiles/Core.dir/__/__/Test/Unit/Core/TestA.cpp.obj"
TARGETS = (f"{OBJECT_A}: CXX_COMPILER__Core_unscanned_Release\n"
           "Source/Engine/CMakeFiles/Engine.dir/cmake_pch.cxx.pch: CXX_COMPILER__Engine_unscanned_Release\n"
           "Bin/Engine.dll: CXX_SHARED_LIBRARY_LINKER__Engine_Release\n"
           "Intermediate/Lib/Engine.lib: CXX_SHARED_LIBRARY_LINKER__Engine_Release\n"
           "table.json: CUSTOM_COMMAND\n"
           "clean: CLEAN\n")
LOG = ("# ninja log v7\n"
       f"0\t9000\t1\t{OBJECT_A}\taa\n"
       f"0\t2000\t2\t{OBJECT_A}\taa\n"
       "0\t3000\t1\tSource/Engine/CMakeFiles/Engine.dir/cmake_pch.cxx.pch\tbb\n"
       "5\t8005\t1\tIntermediate/Lib/Engine.lib\tcc\n"
       "5\t8005\t1\tBin/Engine.dll\tcc\n"
       "0\t500\t1\ttable.json\tdd\n"
       "0\t7000\t1\tSource/Core/CMakeFiles/Core.dir/Deleted.cpp.obj\tee\n")


def _make_deps(map_deps: dict[str, list[str]], version: int = 4) -> bytes:
    """`.ninja_deps` 의 바이트(ninja `DepsLog::RecordDeps` 가 쓰는 꼴 — 경로 기록 뒤에 그 번호를 쓰는 의존 기록)."""
    data = b"# ninjadeps\n" + struct.pack("<i", version)
    map_index: dict[str, int] = {}
    for output, list_input in map_deps.items():
        for path in (output, *list_input):
            if path not in map_index:
                text = path.encode()
                text += b"\0" * (-len(text) % 4)
                data += struct.pack("<I", len(text) + 4) + text + struct.pack("<I", ~len(map_index) & 0xFFFFFFFF)
                map_index[path] = len(map_index)
        numbers = [map_index[output], 0, 0, *(map_index[path] for path in list_input)]
        data += struct.pack("<I", 0x80000000 | len(numbers) * 4) + struct.pack(f"<{len(numbers)}i", *numbers)
    return data


class SummaryTest(unittest.TestCase):
    def test_summary_counts_latest_record_of_current_outputs(self) -> None:
        summary = summarize_build(read_build_edges(LOG, TARGETS, BUILD))
        self.assertEqual(summary["totals"], {"compile": [5000, 2], "link": [8000, 1], "other": [500, 1]}, "다시 지은 기록이 이기고 지운 소스는 빠지며, 산출물이 둘인 링크는 한 번만 센다")
        self.assertEqual(summary["parts"], {"pch": [3000, 1], "unity": [0, 0], "test": [0, 0]})
        self.assertEqual(summary["compile_median"], 2500)
        self.assertEqual(summary["targets"], {"Core": 2000, "Engine": 3000})
        self.assertEqual(summary["units"], {"Engine/cmake_pch.cxx": 3000, "Core/A.cpp": 2000})
        self.assertEqual(summary["links"], {"Bin/Engine.dll": 8000}, "로그의 줄 차례와 상관없이 같은 산출물이 이름이다")

    def test_test_and_unity_units_are_counted_apart(self) -> None:
        list_output = [OBJECT_TEST, "Source/Core/CMakeFiles/Core.dir/Unity/unity_Test_Unit_0.cpp.obj", "Source/Core/CMakeFiles/Core.dir/Unity/unity_Source_Core_0.cpp.obj"]
        log = "".join(f"0\t{index * 1000 + 1000}\t1\t{output}\t{index}\n" for index, output in enumerate(list_output))
        parts = summarize_build(read_build_edges(log, "".join(f"{output}: CXX_COMPILER__Core\n" for output in list_output), BUILD))["parts"]
        self.assertEqual(parts, {"pch": [0, 0], "unity": [5000, 2], "test": [3000, 2]})

    def test_generator_steps_are_named_by_folder(self) -> None:
        """형식을 하나 더해 첫 산출물 이름이 바뀌어도 앞 측정과 같은 이름이다. 절대 경로는 빌드 폴더 기준이 된다."""
        list_output = [f"{BUILD.as_posix()}/Gen/{name}" for name in ("A.gen.cpp", "B.gen.cpp")] + [f"{BUILD.as_posix()}/Done.stamp"]
        log = "".join(f"0\t700\t1\t{output}\taa\n" for output in list_output) + "".join(f"0\t900\t1\t{output}\tbb\n" for output in ("CTestTestfile.cmake", "build.ninja", "a.cmake"))
        targets = "".join(f"{output}: CUSTOM_COMMAND\n" for output in [*list_output, "CTestTestfile.cmake", "build.ninja", "a.cmake"])
        self.assertEqual(summarize_build(read_build_edges(log, targets, BUILD))["others"], {"build.ninja": 900, "Gen/": 700})

    def test_history_compares_with_previous_commit_of_the_same_preset(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "build/P").mkdir(parents=True)
            ninja_log = root / "build/P/.ninja_log"
            summary_log = root / "build/P/Testing/Logs/verify.buildtime.log"
            ninja_log.write_text(LOG, encoding="utf-8")
            self.assertIn("앞 요약 없음", write_build_time(root, "P", "a", TARGETS))
            ninja_log.write_text(LOG + f"0\t6000\t3\t{OBJECT_A}\taa\n", encoding="utf-8")
            for attempt in range(2):   # 같은 커밋을 다시 지어도 견주는 상대는 앞 커밋이다
                line = write_build_time(root, "P", "b", TARGETS)
                self.assertIn("컴파일 9.0 초 (+4.0) 2 개 (+0)", line, f"{attempt}")
            text = summary_log.read_text(encoding="utf-8")
            self.assertIn("(+4.0)  Core/A.cpp", text)
            self.assertIn("[타깃 차이 상위]\n      +4.0  Core\n", text, "바뀌지 않은 타깃은 차이 목록에 없다")
            (root / "build/Q").mkdir()
            (root / "build/Q/.ninja_log").write_text(LOG, encoding="utf-8")
            self.assertIn("앞 요약 없음", write_build_time(root, "Q", "c", TARGETS), "프리셋끼리 견주지 않는다")


class FanoutTest(unittest.TestCase):
    ROOT = Path("C:/repo")
    EDGES = read_build_edges(f"0\t2000\t1\t{OBJECT_A}\taa\n0\t1000\t1\t{OBJECT_TEST}\tbb\n", f"{OBJECT_A}: CXX_COMPILER__Core\n{OBJECT_TEST}: CXX_COMPILER__Core\n", BUILD)

    def test_latest_deps_record_wins_and_cut_record_is_dropped(self) -> None:
        data = _make_deps({"a.obj": ["x.h"], "b.obj": ["x.h", "long_name.h"]})
        self.assertEqual(read_ninja_deps(data), {"a.obj": ["x.h"], "b.obj": ["x.h", "long_name.h"]})
        self.assertEqual(read_ninja_deps(data[:-4]), {"a.obj": ["x.h"]}, "짓는 도중의 반쯤 쓴 기록")
        rewritten = data + struct.pack("<I4i", 0x80000000 | 16, 0, 0, 0, 3)
        self.assertEqual(read_ninja_deps(rewritten)["a.obj"], ["long_name.h"])

    def test_unknown_deps_version_stops(self) -> None:
        for data in (_make_deps({}, version=5), b"# ninjadeps\n", b"something else"):
            with self.assertRaises(CommandError):
                read_ninja_deps(data)

    def test_header_counts_units_and_time(self) -> None:
        """한 헤더가 절대 · 상대 · 다른 대소문자로 적혀도 하나이고, 저장소의 도구 폴더와 시스템 헤더 · 헤더 아닌 입력은 빠진다."""
        deps = {OBJECT_A: ["C:/repo/Source/Core/X.h", "c:\\Repo\\Source\\Core\\Y.h", "Intermediate/Gen/G.h", "C:/repo/Tools/LLVM/stddef.h", "C:/SDK/windows.h", "C:/repo/Source/Core/A.cpp"],
                OBJECT_TEST: ["C:/repo/Source/Core/X.h", "C:/repo/build/P/Intermediate/Gen/G.h"], "gone.obj": ["C:/repo/Source/Core/X.h"]}
        headers = compute_header_fanout(deps, self.EDGES, self.ROOT, "P")
        self.assertEqual(headers, {"Source/Core/X.h": [2, 3000], "Source/Core/Y.h": [1, 2000], "build/P/Intermediate/Gen/G.h": [2, 3000]})

    def test_table_orders_by_commits_times_cost(self) -> None:
        commits = parse_header_commits("\0\n\nSource/Core/Y.h\nSource/Core/A.cpp\n\0\n\nSource/Core/Y.h\nSource/Core/X.h\n\0\n\nSource/Core/A.cpp\n\0\n")
        self.assertEqual(commits, [{"Source/Core/Y.h"}, {"Source/Core/Y.h", "Source/Core/X.h"}, set()], "파일이 없는 커밋(다른 폴더만 바꿈)은 세지 않는다")
        summary = {**summarize_build(self.EDGES), "headers": {"Source/Core/X.h": [2, 3000], "Source/Core/Y.h": [1, 2000]}}
        lines = format_fanout(summary, {"headers": {"Source/Core/X.h": [1, 1000]}}, commits)
        self.assertIn("90% 이상 1 · 50% 이상 2", lines[0])
        self.assertIn("커밋 3 개 가운데 그런 헤더를 고친 것 90% 1 · 50% 2", lines[1])
        self.assertTrue(lines[3].endswith("커밋   2  Source/Core/Y.h"), lines[3])
        self.assertIn("2 (+1) TU", lines[4])


class CommandTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.write_log(DEBUG_PRESET, LOG)

    def write_log(self, preset: str, log: str) -> None:
        build_folder = self.root / "build" / preset
        build_folder.mkdir(parents=True, exist_ok=True)
        (build_folder / ".ninja_log").write_text(log, encoding="utf-8")
        (build_folder / ".ninja_deps").write_bytes(_make_deps({OBJECT_A: [f"{self.root.as_posix()}/Source/Core/X.h"]}))

    def run_command(self, *arguments: str, head: str = "f" * 40) -> str:
        def answer_git(command: list[str], *, cwd: Path) -> str:
            return f"{head}\n" if command[0] == "rev-parse" else "\0\n\nSource/Core/X.h\n"

        output = io.StringIO()
        context = mock.Mock(root=self.root, main_root=self.root)
        command = BuildTimeCommand()
        parser = build_time.argparse.ArgumentParser()
        command.add_arguments(parser)
        with mock.patch.object(build_time, "read_ninja_targets", return_value=TARGETS), mock.patch.object(build_time, "run_git_or_raise", side_effect=answer_git), contextlib.redirect_stdout(output):
            self.assertEqual(command.run(context, parser.parse_args(arguments)), 0)
        return output.getvalue()

    def test_screen_is_short_and_file_has_everything(self) -> None:
        shown = self.run_command()
        self.assertIn(f"| {DEBUG_PRESET} |", shown)
        self.assertNotIn(RELEASE_PRESET, shown, "로그가 없는 프리셋은 뺀다")
        self.assertIn(f"이력에 견줄 앞 측정이 없다: {DEBUG_PRESET}", shown)
        self.assertNotIn("Core/A.cpp", shown)
        report = self.root / "build/build-time/build_time.md"
        self.assertTrue(shown.rstrip().endswith(report.as_posix()))
        text = report.read_text(encoding="utf-8")
        self.assertIn("Core/A.cpp", text)
        self.assertIn("Source/Core/X.h", text)
        self.assertFalse((self.root / "build/State").exists(), "이력을 만들지 않는다")

    def test_compares_with_history_and_given_references(self) -> None:
        write_build_time(self.root, DEBUG_PRESET, "a" * 40, TARGETS)
        self.run_command("--out", str(self.root / "first"))
        self.write_log(DEBUG_PRESET, LOG + f"0\t6000\t3\t{OBJECT_A}\taa\n")
        for arguments in ((), ("--against", "aaaa"), ("--against", str(self.root / "first"))):
            shown = self.run_command(*arguments, "--out", str(self.root / "second"))
            self.assertIn("2 / 9 (+4)", shown, f"{arguments}")
            self.assertIn("+4.0  타깃 Core", shown)
        shown = self.run_command("--measured", "aaaa", "--against", str(self.root / "second"), "--out", str(self.root / "third"))
        self.assertIn("-4.0  타깃 Core", shown, "지정한 두 측정")
        self.assertNotIn("headers", json.loads((self.root / "third" / f"{DEBUG_PRESET}.json").read_text(encoding="utf-8")), "이력에는 헤더가 없다")

    def test_unknown_reference_stops(self) -> None:
        for arguments in (("--against", "bbbb"), ("--measured", "bbbb"), (RELEASE_PRESET,)):
            with self.assertRaises(CommandError, msg=f"{arguments}"):
                self.run_command(*arguments)


if __name__ == "__main__":
    unittest.main()
