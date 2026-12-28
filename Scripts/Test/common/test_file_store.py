"""
파일에 남기는 것(`common/file_store.py`)의 회귀 검사.

실행: python -X utf8 Scripts/Test/common/test_file_store.py (CTest `Scripts.FileStore`). 파일은 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import file_store, tool_download  # noqa: E402
from common.file_store import MANIFEST_ENTRY_LIMIT, FileDigestCache, ResultCache  # noqa: E402
from common.fixture_files import write_fixture_file as write  # noqa: E402
from common.host_platform import is_windows_host  # noqa: E402
from common.project_constants import DIR_BUILD_ENV, FILE_TOOLCHAIN_CONFIG  # noqa: E402
from generators.build_steps import drop_comments  # noqa: E402


# file_store 의 회귀 검사: 원자 교체가 원본 파일의 권한을 지키고, 툴체인 캐시 갱신(`update_toolchain_config`)이 갱신 잠금 안에서 읽고 쓴다.
class SharedFileUpdateTest(unittest.TestCase):
    @unittest.skipIf(is_windows_host(), "Windows 의 권한은 읽기 전용 비트뿐이다")
    def test_replace_keeps_the_original_mode(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "hook.sh"
            path.write_text("old\n", encoding="utf-8")
            path.chmod(0o755)
            file_store.replace_text_atomically(path, "new\n")
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o755)
            fresh = Path(folder) / "fresh.json"
            file_store.replace_text_atomically(fresh, "{}\n")
            self.assertEqual(stat.S_IMODE(fresh.stat().st_mode), file_store.NEW_FILE_MODE)

    def test_replace_writes_the_requested_line_ending(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.txt"
            file_store.replace_text_atomically(path, "a\nb\n")
            self.assertEqual(path.read_bytes(), b"a\nb\n")
            file_store.replace_text_atomically(path, "a\nb\n", newline="\r\n")
            self.assertEqual(path.read_bytes(), b"a\r\nb\r\n")

    def test_toolchain_config_update_waits_for_the_update_lock(self) -> None:
        """다른 프로세스가 갱신 잠금을 쥔 동안에는 쓰지 않는다 — 잠금 없이 읽고 쓰면 나란히 도는 setup 이 서로의 키를 지운다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            config_file = root / DIR_BUILD_ENV / FILE_TOOLCHAIN_CONFIG
            config_file.parent.mkdir(parents=True)
            config_file.write_text(json.dumps({"kept": 1}), encoding="utf-8")
            with mock.patch.object(tool_download, "get_project_root", return_value=root), \
                    mock.patch.object(file_store, "LOCK_TIMEOUT_SECONDS", 0.2):
                with file_store.lock_shared_file(config_file):
                    with self.assertRaises(TimeoutError):
                        tool_download.update_toolchain_config("added", "x")
                self.assertEqual(json.loads(config_file.read_text(encoding="utf-8")), {"kept": 1})
                tool_download.update_toolchain_config("added", 2)
            self.assertEqual(json.loads(config_file.read_text(encoding="utf-8")), {"kept": 1, "added": 2})

    def test_lock_files_stay_bounded_across_many_targets(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(tempfile, "gettempdir", return_value=folder):
            for index in range(600):
                with file_store.lock_shared_file(Path(folder) / f"{index}.json"):
                    pass
            self.assertLessEqual(len(list(Path(folder).glob("sw-shared-*.lock"))), 256)


# result_cache 의 회귀 검사 — 의존 목록 항목의 적중 · 무효화와 트리 사이 경로 자리표시자.
class DependencyEntryTest(unittest.TestCase):
    def test_hit_needs_every_read_file_unchanged_and_the_same_key(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            source, header = write(root / "Source/A.cpp", "a"), write(root / "Source/A.h", "h")

            def make_cache() -> ResultCache:
                return ResultCache(root / "cache", root, root)   # 실행마다 새 객체 — 해시를 다시 잰다

            key = make_cache().make_key("tool", "cl /c", str(source))
            self.assertFalse(make_cache().is_passed(key))
            make_cache().record_passed(key, [str(source), str(header)])
            self.assertTrue(make_cache().is_passed(key))
            self.assertFalse(make_cache().is_passed(make_cache().make_key("tool", "cl /c /DX", str(source))))   # 명령이 다르다
            write(header, "changed")
            self.assertFalse(make_cache().is_passed(key))
            make_cache().record_passed(key, [str(source), str(header)])
            write(header, "h")
            self.assertTrue(make_cache().is_passed(key))   # 옛 내용의 목록도 남아 있다(트리 몇 개가 번갈아 온다)
            for index in range(MANIFEST_ENTRY_LIMIT):
                write(header, f"v{index}")
                make_cache().record_passed(key, [str(source), str(header)])
            write(header, "h")
            self.assertFalse(make_cache().is_passed(key))   # 목록은 `MANIFEST_ENTRY_LIMIT` 개까지
            header.unlink()
            make_cache().record_passed(key, [str(source), str(header)])   # 사라진 파일이 든 목록은 적지 않는다
            self.assertFalse(make_cache().is_passed(key))

    def test_shared_files_live_in_one_set_and_still_invalidate(self) -> None:
        """PCH 헤더처럼 여러 항목이 같이 읽는 파일은 묶음 파일 하나에 두지만, 그 파일이 바뀌면 묶음을 가리키는 모든 항목이 빗나간다."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            first, second, shared = write(root / "Source/A.cpp", "a"), write(root / "Source/B.cpp", "b"), write(root / "Source/pch.h", "p")
            cache = ResultCache(root / "cache", root, root)
            for source in (first, second):
                cache.record_passed(cache.make_key("tool", str(source)), [str(source)], [str(shared)])
            self.assertEqual(len(list((root / "cache").rglob("*.set.json"))), 1)
            self.assertTrue(all(ResultCache(root / "cache", root, root).is_passed(cache.make_key("tool", str(source))) for source in (first, second)))
            write(shared, "changed")
            fresh = ResultCache(root / "cache", root, root)
            self.assertFalse(any(fresh.is_passed(cache.make_key("tool", str(source))) for source in (first, second)))
            for path in (root / "cache").rglob("*.set.json"):
                path.unlink()
            write(shared, "p")
            self.assertFalse(ResultCache(root / "cache", root, root).is_passed(cache.make_key("tool", str(first))))   # 묶음이 정리로 지워지면 빗나간다

    def test_worktree_with_same_content_hits_the_main_tree_entry(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "Main", Path(temporary).resolve() / "Main-wt"
            tool = write(main_root / "Tools/cl.exe", "tool")
            for root in (main_root, tree_root):
                write(root / "Source/A.cpp", '#include "A.h"')
                write(root / "Source/A.h", "h")
            main, tree = ResultCache(main_root / "cache", main_root, main_root), ResultCache(main_root / "cache", tree_root, main_root)

            def key(cache: ResultCache, root: Path) -> str:
                return cache.make_key(str(tool), f"cl -I{root / 'Source'}", str(root / "Source/A.cpp"))

            self.assertEqual(key(main, main_root), key(tree, tree_root))
            main.record_passed(key(main, main_root), [str(main_root / "Source/A.cpp"), str(main_root / "Source/A.h"), str(tool)])
            self.assertTrue(tree.is_passed(key(tree, tree_root)))
            write(tree_root / "Source/A.h", "worktree change")
            self.assertFalse(ResultCache(main_root / "cache", tree_root, main_root).is_passed(key(tree, tree_root)))

    def test_carried_build_copy_hits_the_main_tree_entry(self) -> None:
        """고정한 트리의 생성 헤더 사본(`set_carried`)은 본 트리 build 의 것과 같은 자리표시자다 — 고정한 트리와 본 트리의 tidy 가 결과를 나눈다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            main, tree = ResultCache(main_root / "cache", main_root, main_root), ResultCache(main_root / "cache", tree_root, main_root)
            tree.set_carried(["build/X/Generated"])
            key = lambda cache, root: cache.make_key(f"cl -I{root / 'Source'} -I{root / 'build/X/Generated'} /FI{(root / 'build/X/Generated/A.gen.h').as_posix()}")
            self.assertEqual(key(tree, tree_root), key(main, main_root))
            self.assertNotEqual(tree.make_key(f"-I{tree_root / 'build/X/Other'}"), main.make_key(f"-I{main_root / 'build/X/Other'}"), "사본이 아닌 곳은 그대로다")

    def test_run_specific_folder_is_written_as_its_placeholder(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            keys = []
            for name in ("sw-temporary-1", "sw-temporary-2"):
                cache = ResultCache(root / "cache", root / "tree", root / "tree")
                cache.set_root("<SW_TEMPORARY>", root / name)
                keys.append(cache.make_key("cl", f"-I{root / name / 'gen'}"))
            self.assertEqual(keys[0], keys[1])


# FileDigestCache 회귀 검사 — 캐시가 있든 없든 같은 지문이고, 바뀐 파일만 다시 읽으며, 캐시에 지운 파일의 줄이 남지 않는다.
class FileDigestCacheTest(unittest.TestCase):
    def test_cached_digest_matches_fresh_and_reads_only_changed_files(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "a.h").write_bytes(b"int a;\r\n")
            (root / "b.h").write_bytes(b"int b;\n")
            cache_path = root / "cache" / "digest.json"
            first = FileDigestCache(cache_path)
            digest = first.tree_digest(root, ["a.h", "b.h"])
            first.save()

            # CRLF 와 LF 는 같은 지문이다(체크아웃마다 다른 줄 끝).
            (root / "a.h").write_bytes(b"int a;\n")
            os.utime(root / "a.h", ns=(1, 1))
            self.assertEqual(FileDigestCache(root / "none.json").tree_digest(root, ["a.h", "b.h"]), digest)

            (root / "b.h").write_bytes(b"int c;\n")
            os.utime(root / "b.h", ns=(2, 2))
            second = FileDigestCache(cache_path)
            list_read: list[Path] = []
            original = Path.read_bytes

            def record_read(path: Path) -> bytes:
                list_read.append(path)
                return original(path)

            with mock.patch.object(Path, "read_bytes", record_read):
                changed = second.tree_digest(root, ["a.h", "b.h"])
            self.assertNotEqual(changed, digest)
            self.assertEqual(changed, FileDigestCache(root / "none2.json").tree_digest(root, ["a.h", "b.h"]))
            self.assertEqual(sorted(path.name for path in list_read), ["a.h", "b.h"])   # 둘 다 mtime 이 바뀌었다

            second.save()
            third = FileDigestCache(cache_path)
            with mock.patch.object(Path, "read_bytes", record_read):
                list_read.clear()
                third.tree_digest(root, ["b.h"])
            self.assertEqual(list_read, [])   # 안 바뀐 파일은 읽지 않는다
            third.save()
            self.assertEqual(set(json.loads(cache_path.read_text(encoding="utf-8"))["files"]), {"b.h"})   # 지운 a.h 의 줄은 남지 않는다

    def test_cache_of_another_transform_is_not_trusted(self) -> None:
        """지문을 정하는 코드가 다르면(변환을 다른 파일이 정의했다) 시각 · 크기가 같아도 캐시의 지문을 쓰지 않는다 — 판 번호를 손으로 올리지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "a.h").write_bytes(b"int a; // note\n")
            cache_path = root / "digest.json"
            plain = FileDigestCache(cache_path)
            plain_digest = plain.file_digest(root / "a.h", "a.h")
            plain.save()
            self.assertEqual(FileDigestCache(cache_path, drop_comments).file_digest(root / "a.h", "a.h"), FileDigestCache(root / "none.json", drop_comments).file_digest(root / "a.h", "a.h"))
            self.assertNotEqual(FileDigestCache(cache_path, drop_comments).file_digest(root / "a.h", "a.h"), plain_digest)
            # 변환이 부르는 다른 모듈(cpp_text)의 파일도 판에 든다 — 그 모듈만 고쳐도 옛 지문을 버린다.
            list_read: list[str] = []
            original = Path.read_bytes

            def record_read(path: Path) -> bytes:
                list_read.append(path.name)
                return original(path)

            with mock.patch.object(Path, "read_bytes", record_read):
                file_store.hash_digest_code(drop_comments)
            self.assertLessEqual({"build_steps.py", "cpp_text.py", "file_store.py"}, set(list_read))
            with self.assertRaises(AttributeError):
                FileDigestCache(cache_path, bytes.lower)   # 코드가 없는 변환은 받지 않는다

    def test_engine_abi_digest_ignores_only_comments(self) -> None:
        code = b"#pragma once\nstruct A\n{\n    int _count{ 1'000 };\n    const char* _url{ \"http://a/*b*/\" };\n    const char* _raw{ R\"x( // )x\" };\n    char _quote{ '\\'' };\n};\n"
        commented = b"// head\n#pragma once\nstruct A // why\n{\n\n    int _count{ 1'000 }; ///< one\n    /* block\n       two */\n    const char* _url{ \"http://a/*b*/\" };\n    const char* _raw{ R\"x( // )x\" };\n    char _quote{ '\\'' }; // it's\n};\n"
        self.assertEqual(drop_comments(code), drop_comments(commented))
        for before, after in ((b"1'000", b"1'001"), (b"http://a", b"http://c"), (b"( // )", b"( /* )"), (b"_quote", b"_mark")):
            self.assertNotEqual(drop_comments(code), drop_comments(code.replace(before, after)))


if __name__ == "__main__":
    unittest.main()
