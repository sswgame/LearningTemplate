"""
VS Code 확장 패키징(`vscode_extension.py`) 회귀 검사 — 필요한 확장의 판 고르기(숫자 순), 확장자 없는 파일의 콘텐츠 형식, 테스트를 건너뛴 패키징이 VS Code 를 찾지 않는지,
설치가 낡은 VSIX 를 쓰지 않는지, 함께 쓰는 코드(`file:` 의존)가 VSIX 에 담기는지, 임시 폴더를 못 지워도 통합 테스트의 결과가 남는지.

실행: python -X utf8 Test/Scripts/packaging/test_vscode_extension.py. 임시 폴더만 쓰고 VS Code 를 띄우지 않는다.
"""

from __future__ import annotations

import argparse
import json
import shutil
import re
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.script_command import CommandError, ScriptContext  # noqa: E402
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

    def test_install_packages_again(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            stale = extension / "dist" / "demo-0.0.1.vsix"
            stale.parent.mkdir()
            stale.write_bytes(b"stale")
            args = argparse.Namespace(mode="install", extension=[str(extension)], code=None, integration=False, skip_tests=False)
            with mock.patch.object(vscode_extension, "run_unit_tests", return_value=True) as unit_tests, \
                    mock.patch.object(vscode_extension, "install_package", side_effect=lambda code_path, package_path: zipfile.is_zipfile(package_path)) as install:
                self.assertTrue(VscodeExtensionCommand().run_one(args, Path("code"), extension))
                unit_tests.return_value = False
                self.assertFalse(VscodeExtensionCommand().run_one(args, Path("code"), extension))
            install.assert_called_once_with(Path("code"), stale)

    def test_package_copies_local_dependency_again(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            shared = Path(folder) / "shared"
            (shared / "Source").mkdir(parents=True)
            (shared / "Source" / "Common.js").write_text("new", encoding="utf-8")
            (shared / "notes.txt").write_text("", encoding="utf-8")
            (shared / "package.json").write_text(json.dumps({"name": "shared", "files": ["Source"]}), encoding="utf-8")
            package_path = extension / "package.json"
            package_json = json.loads(package_path.read_text(encoding="utf-8"))
            package_path.write_text(json.dumps(dict(package_json, dependencies={"shared": "file:../shared"})), encoding="utf-8")
            stale = extension / "node_modules" / "shared" / "Source" / "Removed.js"
            stale.parent.mkdir(parents=True)
            stale.write_text("old", encoding="utf-8")
            with zipfile.ZipFile(vscode_extension.write_package(extension)) as archive:
                list_shared = [name for name in archive.namelist() if "node_modules" in name]
                self.assertEqual(sorted(list_shared), ["extension/node_modules/shared/Source/Common.js", "extension/node_modules/shared/package.json"])
                self.assertEqual(archive.read("extension/node_modules/shared/Source/Common.js"), b"new")
            package_path.write_text(json.dumps(dict(package_json, dependencies={"left-pad": "^1.0.0"})), encoding="utf-8")
            with self.assertRaises(CommandError):
                vscode_extension.copy_local_dependencies(extension)

    def test_package_contains_every_required_file(self) -> None:
        repository = Path(__file__).resolve().parents[3]
        for name in ("asset-guid", "shader-assist"):
            with self.subTest(name), tempfile.TemporaryDirectory() as folder:
                shutil.copytree(repository / "Tools" / "vscode-shared", Path(folder) / "vscode-shared")
                shutil.copytree(repository / "Tools" / name, Path(folder) / name, ignore=shutil.ignore_patterns("node_modules", "dist"))
                with zipfile.ZipFile(vscode_extension.write_package(Path(folder) / name)) as archive:
                    set_name = set(archive.namelist())
                    list_require = [(entry, spec) for entry in set_name if entry.endswith(".js") for spec in re.findall(r"require\('((?:\.|vscode-shared/)[^']*)'\)", archive.read(entry).decode("utf-8"))]
                self.assertTrue(any(spec.startswith("vscode-shared/") for _entry, spec in list_require))
                for entry, spec in list_require:
                    base = entry.rsplit("/", 1)[0] if spec.startswith("./") else "extension/node_modules"
                    self.assertIn(f"{base}/{spec.removeprefix('./')}.js", set_name, f"{entry} 의 {spec}")

    def test_locked_temporary_file_keeps_the_result(self) -> None:
        list_open = []

        def run_and_keep_file_open(command: list, **_options: object) -> SimpleNamespace:
            workspace = Path(command[-1])
            (workspace / "integration-result.txt").write_text("PASS\n", encoding="utf-8")
            list_open.append((workspace.parent, open(workspace.parent / "held.bdic", "wb")))   # Windows 는 열린 파일을 지우지 못한다
            return SimpleNamespace(timed_out=False, return_code=0, succeeded=True)

        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            (extension / "Tests" / "Integration").mkdir(parents=True)
            (extension / "Tests" / "Integration" / "Runner.js").write_text("", encoding="utf-8")
            try:
                with mock.patch.object(vscode_extension, "run_process", side_effect=run_and_keep_file_open):
                    self.assertTrue(vscode_extension.run_host_test(Path("code"), extension))
            finally:
                for temporary_root, held in list_open:
                    held.close()
                    shutil.rmtree(temporary_root, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
