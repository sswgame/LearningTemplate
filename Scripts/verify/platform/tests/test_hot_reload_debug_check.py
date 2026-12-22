"""
`hot-reload-debug-check` 의 소스 바꾸기 검사. 지금 확인 컴포넌트 소스에 변형마다 표지가 한 번씩 있고, 표지가 없으면 짓기 전에 멈추는지 본다(lldb · 빌드는 돌리지 않는다).

실행: python -X utf8 Scripts/verify/platform/tests/test_hot_reload_debug_check.py.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from common.script_command import CommandError  # noqa: E402
from verify.platform.hot_reload_debug_check import PATCHES, PROBE, make_patched_probe  # noqa: E402


class PatchProbeTest(unittest.TestCase):
    def test_every_variant_patches_current_probe(self) -> None:
        text = PROBE.read_text(encoding="utf-8")
        for variant, list_patch in PATCHES.items():
            with self.subTest(variant=variant):
                patched = make_patched_probe(text, variant)
                for _, replacement in list_patch:
                    self.assertIn(replacement, patched)

    def test_layout_adds_field_and_constructor_value(self) -> None:
        patched = make_patched_probe(PROBE.read_text(encoding="utf-8"), "layout")
        self.assertIn("int32 _addedValue;", patched)
        self.assertIn(": _addedValue{ 7 }", patched)
        self.assertIn("return _addedValue;", patched)

    def test_missing_marker_stops(self) -> None:
        with self.assertRaises(CommandError):
            make_patched_probe("kTestVersion = 100;\n", "layout")

    def test_repeated_marker_stops(self) -> None:
        with self.assertRaises(CommandError):
            make_patched_probe("kTestVersion = 100;\nkTestVersion = 100;\n", "code")


if __name__ == "__main__":
    unittest.main()
