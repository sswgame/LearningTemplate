"""
clean-dev-caches 회귀 검사 — 나이 · 크기 상한(오래된 것부터), 연 파일 건너뛰기, 비게 된 폴더 지우기, DDC 층의 옛 항목 폴더만 지우고 모르는 폴더는 남기기, --dry-run, 정책 칸 검사.
저장소 표가 엔진 버킷 열거 · 결과 캐시 폴더와 맞는지도 본다(어긋나면 새 버킷 폴더가 "버킷 아님" 으로 지워진다).

실행: python -X utf8 Scripts/verify/preflight/tests/test_clean_dev_caches.py. 임시 폴더만 쓴다(저장소 파일은 읽기만).
"""

from __future__ import annotations

import os
import re
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from common.config_file import ConfigError, require_table  # noqa: E402
from verify.preflight.clean_dev_caches import BYTES_PER_GIGABYTE, DEV_CONFIG_PATH, EvictionPolicy, evict_caches, evict_folder  # noqa: E402
from common.project_constants import DIR_CACHE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.script_read_keys import DevConfigSection, ScriptMember  # noqa: E402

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

        with mock.patch("verify.preflight.clean_dev_caches.os.remove", side_effect=remove):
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
        from common.compile_database import INCLUDE_INDEX_CACHE_DIR
        from verify.tidy.tidy import CACHE_DIR as TIDY_CACHE_DIR
        from verify.preflight.shader_syntax_check import CACHE_DIR as SHADER_SYNTAX_CACHE_DIR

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


if __name__ == "__main__":
    unittest.main()
