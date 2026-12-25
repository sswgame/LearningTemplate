"""
VS Code 확장 패키징(`vscode_extension.py`) 회귀 검사 — 필요한 확장의 판 고르기(숫자 순), 확장자 없는 파일의 콘텐츠 형식, 테스트를 건너뛴 패키징이 VS Code 를 찾지 않는지.

실행: python -X utf8 Scripts/packaging/tests/test_vscode_extension.py. 임시 폴더만 쓰고 VS Code 를 띄우지 않는다.
"""

from __future__ import annotations

import argparse
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.script_command import ScriptContext  # noqa: E402
from packaging import vscode_extension  # noqa: E402
from packaging.vscode_extension import VscodeExtensionCommand, find_required_extensions, make_content_types  # noqa: E402


def _write_extension(root: Path) -> Path:
    """`files` 에 확장자 없는 LICENSE 가 든 작은 확장 폴더."""
    extension = root / "ext"
    (extension / "out").mkdir(parents=True)
    (extension / "out" / "main.js").write_text("", encoding="utf-8")
    (extension / "LICENSE").write_text("MIT", encoding="utf-8")
    (extension / "package.json").write_text(json.dumps({"name": "demo", "version": "0.0.1", "publisher": "sw", "engines": {"vscode": "^1.90.0"},
                                                        "files": ["out", "LICENSE"]}), encoding="utf-8")
    return extension


class VscodeExtensionTest(unittest.TestCase):
    def test_highest_version_is_numeric(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            home = Path(folder)
            extensions = home / ".vscode" / "extensions"
            for name in ("ms-vscode.cmake-tools-1.9.2", "ms-vscode.cmake-tools-1.10.0", "ms-vscode.cmake-tools-1.2.30"):
                (extensions / name).mkdir(parents=True)
            integration = home / "integration"
            integration.mkdir()
            (integration / "RequiredExtensions.json").write_text(json.dumps(["ms-vscode.cmake-tools-"]), encoding="utf-8")
            with mock.patch.object(Path, "home", return_value=home):
                self.assertEqual([path.name for path in find_required_extensions(integration)], ["ms-vscode.cmake-tools-1.10.0"])

    def test_file_without_extension_has_override(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            text = make_content_types(extension, [extension / "package.json", extension / "out" / "main.js", extension / "LICENSE"])
        self.assertNotIn('Extension=""', text)
        self.assertIn('<Override PartName="/extension/LICENSE" ContentType="application/octet-stream"/>', text)
        self.assertIn('<Default Extension=".js" ContentType="application/javascript"/>', text)

    def test_package_without_tests_does_not_look_for_vs_code(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            args = argparse.Namespace(mode="package", extension=[str(extension)], code=None, integration=False, skip_tests=True)
            with mock.patch.object(vscode_extension, "find_code_executable", side_effect=AssertionError("VS Code 를 찾았다")):
                self.assertEqual(VscodeExtensionCommand().run(ScriptContext(Path(folder)), args), 0)
            with zipfile.ZipFile(extension / "dist" / "demo-0.0.1.vsix") as archive:
                self.assertIn("extension/LICENSE", archive.namelist())


if __name__ == "__main__":
    unittest.main()
