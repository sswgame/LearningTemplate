"""
clang_tidy 의 TU 고르기 회귀 검사 — 짝 .cpp 가 없는 헤더는 그 헤더를 (헤더를 거쳐서라도) 포함하는 TU 로 돈다.

실행: python -X utf8 Test/Scripts/lint/test_tidy.py (CTest `Scripts.Tidy`). 임시 폴더만 쓴다.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.include_graph import IncludeClosure, read_database, split_unity_entry, validate_skipped  # noqa: E402
from common.file_store import ResultCache  # noqa: E402
from lint.tidy import SYSTEM_INCLUDE_PATTERN, find_compiler, load_database, make_cache_key, select_check_args, select_entries  # noqa: E402


class SelectCheckArgsTest(unittest.TestCase):
    def test_analyzer_is_dropped_only_for_oversized_changed_runs(self) -> None:
        self.assertEqual([], select_check_args(500, True, 500))
        self.assertEqual(["--checks=-clang-analyzer-*"], select_check_args(501, True, 500))
        self.assertEqual([], select_check_args(5889, False, 500))


class SelectEntriesTest(unittest.TestCase):
    def test_header_without_pair_runs_through_including_unit(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / "Source"
            (source / "Core").mkdir(parents=True)
            (source / "Core/Pair.h").write_text("#pragma once\n", encoding="utf-8")
            (source / "Core/Pair.cpp").write_text('#include "Core/Pair.h"\n', encoding="utf-8")
            (source / "Core/Lone.h").write_text("#pragma once\n", encoding="utf-8")
            (source / "Core/Middle.h").write_text('#include "Core/Lone.h"\n', encoding="utf-8")
            (source / "Core/User.cpp").write_text('#include "Core/Middle.h"\n', encoding="utf-8")
            (source / "Core/Orphan.h").write_text("#pragma once\n", encoding="utf-8")
            list_entry = [{"directory": temporary, "file": (source / name).resolve().as_posix(), "command": "cl"} for name in ("Core/Pair.cpp", "Core/User.cpp")]
            selected, skipped = select_entries(list_entry, [source / "Core/Pair.h", source / "Core/Lone.h", source / "Core/Orphan.h"], source)
            self.assertEqual(sorted(Path(entry["file"]).name for entry in selected), ["Pair.cpp", "User.cpp"])   # 짝 · 헤더를 거친 포함
            self.assertEqual([path.name for path in skipped], ["Orphan.h"])   # 포함하는 TU 가 없다


class ValidateSkippedTest(unittest.TestCase):
    """건너뛴 파일은 끝 줄에 세고, 새 파일이 건너뛰었거나 볼 파일이 있는데 TU 가 0 개면 진다."""

    def test_added_file_or_zero_units_fail_and_other_platform_folders_do_not(self) -> None:
        other = {"Linux", "Android"}
        lines, failed = validate_skipped("t", ["Source/Core/A.cpp", "Source/Core/Old.h"], ["Source/Core/Old.h"], 1, set(), other)
        self.assertFalse(failed)   # 있던 파일 건너뜀은 센다
        self.assertIn("건너뜀 1개(새 파일 0개)", lines[0])
        lines, failed = validate_skipped("t", ["Source/Core/A.cpp", "Source/Core/New.cpp"], ["Source/Core/New.cpp"], 1, {"source/core/new.cpp"}, other)
        self.assertTrue(failed)
        self.assertIn("Source/Core/New.cpp", lines[1])
        _, failed = validate_skipped("t", ["Source/Core/Linux/New.cpp"], ["Source/Core/Linux/New.cpp"], 0, {"source/core/linux/new.cpp"}, other)
        self.assertFalse(failed)   # 다른 플랫폼 폴더는 이 DB 에 없는 것이 맞다
        fixture = "Test/Integration/ReflectionParser/Fixtures/New.h"
        _, failed = validate_skipped("t", ["Source/Core/A.cpp", fixture], [fixture], 1, {fixture.lower()}, other)
        self.assertFalse(failed)   # 파서 사례는 컴파일하지 않고 파서에만 넣는다
        lines, failed = validate_skipped("t", ["Source/Core/Old.h"], ["Source/Core/Old.h"], 0, set(), other)
        self.assertTrue(failed)    # 볼 파일이 있는데 TU 0 개
        self.assertEqual(validate_skipped("t", [], [], 0, set(), other), ([], False))   # 바뀐 파일이 없으면 0 개가 맞다

    def test_unity_entry_to_source_entries(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            unity = Path(temporary) / "Unity" / "unity_0_cxx.cxx"
            unity.parent.mkdir()
            unity.write_text('#include "D:/a/Source/A.cpp"\n#include "D:/a/Source/B.cpp"\n', encoding="utf-8")
            windows_path = unity.as_posix().replace("/", "\\")
            entry = {"directory": temporary, "file": unity.as_posix(), "command": f"cl /Fox.obj -c -- {windows_path}"}
            self.assertEqual([(part["file"], part["command"]) for part in split_unity_entry(entry)],
                             [("D:/a/Source/A.cpp", "cl /Fox.obj -c -- D:\\a\\Source\\A.cpp"), ("D:/a/Source/B.cpp", "cl /Fox.obj -c -- D:\\a\\Source\\B.cpp")])
            plain = {"directory": temporary, "file": "D:/a/Source/A.cpp", "command": "cl -c -- A.cpp"}
            self.assertEqual(split_unity_entry(plain), [plain])

    def test_missing_database_stops(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            with self.assertRaises(RuntimeError):
                read_database(Path(temporary), "Preset")


class CacheKeyTest(unittest.TestCase):
    """결과 캐시 키 — 포함 닫힘(-I · /FI · 조건부 포함)의 내용이 바뀌면 키가 바뀌고, 닫힘 밖 파일은 키를 바꾸지 않는다."""

    def test_key_follows_include_closure(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, generated = root / "Source", root / "gen"
            (source / "Core").mkdir(parents=True)
            generated.mkdir()
            (source / "Core/A.cpp").write_text('#include "Core/B.h"\n#ifdef X\n#include <Gen.h>\n#endif\n', encoding="utf-8")
            (source / "Core/B.h").write_text("#pragma once\n#include <vector>\n", encoding="utf-8")
            (generated / "Gen.h").write_text("int g;\n", encoding="utf-8")
            (root / "Forced.h").write_text("#pragma once\n", encoding="utf-8")
            (source / "Core/Other.h").write_text("#pragma once\n", encoding="utf-8")
            entry = {"directory": temporary, "file": (source / "Core/A.cpp").as_posix(),
                     "command": f"clang-cl -I{source} -I{generated} /FI{root / 'Forced.h'} -c Core/A.cpp"}

            def key() -> str | None:
                return make_cache_key("base", entry, IncludeClosure(), ResultCache(root / "cache", root, root))

            first = key()
            self.assertIsNotNone(first)
            (source / "Core/Other.h").write_text("int changed;\n", encoding="utf-8")
            self.assertEqual(key(), first)   # 닫힘 밖
            for path in (source / "Core/B.h", generated / "Gen.h", root / "Forced.h"):
                path.write_text(path.read_text(encoding="utf-8") + "// changed\n", encoding="utf-8")
                changed = key()
                self.assertNotEqual(changed, first, path.name)   # 따옴표 · 조건부 꺾쇠 · 강제 포함
                first = changed
            (source / "Gen.h").write_text("int shadow;\n", encoding="utf-8")   # 앞 포함 폴더(-I Source)에 같은 이름 헤더가 새로 생긴다
            self.assertNotEqual(key(), first)
            (source / "Core/A.cpp").write_text('#include SW_HEADER\n', encoding="utf-8")
            self.assertIsNone(key())   # 매크로 포함은 캐시하지 않는다

    def test_main_and_worktree_with_same_content_give_same_key(self) -> None:
        """본 트리와 워크트리(가짜 루트 둘, 구분자 · 대소문자도 다르게)가 같은 내용이면 키가 같고, 캐시 출력은 읽는 트리 경로로 돌아온다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary) / "Main", Path(temporary) / "Main-wt"   # 워크트리 이름이 본 트리 이름으로 시작한다
            pch_dir = main_root / "build/Preset/pch"
            pch_dir.mkdir(parents=True)
            (pch_dir / "pch.h").write_text('#include "Core/B.h"\n', encoding="utf-8")
            (pch_dir / "cmake_pch.hxx").write_text(f'#pragma clang system_header\n#include "{(pch_dir / "pch.h").as_posix()}"\n', encoding="utf-8")
            for root in (main_root, tree_root):
                (root / "Source/Core").mkdir(parents=True)
                (root / "Source/Core/A.cpp").write_text('#include "Core/B.h"\n', encoding="utf-8")
                (root / "Source/Core/B.h").write_text("#pragma once\n", encoding="utf-8")
            database = main_root / "build/Preset/compile_commands.json"
            database.write_text(json.dumps([{"directory": str(main_root / "build/Preset"), "file": str(main_root / "Source/Core/A.cpp"),
                                             "command": f"{main_root / 'Tools/clang-cl.exe'} -I{main_root / 'Source'} /Yucmake_pch.hxx /FI{(pch_dir / 'cmake_pch.hxx').as_posix()} -c {main_root / 'Source/Core/A.cpp'}"}]),
                                encoding="utf-8")

            def key_and_entry(root: Path, spelled: Path) -> tuple[str | None, dict]:
                entry = load_database(main_root, root, "Preset")[0]
                return make_cache_key("base", entry, IncludeClosure(), ResultCache(main_root / "cache", spelled, main_root)), entry

            main_key, _ = key_and_entry(main_root, main_root)
            tree_key, tree_entry = key_and_entry(tree_root, Path(str(tree_root).upper()))
            self.assertIsNotNone(main_key)
            self.assertEqual(main_key, tree_key)
            self.assertIn(str(tree_root / "Source"), tree_entry["command"])
            (tree_root / "Source/Core/B.h").write_text("int changed;\n", encoding="utf-8")
            self.assertNotEqual(key_and_entry(tree_root, tree_root)[0], main_key)   # 워크트리 헤더 내용이 키에 든다

            cache_dir = Path(temporary) / "cache"
            ResultCache(cache_dir, main_root, main_root).write("k1", f"{main_root / 'Source/Core/A.cpp'}:1:1: warning: x [c]\n{pch_dir / 'pch.h'}")
            self.assertEqual(ResultCache(cache_dir, tree_root, main_root).read("k1"),f"{tree_root / 'Source/Core/A.cpp'}:1:1: warning: x [c]\n{pch_dir / 'pch.h'}")


class CacheHitTest(unittest.TestCase):
    """적중은 항목의 쓰기 시각을 올린다(`clean-dev-caches` 의 LRU 가 이 시각으로 지운다). 키 재료(컴파일러 · 시스템 포함)를 읽는 규칙도 본다."""

    def test_hit_touches_entry(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            cache_dir, tree = Path(temporary) / "cache", Path(temporary)
            cache = ResultCache(cache_dir, tree, tree)
            old = time.time() - 30 * 86400
            cache.write("aa1", "out")
            path = cache_dir / "aa" / "aa1.txt"
            os.utime(path, (old, old))
            self.assertEqual(cache.read("aa1"), "out")
            self.assertGreater(path.stat().st_mtime, old + 86400)

    def test_system_include_and_compiler_are_read_from_the_driver_output(self) -> None:
        line = ' "clang.exe" "-cc1" "-triple" "x86_64-pc-windows-msvc19.51.36260" "-internal-isystem" "C:\\VC\\14.51\\include" "-internal-externc-isystem" "/usr/include"'
        self.assertEqual(SYSTEM_INCLUDE_PATTERN.findall(line), ["x86_64-pc-windows-msvc19.51.36260", "C:\\VC\\14.51\\include", "/usr/include"])
        self.assertEqual(find_compiler({"command": '"C:/a b/clang-cl.exe" /c x.cpp'}), "C:/a b/clang-cl.exe")
        self.assertEqual(find_compiler({"command": "/usr/bin/clang++ -c x.cpp"}), "/usr/bin/clang++")


if __name__ == "__main__":
    unittest.main()
