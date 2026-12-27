"""cook_code_digest 회귀 검사 — 셰이더 도구 버전 글이 DXC 와 Tint(dawn) 판을 모두 싣고, 하나라도 설치 기록에 없으면 오류다.
설치 기록은 쿠킹하는 트리플릿의 깔린 핵심 단락만 읽는다: 다른 트리플릿 · 지운 판(`not-installed`) · 기능 단락의 줄은 판이 아니고, 포트 판(`Port-Version`)은 판에 붙는다.

실행: python -X utf8 Test/Scripts/generators/test_cook_code_digest.py. 설치 기록은 임시 폴더에 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from generators.cook_code_digest import compute_digest, make_header_text, make_tool_version_text  # noqa: E402
from common.file_store import FileDigestCache  # noqa: E402

TRIPLET = "x64-windows"
MANIFEST = Path(__file__).resolve().parents[3] / "vcpkg.json"   # 실제 매니페스트 — 어느 트리플릿에 셰이더 도구를 까는지가 답이다
STATUS_TEXT = (
    "Package: directx-dxc\nVersion: 2025-02-20\nArchitecture: x64-windows\nStatus: install ok installed\n\n"
    "Package: dawn\nVersion: 20250621.085109\nArchitecture: x64-windows\nStatus: install ok installed\n\n"
    "Package: dawn\nFeature: tint-tools\nArchitecture: x64-windows\nStatus: install ok installed\n"
)
# 지운 옛 판 · 다른 트리플릿 판이 앞에 남은 기록(vcpkg 는 단락을 지우지 않고 상태만 바꾼다), 깔린 판은 포트 판이 붙는다
NOISY_STATUS_TEXT = (
    "Package: directx-dxc\nVersion: 2024-01-01\nArchitecture: x64-windows\nStatus: purge ok not-installed\n\n"
    "Package: directx-dxc\nVersion: 2023-05-05\nArchitecture: x64-linux\nStatus: install ok installed\n\n"
    "Package: directx-dxc\nVersion: 2025-02-20\nPort-Version: 2\nArchitecture: x64-windows\nStatus: install ok installed\n\n"
    "Package: dawn\nVersion: 20250621.085109\nPort-Version: 0\nArchitecture: x64-windows\nStatus: install ok installed\n"
)


def _write_status(folder: str, text: str) -> Path:
    status_path = Path(folder) / "status"
    status_path.write_text(text, encoding="utf-8")
    return status_path


class CookCodeDigestTest(unittest.TestCase):
    def test_tool_version_carries_dxc_and_tint(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            version = make_tool_version_text(_write_status(folder, STATUS_TEXT), TRIPLET, MANIFEST)
        self.assertEqual("directx-dxc 2025-02-20; dawn 20250621.085109", version)
        self.assertIn(f'kShaderCompilerVersion = "{version}"', make_header_text({}, version))

    def test_reads_only_the_installed_paragraph_of_the_cooking_triplet(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            version = make_tool_version_text(_write_status(folder, NOISY_STATUS_TEXT), TRIPLET, MANIFEST)
        self.assertEqual("directx-dxc 2025-02-20#2; dawn 20250621.085109", version)

    def test_missing_tint_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            status_path = _write_status(folder, "Package: directx-dxc\nVersion: 2025-02-20\nArchitecture: x64-windows\nStatus: install ok installed\n")
            with self.assertRaises(ValueError):
                make_tool_version_text(status_path, TRIPLET, MANIFEST)
            with self.assertRaises(ValueError):   # 다른 트리플릿에만 깔렸으면 없는 것이다
                make_tool_version_text(_write_status(folder, STATUS_TEXT), "x64-linux", MANIFEST)

    def test_package_the_manifest_leaves_out_reads_none(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            version = make_tool_version_text(_write_status(folder, STATUS_TEXT), "arm64-linux", MANIFEST)
        self.assertEqual("directx-dxc none; dawn none", version)

    def test_compile_flags_leave_the_shader_digest_alone(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            flags_path = root / "cmake" / "Toolchain" / "Compiler" / "Clang.cmake"
            flags_path.parent.mkdir(parents=True)
            flags_path.write_text("-ffp-contract=fast\n", encoding="utf-8")
            (root / "vcpkg.json").write_text("{}\n", encoding="utf-8")
            (root / "cooker.cpp").write_text("int x;\n", encoding="utf-8")
            before = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_before.json"))
            shader_before = compute_digest(root, "ShaderCompiler", ["cooker.cpp"], FileDigestCache(root / "cache_shader_before.json"))
            flags_path.write_text("-ffp-contract=off\n", encoding="utf-8")
            after = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_after.json"))
            shader_after = compute_digest(root, "ShaderCompiler", ["cooker.cpp"], FileDigestCache(root / "cache_shader_after.json"))
        self.assertNotEqual(before, after)
        self.assertEqual(shader_before, shader_after)

    def test_dependency_resolution_scripts_leave_every_digest_alone(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for relative in ("cmake/Toolchain/Compiler/Clang.cmake", "cmake/Toolchain/Vcpkg/Vcpkg.cmake", "vcpkg.json", "cooker.cpp"):
                (root / relative).parent.mkdir(parents=True, exist_ok=True)
                (root / relative).write_text("x\n", encoding="utf-8")
            before = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_before.json"))
            (root / "cmake/Toolchain/Vcpkg/Vcpkg.cmake").write_text("lock\n", encoding="utf-8")
            after = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_after.json"))
        self.assertEqual(before, after)


if __name__ == "__main__":
    unittest.main()
