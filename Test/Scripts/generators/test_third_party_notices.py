"""
서드파티 고지의 콘텐츠 절 검사 — 배포 도메인의 출처 문서만 모으고(`dev/` 는 뺀다), 라이선스 전문이 고지에 그대로 실린다. 저장소의 OFL 글꼴 고지도 한 번 본다.

실행: python -X utf8 Test/Scripts/generators/test_third_party_notices.py. 콘텐츠 폴더는 임시 폴더에 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.project_paths import get_project_root  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402
from generators.third_party_notices import collect_content_credits, make_notice_text  # noqa: E402


class ThirdPartyNoticesTest(unittest.TestCase):
    def test_shipped_domains_are_collected_and_dev_is_not(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for relative in ("engine/resource", "engine/dev", "game/hub/resource"):
                (root / relative).mkdir(parents=True)
                (root / relative / "credits.md").write_text(f"license of {relative}\n", encoding="utf-8")
            list_credits = collect_content_credits(root)
            self.assertEqual([domain for domain, _ in list_credits], ["engine", "game/hub"])
            text = make_notice_text([], root, (), list_credits)
        self.assertIn("license of engine/resource", text)
        self.assertIn("license of game/hub/resource", text)
        self.assertNotIn("license of engine/dev", text)

    def test_folder_without_credits_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as folder, self.assertRaises(GeneratorError):
            collect_content_credits(Path(folder))

    def test_repository_font_license_is_collected(self) -> None:
        text = make_notice_text([], Path(), (), collect_content_credits(get_project_root() / "Content"))
        self.assertIn("Reserved Font Name 'Pretendard'", text)
        self.assertIn("SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007", text)


if __name__ == "__main__":
    unittest.main()
