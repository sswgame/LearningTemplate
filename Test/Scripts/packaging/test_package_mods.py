"""
Pack 모드 스테이징 회귀 검사 — 배포 패키지는 묶은 모드(`mod.xml` + `content.pack`)만 담고, 형식이 틀린 id(경로 탈출) · 묶지 않은 모드는 실패다.

실행: python -X utf8 Test/Scripts/packaging/test_package_mods.py (CTest `Scripts.PackageMods`). 프로젝트 폴더는 임시 폴더다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from packaging.build_package import PackageError, PackageRequest, MOD_EXPORT_FOLDER, select_staged_mods, stage_package  # noqa: E402


class PackageModsTest(unittest.TestCase):
    def test_packed_mod_is_staged_with_its_two_files(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)   # Bin 폴더(`<Bin>/ModPacks`)
            exported = root / MOD_EXPORT_FOLDER / "demo_lantern"
            exported.mkdir(parents=True)
            (exported / "mod.xml").write_text("<Mod/>", encoding="utf-8")
            (exported / "content.pack").write_bytes(b"pack")
            list_mod = select_staged_mods(root, ["demo_lantern"])
            self.assertEqual(1, len(list_mod))
            self.assertEqual("demo_lantern", list_mod[0][0])
            self.assertEqual(["mod.xml", "content.pack"], [path.name for path in list_mod[0][1]])

    def test_unpacked_mod_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(PackageError) as context:
                select_staged_mods(Path(folder), ["demo_lantern"])
            self.assertIn("mod.pack demo_lantern", str(context.exception))

    def test_failed_checks_keep_the_previous_package(self) -> None:
        """틀린 모드 id · 빠진 서버 설정은 옛 스테이징 폴더를 지우기 전에 멈춘다(지운 뒤 멈추면 앞 패키지도 잃는다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "Bin"
            bin_dir.mkdir()
            staging_dir = root / "Out" / "Game-Server"
            staging_dir.mkdir(parents=True)
            kept = staging_dir / "previous.txt"
            kept.write_text("앞 패키지", encoding="utf-8")
            for request in (PackageRequest(target="Server", rhi="", output_root=root / "Out"),
                            PackageRequest(target="Client", rhi="", output_root=root / "Out", list_mod_id=["../escape"])):
                with self.subTest(target=request.target), self.assertRaises(PackageError):
                    stage_package(request, root, bin_dir, staging_dir)
                self.assertTrue(kept.is_file())

    def test_bad_id_fails_before_touching_paths(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            for bad_id in ("../escape", "Upper", "a/b", ""):
                with self.assertRaises(PackageError):
                    select_staged_mods(Path(folder), [bad_id])


if __name__ == "__main__":
    unittest.main()
