"""
shader-syntax-check 의 회귀 검사 — 계획 읽기, include 닫힘으로 진입점 고르기, define 덮기, 도구별 명령 만들기.

실행: python -X utf8 Scripts/lint/tests/test_shader_syntax_check.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import argparse
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.run_process import ExitCode  # noqa: E402
from assets.asset_guid import make_source_disk_path  # noqa: E402
from common.fixture_files import write_fixture_file as write  # noqa: E402
from common.git import get_main_working_tree  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.key_tables import DevConfigSection, ScriptMember, ShaderPlanKey  # noqa: E402
from common.script_command import ScriptContext  # noqa: E402
from lint.shader_syntax_check import (DXC_TOOL_PATH, CheckReport, ShaderSyntaxCommand, ShaderVariant, cover_variants, find_disallowed_warnings, find_include_roots,  # noqa: E402
                                  is_standalone_header, make_compile_command, read_dependency_dump, read_diagnostics, read_problems, read_variants, select_variants, write_header_probes)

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
                with tempfile.TemporaryDirectory() as work, mock.patch("lint.shader_syntax_check.CACHE_DIR", Path(temporary) / "cache"), \
                     mock.patch("lint.shader_syntax_check.lower_priority"), mock.patch("sys.stdout", new_callable=io.StringIO) as output:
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
                with mock.patch("lint.shader_syntax_check.CACHE_DIR", project / "cache"), mock.patch("lint.shader_syntax_check.lower_priority"), mock.patch("sys.stdout", new_callable=io.StringIO):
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


if __name__ == "__main__":
    unittest.main()
