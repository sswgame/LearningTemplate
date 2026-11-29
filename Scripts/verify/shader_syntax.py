#!/usr/bin/env python3
"""
Scripts/verify/shader_syntax.py

바뀐 셰이더를 쿠커와 같은 인자로 dxc · fxc 실행 파일에 넣어 컴파일만 해 본다. 엔진을 짓지 못하는 워크트리에서 셰이더를 고친 뒤 통합 쿠킹 전에 오류를 본다
(`syntax` 의 셰이더 판. 언리얼 `ShaderCompileWorker` 가 작업 파일을 받아 컴파일하는 자리).

  py -3 -m Scripts shader-syntax --changed [기준]              # 기준(기본 origin/main)과 다른 .hlsl · .hlsli 가 닿는 진입점 셰이더
  py -3 -m Scripts shader-syntax --files Content/engine/shaders/post_bloom.hlsl
  … --formats dx11,web        # 형식 폴더 이름(계획의 `formats` 열쇠 — dx11 · dx12 · vk · gl · web 꼴), 기본은 계획의 모든 형식
  … --variants all            # 변형을 모두(기본 cover: 진입점마다 define 하나하나가 한 번은 들게 고른 변형만)
  … --plan <파일>             # 앞서 쓴 계획을 다시 쓴다(없으면 본 트리 App 으로 새로 쓴다)

무엇을 컴파일하는가는 손으로 적지 않는다. 본 트리가 지은 App 의 `--cook-shaders -shader-plan=<파일>`(ShaderCookDriver::writeCompilePlan)이
쿠킹 요청 · 엔진 define(엔진 텍스처 칸 · 빛 종류 마스크 · 렌더 정책) · 스테이지 매크로 · 형식마다의 명령줄 인자와 define(단계 바인딩 한도) · Tint 인자를 JSON 으로 쓰고, 이 명령은 그 계획을
이 트리의 `Content/` 소스로 돌린다. 컴파일러는 본 트리의 것이다(dxc 는 엔진이 싣는 vcpkg 판, tint 는 App 옆, fxc 는 Windows SDK).

보지 못하는 것: 계획은 본 트리 바이너리 · 콘텐츠의 것이라 이 트리가 C++ 표(엔진 텍스처 칸 · 인자)나 요청(패스 표 · 머티리얼)을 바꿨으면 그 몫은 통합 쿠킹이 본다.
머티리얼 그래프가 만드는 소스(디스크에 없는 셰이더)와 GL SPIR-V 패치(바이트 고치기라 실패하지 않는다)는 건너뛴다. 리플렉션 · 바인딩 계약 검사는 쿠킹이 한다.

종료 코드: 컴파일이 진 변형이 있으면 FAILURE.
"""

from __future__ import annotations

import argparse
import json
import re
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

from common.command import Command, ScriptContext
from common.compile_database import DEFAULT_BASE, lower_priority
from common.exit_code import ExitCode
from common.git import find_merge_base, list_changed_files
from common.host_platform import executable_name, is_windows_host
from common.paths import get_bin_dir, get_build_dir
from common.run_process import run_process

DEFAULT_PRESET = "Ninja-Release"
DEFAULT_JOBS = 8
SHADER_EXTENSIONS = {".hlsl", ".hlsli"}
INCLUDE_PATTERN = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)
ERROR_PATTERN = re.compile(r"error", re.IGNORECASE)
MAX_ERRORS_PER_VARIANT = 6
#: vcpkg 가 dxc · tint 를 두는 자리(본 트리 `build/vcpkg_installed/<트리플릿>/tools/…`). 엔진이 싣는 dxcompiler 와 같은 판이다.
DXC_TOOL_PATH = Path("tools/directx-dxc") / executable_name("dxc")
FXC_SDK_GLOB = "Windows Kits/10/bin/*/x64/fxc.exe"
PLAN_TIMEOUT_SECONDS = 600


@dataclass(frozen=True)
class ShaderVariant:
    """계획의 요청 하나. 형식 인자는 계획의 `formats` 칸이고, @p formats 는 쿠커가 이 요청을 굽는 형식 폴더다(`locateBinary`)."""
    source: str
    entry: str
    stage: str
    defines: tuple[str, ...]
    formats: tuple[str, ...]


def read_variants(plan: dict) -> list[ShaderVariant]:
    """계획의 요청. 진입점이 비었으면 스테이지 기본 진입점이다(쿠커 `ShaderStageInfo::resolveEntryPoint` 와 같은 규칙)."""
    if plan["requests"] and "formats" not in plan["requests"][0]:
        raise SystemExit("[shader-syntax] 계획의 요청에 formats 칸이 없다 — App 을 다시 지어 계획을 새로 쓴다")
    list_variant = []
    for request in plan["requests"]:
        entry = request["entry"] or plan["stages"][request["stage"]]["entry"]
        list_variant.append(ShaderVariant(request["source"].lower(), entry, request["stage"], tuple(request["defines"]), tuple(request["formats"])))
    return list_variant


def find_include(name: str, list_folder: list[Path]) -> Path | None:
    """`#include "name"` 을 @p list_folder 차례로 찾는다. 없으면 None."""
    for folder in list_folder:
        candidate = folder / name
        if candidate.is_file():
            return candidate.resolve()
    return None


def collect_include_closure(source: Path, list_root: list[Path], cache: dict[Path, tuple[Path, ...]]) -> set[Path]:
    """@p source 와 그것이 (거쳐서라도) include 하는 파일 모두. 찾는 차례는 include 한 파일의 폴더, 주 소스 폴더, include 루트(엔진 해석기와 같은 차례에 DXC 의 상대 찾기를 더한 것)다."""
    list_search = [source.parent, *list_root]
    visited: set[Path] = set()
    list_pending = [source.resolve()]
    while list_pending:
        path = list_pending.pop()
        if path in visited:
            continue
        visited.add(path)
        if path not in cache:
            text = path.read_text(encoding="utf-8", errors="replace")
            found = (find_include(name, [path.parent, *list_search]) for name in INCLUDE_PATTERN.findall(text))
            cache[path] = tuple(include for include in found if include is not None)
        list_pending.extend(cache[path])
    return visited


def select_variants(list_variant: list[ShaderVariant], list_changed: list[Path], content_root: Path, list_root: list[Path]) -> tuple[list[ShaderVariant], list[Path]]:
    """바뀐 파일을 (거쳐서라도) include 하는 진입점 셰이더의 변형. 둘째는 어느 요청에도 닿지 않은 바뀐 파일이다. 디스크에 없는 소스(생성 셰이더)는 뺀다."""
    set_changed = {path.resolve() for path in list_changed}
    cache: dict[Path, tuple[Path, ...]] = {}
    map_closure: dict[str, set[Path]] = {}
    selected: list[ShaderVariant] = []
    reached: set[Path] = set()
    for variant in list_variant:
        if variant.source not in map_closure:
            source = content_root / variant.source
            map_closure[variant.source] = collect_include_closure(source, list_root, cache) if source.is_file() else set()
        touched = map_closure[variant.source] & set_changed
        if touched:
            selected.append(variant)
            reached |= touched
    return selected, sorted(set_changed - reached)


def cover_variants(list_variant: list[ShaderVariant]) -> list[ShaderVariant]:
    """(소스, 진입점, 스테이지, 형식)마다 첫 변형과, 앞 변형에 없던 define 을 가진 변형만 남긴다(쿠커 표본 굽기 `ShaderCookSampleAxis::PermutationDefine` 과 같은 덮기).
    형식이 열쇠에 드는 것은 일부 형식에만 굽는 변형(변위)이 모든 형식에 굽는 변형을 덮어 그 형식을 빠뜨리지 않게 하려는 것이다."""
    map_covered: dict[tuple[str, str, str, tuple[str, ...]], set[str]] = {}
    list_kept = []
    for variant in list_variant:
        key = (variant.source, variant.entry, variant.stage, variant.formats)
        covered = map_covered.get(key)
        if covered is None or not covered.issuperset(variant.defines):
            list_kept.append(variant)
            map_covered.setdefault(key, set()).update(variant.defines)
    return list_kept


def make_compile_command(plan: dict, format_name: str, variant: ShaderVariant, content_root: Path, list_root: list[Path], compiler: Path, output: Path) -> list[str]:
    """변형 하나를 형식 @p format_name 으로 컴파일하는 명령. 계획의 인자 첫 칸이 도구(dxc · fxc)다 — 플래그 꼴(`-` · `/`)이 도구마다 다르다."""
    tool, *list_argument = plan["formats"][format_name][variant.stage]
    flag = "/" if tool == "fxc" else "-"
    source = content_root / variant.source
    command = [str(compiler), *(["/nologo"] if tool == "fxc" else []), *list_argument, f"{flag}E", variant.entry]
    for folder in [source.parent, *list_root]:
        command += [f"{flag}I", str(folder)]
    stage_macro = plan["stages"][variant.stage]["macro"]
    for define in [*variant.defines, *plan["engineDefines"], f"{stage_macro}=1", *plan["formatDefines"][format_name]]:
        command += [f"{flag}D", define]
    return [*command, f"{flag}Fo", str(output), str(source)]


def find_fxc() -> Path | None:
    """가장 새 Windows SDK 의 fxc.exe. 엔진의 FXC 는 System32 d3dcompiler_47 을 부르고 SDK 의 fxc 도 같은 라이브러리를 싣는다."""
    list_found = sorted(Path("C:/Program Files (x86)").glob(FXC_SDK_GLOB))
    return list_found[-1] if list_found else None


def read_problems(output: str) -> list[str]:
    """컴파일러 출력의 오류 줄(앞 몇 줄). 오류 줄이 없으면 끝 글."""
    list_line = [line for line in output.splitlines() if ERROR_PATTERN.search(line)]
    return list_line[:MAX_ERRORS_PER_VARIANT] or [output.strip()[-400:]]


class ShaderSyntaxCommand(Command):
    name = "shader-syntax"
    help = "바뀐 셰이더를 쿠커와 같은 인자로 dxc · fxc 에 넣어 컴파일만 해 본다(빌드 없이, 본 트리 App 의 컴파일 계획) — --changed [기준] · --files · --formats · --variants cover|all · --plan · --jobs"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--changed", nargs="?", const=DEFAULT_BASE, metavar="기준", help=f"기준(기본 {DEFAULT_BASE})과 다른 Content 의 .hlsl · .hlsli")
        parser.add_argument("--files", nargs="+", type=Path, default=[], help="지정한 셰이더 파일(.hlsli 는 include 하는 진입점으로)")
        parser.add_argument("--formats", help="쉼표로 가른 형식 폴더 이름(계획의 formats 열쇠). 기본은 계획의 모든 형식")
        parser.add_argument("--variants", choices=("cover", "all"), default="cover", help="cover: 진입점마다 define 마다 한 번은 드는 변형만(기본), all: 모두")
        parser.add_argument("--plan", type=Path, help="앞서 쓴 컴파일 계획(JSON). 없으면 본 트리 App 으로 새로 쓴다")
        parser.add_argument("--jobs", type=int, default=DEFAULT_JOBS, help=f"동시 컴파일 수(기본 {DEFAULT_JOBS})")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help=f"계획을 쓸 App 과 tint 의 프리셋(기본 {DEFAULT_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.changed is None and not args.files:
            self.parser.error("--changed [기준] 또는 --files 를 준다")
        tree_root, main_root = context.root, context.main_root
        list_changed = [path if path.is_absolute() else tree_root / path for path in args.files]
        if args.changed is not None:
            list_changed += [tree_root / path for path in list_changed_files(tree_root, find_merge_base(tree_root, args.changed), pathspec=["Content"], diff_filter="ACM")]
        list_changed = [path for path in list_changed if path.suffix.lower() in SHADER_EXTENSIONS]
        if not list_changed:
            print("[shader-syntax] 바뀐 셰이더가 없다")
            return ExitCode.PASSED

        with tempfile.TemporaryDirectory(prefix="sw-shader-syntax-") as work:
            work_folder = Path(work)
            plan = self._read_plan(args, main_root, work_folder)
            if plan is None:
                return ExitCode.USAGE_ERROR
            content_root = tree_root / "Content"
            list_root = [content_root / relative for relative in plan["includeRoots"]]
            selected, list_unreached = select_variants(read_variants(plan), list_changed, content_root, list_root)
            for path in list_unreached:
                print(f"[shader-syntax] 건너뜀(어느 쿠킹 요청도 include 하지 않는다): {path.relative_to(tree_root).as_posix()}")
            if args.variants == "cover":
                selected = cover_variants(selected)
            list_format = args.formats.split(",") if args.formats else list(plan["formats"])
            unknown = [name for name in list_format if name not in plan["formats"]]
            if unknown:
                print(f"[shader-syntax] 계획에 없는 형식: {', '.join(unknown)} (있는 것: {', '.join(plan['formats'])})")
                return ExitCode.USAGE_ERROR
            return self._compile(plan, selected, list_format, content_root, list_root, main_root, args, work_folder)

    def _read_plan(self, args: argparse.Namespace, main_root: Path, work_folder: Path) -> dict | None:
        """--plan 을 읽거나 본 트리 App 으로 새로 쓴다. 못 하면 까닭을 찍고 None."""
        plan_file = args.plan
        if plan_file is None:
            app = get_bin_dir(args.preset, main_root) / executable_name("App")
            if not app.is_file():
                print(f"[shader-syntax] {app} 가 없다 — 본 트리를 지은 뒤 돌린다(이 명령은 빌드하지 않는다)")
                return None
            plan_file = work_folder / "plan.json"
            result = run_process([app, "--cook-shaders", f"-shader-plan={plan_file}", "-unattended", f"-log-file={work_folder / 'plan.log'}"], cwd=main_root,
                                 timeout_seconds=PLAN_TIMEOUT_SECONDS)
            if not result.succeeded or not plan_file.is_file():
                print(f"[shader-syntax] 컴파일 계획을 쓰지 못했다(App 종료 코드 {result.return_code}) — 이 App 이 -shader-plan 을 모르면 본 트리를 다시 짓는다", result.stdout[-800:], sep="\n")
                return None
        plan = json.loads(plan_file.read_text(encoding="utf-8"))
        if "formatDefines" not in plan:
            print(f"[shader-syntax] 계획 {plan_file} 에 formatDefines(형식마다의 단계 한도 define)가 없다 — 이 App 은 옛 판이라 본 트리를 다시 짓는다")
            return None
        return plan

    def _compile(self, plan: dict, selected: list[ShaderVariant], list_format: list[str], content_root: Path, list_root: list[Path], main_root: Path,
                 args: argparse.Namespace, work_folder: Path) -> int:
        triplet = "x64-windows" if is_windows_host() else "x64-linux"
        map_compiler = {"dxc": get_build_dir("vcpkg_installed", main_root) / triplet / DXC_TOOL_PATH, "fxc": find_fxc()}
        tint = get_bin_dir(args.preset, main_root) / executable_name("tint")
        # 계획에 칸이 없는 스테이지는 그 형식이 굽지 않는다(ShaderTargetFormatInfo::hasStage — WebGPU 의 헐 · 도메인 · 지오메트리). 쿠커와 같이 뺀다.
        list_job = [(format_name, variant) for format_name in list_format for variant in selected if format_name in variant.formats]
        for tool in {plan["formats"][format_name][variant.stage][0] for format_name, variant in list_job}:
            if map_compiler[tool] is None or not map_compiler[tool].is_file():
                print(f"[shader-syntax] {tool} 실행 파일을 찾지 못했다: {map_compiler[tool]}")
                return ExitCode.USAGE_ERROR

        def compile_job(index: int) -> list[str]:
            format_name, variant = list_job[index]
            output = work_folder / f"{index}.{'spv' if format_name == plan['wgslFormat'] else 'bin'}"   # Tint 는 확장자로 입력 형식을 고른다
            command = make_compile_command(plan, format_name, variant, content_root, list_root, map_compiler[plan["formats"][format_name][variant.stage][0]], output)
            result = run_process(command)
            if result.return_code != 0:
                return read_problems(result.stdout + result.stderr)
            if format_name != plan["wgslFormat"]:
                return []
            # WGSL 은 쿠커처럼 SPIR-V 를 Tint 로 옮겨 본다(Dawn 의 WGSL 규칙은 SPIR-V 에 없다).
            translated = run_process([tint, *plan["tint"], "-o", work_folder / f"{index}.wgsl", output])
            return [] if translated.return_code == 0 else ["tint: " + line for line in read_problems(translated.stdout + translated.stderr)]

        lower_priority()
        started = time.monotonic()
        print(f"[shader-syntax] 변형 {len(selected)}개 × 형식 {len(list_format)}개 = {len(list_job)}개 · 동시 {args.jobs}", flush=True)
        failed_count = 0
        with ThreadPoolExecutor(args.jobs) as pool:
            for (format_name, variant), list_problem in zip(list_job, pool.map(compile_job, range(len(list_job)))):
                if not list_problem:
                    continue
                failed_count += 1
                defines = " ".join(variant.defines)
                print(f"  [{format_name}] {variant.source} {variant.entry} ({variant.stage}) {defines}", *(f"    {line}" for line in list_problem), sep="\n", flush=True)
        print(f"[shader-syntax] {'FAIL' if failed_count else 'OK'} — {len(list_job)}개 가운데 오류 {failed_count}개 ({time.monotonic() - started:.0f} s)")
        return ExitCode.FAILURE if failed_count else ExitCode.PASSED
