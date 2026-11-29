"""
shader-syntax 의 회귀 검사 — 계획 읽기, include 닫힘으로 진입점 고르기, define 덮기, 도구별 명령 만들기.

실행: python -X utf8 Scripts/verify/tests/test_shader_syntax.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.shader_syntax import (  # noqa: E402
    ShaderVariant, cover_variants, is_standalone_header, make_compile_command, read_variants, select_variants, write_header_probes,
)

PLAN = {
    "includeRoots": ["engine/shaders"],
    "engineDefines": ["SW_EMU_SLOT_ShadowMap=0"],
    "stages": {"vs": {"macro": "SW_SHADER_STAGE_VERTEX", "entry": "VSMain"}, "cs": {"macro": "SW_SHADER_STAGE_COMPUTE", "entry": "CSMain"}},
    "formats": {"dx11": {"vs": ["fxc", "/T", "vs_5_0", "/Ges", "/Zpr", "/D", "DX11=1"]},
                "vk": {"vs": ["dxc", "-T", "vs_6_6", "-Zpr", "-spirv", "-D", "VULKAN=1"]},
                "web": {"vs": ["dxc", "-T", "vs_6_6", "-Zpr", "-spirv", "-D", "WEBGPU=1"]}},
    "formatDefines": {"dx11": [], "vk": [], "web": ["SW_STAGE_TEXTURE_UNIT_LIMIT=16", "SW_STAGE_STORAGE_BUFFER_LIMIT=10"]},
    "requests": [{"source": "Game/Pack/shaders/a.hlsl", "entry": "", "stage": "vs", "defines": ["A=1"]}],
}


def write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class ReadVariantsTest(unittest.TestCase):
    def test_empty_entry_takes_the_stage_default_and_source_is_lowercase(self) -> None:
        self.assertEqual(read_variants(PLAN), [ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", ("A=1",))])


class SelectVariantsTest(unittest.TestCase):
    def test_header_reached_through_include_root_selects_its_entry_shaders(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            content = Path(temporary).resolve() / "Content"
            root = content / "engine/shaders"
            header = write(root / "binding.hlsli", '#include "deep/slots.hlsli"\n')
            deep = write(root / "deep/slots.hlsli")
            lonely = write(root / "unused.hlsli")
            write(content / "game/pack/shaders/a.hlsl", '#include "binding.hlsli"\n')
            write(content / "game/pack/shaders/b.hlsl", "float4 VSMain() : SV_Position { return 0; }\n")
            list_variant = [ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", ()), ShaderVariant("game/pack/shaders/b.hlsl", "VSMain", "vs", ()),
                            ShaderVariant("game/pack/shaders/generated.hlsl", "VSMain", "vs", ())]   # 디스크에 없는 생성 소스
            selected, unreached = select_variants(list_variant, [deep, lonely], content, [root])
            self.assertEqual([variant.source for variant in selected], ["game/pack/shaders/a.hlsl"])
            self.assertEqual(unreached, [lonely.resolve()])
            selected, _ = select_variants(list_variant, [header], content, [root])
            self.assertEqual(len(selected), 1)


class CoverVariantsTest(unittest.TestCase):
    def test_keeps_first_variant_and_variants_with_new_define(self) -> None:
        def make(*defines: str) -> ShaderVariant:
            return ShaderVariant("s.hlsl", "PSMain", "ps", defines)

        list_variant = [make("A=1"), make("A=1", "B=1"), make("B=1"), make("A=0"), ShaderVariant("s.hlsl", "PSAlt", "ps", ("A=1",))]
        self.assertEqual(cover_variants(list_variant), [make("A=1"), make("A=1", "B=1"), make("A=0"), list_variant[-1]])


class HeaderProbeTest(unittest.TestCase):
    def test_probe_includes_only_the_header_and_marker_on_first_line_skips_it(self) -> None:
        plan = {**PLAN, "stages": {**PLAN["stages"], "ps": {"macro": "SW_SHADER_STAGE_PIXEL", "entry": "PSMain"}}}
        with tempfile.TemporaryDirectory() as temporary:
            content = Path(temporary).resolve() / "Content"
            header = write(content / "engine/shaders/a.hlsli", "float f() { return 0; }\n")
            marked = write(content / "engine/shaders/b.hlsli", "// skip-me — 진입점이 먼저 정의한다\n")
            self.assertTrue(is_standalone_header(header, "skip-me"))
            self.assertFalse(is_standalone_header(marked, "skip-me"))
            work = Path(temporary) / "work"
            work.mkdir()
            [variant] = write_header_probes(plan, [header], content, work)
            self.assertEqual((variant.entry, variant.stage, variant.defines), ("PSMain", "ps", ()))
            probe = Path(variant.source).read_text(encoding="utf-8")
            self.assertEqual(probe.splitlines()[0], f'#include "{header.as_posix()}"')
            self.assertIn("PSMain", probe)


class MakeCompileCommandTest(unittest.TestCase):
    def test_fxc_and_dxc_take_their_own_flag_form_and_all_define_sources(self) -> None:
        content, root = Path("C:/t/Content"), Path("C:/t/Content/engine/shaders")
        variant = ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", ("A=1",))
        fxc = make_compile_command(PLAN, "dx11", variant, content, [root], Path("fxc.exe"), Path("out.bin"))
        self.assertEqual(fxc[:8], ["fxc.exe", "/nologo", "/T", "vs_5_0", "/Ges", "/Zpr", "/D", "DX11=1"])
        self.assertIn("/E", fxc)
        self.assertEqual(fxc[-3:], ["/Fo", "out.bin", str(content / variant.source)])
        dxc = make_compile_command(PLAN, "vk", variant, content, [root], Path("dxc.exe"), Path("out.bin"))
        for define in ("A=1", "SW_EMU_SLOT_ShadowMap=0", "SW_SHADER_STAGE_VERTEX=1"):
            self.assertEqual(dxc[dxc.index(define) - 1], "-D")
        self.assertEqual(dxc[dxc.index(str(root)) - 1], "-I")
        self.assertNotIn("/nologo", dxc)
        self.assertNotIn("SW_STAGE_TEXTURE_UNIT_LIMIT=16", dxc)

    def test_format_defines_reach_only_their_format(self) -> None:
        # 웹 형식의 단계 한도 define 이 빠지면 SW_STAGE_TEXTURE_LIMIT_16 갈래를 구문 검사하지 못한다(쿠커 makeFullDesc 와 같은 define).
        content, root = Path("C:/t/Content"), Path("C:/t/Content/engine/shaders")
        variant = ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", ())
        web = make_compile_command(PLAN, "web", variant, content, [root], Path("dxc.exe"), Path("out.spv"))
        for define in PLAN["formatDefines"]["web"]:
            self.assertEqual(web[web.index(define) - 1], "-D")


if __name__ == "__main__":
    unittest.main()
