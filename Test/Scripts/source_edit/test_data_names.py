"""
데이터 문서(Content · Config)에 적힌 이름이 모두 지금 선언과 맞는지 — 칸 · 열거형 값 · `형식._칸` · 손으로 읽는 원소의 속성.

씬 · 프리팹 읽기는 모르는 이름을 경고만 하고 넘기므로, 선언을 손으로 바꾸면 그 값을 쓰는 화면이 고장 날 때까지 모른다. 지면 개명을
`py -3 -m Scripts rename-symbol 형식._옛칸=_새칸` 으로 다시 하거나 데이터를 고친다.

실행: python -X utf8 Test/Scripts/source_edit/test_data_names.py (CTest `Scripts.DataNames`). 이 저장소의 추적 파일을 읽는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from source_edit.rename_symbol import RenameSymbolCommand  # noqa: E402


class DataNamesTest(unittest.TestCase):
    def test_every_data_name_matches_its_declaration(self) -> None:
        self.assertEqual(int(RenameSymbolCommand.main(["--verify"])), 0, "위 자리의 이름을 읽는 칸 · 코드가 없다")


if __name__ == "__main__":
    unittest.main()
