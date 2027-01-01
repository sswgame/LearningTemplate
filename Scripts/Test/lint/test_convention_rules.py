"""
convention_rules 회귀 검사 — 검출기마다 걸리는 예 · 통과하는 예, 규칙 줄 읽기와 분류, 규칙 줄이 바뀌면 알리는지.

실행: python -X utf8 Scripts/Test/lint/test_convention_rules.py (CTest `Scripts.ConventionRules`).
"""

from __future__ import annotations

import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.repo_index import LintScope  # noqa: E402
from lint.lint_rule import SourceFile  # noqa: E402
from lint.rules.convention_rules import (DETECTED, DETECTORS, BLOCKED, JUDGED, ConventionAuditCommand, ConventionsRule, classify_rules, find_stale_rules, find_violations,  # noqa: E402
                                         read_rule_lines)

ROOT = Path(__file__).resolve().parents[3]
DOCUMENT = """# 제목
| 대상 | 꼴 |
| --- | --- |
| 지역 | `camelCase` |

- 첫 규칙이다.
   1. 안쪽 규칙이다(린트 `layers` 강제).
```
- 코드 블록
```
문단은 세지 않는다.
"""


class ConventionRulesTest(unittest.TestCase):
    def test_every_detector_catches_bad_and_passes_good(self) -> None:
        for detector in DETECTORS:
            with self.subTest(detector.id):
                self.assertTrue(detector.selects(detector.example_path))
                self.assertTrue(detector.find_lines(SourceFile(detector.example_path, detector.bad)), "걸리는 예를 놓쳤다")
                self.assertEqual(detector.find_lines(SourceFile(detector.example_path, detector.good)), [], "통과하는 예를 잡았다")

    def test_detector_ids_are_unique(self) -> None:
        self.assertEqual(len({detector.id for detector in DETECTORS}), len(DETECTORS))

    def test_violation_line_and_allowed_place(self) -> None:
        text = "// class Duration;\n\nclass Duration;\n"
        list_detector = [detector for detector in DETECTORS if detector.id == "shared-forward-declaration"]
        self.assertEqual(find_violations(SourceFile("Source/Engine/A.h", text), list_detector), [(3, "shared-forward-declaration")])
        self.assertEqual(find_violations(SourceFile("Source/Core/CoreFwd.h", text), list_detector), [])
        self.assertEqual(find_violations(SourceFile("Source/ThirdParty/A.h", text), list_detector), [])

    def test_rule_lines(self) -> None:
        list_rule = read_rule_lines(DOCUMENT)
        self.assertEqual([rule.line for rule in list_rule], [4, 6, 7])
        self.assertEqual(read_rule_lines("- 첫   규칙이다.\n")[0].digest, list_rule[1].digest)
        self.assertNotEqual(read_rule_lines("- 첫 규칙이었다.\n")[0].digest, list_rule[1].digest)

    def test_categories(self) -> None:
        self.assertEqual([category for _, category, _ in classify_rules(read_rule_lines(DOCUMENT), "docs/agents/A.md", ["layers"])], [JUDGED, JUDGED, BLOCKED])
        # 검출기가 가리키는 실제 줄: 린트로 올린 것은 강제, 나머지는 기계 검출이다
        map_enforced: dict[tuple[str, str], bool] = {}
        for detector in DETECTORS:
            key = (detector.document, detector.digest)
            map_enforced[key] = map_enforced.get(key, True) and detector.blocks
        for (document, digest), blocks in map_enforced.items():
            list_rule = [rule for rule in read_rule_lines((ROOT / document).read_text(encoding="utf-8")) if rule.digest == digest]
            self.assertEqual([category for _, category, _ in classify_rules(list_rule, document, [])], [BLOCKED if blocks else DETECTED], document)

    def test_changed_rule_line_is_reported(self) -> None:
        detector = DETECTORS[0]
        others = [other.digest for other in DETECTORS if other.document == detector.document]
        self.assertEqual(find_stale_rules({detector.document: others}), [])
        list_problem = find_stale_rules({detector.document: [digest for digest in others if digest != detector.digest]})
        self.assertEqual(len(list_problem), 1)
        self.assertIn(detector.id, list_problem[0].message)

    def test_lint_rule_stops_only_blocking_detectors(self) -> None:
        rule = ConventionsRule(ROOT)
        path = "Source/Engine/A.cpp"
        found = rule.inspect(SourceFile(path, "std::filesystem::exists( p );\n_id = _nextID++;\n"))
        self.assertEqual(found, [[1, "std-filesystem"]])
        list_problem = rule.evaluate(LintScope((path,), (), False), {path: found})
        self.assertEqual(len(list_problem), 1)
        self.assertEqual((list_problem[0].path, list_problem[0].line), (path, 1))
        # 저장소 전체에서 문서가 사라지면 그 문서를 가리키는 검출기가 모두 낡았다
        self.assertEqual(len(rule.evaluate(LintScope((), (), True), {})), len(DETECTORS))

    def test_command_prints_file_lines(self) -> None:
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(ConventionAuditCommand.main(["--lines"]), 0)
        for line in output.getvalue().splitlines():
            self.assertRegex(line, rf"^[\w/]+\.md:\d+: (?:{BLOCKED}|{DETECTED}|{JUDGED})(?:\([^)]+\))? [0-9a-f]{{8}} ")
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            ConventionAuditCommand.main(["no-such-detector"])


if __name__ == "__main__":
    unittest.main()
