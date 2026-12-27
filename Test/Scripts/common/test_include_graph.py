"""
컴파일 DB 와 include 관계(`common/include_graph.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_include_graph.py (CTest `Scripts.IncludeGraph`). 임시 폴더만 쓴다.
"""

from __future__ import annotations

import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.file_store import file_sha256, to_cache_key  # noqa: E402
from common.fixture_files import write_fixture_file as write  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.include_graph import (BUILT_CXX_FOLDERS, IncludeClosure, added_files, changed_files, expand_unity_entries,  # noqa: E402
                                  find_missing_forced_headers, make_include_index, read_other_platform_folders, rewrite_command)


# compile_database 의 회귀 검사 — 역 포함 표 캐시, 갈라진 커밋 기준의 바뀐 파일, 워크트리 명령 고쳐 쓰기, 다른 플랫폼 폴더.
def _write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class IncludeIndexCacheTest(unittest.TestCase):
    def test_cached_includes_are_read_again_only_when_time_or_size_changes(self) -> None:
        """역 포함 표 캐시는 시각 · 크기가 같은 파일을 다시 읽지 않고, 시각이 바뀌면 새 include 를 본다. 막 고친 파일은 캐시에 두지 않는다."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            cache_folder = root / "cache"
            (root / "Source").mkdir()
            header_a, header_b, source = root / "Source/A.h", root / "Source/B.h", root / "Source/C.cpp"
            header_a.write_text("", encoding="utf-8")
            header_b.write_text("", encoding="utf-8")
            source.write_text('#include "A.h"\n', encoding="utf-8")
            old_ns = time.time_ns() - 60 * 1_000_000_000
            os.utime(source, ns=(old_ns, old_ns))
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("A.h"), [source])
            # 크기 · 시각이 같으면 내용이 바뀌어도 캐시를 믿는다(ninja 와 같은 판정) — 캐시가 쓰였다는 증거다.
            source.write_text('#include "B.h"\n', encoding="utf-8")
            os.utime(source, ns=(old_ns, old_ns))
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("A.h"), [source])
            with mock.patch("common.include_graph.INCLUDE_CACHE_FORMAT", "test-next"):   # 꼴이 바뀌면 옛 목록을 믿지 않는다
                self.assertEqual(make_include_index(root, cache_folder).get_including_files("B.h"), [source])
            os.utime(source, ns=(old_ns + 1_000_000_000, old_ns + 1_000_000_000))
            index = make_include_index(root, cache_folder)
            self.assertEqual(index.get_including_files("A.h"), [])
            self.assertEqual(index.get_including_files("B.h"), [source])
            # 막 고친 파일(racy)은 시각을 적지 않아, 같은 크기 · 시각으로 또 고쳐도 다음 실행이 다시 읽는다.
            source.write_text('#include "A.h"\n', encoding="utf-8")
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("A.h"), [source])
            stat = source.stat()
            source.write_text('#include "B.h"\n', encoding="utf-8")
            os.utime(source, ns=(stat.st_atime_ns, stat.st_mtime_ns))
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("B.h"), [source])


class ChangedBaseTest(unittest.TestCase):
    def test_changes_count_from_the_merge_base_not_the_moved_base(self) -> None:
        """기준(main)이 갈래보다 앞서 가도 기준에만 들어온 파일은 고르지 않는다(남의 오류가 섞여 작업자가 "무관한 오류" 로 넘겼다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            git = ["-c", "user.name=t", "-c", "user.email=t@localhost", "-c", "core.autocrlf=false"]
            run_git_or_raise(["init", "-q", "-b", "base"], cwd=root)
            _write(root / "Source/Core/Old.h")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "a"], cwd=root)
            run_git_or_raise(["checkout", "-q", "-b", "work"], cwd=root)
            _write(root / "Source/Core/Mine.cpp")
            _write(root / "Test/Unit/Core/TestMine.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "mine"], cwd=root)
            run_git_or_raise(["checkout", "-q", "base"], cwd=root)
            _write(root / "Source/Core/Theirs.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "theirs"], cwd=root)
            run_git_or_raise(["checkout", "-q", "work"], cwd=root)
            _write(root / "Source/Core/Old.h", "// 작업 트리\n")
            self.assertEqual(sorted(path.name for path in changed_files(root, "base")), ["Mine.cpp", "Old.h"])
            self.assertEqual(added_files(root, "base"), {"source/core/mine.cpp"})   # tidy 는 Source 만 본다
            self.assertEqual(sorted(path.name for path in changed_files(root, "base", BUILT_CXX_FOLDERS)), ["Mine.cpp", "Old.h", "TestMine.cpp"])
            self.assertEqual(added_files(root, "base", BUILT_CXX_FOLDERS), {"source/core/mine.cpp", "test/unit/core/testmine.cpp"})


class CommandTest(unittest.TestCase):
    def test_build_newer_than_the_tree_is_reported_before_running(self) -> None:
        """본 트리 빌드가 만든 층 pch 가 이 트리에 없는 헤더를 적으면(워크트리가 옛 커밋) TU 마다 지기 전에 그 헤더를 낸다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            _write(tree_root / "Source/Core/Old.h")
            layer_pch = _write(main_root / "build/X/Source/Core/pch/layer3/pch.h", '#include "Core/Old.h"\n#include "Core/Base/PassKey.h"\n#include <vector>\n')
            commands = [f"cl /FI{layer_pch.as_posix()} /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -TP"]
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), ["Source/Core/Base/PassKey.h", "Source/Engine/pch.h"])
            _write(tree_root / "Source/Core/Base/PassKey.h")
            _write(tree_root / "Source/Engine/pch.h")
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), [])

    def test_pch_headers_come_from_this_tree(self) -> None:
        """강제 포함한 cmake_pch.hxx 는 본 트리 헤더를 절대 경로로 적는다 — 그대로 두면 이 트리의 같은 헤더와 두 번 정의된다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            header = (main_root / "Source/Engine/pch.h").as_posix()
            pch = _write(main_root / "build/X/cmake_pch.hxx", f'#pragma clang system_header\n#ifdef __cplusplus\n#include "{header}"\n#endif\n')
            command = rewrite_command(f"cl /Yucmake_pch.hxx /FI{pch.as_posix()} -c a.cpp", main_root, tree_root)
            self.assertEqual(command, f"cl /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -c a.cpp")

    def test_other_platform_folders_leave_out_the_host(self) -> None:
        self.assertNotIn("Windows", read_other_platform_folders(Path(__file__).resolve().parents[3]))


def _make_unity_database(root: Path) -> tuple[list[dict], Path, Path, Path]:
    """묶음 TU 하나(원본 둘)와 그 가운데 하나의 개별 항목이 든 DB. (항목, 묶음 파일, 원본 a, 원본 b)."""
    source_a, source_b = _write(root / "Source/Engine/A.cpp"), _write(root / "Source/Physics/B.cpp")
    unity = _write(root / "build/X/Source/CMakeFiles/E.dir/Unity/unity_0_cxx.cxx",
                   f'/* generated by CMake */\n#include "{source_a.as_posix()}"\n\n#include "{source_b.as_posix()}"\n')
    unity_native = str(unity).replace("/", "\\")
    list_entry = [
        {"directory": "d", "file": unity.as_posix(), "command": f"cl -DUNITY /FoUnity\\unity_0_cxx.cxx.obj -c -- {unity_native}", "output": "u.obj"},
        {"directory": "d", "file": source_b.as_posix().upper(), "command": f"cl -DSOLO -c -- {source_b}", "output": "b.obj"},
    ]
    return list_entry, unity, source_a, source_b


class ExpandUnityTest(unittest.TestCase):
    def test_unity_entries_expand_to_one_entry_per_source(self) -> None:
        """묶음 항목은 빠지고 원본마다 항목 하나다. 개별 항목이 있는 원본은 그 명령을 남기고, 나머지는 묶음 명령의 파일 자리만 원본으로 바꾼다."""
        with tempfile.TemporaryDirectory() as temporary:
            list_entry, unity, source_a, source_b = _make_unity_database(Path(temporary).resolve())
            list_expanded = expand_unity_entries(list_entry)
            self.assertEqual(sorted(entry["file"].lower() for entry in list_expanded), sorted([source_a.as_posix().lower(), source_b.as_posix().lower()]))
            map_command = {Path(entry["file"]).name.lower(): entry["command"] for entry in list_expanded}
            self.assertIn("-DSOLO", map_command["b.cpp"])
            native_a = source_a.as_posix().replace("/", "\\")
            self.assertTrue(map_command["a.cpp"].endswith(f"-- {native_a}"))
            self.assertIn("-DUNITY", map_command["a.cpp"])
            self.assertNotIn(unity.name, "".join(entry["file"] for entry in list_expanded))

    def test_missing_unity_file_stops(self) -> None:
        """묶음 파일이 없으면 그 묶음의 원본이 말없이 빠지므로 멈춘다."""
        with tempfile.TemporaryDirectory() as temporary:
            list_entry, unity, _, _ = _make_unity_database(Path(temporary).resolve())
            unity.unlink()
            with self.assertRaisesRegex(RuntimeError, "unity_0_cxx.cxx"):
                expand_unity_entries(list_entry)


# include_closure 의 회귀 검사: 찾는 차례(따옴표 · 꺾쇠), 전이 닫힘, 강제 포함, 매크로 포함, 내용 해시.
def _key(path: Path) -> str:
    return to_cache_key(str(path))


class IncludeClosureTest(unittest.TestCase):
    def test_follows_nested_includes_in_search_order(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            include = root / "include"
            source = write(root / "src/a.cpp", '#include "local.h"\n#include <shared.h>\n#include <system_only>\n')
            local = write(root / "src/local.h", '#  include "deep/x.h"\n')
            shadowed = write(include / "local.h")   # 따옴표 include 는 포함한 파일의 폴더가 먼저다
            deep = write(include / "deep/x.h", "#if 0\n#include \"cond.h\"\n#endif\n")
            conditional = write(include / "cond.h")
            shared = write(include / "shared.h")
            write(root / "src/shared.h")   # 꺾쇠 include 는 포함한 파일의 폴더를 보지 않는다
            closure = IncludeClosure()
            self.assertEqual(closure.collect_paths(source, [include]), {_key(source), _key(local), _key(deep), _key(conditional), _key(shared)})
            self.assertNotIn(_key(shadowed), closure.collect_paths(source, [include]))
            list_file = closure.collect(str(source), [], (_key(include),))
            self.assertEqual(list_file, sorted(list_file))
            self.assertEqual(dict(list_file)[_key(deep)], file_sha256(deep))

    def test_forced_include_adds_and_macro_include_returns_none(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pch = write(root / "pch.h", '#include "base.h"\n')
            base = write(root / "base.h")
            source = write(root / "a.cpp")
            closure = IncludeClosure()
            self.assertEqual({path for path, _ in closure.collect(str(source), [str(pch)], ())}, {_key(source), _key(pch), _key(base)})
            write(root / "b.cpp", "#include SOME_MACRO\n")
            self.assertIsNone(closure.collect_paths(root / "b.cpp", []))
            self.assertIsNone(closure.collect(str(source), [str(root / "b.cpp")], ()), "강제 포함의 닫힘이 열려 있으면 TU 도 열려 있다")


if __name__ == "__main__":
    unittest.main()
