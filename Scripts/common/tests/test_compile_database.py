"""
compile_database 의 회귀 검사 — 역 포함 표 캐시, 갈라진 커밋 기준의 바뀐 파일, 워크트리 명령 고쳐 쓰기, 다른 플랫폼 폴더.

실행: python -X utf8 Scripts/common/tests/test_compile_database.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.compile_database import (BUILT_CXX_FOLDERS, added_files, changed_files, find_missing_forced_headers, make_include_index, read_other_platform_folders,  # noqa: E402
                                     rewrite_command)
from common.git import run_git_or_raise  # noqa: E402


def write(path: Path, text: str = "") -> Path:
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
            with mock.patch("common.compile_database.INCLUDE_CACHE_FORMAT", "test-next"):   # 꼴이 바뀌면 옛 목록을 믿지 않는다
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
            write(root / "Source/Core/Old.h")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "a"], cwd=root)
            run_git_or_raise(["checkout", "-q", "-b", "work"], cwd=root)
            write(root / "Source/Core/Mine.cpp")
            write(root / "Test/Unit/Core/TestMine.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "mine"], cwd=root)
            run_git_or_raise(["checkout", "-q", "base"], cwd=root)
            write(root / "Source/Core/Theirs.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "theirs"], cwd=root)
            run_git_or_raise(["checkout", "-q", "work"], cwd=root)
            write(root / "Source/Core/Old.h", "// 작업 트리\n")
            self.assertEqual(sorted(path.name for path in changed_files(root, "base")), ["Mine.cpp", "Old.h"])
            self.assertEqual(added_files(root, "base"), {"source/core/mine.cpp"})   # tidy 는 Source 만 본다
            self.assertEqual(sorted(path.name for path in changed_files(root, "base", BUILT_CXX_FOLDERS)), ["Mine.cpp", "Old.h", "TestMine.cpp"])
            self.assertEqual(added_files(root, "base", BUILT_CXX_FOLDERS), {"source/core/mine.cpp", "test/unit/core/testmine.cpp"})


class CommandTest(unittest.TestCase):
    def test_build_newer_than_the_tree_is_reported_before_running(self) -> None:
        """본 트리 빌드가 만든 층 pch 가 이 트리에 없는 헤더를 적으면(워크트리가 옛 커밋) TU 마다 지기 전에 그 헤더를 낸다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            write(tree_root / "Source/Core/Old.h")
            layer_pch = write(main_root / "build/X/Source/Core/pch/layer3/pch.h", '#include "Core/Old.h"\n#include "Core/Base/PassKey.h"\n#include <vector>\n')
            commands = [f"cl /FI{layer_pch.as_posix()} /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -TP"]
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), ["Source/Core/Base/PassKey.h", "Source/Engine/pch.h"])
            write(tree_root / "Source/Core/Base/PassKey.h")
            write(tree_root / "Source/Engine/pch.h")
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), [])

    def test_pch_headers_come_from_this_tree(self) -> None:
        """강제 포함한 cmake_pch.hxx 는 본 트리 헤더를 절대 경로로 적는다 — 그대로 두면 이 트리의 같은 헤더와 두 번 정의된다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            header = (main_root / "Source/Engine/pch.h").as_posix()
            pch = write(main_root / "build/X/cmake_pch.hxx", f'#pragma clang system_header\n#ifdef __cplusplus\n#include "{header}"\n#endif\n')
            command = rewrite_command(f"cl /Yucmake_pch.hxx /FI{pch.as_posix()} -c a.cpp", main_root, tree_root)
            self.assertEqual(command, f"cl /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -c a.cpp")

    def test_other_platform_folders_leave_out_the_host(self) -> None:
        self.assertNotIn("Windows", read_other_platform_folders(Path(__file__).resolve().parents[3]))


if __name__ == "__main__":
    unittest.main()
