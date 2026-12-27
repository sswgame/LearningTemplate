"""
Test/Scripts/environment_setup/test_workspace_care.py

작업 폴더를 돌보는 명령(`workspace_care.py`) 검사 — clangd 컴파일 DB, 개발 캐시 정리, git 잠금 찾기.

실행: python -X utf8 Test/Scripts/environment_setup/test_workspace_care.py (CTest `Scripts.WorkspaceCare`).
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
import re
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError, require_table  # noqa: E402
from common.key_tables import DevConfigSection, ScriptMember  # noqa: E402
from common.project_constants import DIR_CACHE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.script_command import CommandError, ScriptContext  # noqa: E402
from environment_setup import workspace_care  # noqa: E402
from environment_setup.workspace_care import (BYTES_PER_GIGABYTE, ClangdDbCommand, DEV_CONFIG_PATH, EvictionPolicy, MIN_AGE_SECONDS, describe_lock, evict_caches,
                                              evict_folder, find_missing_sources, list_lock_files)  # noqa: E402


# ------------------------------------------------------------------------------
# clangd-db 검사: 프리셋 DB 의 유니티 묶음을 펼쳐 build/compile_commands.json 에 원자 교체로 쓰고, 같으면 쓰지 않으며, 빈 프리셋은 거절한다.
# ------------------------------------------------------------------------------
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
        with mock.patch("common.script_command.get_main_working_tree", return_value=root), \
                mock.patch.object(workspace_care, "read_other_platform_folders", return_value={"Android"}), contextlib.redirect_stdout(output):
            ClangdDbCommand().run(ScriptContext(root), argparse.Namespace(preset=preset))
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
            with mock.patch.object(workspace_care, "read_other_platform_folders", return_value={"Android"}):
                list_missing = find_missing_sources(root, [{"file": str(source_a)}])
            self.assertEqual(list_missing, ["Source/Engine/B.cpp", "Source/Engine/Missing.cpp"])


# ------------------------------------------------------------------------------
# clean-dev-caches 회귀 검사 — 나이 · 크기 상한(오래된 것부터), 연 파일 건너뛰기, 비게 된 폴더 지우기, DDC 층의 옛 항목 폴더만 지우고 모르는 폴더는 남기기, --dry-run, 정책 칸 검사.
# 저장소 표가 엔진 버킷 열거 · 결과 캐시 폴더와 맞는지도 본다(어긋나면 새 버킷 폴더가 "버킷 아님" 으로 지워진다).
# ------------------------------------------------------------------------------
REPOSITORY_ROOT = get_project_root()
DAY = 86400
LAYER_LIST = ScriptMember.DerivedDataSettings._listLayer
LayerField = ScriptMember.DerivedDataLayerSettings


def _write_file(path: Path, size: int, age_days: float, now: float) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"x" * size)
    stamp = now - age_days * DAY
    os.utime(path, (stamp, stamp))
    return path


def _make_config(age_days: int = 7, max_size_gb: int = 1) -> dict:
    policy = {"_unusedFileAgeDays": age_days, "_maxSizeGB": max_size_gb}
    return {
        "_cacheEviction": {"_listDerivedDataBucket": [{"_name": "Cook", **policy}], "_listCacheFolder": [{"_name": "TidyCache", **policy}]},
        DevConfigSection._derivedData: {LAYER_LIST: [
            {LayerField._name: "Local", LayerField._root: "DDC", LayerField._rootEnvironment: "", LayerField._access: "ReadWrite"},
            {LayerField._name: "Shared", LayerField._root: "", LayerField._rootEnvironment: "SW_TEST_SHARED", LayerField._access: "ReadOnly"},
        ]},
    }


class EvictFolderTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.addCleanup(self._folder.cleanup)
        self.root = Path(self._folder.name) / "Bucket"
        self.now = time.time()

    def test_age_then_size_limit_remove_oldest_first(self) -> None:
        expired = _write_file(self.root / "aa" / "expired", 10, 10, self.now)
        old = _write_file(self.root / "bb" / "old", 10, 3, self.now)
        recent = _write_file(self.root / "cc" / "recent", 10, 2, self.now)
        new = _write_file(self.root / "cc" / "new", 10, 0, self.now)
        result = evict_folder(self.root, EvictionPolicy(7, 20), self.now, dry_run=False)
        self.assertEqual((result.removed_files, result.removed_bytes, result.kept_bytes), (2, 20, 20))   # 나이로 하나, 상한으로 가장 오래된 하나
        self.assertFalse(expired.exists() or old.exists())
        self.assertTrue(recent.exists() and new.exists())
        self.assertFalse((self.root / "aa").exists() or (self.root / "bb").exists())   # 비게 된 폴더도 지운다
        self.assertTrue(self.root.is_dir())   # 정리하는 폴더 자신은 남긴다

    def test_open_file_is_skipped(self) -> None:
        busy = _write_file(self.root / "aa" / "busy", 10, 30, self.now)
        free = _write_file(self.root / "aa" / "free", 10, 30, self.now)
        real_remove = os.remove

        def remove(path: str) -> None:
            if Path(path) == busy:
                raise PermissionError(32, "다른 프로세스가 연 파일")
            real_remove(path)

        with mock.patch("environment_setup.workspace_care.os.remove", side_effect=remove):
            result = evict_folder(self.root, EvictionPolicy(7, BYTES_PER_GIGABYTE), self.now, dry_run=False)
        self.assertEqual((result.removed_files, result.skipped_files, result.kept_bytes), (1, 1, 10))
        self.assertTrue(busy.exists())
        self.assertFalse(free.exists())
        self.assertTrue((self.root / "aa").is_dir())   # 남은 파일이 있으면 폴더도 남는다

    def test_dry_run_counts_without_removing(self) -> None:
        expired = _write_file(self.root / "aa" / "expired", 10, 10, self.now)
        result = evict_folder(self.root, EvictionPolicy(7, BYTES_PER_GIGABYTE), self.now, dry_run=True)
        self.assertEqual((result.removed_files, result.removed_bytes), (1, 10))
        self.assertTrue(expired.exists())

    def test_empty_subfolder_is_removed(self) -> None:
        (self.root / "aa" / "deep").mkdir(parents=True)
        _write_file(self.root / "bb" / "kept", 10, 0, self.now)
        evict_folder(self.root, EvictionPolicy(7, BYTES_PER_GIGABYTE), self.now, dry_run=False)
        self.assertFalse((self.root / "aa").exists())
        self.assertTrue((self.root / "bb" / "kept").exists())


class EvictCachesTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.addCleanup(self._folder.cleanup)
        self.derived = Path(self._folder.name) / DIR_CACHE
        self.shared = Path(self._folder.name) / "Shared"
        self.now = time.time()

    def test_buckets_foreign_folders_and_cache_folders(self) -> None:
        bucket_old = _write_file(self.derived / "DDC" / "Cook" / "ab" / "old", 10, 30, self.now)
        bucket_new = _write_file(self.derived / "DDC" / "Cook" / "ab" / "new", 10, 0, self.now)
        foreign = _write_file(self.derived / "DDC" / "ab" / "legacy", 10, 0, self.now)   # 버킷이 없던 때의 배치 — 나이와 상관없이 지운다
        loose = _write_file(self.derived / "DDC" / "note.txt", 10, 30, self.now)   # 층 루트의 파일은 건드리지 않는다
        tidy_old = _write_file(self.derived / "TidyCache" / "aa" / "aa1.txt", 10, 30, self.now)
        shared_old = _write_file(self.shared / "Cook" / "ab" / "old", 10, 30, self.now)   # 읽기 전용 층
        result = evict_caches(_make_config(), self.derived, self.now, dry_run=False, environment={"SW_TEST_SHARED": str(self.shared)})
        self.assertEqual(result.removed_files, 3)
        self.assertFalse(bucket_old.exists() or foreign.exists() or tidy_old.exists())
        self.assertFalse((self.derived / "DDC" / "ab").exists())
        self.assertTrue(bucket_new.exists() and loose.exists() and shared_old.exists())

    def test_writable_environment_layer_is_evicted_only_when_set(self) -> None:
        config = _make_config()
        config[DevConfigSection._derivedData][LAYER_LIST][1][LayerField._access] = "ReadWrite"
        shared_old = _write_file(self.shared / "Cook" / "ab" / "old", 10, 30, self.now)
        evict_caches(config, self.derived, self.now, dry_run=False, environment={})
        self.assertTrue(shared_old.exists())   # 변수가 없으면 그 층은 없다
        evict_caches(config, self.derived, self.now, dry_run=False, environment={"SW_TEST_SHARED": str(self.shared)})
        self.assertFalse(shared_old.exists())

    def test_unknown_folders_in_a_layer_root_are_kept(self) -> None:
        """층 루트의 모르는 폴더는 지우지 않는다 — 통째로 지우는 것은 파생물 폴더 아래 층의 옛 항목 폴더(키 앞 두 글자) 모양뿐이다.
        환경 변수 층은 사람이 고른 폴더라 버킷 밖은 모양이 맞아도 남긴다."""
        config = _make_config()
        config[DevConfigSection._derivedData][LAYER_LIST][1][LayerField._access] = "ReadWrite"
        project = _write_file(self.derived / "DDC" / "Projects" / "notes.txt", 10, 30, self.now)
        upper = _write_file(self.derived / "DDC" / "EF" / "legacy", 10, 30, self.now)   # 키 폴더는 소문자다
        shared_two = _write_file(self.shared / "cd" / "mine", 10, 30, self.now)
        shared_other = _write_file(self.shared / "Photos" / "a.jpg", 10, 30, self.now)
        legacy = _write_file(self.derived / "DDC" / "ab" / "legacy", 10, 30, self.now)
        result = evict_caches(config, self.derived, self.now, dry_run=False, environment={"SW_TEST_SHARED": str(self.shared)})
        self.assertTrue(project.exists() and upper.exists() and shared_two.exists() and shared_other.exists())
        self.assertFalse(legacy.exists())
        self.assertEqual(sorted(Path(path).name for path in result.kept_foreign), ["EF", "Photos", "Projects", "cd"])

    def test_bad_policy_stops(self) -> None:
        with self.assertRaises(ConfigError):
            evict_caches(_make_config(age_days=0), self.derived, self.now, dry_run=True, environment={})
        config = _make_config()
        del config["_cacheEviction"]["_listCacheFolder"]
        with self.assertRaises(ConfigError):
            evict_caches(config, self.derived, self.now, dry_run=True, environment={})


class RepositoryTableTest(unittest.TestCase):
    """저장소 DevConfig 의 표가 엔진 버킷 열거 · 결과 캐시 폴더 상수와 같은지."""

    def test_table_matches_engine_buckets_and_result_caches(self) -> None:
        from common.include_graph import INCLUDE_INDEX_CACHE_DIR
        from lint.tidy import CACHE_DIR as TIDY_CACHE_DIR
        from lint.shader_syntax_check import CACHE_DIR as SHADER_SYNTAX_CACHE_DIR

        section = require_table(REPOSITORY_ROOT / DEV_CONFIG_PATH)["_cacheEviction"]
        header = (REPOSITORY_ROOT / "Source/Engine/Data/Asset/Cook/CookRecord.h").read_text(encoding="utf-8")
        body = re.search(r"enum class DerivedDataBucket\b[^{]*\{(.*?)\}", header, re.S)
        self.assertIsNotNone(body)
        list_engine = [name for name in re.findall(r"^\s*(\w+),", body.group(1), re.M) if name != "Count"]
        self.assertEqual(sorted(entry["_name"] for entry in section["_listDerivedDataBucket"]), sorted(list_engine))
        list_cache = [entry["_name"] for entry in section["_listCacheFolder"]]
        for cache_dir in (TIDY_CACHE_DIR, SHADER_SYNTAX_CACHE_DIR, INCLUDE_INDEX_CACHE_DIR):
            self.assertEqual(cache_dir.parent, Path(DIR_CACHE))
            self.assertIn(cache_dir.name, list_cache)


# ------------------------------------------------------------------------------
# find-git-locks 회귀 검사 — 빈 · 닫힌 · 오래된 잠금만 찌꺼기이고, 열린 것 · 갓 만든 것 · 내용이 든 것은 지우지 않는다.
# ------------------------------------------------------------------------------
class GitLocksTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.addCleanup(self._folder.cleanup)
        self._git = Path(self._folder.name)
        self._lock = self._git / "worktrees" / "w" / "index.lock"
        self._lock.parent.mkdir(parents=True)
        self._lock.touch()
        self._later = self._lock.stat().st_mtime + MIN_AGE_SECONDS + 1

    def test_every_git_folder_is_listed(self) -> None:
        (self._git / "HEAD.lock").touch()
        (self._git / "index").touch()
        self.assertEqual(list_lock_files(self._git), [self._git / "HEAD.lock", self._lock])

    def test_only_empty_closed_old_locks_are_leftover(self) -> None:
        self.assertTrue(describe_lock(self._lock, self._later)[0])
        self.assertFalse(describe_lock(self._lock, self._later - MIN_AGE_SECONDS)[0])
        with self._lock.open("rb"):
            self.assertFalse(describe_lock(self._lock, self._later)[0])
        self._lock.write_bytes(b"DIRC")
        self.assertFalse(describe_lock(self._lock, self._later + MIN_AGE_SECONDS)[0])


if __name__ == "__main__":
    unittest.main()
