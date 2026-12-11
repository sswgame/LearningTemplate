"""
커밋 전 정체성 검사(`asset_guid.find_staged_asset_guid_problems`)가 스테이지한 임포트 산출물을 산출물로 보는지 본다. 산출물은 자기 정체성이 없고 정체성은 스테이지 밖
원본 .meta 의 산출물 표라, 그 원본 짝을 인덱스에서 함께 읽지 않으면 산출물마다 머리 · .meta 없음으로 걸려 통합 담당의 산출물 커밋이 막힌다.

실행: python -X utf8 Scripts/assets/tests/test_staged_outputs.py. 임시 폴더에 git 저장소를 만든다(규칙은 저장소의 `Config/Dev/AssetIdentity.json` 을 베낀다).
"""

from __future__ import annotations

import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.git import run_git  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from assets.asset_guid import RULES_PATH, find_staged_asset_guid_problems, make_meta_text  # noqa: E402


class StagedOutputTest(unittest.TestCase):
    def find_staged_problems(self, map_staged: dict[str, str]) -> list[str]:
        """원본 · .meta 를 커밋한 임시 저장소에 @p map_staged 를 스테이지하고 커밋 전 검사의 결함을 돌려준다(인덱스 읽기가 저장소마다 캐시돼 경우마다 새 저장소다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def write(path: str, text: str) -> None:
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text, encoding="utf-8", newline="\n")

            def git(*args: str) -> None:
                result = run_git(["-c", "user.name=t", "-c", "user.email=t@t", *args], cwd=root)
                self.assertTrue(result.succeeded, result.stderr)

            (root / RULES_PATH).parent.mkdir(parents=True)
            shutil.copyfile(get_project_root() / RULES_PATH, root / RULES_PATH)
            write("Content_Raw/game/x/models/rock.glb", "glb")
            write("Content_Raw/game/x/models/rock.glb.meta", make_meta_text("raw/game/x/models/rock.glb", "0123456789abcdef0123456789abcdef",
                                                                             outputs=(("/rock.mesh", "11111111111111111111111111111111"),)))
            git("init", "-q")
            git("add", ".")
            git("commit", "-q", "-m", "원본")
            for path, text in map_staged.items():
                write(path, text)
            git("add", ".")
            return find_staged_asset_guid_problems(root) or []

    def test_outputs_resolve_through_the_unstaged_source_meta(self) -> None:
        self.assertEqual(self.find_staged_problems({"Content/game/x/models/rock/rock.mesh": "mesh",                       # 표에 있는 산출물
                                     "Content/game/x/models/rock/materials/a.material": "<Material/>"}), [])   # 표에 아직 없는 머리 없는 글 산출물

    def test_outputs_without_sources_are_still_caught(self) -> None:
        self.assertEqual(len(self.find_staged_problems({"Content/game/x/models/lost/lost.mesh": "mesh"})), 1)


if __name__ == "__main__":
    unittest.main()
