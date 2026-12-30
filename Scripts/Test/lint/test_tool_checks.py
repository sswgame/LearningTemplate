"""
Scripts/Test/lint/test_tool_checks.py

바깥 도구 검사 명령(`tool_checks.py` — clang-tidy · 셰이더 컴파일)과 vcpkg 매니페스트 포맷(`lint.py`) 검사.

실행: python -X utf8 Scripts/Test/lint/test_tool_checks.py (CTest `Scripts.ToolChecks`).
"""

from __future__ import annotations

import argparse
import io
import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.file_store import ResultCache  # noqa: E402
from common.fixture_files import write_fixture_file as write  # noqa: E402
from common.git import get_main_working_tree  # noqa: E402
from common.include_graph import IncludeClosure, read_database, split_unity_entry, validate_skipped  # noqa: E402
from common.key_tables import DevConfigSection, ScriptMember, ShaderPlanKey  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from common.script_command import ScriptContext  # noqa: E402
from assets.asset_guid import make_source_disk_path  # noqa: E402
from lint.lint import FormatCommand, run_vcpkg_manifest_format  # noqa: E402
from lint.tool_checks import (CheckReport, DXC_TOOL_PATH, SYNTAX_CHECK_DEFINE, SYSTEM_INCLUDE_PATTERN, ShaderSyntaxCommand, ShaderVariant, cover_variants, find_compiler,
                              find_disallowed_warnings, find_include_roots, is_standalone_header, load_database, make_cache_key, make_compile_command,
                              read_dependency_dump, read_diagnostics, read_problems, read_variants, select_check_args, select_entries, select_variants,
                              write_header_probes)  # noqa: E402


# ------------------------------------------------------------------------------
# clang_tidy 의 TU 고르기 회귀 검사 — 짝 .cpp 가 없는 헤더는 그 헤더를 (헤더를 거쳐서라도) 포함하는 TU 로 돈다.
# ------------------------------------------------------------------------------
class SelectCheckArgsTest(unittest.TestCase):
    def test_analyzer_is_dropped_only_for_oversized_changed_runs(self) -> None:
        self.assertEqual([], select_check_args(500, True, 500))
        self.assertEqual(["--checks=-clang-analyzer-*"], select_check_args(501, True, 500))
        self.assertEqual([], select_check_args(5889, False, 500))


class SelectEntriesTest(unittest.TestCase):
    def test_header_without_pair_runs_through_including_unit(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / "Source"
            (source / "Core").mkdir(parents=True)
            (source / "Core/Pair.h").write_text("#pragma once\n", encoding="utf-8")
            (source / "Core/Pair.cpp").write_text('#include "Core/Pair.h"\n', encoding="utf-8")
            (source / "Core/Lone.h").write_text("#pragma once\n", encoding="utf-8")
            (source / "Core/Middle.h").write_text('#include "Core/Lone.h"\n', encoding="utf-8")
            (source / "Core/User.cpp").write_text('#include "Core/Middle.h"\n', encoding="utf-8")
            (source / "Core/Orphan.h").write_text("#pragma once\n", encoding="utf-8")
            list_entry = [{"directory": temporary, "file": (source / name).resolve().as_posix(), "command": "cl"} for name in ("Core/Pair.cpp", "Core/User.cpp")]
            selected, skipped = select_entries(list_entry, [source / "Core/Pair.h", source / "Core/Lone.h", source / "Core/Orphan.h"], source)
            self.assertEqual(sorted(Path(entry["file"]).name for entry in selected), ["Pair.cpp", "User.cpp"])   # 짝 · 헤더를 거친 포함
            self.assertEqual([path.name for path in skipped], ["Orphan.h"])   # 포함하는 TU 가 없다


class ValidateSkippedTest(unittest.TestCase):
    """건너뛴 파일은 끝 줄에 세고, 새 파일이 건너뛰었거나 볼 파일이 있는데 TU 가 0 개면 진다."""

    def test_added_file_or_zero_units_fail_and_other_platform_folders_do_not(self) -> None:
        other = {"Linux", "Android"}
        lines, failed = validate_skipped("t", ["Source/Core/A.cpp", "Source/Core/Old.h"], ["Source/Core/Old.h"], 1, set(), other)
        self.assertFalse(failed)   # 있던 파일 건너뜀은 센다
        self.assertIn("건너뜀 1개(새 파일 0개)", lines[0])
        lines, failed = validate_skipped("t", ["Source/Core/A.cpp", "Source/Core/New.cpp"], ["Source/Core/New.cpp"], 1, {"source/core/new.cpp"}, other)
        self.assertTrue(failed)
        self.assertIn("Source/Core/New.cpp", lines[1])
        _, failed = validate_skipped("t", ["Source/Core/Linux/New.cpp"], ["Source/Core/Linux/New.cpp"], 0, {"source/core/linux/new.cpp"}, other)
        self.assertFalse(failed)   # 다른 플랫폼 폴더는 이 DB 에 없는 것이 맞다
        fixture = "Test/Integration/ReflectionParser/Fixtures/New.h"
        _, failed = validate_skipped("t", ["Source/Core/A.cpp", fixture], [fixture], 1, {fixture.lower()}, other)
        self.assertFalse(failed)   # 파서 사례는 컴파일하지 않고 파서에만 넣는다
        lines, failed = validate_skipped("t", ["Source/Core/Old.h"], ["Source/Core/Old.h"], 0, set(), other)
        self.assertTrue(failed)    # 볼 파일이 있는데 TU 0 개
        self.assertEqual(validate_skipped("t", [], [], 0, set(), other), ([], False))   # 바뀐 파일이 없으면 0 개가 맞다

    def test_unity_entry_to_source_entries(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            unity = Path(temporary) / "Unity" / "unity_0_cxx.cxx"
            unity.parent.mkdir()
            unity.write_text('#include "D:/a/Source/A.cpp"\n#include "D:/a/Source/B.cpp"\n', encoding="utf-8")
            windows_path = unity.as_posix().replace("/", "\\")
            entry = {"directory": temporary, "file": unity.as_posix(), "command": f"cl /Fox.obj -c -- {windows_path}"}
            self.assertEqual([(part["file"], part["command"]) for part in split_unity_entry(entry)],
                             [("D:/a/Source/A.cpp", "cl /Fox.obj -c -- D:\\a\\Source\\A.cpp"), ("D:/a/Source/B.cpp", "cl /Fox.obj -c -- D:\\a\\Source\\B.cpp")])
            plain = {"directory": temporary, "file": "D:/a/Source/A.cpp", "command": "cl -c -- A.cpp"}
            self.assertEqual(split_unity_entry(plain), [plain])

    def test_missing_database_stops(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            with self.assertRaises(RuntimeError):
                read_database(Path(temporary), "Preset")


class CacheKeyTest(unittest.TestCase):
    """결과 캐시 키 — 포함 닫힘(-I · /FI · 조건부 포함)의 내용이 바뀌면 키가 바뀌고, 닫힘 밖 파일은 키를 바꾸지 않는다."""

    def test_key_follows_include_closure(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, generated = root / "Source", root / "gen"
            (source / "Core").mkdir(parents=True)
            generated.mkdir()
            (source / "Core/A.cpp").write_text('#include "Core/B.h"\n#ifdef X\n#include <Gen.h>\n#endif\n', encoding="utf-8")
            (source / "Core/B.h").write_text("#pragma once\n#include <vector>\n", encoding="utf-8")
            (generated / "Gen.h").write_text("int g;\n", encoding="utf-8")
            (root / "Forced.h").write_text("#pragma once\n", encoding="utf-8")
            (source / "Core/Other.h").write_text("#pragma once\n", encoding="utf-8")
            entry = {"directory": temporary, "file": (source / "Core/A.cpp").as_posix(),
                     "command": f"clang-cl -I{source} -I{generated} /FI{root / 'Forced.h'} -c Core/A.cpp"}

            def key() -> str | None:
                return make_cache_key("base", entry, IncludeClosure(), ResultCache(root / "cache", root, root))

            first = key()
            self.assertIsNotNone(first)
            (source / "Core/Other.h").write_text("int changed;\n", encoding="utf-8")
            self.assertEqual(key(), first)   # 닫힘 밖
            for path in (source / "Core/B.h", generated / "Gen.h", root / "Forced.h"):
                path.write_text(path.read_text(encoding="utf-8") + "// changed\n", encoding="utf-8")
                changed = key()
                self.assertNotEqual(changed, first, path.name)   # 따옴표 · 조건부 꺾쇠 · 강제 포함
                first = changed
            (source / "Gen.h").write_text("int shadow;\n", encoding="utf-8")   # 앞 포함 폴더(-I Source)에 같은 이름 헤더가 새로 생긴다
            self.assertNotEqual(key(), first)
            (source / "Core/A.cpp").write_text('#include SW_HEADER\n', encoding="utf-8")
            self.assertIsNone(key())   # 매크로 포함은 캐시하지 않는다

    def test_main_and_worktree_with_same_content_give_same_key(self) -> None:
        """본 트리와 워크트리(가짜 루트 둘, 구분자 · 대소문자도 다르게)가 같은 내용이면 키가 같고, 캐시 출력은 읽는 트리 경로로 돌아온다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary) / "Main", Path(temporary) / "Main-wt"   # 워크트리 이름이 본 트리 이름으로 시작한다
            pch_dir = main_root / "build/Preset/pch"
            pch_dir.mkdir(parents=True)
            (pch_dir / "pch.h").write_text('#include "Core/B.h"\n', encoding="utf-8")
            (pch_dir / "cmake_pch.hxx").write_text(f'#pragma clang system_header\n#include "{(pch_dir / "pch.h").as_posix()}"\n', encoding="utf-8")
            for root in (main_root, tree_root):
                (root / "Source/Core").mkdir(parents=True)
                (root / "Source/Core/A.cpp").write_text('#include "Core/B.h"\n', encoding="utf-8")
                (root / "Source/Core/B.h").write_text("#pragma once\n", encoding="utf-8")
            database = main_root / "build/Preset/compile_commands.json"
            database.write_text(json.dumps([{"directory": str(main_root / "build/Preset"), "file": str(main_root / "Source/Core/A.cpp"),
                                             "command": f"{main_root / 'Tools/clang-cl.exe'} -I{main_root / 'Source'} /Yucmake_pch.hxx /FI{(pch_dir / 'cmake_pch.hxx').as_posix()} -c {main_root / 'Source/Core/A.cpp'}"}]),
                                encoding="utf-8")

            def key_and_entry(root: Path, spelled: Path) -> tuple[str | None, dict]:
                entry = load_database(main_root, root, "Preset")[0]
                return make_cache_key("base", entry, IncludeClosure(), ResultCache(main_root / "cache", spelled, main_root)), entry

            main_key, _ = key_and_entry(main_root, main_root)
            tree_key, tree_entry = key_and_entry(tree_root, Path(str(tree_root).upper()))
            self.assertIsNotNone(main_key)
            self.assertEqual(main_key, tree_key)
            self.assertIn(str(tree_root / "Source"), tree_entry["command"])
            (tree_root / "Source/Core/B.h").write_text("int changed;\n", encoding="utf-8")
            self.assertNotEqual(key_and_entry(tree_root, tree_root)[0], main_key)   # 워크트리 헤더 내용이 키에 든다

            cache_dir = Path(temporary) / "cache"
            ResultCache(cache_dir, main_root, main_root).write("k1", f"{main_root / 'Source/Core/A.cpp'}:1:1: warning: x [c]\n{pch_dir / 'pch.h'}")
            self.assertEqual(ResultCache(cache_dir, tree_root, main_root).read("k1"),f"{tree_root / 'Source/Core/A.cpp'}:1:1: warning: x [c]\n{pch_dir / 'pch.h'}")


class CacheHitTest(unittest.TestCase):
    """적중은 항목의 쓰기 시각을 올린다(`clean-dev-caches` 의 LRU 가 이 시각으로 지운다). 키 재료(컴파일러 · 시스템 포함)를 읽는 규칙도 본다."""

    def test_hit_touches_entry(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            cache_dir, tree = Path(temporary) / "cache", Path(temporary)
            cache = ResultCache(cache_dir, tree, tree)
            old = time.time() - 30 * 86400
            cache.write("aa1", "out")
            path = cache_dir / "aa" / "aa1.txt"
            os.utime(path, (old, old))
            self.assertEqual(cache.read("aa1"), "out")
            self.assertGreater(path.stat().st_mtime, old + 86400)

    def test_system_include_and_compiler_are_read_from_the_driver_output(self) -> None:
        line = ' "clang.exe" "-cc1" "-triple" "x86_64-pc-windows-msvc19.51.36260" "-internal-isystem" "C:\\VC\\14.51\\include" "-internal-externc-isystem" "/usr/include"'
        self.assertEqual(SYSTEM_INCLUDE_PATTERN.findall(line), ["x86_64-pc-windows-msvc19.51.36260", "C:\\VC\\14.51\\include", "/usr/include"])
        self.assertEqual(find_compiler({"command": '"C:/a b/clang-cl.exe" /c x.cpp'}), "C:/a b/clang-cl.exe")
        self.assertEqual(find_compiler({"command": "/usr/bin/clang++ -c x.cpp"}), "/usr/bin/clang++")


# ------------------------------------------------------------------------------
# shader-syntax-check 의 회귀 검사 — 계획 읽기, include 닫힘으로 진입점 고르기, define 덮기, 도구별 명령 만들기.
# ------------------------------------------------------------------------------
MAIN_ROOT = get_main_working_tree(get_project_root())   # 워크트리에는 build 가 없다
DXC = MAIN_ROOT / "build/vcpkg_installed/x64-windows" / DXC_TOOL_PATH

PLAN = {
    ShaderPlanKey.includeRoots: ["engine/resource/shaders"],
    ShaderPlanKey.engineDefines: ["SW_MATERIAL_PADDING_FIELD=_swPad"],
    ShaderPlanKey.stages: {"vs": {ShaderPlanKey.macro: "SW_SHADER_STAGE_VERTEX", ShaderPlanKey.entry: "VSMain"}, "cs": {ShaderPlanKey.macro: "SW_SHADER_STAGE_COMPUTE", ShaderPlanKey.entry: "CSMain"}},
    ShaderPlanKey.formats: {"dx11": {"vs": ["fxc", "/T", "vs_5_0", "/Ges", "/Zpr", "/D", "DX11=1"]},
                "vk": {"vs": ["dxc", "-T", "vs_6_6", "-Zpr", "-spirv", "-D", "VULKAN=1"]},
                "web": {"vs": ["dxc", "-T", "vs_6_6", "-Zpr", "-spirv", "-D", "WEBGPU=1"]}},
    ShaderPlanKey.formatDefines: {"dx11": [], "vk": [], "web": ["SW_STAGE_TEXTURE_UNIT_LIMIT=16", "SW_STAGE_STORAGE_BUFFER_LIMIT=10"]},
    ShaderPlanKey.requests: [{ShaderPlanKey.source: "Game/Pack/shaders/a.hlsl", ShaderPlanKey.entry: "", ShaderPlanKey.stage: "vs", ShaderPlanKey.defines: ["A=1"], ShaderPlanKey.formats: ["dx11", "vk"]}],
}
ALL = ("dx11", "vk", "web")


class IncludeRootsTest(unittest.TestCase):
    def test_plan_root_is_the_shader_folder_on_disk(self) -> None:
        """계획의 루트를 에셋 id 로 읽으면 resource 폴더가 두 번 들어가 모든 셰이더가 include 를 찾지 못한다."""
        self.assertEqual(find_include_roots(PLAN, Path("C:/t")), [Path("C:/t") / make_source_disk_path("engine/shaders")])


class ReadVariantsTest(unittest.TestCase):
    def test_empty_entry_takes_the_stage_default_and_source_is_lowercase(self) -> None:
        self.assertEqual(read_variants(PLAN), [ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", ("A=1",), ("dx11", "vk"))])


class DisallowedWarningTest(unittest.TestCase):
    """엔진 `ShaderWarningPolicy::findDisallowedWarnings` 와 같은 판정이다 — 도구가 통과시킨 셰이더가 엔진에서 지지 않게."""

    def test_compiler_warning_lines_outside_the_list_are_kept(self) -> None:
        text = "\n".join(["a.hlsl(3,5): warning X4000: use of potentially uninitialized variable",
                          "a.hlsl:4:1: warning: unused [-Wunused-value]",
                          "warning: tint said",
                          "a.hlsl(9,1): warning X3571: pow(f, e)",
                          "    int x = 0;"])
        self.assertEqual(find_disallowed_warnings(text, ["X3571"]), ["a.hlsl(3,5): warning X4000: use of potentially uninitialized variable",
                                                                     "a.hlsl:4:1: warning: unused [-Wunused-value]", "warning: tint said"])


class SelectVariantsTest(unittest.TestCase):
    def test_header_reached_through_include_root_selects_its_entry_shaders(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary).resolve()
            root = project / make_source_disk_path("engine/shaders")
            header = write(root / "binding.hlsli", '#include "deep/slots.hlsli"\n')
            deep = write(root / "deep/slots.hlsli")
            lonely = write(root / "unused.hlsli")
            write(project / make_source_disk_path("game/pack/shaders/a.hlsl"), '#include "binding.hlsli"\n')
            write(project / make_source_disk_path("game/pack/shaders/b.hlsl"), "float4 VSMain() : SV_Position { return 0; }\n")
            list_variant = [ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", (), ALL), ShaderVariant("game/pack/shaders/b.hlsl", "VSMain", "vs", (), ALL),
                            ShaderVariant("game/pack/shaders/generated.hlsl", "VSMain", "vs", (), ALL)]   # 디스크에 없는 생성 소스
            selected, unreached = select_variants(list_variant, [deep, lonely], project, [root])
            self.assertEqual([variant.source for variant in selected], ["game/pack/shaders/a.hlsl"])
            self.assertEqual(unreached, [lonely.resolve()])
            selected, _ = select_variants(list_variant, [header], project, [root])
            self.assertEqual(len(selected), 1)


class CoverVariantsTest(unittest.TestCase):
    def test_keeps_first_variant_and_variants_with_new_define(self) -> None:
        def make(*defines: str) -> ShaderVariant:
            return ShaderVariant("s.hlsl", "PSMain", "ps", defines, ALL)

        list_variant = [make("A=1"), make("A=1", "B=1"), make("B=1"), make("A=0"), ShaderVariant("s.hlsl", "PSAlt", "ps", ("A=1",), ALL)]
        self.assertEqual(cover_variants(list_variant), [make("A=1"), make("A=1", "B=1"), make("A=0"), list_variant[-1]])


class HeaderProbeTest(unittest.TestCase):
    def test_probe_includes_only_the_header_and_marker_on_first_line_skips_it(self) -> None:
        plan = {**PLAN, ShaderPlanKey.pixelStage: "ps", ShaderPlanKey.stages: {**PLAN[ShaderPlanKey.stages], "ps": {ShaderPlanKey.macro: "SW_SHADER_STAGE_PIXEL", ShaderPlanKey.entry: "PSMain"}}}
        with tempfile.TemporaryDirectory() as temporary:
            content = Path(temporary).resolve() / "Content"
            header = write(content / "engine/resource/shaders/a.hlsli", "float f() { return 0; }\n")
            marked = write(content / "engine/resource/shaders/b.hlsli", "// skip-me — 진입점이 먼저 정의한다\n")
            self.assertTrue(is_standalone_header(header, "skip-me"))
            self.assertFalse(is_standalone_header(marked, "skip-me"))
            work = Path(temporary) / "work"
            work.mkdir()
            [variant] = write_header_probes(plan, [header], content.parent, work)
            self.assertEqual((variant.entry, variant.stage, variant.defines), ("PSMain", "ps", ()))
            probe = Path(variant.source).read_text(encoding="utf-8")
            self.assertEqual(probe.splitlines()[0], f'#include "{header.as_posix()}"')
            self.assertIn("PSMain", probe)


class MakeCompileCommandTest(unittest.TestCase):
    def test_fxc_and_dxc_take_their_own_flag_form_and_all_define_sources(self) -> None:
        project, root = Path("C:/t"), Path("C:/t") / make_source_disk_path("engine/shaders")
        variant = ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", ("A=1",), ALL)
        fxc = make_compile_command(PLAN, "dx11", variant, project, [root], Path("fxc.exe"), Path("out.bin"))
        self.assertEqual(fxc[:8], ["fxc.exe", "/nologo", "/T", "vs_5_0", "/Ges", "/Zpr", "/D", "DX11=1"])
        self.assertIn("/E", fxc)
        self.assertEqual(fxc[-3:], ["/Fo", "out.bin", str(project / make_source_disk_path(variant.source))])
        dxc = make_compile_command(PLAN, "vk", variant, project, [root], Path("dxc.exe"), Path("out.bin"))
        for define in ("A=1", "SW_MATERIAL_PADDING_FIELD=_swPad", "SW_SHADER_STAGE_VERTEX=1"):
            self.assertEqual(dxc[dxc.index(define) - 1], "-D")
        self.assertEqual(dxc[dxc.index(str(root)) - 1], "-I")
        self.assertNotIn("/nologo", dxc)
        self.assertNotIn("SW_STAGE_TEXTURE_UNIT_LIMIT=16", dxc)

    def test_syntax_check_define_drops_message_text_in_the_shader_header(self) -> None:
        # 메시지를 켠 변형은 글 → 번호 단계가 없는 이 명령에서 늘 졌다. 셰이더가 읽는 이름과 명령이 거는 이름이 갈리면 다시 진다.
        project = Path("C:/t")
        variant = ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", (), ALL)
        header = (get_project_root() / "Content/engine/resource/shaders/shared/gpu/gpu_message_ids.hlsli").read_text(encoding="utf-8")
        self.assertIn(f"defined( {SYNTAX_CHECK_DEFINE.partition('=')[0]} )", header)
        for format_name, flag in (("dx11", "/D"), ("vk", "-D")):
            command = make_compile_command(PLAN, format_name, variant, project, [], Path("tool.exe"), Path("out.bin"))
            self.assertEqual(command[command.index(SYNTAX_CHECK_DEFINE) - 1], flag)

    def test_format_defines_reach_only_their_format(self) -> None:
        # 웹 형식의 단계 한도 define 이 빠지면 단계 텍스처 예산의 갈래(common.hlsli SW_SURFACE_READS_*)를 구문 검사하지 못한다(쿠커 makeFullDesc 와 같은 define).
        project, root = Path("C:/t"), Path("C:/t") / make_source_disk_path("engine/shaders")
        variant = ShaderVariant("game/pack/shaders/a.hlsl", "VSMain", "vs", (), ALL)
        web = make_compile_command(PLAN, "web", variant, project, [root], Path("dxc.exe"), Path("out.spv"))
        for define in PLAN[ShaderPlanKey.formatDefines]["web"]:
            self.assertEqual(web[web.index(define) - 1], "-D")


class ResultCacheTest(unittest.TestCase):
    @unittest.skipUnless(DXC.is_file(), "본 트리 vcpkg 의 dxc 가 없다")
    def test_second_run_hits_and_read_header_change_or_failure_runs_again(self) -> None:
        """같은 입력은 두 번째에 적중하고, 읽은 include 가 바뀌거나 define 이 바뀌면 다시 돈다. 진 변형은 적지 않아 늘 다시 돈다."""
        plan = {ShaderPlanKey.includeRoots: ["engine/resource/shaders"], ShaderPlanKey.engineDefines: [], ShaderPlanKey.formatDefines: {"vk": []}, ShaderPlanKey.wgslFormat: "web", ShaderPlanKey.tint: [],
                ShaderPlanKey.stages: {"vs": {ShaderPlanKey.macro: "SW_SHADER_STAGE_VERTEX", ShaderPlanKey.entry: "VSMain"}}, ShaderPlanKey.formats: {"vk": {"vs": ["dxc", "-T", "vs_6_0", "-spirv"]}}}
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary).resolve()
            shaders = project / make_source_disk_path("engine/shaders")
            write(Path(temporary) / "Config/Dev/DevConfig.json", json.dumps({"_comment": "테스트 표", DevConfigSection._shaderWarning: {ScriptMember.ShaderWarningPolicy._listAllowed: []}}))
            header = write(shaders / "inc.hlsli", "float4 f() { return 1; }\n")
            write(shaders / "unused.hlsli", "\n")
            source = write(shaders / "a.hlsl", '#include "inc.hlsli"\nfloat4 VSMain() : SV_Position { return f(); }\n')
            variant = ShaderVariant("engine/shaders/a.hlsl", "VSMain", "vs", (), ("vk",))

            def run(*list_variant: ShaderVariant) -> tuple[int, str]:
                with tempfile.TemporaryDirectory() as work, mock.patch("lint.tool_checks.SHADER_SYNTAX_CACHE_DIR", Path(temporary) / "cache"), \
                     mock.patch("lint.tool_checks.lower_priority"), mock.patch("sys.stdout", new_callable=io.StringIO) as output:
                    result = ShaderSyntaxCommand()._compile(plan, list(list_variant), ["vk"], project, [shaders], MAIN_ROOT,
                                                            mock.Mock(preset="Ninja-Release", jobs=2), Path(work), CheckReport())
                return result, output.getvalue()

            self.assertIn("캐시 적중 0/1", run(variant)[1])
            self.assertIn("캐시 적중 1/1", run(variant)[1])
            write(shaders / "unused.hlsli", "// changed\n")
            self.assertIn("캐시 적중 1/1", run(variant)[1])   # 읽지 않은 파일
            write(header, "float4 f() { return 2; }\n")
            self.assertIn("캐시 적중 0/1", run(variant)[1])   # 읽은 include
            self.assertIn("캐시 적중 0/1", run(ShaderVariant("engine/shaders/a.hlsl", "VSMain", "vs", ("X=1",), ("vk",)))[1])   # define
            write(source, "float4 VSMain() : SV_Position { return undefined_thing; }\n")
            for _ in range(2):
                result, output = run(variant)
                self.assertEqual(result, ExitCode.FAILURE)
                self.assertIn("캐시 적중 0/1", output)   # 진 것은 적지 않는다


class ReadProblemsTest(unittest.TestCase):
    def test_error_line_before_a_long_shutdown_log_is_kept(self) -> None:
        shutdown = [f"[Info] shutdown stage {index}" for index in range(100)]
        self.assertEqual(read_problems("\n".join(["[Error] module load failed", *shutdown])), ["[Error] module load failed"])


class ReadDiagnosticsTest(unittest.TestCase):
    """줄 꼴은 dxc 1.9 · fxc 10.0.26100 이 실제로 낸 것이다."""

    def read(self, *lines: str, allowed: tuple[str, ...] = ()) -> list[tuple[str, int, int, str, str]]:
        source = Path(tempfile.gettempdir()) / "a.hlsl"
        return [(item.path.name, item.line, item.column, item.severity, item.message) for item in read_diagnostics("\n".join(lines), source, list(allowed))]

    def test_dxc_and_fxc_lines_are_read_and_notes_are_not(self) -> None:
        self.assertEqual(self.read("In file included from C:/t/a.hlsl:1:", "C:/t/sub/inc.hlsli:3:12: error: use of undeclared identifier 'x'", "    return x;", "           ^",
                                   "C:/t/a.hlsl:2:1: note: declared here", "C:/t/a.hlsl:1:10: fatal error: 'gone.hlsli' file not found"),
                         [("inc.hlsli", 3, 12, "error", "use of undeclared identifier 'x'"), ("a.hlsl", 1, 10, "error", "'gone.hlsli' file not found")])
        self.assertEqual(self.read("C:\\t (1)\\b.hlsli(3,12-25): error X3004: undeclared identifier 'x'", "C:\\t\\b.hlsli(7): error X3000: syntax error", "", "compilation failed; no code produced"),
                         [("b.hlsli", 3, 12, "error", "X3004: undeclared identifier 'x'"), ("b.hlsli", 7, 1, "error", "X3000: syntax error")])

    def test_error_without_line_goes_to_the_source_and_allowed_warning_is_dropped(self) -> None:
        self.assertEqual(self.read("error: validation errors", "error X3501: 'PSMain': entrypoint not found", "C:/t/b.hlsl(9,1): warning X3571: pow(f, e)", "C:/t/b.hlsl(9,1): warning X4000: uninitialized",
                                   allowed=("X3571",)),
                         [("a.hlsl", 1, 1, "error", "validation errors"), ("a.hlsl", 1, 1, "error", "X3501: 'PSMain': entrypoint not found"), ("b.hlsl", 9, 1, "warning", "X4000: uninitialized")])


class ReportTest(unittest.TestCase):
    @unittest.skipUnless(DXC.is_file(), "본 트리 vcpkg 의 dxc 가 없다")
    def test_report_places_header_error_and_lists_unreached_files(self) -> None:
        plan = {**PLAN, ShaderPlanKey.engineDefines: [], ShaderPlanKey.pixelStage: "vs", ShaderPlanKey.wgslFormat: "web", ShaderPlanKey.tint: [], ShaderPlanKey.formats: {"vk": {"vs": ["dxc", "-T", "vs_6_0", "-spirv"]}},
                ShaderPlanKey.requests: [{ShaderPlanKey.source: "engine/shaders/a.hlsl", ShaderPlanKey.entry: "", ShaderPlanKey.stage: "vs", ShaderPlanKey.defines: [define], ShaderPlanKey.formats: ["vk"]} for define in ("A=1", "B=1")]}
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary).resolve()
            shaders = project / make_source_disk_path("engine/shaders")
            write(project / "Config/Dev/DevConfig.json", json.dumps({"_comment": "테스트 표", DevConfigSection._shaderWarning: {ScriptMember.ShaderWarningPolicy._listAllowed: []}}))
            plan_file = write(project / "plan.json", json.dumps(plan))
            header = write(shaders / "inc.hlsli", "float4 f()\n{\n    return undefined_thing;\n}\n")
            lonely = write(shaders / "lonely.hlsli")
            source = write(shaders / "a.hlsl", '#include "inc.hlsli"\nfloat4 VSMain() : SV_Position { return f(); }\n')
            report_file = project / "report/report.json"
            report_file.parent.mkdir()
            context = ScriptContext(project)
            context.__dict__["main_root"] = MAIN_ROOT   # cached_property 를 채운다(임시 폴더는 git 저장소가 아니다)

            def run(*list_argument: object) -> int:
                command = ShaderSyntaxCommand()
                command.parser = argparse.ArgumentParser()
                command.add_arguments(command.parser)
                with mock.patch("lint.tool_checks.SHADER_SYNTAX_CACHE_DIR", project / "cache"), mock.patch("lint.tool_checks.lower_priority"), mock.patch("sys.stdout", new_callable=io.StringIO):
                    return command.run(context, command.parser.parse_args([str(argument) for argument in list_argument]))

            self.assertEqual(run("--files", header, lonely, "--plan", plan_file, "--report", report_file), ExitCode.FAILURE)
            report = json.loads(report_file.read_text(encoding="utf-8"))
            self.assertEqual((report["sources"], report["unreached"]), ([str(source)], [str(lonely)]))
            [row] = report["diagnostics"]
            self.assertEqual((row["source"], row["path"], row["line"], row["column"], row["severity"]), (str(source), str(header), 3, 12, "error"))
            self.assertEqual(row["variants"], ["[vk] VSMain (vs) A=1", "[vk] VSMain (vs) B=1"])
            self.assertEqual([path.name for path in report_file.parent.iterdir()], ["report.json"])   # 중간 산출물 폴더는 남지 않는다

            report_file.unlink()
            self.assertEqual(run("--files", header, "--preset", "No-Such-Preset", "--report", report_file), ExitCode.USAGE_ERROR)   # App 이 없어 계획을 못 쓴다
            self.assertFalse(report_file.exists())
            self.assertEqual(run("--write-plan", project / "written.json", "--preset", "No-Such-Preset"), ExitCode.USAGE_ERROR)   # 계획만 쓰는 길도 같은 까닭으로 멈춘다
            self.assertFalse((project / "written.json").exists())


class DependencyDumpTest(unittest.TestCase):
    def test_reads_one_path_per_line_with_spaces_kept(self) -> None:
        # dxc 1.9 `-M` 의 실제 꼴: 첫 줄에 대상과 원본, 다음 줄마다 파일 하나(공백 경로를 이스케이프하지 않는다).
        dump = "C:\\t\\a.hlsl: C:\\t\\a.hlsl \\\n C:\\t/inc.hlsli \\\n C:\\t\\sub dir\\inc2.hlsli\n\n"
        self.assertEqual(read_dependency_dump(dump), ["C:\\t\\a.hlsl", "C:\\t/inc.hlsli", "C:\\t\\sub dir\\inc2.hlsli"])


# ------------------------------------------------------------------------------
# vcpkg 매니페스트 포맷 회귀 검사 — `--check` 는 어긋난 파일을 알리고 고치지 않으며, 고치는 쪽은 다른 파일만 다시 쓴다. 명령이 없거나 지면 오류다.
# ------------------------------------------------------------------------------
FAKE_VCPKG = """
import json, sys
assert sys.argv[1] == "format-manifest"
for path in sys.argv[2:]:
    with open(path, encoding="utf-8") as handle:
        manifest = json.load(handle)
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(json.dumps(manifest, sort_keys=True))
"""
UNSORTED = '{"b": 1, "a": 2}'
SORTED = '{"a": 2, "b": 1}'


class FormatArgumentTest(unittest.TestCase):
    def test_files_are_taken_with_and_without_the_option(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            write(root / "a.h")
            write(root / "b.h")
            parser = argparse.ArgumentParser()
            FormatCommand().add_arguments(parser)
            for list_argument, expected in ((["a.h", "b.h"], ("a.h", "b.h")), (["--files", "a.h", "b.h"], ("a.h", "b.h")), (["--check", "b.h"], ("b.h",))):
                self.assertEqual(FormatCommand.select_scope(root, parser.parse_args(list_argument)).list_file, expected, list_argument)


class VcpkgManifestFormatTest(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        (self.folder / "fake.py").write_text(FAKE_VCPKG, encoding="utf-8")
        self.command = [sys.executable, self.folder / "fake.py"]

    def make_manifest(self, name: str, text: str) -> Path:
        path = self.folder / name / "vcpkg.json"
        path.parent.mkdir()
        path.write_text(text, encoding="utf-8")
        return path

    def test_check_reports_without_writing(self) -> None:
        manifest = self.make_manifest("a", UNSORTED)
        self.assertNotEqual(0, run_vcpkg_manifest_format([manifest], check_only=True, vcpkg_command=self.command))
        self.assertEqual(UNSORTED, manifest.read_text(encoding="utf-8"))

    def test_fix_rewrites_and_check_then_passes(self) -> None:
        list_manifest = [self.make_manifest("a", UNSORTED), self.make_manifest("b", SORTED)]
        self.assertEqual(0, run_vcpkg_manifest_format(list_manifest, check_only=False, vcpkg_command=self.command))
        self.assertEqual([SORTED, SORTED], [path.read_text(encoding="utf-8") for path in list_manifest])
        self.assertEqual(0, run_vcpkg_manifest_format(list_manifest, check_only=True, vcpkg_command=self.command))

    def test_failing_or_missing_command_is_error(self) -> None:
        broken = self.make_manifest("a", "{")
        self.assertNotEqual(0, run_vcpkg_manifest_format([broken], check_only=False, vcpkg_command=self.command))
        self.assertEqual("{", broken.read_text(encoding="utf-8"))
        self.assertNotEqual(0, run_vcpkg_manifest_format([broken], check_only=True, vcpkg_command=[self.folder / "missing"]))


if __name__ == "__main__":
    unittest.main()
