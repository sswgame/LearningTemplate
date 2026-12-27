"""
에셋 정체성 커밋 훅(`asset_guid.find_staged_asset_guid_problems`)의 읽기 한도 — 에셋을 옮긴 스테이지에서 그 에셋을 `guid:` 로 가리키는 파일(씬 · 프리팹)을 열지 않는다.
GUID 겹침은 정체성 색인(`_open_index_identities`) 요약으로 판정하고, 겹침이 있을 때만 사실을 읽어 겹친 파일 이름을 낸다.

실행: python -X utf8 Test/Scripts/lint/test_asset_identity_reads.py. 임시 폴더에 git 저장소를 짓는다.
"""

from __future__ import annotations

import builtins
import io
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import IO, Any

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from assets.asset_guid import RULES_PATH, find_staged_asset_guid_problems, make_meta_text  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.project_constants import DIR_CACHE, DIR_STATE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from lint.lint import list_blob_reads  # noqa: E402
from common.repo_index import LintScope, clear_read_cache  # noqa: E402
from lint.rule_tables import TABLE_FOLDER  # noqa: E402

MOVED_GUID = "0123456789abcdef0011223344556677"
OTHER_GUID = "fedcba98765432100011223344556677"


def _write_asset(root: Path, path: str, text: str, guid: str) -> None:
    write_fixture_file(root / path, text)
    write_fixture_file(root / f"{path}.meta", make_meta_text(path, guid))


def _make_repository(root: Path) -> None:
    """옮길 애니 그래프 하나와 그것을 GUID 로 가리키는 씬 · 프리팹, 그리고 커밋."""
    run_fixture_git(root, "init", "-q")
    write_fixture_file(root / RULES_PATH, (get_project_root() / RULES_PATH).read_text(encoding="utf-8"))
    _write_asset(root, "Content/common/resource/data/anim/hero.animgraph.xml", "<AnimGraph/>\n", MOVED_GUID)
    _write_asset(root, "Content/common/resource/prefabs/hero.prefab.xml", f'<Prefab _animGraph="guid:{MOVED_GUID}"/>\n', OTHER_GUID)
    for index in range(3):
        _write_asset(root, f"Content/game/hub/resource/p/maps/m{index}.scene.xml", f'<Scene _animGraph="guid:{MOVED_GUID}"/>\n', f"{index + 1:031x}a")
    run_fixture_git(root, "add", "-A")
    run_fixture_git(root, "commit", "-q", "-m", "t")


def _count_reads(root: Path, scope: LintScope) -> tuple[list[str] | None, list[str]]:
    """판정과, 판정이 연 저장소 파일 · 읽은 인덱스 블롭(`lint.find_read_bound_problems` 와 같은 셈, 규칙 표 · 사실 캐시는 빼고)."""
    resolved_root = root.resolve()
    list_opened: list[str] = []
    original_open, original_run = io.open, subprocess.run

    def counting_open(file: Any, *args: Any, **kwargs: Any) -> IO[Any]:   # io.open 과 같은 인자
        if isinstance(file, (str, Path)) and resolved_root in Path(file).resolve().parents:
            relative = Path(file).resolve().relative_to(resolved_root).as_posix()
            if not relative.startswith(("Config/", TABLE_FOLDER, f"{DIR_CACHE}/", f"{DIR_STATE}/", ".git/")):
                list_opened.append(relative)
        return original_open(file, *args, **kwargs)

    def counting_run(list_argument: Any, *args: Any, **kwargs: Any) -> subprocess.CompletedProcess:   # subprocess.run 과 같은 인자
        if isinstance(list_argument, (list, tuple)):
            list_opened.extend(relative for revision, relative in list_blob_reads([str(part) for part in list_argument], kwargs.get("input")) if not revision)
        return original_run(list_argument, *args, **kwargs)

    find_staged_asset_guid_problems(root, scope)   # 정체성 색인 데우기
    clear_read_cache()
    io.open = builtins.open = counting_open
    subprocess.run = counting_run
    try:
        list_problem = find_staged_asset_guid_problems(root, scope)
    finally:
        io.open = builtins.open = original_open
        subprocess.run = original_run
    return list_problem, list_opened


class AssetIdentityReadsTest(unittest.TestCase):
    def test_moved_asset_does_not_open_its_referrers(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _make_repository(root)
            old, new = "Content/common/resource/data/anim/hero.animgraph.xml", "Content/common/resource/animation/hero.animgraph.xml"
            (root / new).parent.mkdir(parents=True)
            shutil.move(root / old, root / new)
            shutil.move(root / f"{old}.meta", root / f"{new}.meta")
            run_fixture_git(root, "add", "-A")
            list_problem, list_opened = _count_reads(root, LintScope((new, f"{new}.meta"), (old, f"{old}.meta"), False))
            self.assertEqual(list_problem, [])
            self.assertEqual(list_opened, [f"{new}.meta"], "옮긴 에셋 하나의 커밋이 그 .meta 만 한 번 읽어야 한다(GUID 로 가리키는 씬 · 프리팹을 열었다)")

    def test_copied_guid_is_still_found(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _make_repository(root)
            copy = "Content/common/resource/animation/hero_copy.animgraph.xml"
            write_fixture_file(root / copy, (root / "Content/common/resource/data/anim/hero.animgraph.xml").read_text(encoding="utf-8"))
            write_fixture_file(root / f"{copy}.meta", (root / "Content/common/resource/data/anim/hero.animgraph.xml.meta").read_text(encoding="utf-8").replace("hero.animgraph.xml", "hero_copy.animgraph.xml"))
            run_fixture_git(root, "add", "-A")
            list_problem, _ = _count_reads(root, LintScope((copy, f"{copy}.meta"), (), False))
            self.assertEqual(len(list_problem or []), 1, list_problem)
            self.assertIn("Content/common/resource/data/anim/hero.animgraph.xml", list_problem[0])


if __name__ == "__main__":
    unittest.main()
