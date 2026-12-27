"""
serialization-compat-check 회귀 검사 — 판을 올리지 않은 상태 배치 바뀜을 잡고(음성 대조: 판을 올리면 통과, 출시 전이면 알리기만), 꾸미기 스키마를 출시 스냅숏과 견준다: 추가만은 통과, 단계 없는 제거는 실패하고 --fix 가 Remove 단계와 판 올림을 적는다(음성 대조: 단계가 있으면 통과),
이름 바꾸기 · 종류 바꾸기는 명시 단계 없이 실패, 판이 출시 판보다 낮으면 실패.

실행: python -X utf8 Test/Scripts/packaging/test_serialization_compat_check.py (CTest `Scripts.SerializationCompatCheck`). 저장소를 읽지 않는다(임시 폴더).
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))  # Scripts

from packaging.serialization_compat_check import SNAPSHOT_PATH, Issue, Snapshot, compare, compare_records, compare_states, load_snapshot, parse_catalog, run, write_snapshot  # noqa: E402

RELEASED = """<?xml version="1.0" encoding="utf-8"?>
<CustomizationSchemaCatalog>
  <Schema id="Cloak">
    <Color name="Tint" default="1 1 1 1"/>
    <Slider name="Shine" min="0" max="1"/>
    <Slider name="Clasp" min="0" max="3"/>
  </Schema>
</CustomizationSchemaCatalog>
"""


def _catalog(body: str, head: str = '<Schema id="Cloak">') -> str:
    return f'<?xml version="1.0" encoding="utf-8"?>\n<CustomizationSchemaCatalog>\n  {head}\n{body}  </Schema>\n</CustomizationSchemaCatalog>\n'


TINT = '    <Color name="Tint" default="1 1 1 1"/>\n'
SHINE = '    <Slider name="Shine" min="0" max="1"/>\n'
GEM = '    <Slider name="Clasp" min="0" max="3"/>\n'


class CompareTest(unittest.TestCase):
    def issues(self, text: str) -> list[Issue]:
        return compare(parse_catalog(RELEASED), parse_catalog(text))

    def test_added_parameter_passes(self) -> None:
        self.assertEqual([], self.issues(_catalog(TINT + SHINE + GEM + '    <Color name="Trim" default="1 1 1 1"/>\n')))

    def test_removal_without_step_fails_and_is_fixable(self) -> None:
        issues = self.issues(_catalog(TINT + SHINE))
        self.assertEqual(1, len(issues))
        self.assertEqual("Clasp", issues[0].removable)

    def test_removal_with_step_passes(self) -> None:
        text = _catalog('    <Migration toVersion="1"><Remove parameter="Clasp"/></Migration>\n' + TINT + SHINE, '<Schema id="Cloak" version="1">')
        self.assertEqual([], self.issues(text))

    def test_rename_without_step_fails_not_fixable(self) -> None:
        issues = self.issues(_catalog('    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE + GEM))
        self.assertEqual(1, len(issues))
        self.assertFalse(issues[0].fixable)
        self.assertIn('<Rename from="Tint" to="Primary"/>', issues[0].message)

    def test_rename_with_step_passes(self) -> None:
        text = _catalog('    <Migration toVersion="1"><Rename from="Tint" to="Primary"/></Migration>\n    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE + GEM,
                        '<Schema id="Cloak" version="1">')
        self.assertEqual([], self.issues(text))

    def test_kind_change_needs_step(self) -> None:
        changed = TINT + SHINE + '    <Color name="Clasp" default="1 1 1 1"/>\n'
        issues = self.issues(_catalog(changed))
        self.assertEqual(1, len(issues))
        self.assertFalse(issues[0].fixable)
        stepped = _catalog('    <Migration toVersion="1"><PaletteIndexToColor parameter="Clasp" palette="Metals"/></Migration>\n' + changed, '<Schema id="Cloak" version="1">')
        self.assertEqual([], self.issues(stepped))

    def test_lower_version_fails(self) -> None:
        released = parse_catalog(_catalog(TINT, '<Schema id="Cloak" version="3">'))
        self.assertEqual(1, len(compare(released, parse_catalog(_catalog(TINT)))))


class FixTest(unittest.TestCase):
    def run_in(self, text: str, fix: bool, released: bool = True) -> tuple[int, str]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            write_snapshot(root / SNAPSHOT_PATH, Snapshot(released, parse_catalog(RELEASED), {}, {}))
            path = root / "Content" / "common" / "resource" / "definitions" / "appearance" / "customization.xml"
            path.parent.mkdir(parents=True)
            path.write_text(text, encoding="utf-8")
            code = run(root, "check", fix)
            return code, path.read_text(encoding="utf-8")

    def test_check_fails_on_removal_without_step(self) -> None:
        code, text = self.run_in(_catalog(TINT + SHINE), fix=False)
        self.assertEqual(1, code)
        self.assertNotIn("<Remove", text)

    def test_check_only_reports_before_release(self) -> None:
        code, text = self.run_in(_catalog(TINT + SHINE), fix=False, released=False)
        self.assertEqual(0, code)
        self.assertNotIn("<Remove", text)

    def test_fix_writes_remove_and_raises_version(self) -> None:
        code, text = self.run_in(_catalog(TINT + SHINE), fix=True)
        self.assertEqual(0, code)
        self.assertIn('<Schema id="Cloak" version="1">', text)
        self.assertIn('<Migration toVersion="1"><Remove parameter="Clasp"/></Migration>', text)
        self.assertEqual([], compare(parse_catalog(RELEASED), parse_catalog(text)))

    def test_fix_adds_to_pending_version(self) -> None:
        pending = _catalog('    <Migration toVersion="1"><Rename from="Tint" to="Primary"/></Migration>\n    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE,
                           '<Schema id="Cloak" version="1">')
        code, text = self.run_in(pending, fix=True)
        self.assertEqual(0, code)
        self.assertIn('<Rename from="Tint" to="Primary"/><Remove parameter="Clasp"/></Migration>', text)
        self.assertEqual(1, text.count("<Migration"))

    def test_fix_does_not_write_a_rename(self) -> None:
        code, text = self.run_in(_catalog('    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE + GEM), fix=True)
        self.assertEqual(1, code)
        self.assertNotIn("<Remove", text)


class StateLayoutTest(unittest.TestCase):
    BEFORE = {"sw::Wallet": {"version": 0, "layout": "_coins:int32;"}}

    def test_layout_change_without_version_is_caught(self) -> None:
        changed = {"sw::Wallet": {"version": 0, "layout": "_coins:int64;"}}
        self.assertEqual(1, len(compare_states(self.BEFORE, changed)))
        reordered = {"sw::Wallet": {"version": 0, "layout": "_gems:int32;_coins:int32;"}}
        self.assertEqual(1, len(compare_states(self.BEFORE, reordered)))

    def test_raised_version_new_and_missing_types_pass(self) -> None:
        self.assertEqual([], compare_states(self.BEFORE, {"sw::Wallet": {"version": 1, "layout": "_coins:int64;"}}))
        self.assertEqual([], compare_states(self.BEFORE, {"sw::Purse": {"version": 0, "layout": "_x:int32;"}}))
        self.assertEqual(1, len(compare_states({"sw::Wallet": {"version": 1, "layout": ""}}, {"sw::Wallet": {"version": 0, "layout": ""}})))

    def run_compat(self, mode: str, released: bool) -> tuple[int, dict]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Content").mkdir()
            write_snapshot(root / SNAPSHOT_PATH, Snapshot(released, {}, self.BEFORE, {}))
            layouts = root / "layouts.json"
            layouts.write_text(json.dumps({"states": {"sw::Wallet": {"version": 0, "layout": "_coins:int64;"}}, "records": {}}), encoding="utf-8")
            return run(root, mode, False, layouts), load_snapshot(root / SNAPSHOT_PATH).states

    def test_released_snapshot_fails_and_is_not_overwritten(self) -> None:
        self.assertEqual(1, self.run_compat("check", True)[0])
        self.assertEqual((1, self.BEFORE), self.run_compat("accept", True))

    def test_before_release_only_the_snapshot_is_taken_again(self) -> None:
        self.assertEqual(0, self.run_compat("check", False)[0])
        code, states = self.run_compat("accept", False)
        self.assertEqual((0, "_coins:int64;"), (code, states["sw::Wallet"]["layout"]))


class RecordLayoutTest(unittest.TestCase):
    BEFORE = {"sw::Mail": {"version": 0, "layout": "_title:string;_holder:LedgerHolder{_kind:LedgerHolderKind;_accountID:uint64;};"}}

    def test_added_removed_and_reordered_properties_pass(self) -> None:
        """레코드는 이름으로 짝지어 읽는다 — 칸 더하기 · 빼기 · 차례는 판을 요구하지 않는다."""
        changed = {"sw::Mail": {"version": 0, "layout": "_body:string;_holder:LedgerHolder{_kind:LedgerHolderKind;_accountID:uint64;};"}}
        self.assertEqual([], compare_records(self.BEFORE, changed))
        self.assertEqual([], compare_records(self.BEFORE, {"sw::Other": {"version": 0, "layout": "_x:int32;"}}))

    def test_type_change_needs_version(self) -> None:
        """같은 이름 칸의 형식(안쪽 구조체 칸 포함)이 바뀌면 판을 올려야 한다. 올리면 통과, 내리면 실패다."""
        retyped = {"sw::Mail": {"version": 0, "layout": "_title:int32;_holder:LedgerHolder{_kind:LedgerHolderKind;_accountID:uint64;};"}}
        self.assertEqual(1, len(compare_records(self.BEFORE, retyped)))
        nested = {"sw::Mail": {"version": 0, "layout": "_title:string;_holder:LedgerHolder{_kind:LedgerHolderKind;_accountID:uint32;};"}}
        self.assertEqual(1, len(compare_records(self.BEFORE, nested)))
        self.assertEqual([], compare_records(self.BEFORE, {"sw::Mail": {"version": 1, "layout": "_title:int32;"}}))
        self.assertEqual(1, len(compare_records({"sw::Mail": {"version": 1, "layout": ""}}, {"sw::Mail": {"version": 0, "layout": ""}})))


if __name__ == "__main__":
    unittest.main()
