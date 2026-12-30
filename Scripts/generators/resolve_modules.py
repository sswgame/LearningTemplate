"""
Scripts/generators/resolve_modules.py

모듈 해석 한 벌. 매니페스트(`common/module_manifest.py` 가 읽고 검사한 모델)를 이 구성(플랫폼 · 구성 · 빌드 타깃 · 정적 RHI)으로 해석해
CMake 가 include 하는 `ModuleResolution.cmake` 와 실행 파일에 드는 모듈 표(`Intermediate/Generated/sw/config/ModuleTable.gen.h`)를 쓴다. 런타임(`Engine/System/Module/ModuleCatalog`)은 표를 읽을 뿐
다시 해석하지 않는다. 에디터 모듈 창의 켜기 / 끄기 미리 보기는 표의 `resolve` 줄에 `--preview` 를 붙여 이 생성기를 다시 부른다.

모듈 표는 탭으로 나눈 UTF-8 줄이다(C++ 읽기: `ModuleCatalog::parseTable`). 정적 모듈 구성(배포 · 웹 · Android)은 빈 표다.
  resolve <파이썬> <인자>…                 (작업 폴더는 소스 트리)
  module <이름> <종류> <판> <기본 켜짐 0|1> <프로젝트 덮어쓰기 -|0|1> <의존,…> <App 에서 꺼진 까닭> <Server 에서 꺼진 까닭> <설명>
`module` 줄은 켜진 것이 적재 순서대로 먼저고 꺼진 것이 이름 순으로 뒤다. 까닭이 비면 그 실행에서 켜져 있다.

configure 는 이 명령을 따로 띄우지 않는다 — run-generators 가 생성기 뒤에 같은 프로세스에서 부른다(`--resolve-modules`). 구성 값(플랫폼 · 구성 · 빌드 타깃)은
CMake 가 project() 앞에 정해 넘기고(cmake/Modules/Config/BuildOptions.cmake), 게임 이름과 정적 구성의 RHI 백엔드(이름 · 모듈 · `auto` 의 플랫폼 기본)는 여기서 읽는다.

  python -m Scripts resolve-modules --output <빌드>/Intermediate/Config/ModuleResolution.cmake --header <빌드>/Intermediate/Generated/sw/config/ModuleTable.gen.h --platform Windows --configuration Dev --target-type Game
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field, replace
from pathlib import Path

from common.project_paths import SOURCE_FOLDER
from common.script_command import Command, ScriptContext  # noqa: E402
from common.key_tables import COOK_CONTRACT_CONFIG_RELATIVE, CookContractConfig  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from common.config_file import describe_path  # noqa: E402
from common.module_manifest import FOLLOWER_TYPES, GAME_DEPENDENCY_KEY, ModuleManifest, collect_dependency_closure, is_game_kit, read_module_manifests  # noqa: E402
from common.project_constants import GAME_NAME  # noqa: E402
from generators.generator_output import GeneratorError, record_read_files, require_build_output_dir, to_cmake_value, write_generated_file, write_input_list  # noqa: E402

TAG = "ModuleResolution"
PROJECT_MODULE = "SWGame"
SUBJECT = "Module"


@dataclass(frozen=True)
class BuildModuleContext:
    """이 구성. `target_type` 은 `SW_TARGET_TYPE`(Game 은 Client · Server 둘 다), `static_rhi_module` 은 정적 모듈 구성이 링크하는 RHI 모듈(동적이면 빈 글)."""
    platform: str
    configuration: str
    target_type: str
    game_name: str
    static_rhi_backend: str = ""
    static_rhi_module: str = ""
    prune_unused_kits: bool = False

    @property
    def build_targets(self) -> tuple[str, ...]:
        return ("Client", "Server") if self.target_type == "Game" else (self.target_type,)


@dataclass
class BuildModuleResolution:
    """해석 결과. `map_reason` 에 든 이름이 꺼진 모듈이다."""
    list_name: list[str]
    map_reason: dict[str, str] = field(default_factory=dict)
    list_active: list[str] = field(default_factory=list)
    list_unused: list[str] = field(default_factory=list)
    list_load_order: list[str] = field(default_factory=list)
    list_catalog: list[str] = field(default_factory=list)   # 모듈 표에 둘 모듈(정적 구성은 비어 있다)
    map_type_order: dict[str, list[str]] = field(default_factory=dict)   # 종류마다 꺼진 것까지 의존 순서로


def resolve_static_rhi_backend(platform: str, requested: str, contract: CookContractConfig) -> tuple[str, str]:
    """
    정적 모듈 구성이 Engine 에 링크할 RHI 백엔드의 (이름, 모듈 이름). @p requested 는 CMake 캐시 `SW_SHIPPING_RHI_BACKEND` 그대로다 — `auto` 나 쿠킹 표의 이름.

    `auto` 는 쿠킹 표 `platform_rhi_backends` 의 그 플랫폼 기본(`default`)이다. 표에 없는 플랫폼 · 이름(명령줄 이름 `dx12` · `vk` 포함)은 구성을 세운다.
    """
    name = requested
    if requested == "auto":
        if platform not in contract.map_default_backend_by_platform:
            raise GeneratorError(COOK_CONTRACT_CONFIG_RELATIVE, f"platform_rhi_backends 에 플랫폼 '{platform}' 줄이 없다 — 정적 모듈 구성이 링크할 기본 백엔드(default)를 적는다")
        name = contract.map_default_backend_by_platform[platform]
    backend = next((backend for backend in contract.list_backend if backend.name == name), None)
    if backend is None:
        raise GeneratorError("SW_SHIPPING_RHI_BACKEND", f"모르는 백엔드 '{requested}' — auto 나 {COOK_CONTRACT_CONFIG_RELATIVE} rhi_backends 의 이름"
                                                        f"({', '.join(backend.name for backend in contract.list_backend)})을 준다")
    return backend.name, backend.module_name


def _parse_version(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def _sort_by_dependency(list_name: list[str], map_by_name: dict[str, ModuleManifest]) -> list[str]:
    """의존이 먼저, 동점은 이름 순(Kahn — 런타임 `DependencyGraph::sortByName` 와 같다). 목록 밖의 의존은 보지 않는다. 아무도 못 고르면 순환이다."""
    list_remaining = list(list_name)
    list_order: list[str] = []
    while list_remaining:
        set_remaining = set(list_remaining)
        list_ready = [name for name in list_remaining if not set_remaining.intersection(map_by_name[name].list_dependency)]
        if not list_ready:
            raise GeneratorError(SUBJECT, f"Module dependency cycle among: {';'.join(list_remaining)}")
        picked = min(list_ready)
        list_order.append(picked)
        list_remaining.remove(picked)
    return list_order


def _decide_activation(list_manifest: list[ModuleManifest], context: BuildModuleContext, resolution: BuildModuleResolution) -> None:
    """켜짐 = (프로젝트 `_listModuleOverride` 의 값, 없으면 `_bEnabledByDefault`) 이고 플랫폼 · 구성 · 빌드 타깃에 있음. 정적 구성은 링크한 RHI 하나만 켠다. 프로젝트는 늘 켜진다."""
    project = next((manifest for manifest in list_manifest if manifest.name == PROJECT_MODULE), None)
    if project is None:
        raise GeneratorError(SUBJECT, f"Source/Game/Samples/{context.game_name}/SWGame.module.json is missing — the project manifest decides which modules are on")
    map_override = dict(project.list_override)
    for name in map_override:
        if name not in resolution.list_name:
            raise GeneratorError(project.path, f"module override names an unknown module '{name}'")
    for manifest in list_manifest:
        name = manifest.name
        enabled, reason = manifest.enabled_by_default, "disabled by default"
        if name in map_override:
            enabled, reason = map_override[name], "disabled by the project"
        if name == PROJECT_MODULE:
            enabled = True
        if not enabled:
            resolution.map_reason[name] = reason
        elif context.platform not in manifest.list_platform:
            resolution.map_reason[name] = f"not available on {context.platform}"
        elif context.configuration not in manifest.list_configuration:
            resolution.map_reason[name] = f"not built for {context.configuration}"
        elif not set(manifest.list_target).intersection(context.build_targets):
            resolution.map_reason[name] = f"not built for the {context.target_type} target"
        elif context.static_rhi_module and manifest.category == "RHI" and name != context.static_rhi_module:
            resolution.map_reason[name] = f"not the linked RHI backend (SW_SHIPPING_RHI_BACKEND={context.static_rhi_backend})"
        else:
            resolution.list_active.append(name)


def _collect_unused_kits(list_active: list[str], map_by_name: dict[str, ModuleManifest]) -> list[str]:
    """켜진 키트 가운데 쓰는 모듈(키트가 아닌 켜진 모듈 · 프로젝트가 켠 키트)에서 의존과 키트 짝(공유 키트를 쓰면 `Game_Server_<X>` · `Game_Client_<X>` 도)으로 닿지 않는 것(이름 순).
    에디터 확장 · 개발 기능(FOLLOWER_TYPES)은 쓰는 쪽이 아니다. 키트가 쓰이지 않으면 따라 꺼진다(`_deactivate_extensions`)."""
    map_override = dict(map_by_name[PROJECT_MODULE].list_override) if PROJECT_MODULE in map_by_name else {}
    list_seed = [name for name in list_active
                 if map_by_name[name].category not in ("Kit", *FOLLOWER_TYPES) or (map_by_name[name].category == "Kit" and map_override.get(name, False))]
    set_reached = collect_dependency_closure(list_seed, map_by_name, include_kit_pairs=True)
    return sorted(name for name in list_active if map_by_name[name].category == "Kit" and name not in set_reached)


def _deactivate_extensions(map_by_name: dict[str, ModuleManifest], resolution: BuildModuleResolution) -> None:
    """의존(EditorModule · 키트)이 꺼진 에디터 확장 · 개발 기능(FOLLOWER_TYPES)을 끈다(오류가 아니다). 의존이 쓰지 않아 뺀 키트면
    확장도 뺀 목록에 든다. 확장이 확장에 의존할 수 있어 바뀌는 것이 없을 때까지 돈다."""
    changed = True
    while changed:
        changed = False
        for name in list(resolution.list_active):
            if map_by_name[name].category not in FOLLOWER_TYPES:
                continue
            for dependency in map_by_name[name].list_dependency:
                if dependency not in map_by_name:
                    break
                if dependency in resolution.map_reason:
                    resolution.map_reason[name] = f"needs {dependency}, which is {resolution.map_reason[dependency]}"
                    resolution.list_active.remove(name)
                    if dependency in resolution.list_unused:
                        resolution.list_unused.append(name)
                    changed = True
                    break


def _require_active_dependencies(map_by_name: dict[str, ModuleManifest], resolution: BuildModuleResolution) -> None:
    """켜진 모듈의 의존은 매니페스트가 있고 · 개발 기능(DevFeature)이 아니고 · 켜져 있고 · `_minVersion` 이상이어야 한다. 아니면 구성을 세운다."""
    for name in resolution.list_active:
        manifest = map_by_name[name]
        for dependency, min_version in zip(manifest.list_dependency, manifest.list_dependency_min_version):
            if dependency not in map_by_name:
                raise GeneratorError(manifest.path, f"Module '{name}' depends on '{dependency}', which has no manifest (missing module)")
            if map_by_name[dependency].category == "DevFeature":
                raise GeneratorError(manifest.path, f"모듈 '{name}' 이 개발 기능 '{dependency}' 에 의존한다 — 개발 기능은 혼자 핫 리로드하고 의존한 모듈까지 내리게 된다. 부르는 코드를 EngineDev 로 옮기거나 런타임 창구로 부른다")
            if dependency in resolution.map_reason:
                # 게임 매니페스트에 적지 않은 키트도 게임 의존이다 — 고칠 곳은 게임이 아니라 그 키트의 매니페스트다.
                hint = (f" — 키트는 적지 않아도 게임 의존이다. 게임이 늘 싣지 못하는 키트는 {describe_path(map_by_name[dependency].path)} 에 `{GAME_DEPENDENCY_KEY}: false` 를 적는다"
                        if manifest.category == "Game" and is_game_kit(dependency, map_by_name[dependency].category) else "")
                raise GeneratorError(manifest.path, f"Module '{name}' depends on '{dependency}', which is {resolution.map_reason[dependency]}{hint}")
            if _parse_version(map_by_name[dependency].version) < _parse_version(min_version):
                raise GeneratorError(manifest.path, f"Module '{name}' needs '{dependency}' {min_version} or later, but {map_by_name[dependency].version} is present")


def _collect_catalog(map_by_name: dict[str, ModuleManifest], resolution: BuildModuleResolution) -> list[str]:
    """모듈 표에 둘 모듈. 쓰지 않아 뺀 키트는 두지 않고, 남긴 것의 의존이 빠졌으면 그것도 뺀다(표가 스스로 닫혀 있어야 모듈 창이 의존을 따라간다)."""
    list_kept = [name for name in resolution.list_name if name not in resolution.list_unused]
    changed = True
    while changed:
        changed = False
        for name in list(list_kept):
            if any(dependency in map_by_name and dependency not in list_kept for dependency in map_by_name[name].list_dependency):
                list_kept.remove(name)
                changed = True
    return list_kept


def resolve_build_modules(list_manifest: list[ModuleManifest], context: BuildModuleContext) -> BuildModuleResolution:
    """이 구성의 모듈 해석. 틀리면(모르는 켜기 이름 · 빠진 · 꺼진 의존 · 낮은 판 · 순환) `GeneratorError`."""
    map_by_name: dict[str, ModuleManifest] = {}
    for manifest in list_manifest:
        if manifest.name in map_by_name:
            raise GeneratorError(manifest.path, f"module '{manifest.name}' is declared twice")
        map_by_name[manifest.name] = manifest
    resolution = BuildModuleResolution(list_name=[manifest.name for manifest in list_manifest])
    _decide_activation(list_manifest, context, resolution)
    if context.prune_unused_kits:
        resolution.list_unused = _collect_unused_kits(resolution.list_active, map_by_name)
        for name in resolution.list_unused:
            resolution.map_reason[name] = f"not used by {context.game_name} (SW_BUILD_UNUSED_KITS=OFF)"
            resolution.list_active.remove(name)
    _deactivate_extensions(map_by_name, resolution)
    _require_active_dependencies(map_by_name, resolution)
    resolution.list_load_order = _sort_by_dependency(resolution.list_active, map_by_name)
    if not context.static_rhi_module:   # 실행이 매니페스트를 읽어 모듈을 올리는 구성만(정적 구성은 링크가 정했다)
        resolution.list_catalog = _collect_catalog(map_by_name, resolution)
    for category in sorted({manifest.category for manifest in list_manifest}):
        resolution.map_type_order[category] = _sort_by_dependency([manifest.name for manifest in list_manifest if manifest.category == category], map_by_name)
    return resolution


def make_cmake_text(list_manifest: list[ModuleManifest], context: BuildModuleContext, resolution: BuildModuleResolution) -> str:
    """
    CMake 가 include 하는 전역 속성 줄. 쓰는 곳: `ModuleManifest.cmake` · `ModuleLibrary.cmake` · `ModuleTypes.cmake` · `ModuleRegistry.cmake` · `RHIBackends.cmake` 의 `SW_MODULE_<이름>_*`.

    `SW_SHIPPING_RHI_BACKEND` 는 캐시의 `auto` 를 푼 이름이다(같은 이름의 보통 변수로 캐시를 가린다 — AutoOption.cmake 와 같은 방식). 동적 구성은 빈 글이다.
    """
    lines = ["# AUTO-GENERATED by Scripts/generators/resolve_modules.py — do not edit.", "",
             f'set(SW_SHIPPING_RHI_BACKEND "{to_cmake_value(context.static_rhi_backend)}")']

    def add(name: str, value: object) -> None:
        lines.append(f'set_property(GLOBAL PROPERTY {name} "{to_cmake_value(value)}")')

    add("SW_MODULE_NAMES", resolution.list_name)
    for manifest in list_manifest:
        prefix = f"SW_MODULE_{manifest.name}"
        # 폴더는 CMake 의 루트 글로 적는다 — 파이썬이 푼 절대 경로는 드라이브 글자의 대소문자가 `CMAKE_SOURCE_DIR` 과 다를 수 있고, 소스 훑기(`SourceTree.cmake`)는 앞머리 글로 견준다.
        lines.append(f'set_property(GLOBAL PROPERTY {prefix}_DIR "${{CMAKE_SOURCE_DIR}}/Source/{to_cmake_value(manifest.folder)}")')
        add(f"{prefix}_TYPE", manifest.category)
        add(f"{prefix}_TARGETS", manifest.list_target)
        add(f"{prefix}_DEPENDENCIES", manifest.list_dependency)
        add(f"{prefix}_ACTIVE", "OFF" if manifest.name in resolution.map_reason else "ON")
        add(f"{prefix}_REASON", resolution.map_reason.get(manifest.name, ""))
    add("SW_MODULE_LOAD_ORDER", resolution.list_load_order)
    for category, list_name in resolution.map_type_order.items():
        add(f"SW_MODULE_ORDER_{category}", list_name)
    return "\n".join(lines) + "\n"


def _make_module_lines(list_manifest: list[ModuleManifest], context: BuildModuleContext, resolution: BuildModuleResolution) -> list[str]:
    """모듈 표의 `module` 줄. Server 실행 파일은 대상이 Server 하나라 따로 해석한 까닭을 적는다(서버를 짓지 않는 구성은 모두 꺼짐)."""
    if "Server" in context.build_targets:
        server_reason = resolve_build_modules(list_manifest, replace(context, target_type="Server", prune_unused_kits=False)).map_reason
    else:
        server_reason = {name: "not built for the Server target" for name in resolution.list_name}
    map_by_name = {manifest.name: manifest for manifest in list_manifest}
    map_override = dict(map_by_name[PROJECT_MODULE].list_override)
    set_catalog = set(resolution.list_catalog)
    list_name = [name for name in resolution.list_load_order if name in set_catalog] + sorted(set_catalog.difference(resolution.list_load_order))
    lines = []
    for name in list_name:
        manifest = map_by_name[name]
        override = "-" if name not in map_override else str(int(map_override[name]))
        lines.append("\t".join(("module", name, manifest.category, manifest.version, str(int(manifest.enabled_by_default)), override, ",".join(manifest.list_dependency),
                                resolution.map_reason.get(name, ""), server_reason.get(name, ""), " ".join(manifest.description.split()))))
    return lines


def _make_preview_command(context: BuildModuleContext) -> list[str]:
    """모듈 창이 이 구성 그대로 다시 해석할 명령(`resolve` 줄). 정적 모듈 구성은 미리 볼 것이 없다."""
    command = [sys.executable, "-X", "utf8", "-m", "Scripts", "resolve-modules", "--platform", context.platform, "--configuration", context.configuration,
               "--target-type", context.target_type]
    return [*command, "--prune-unused-kits"] if context.prune_unused_kits else command


def make_table_lines(list_manifest: list[ModuleManifest], context: BuildModuleContext, resolution: BuildModuleResolution) -> list[str]:
    if context.static_rhi_module:
        return []
    return ["\t".join(("resolve", *_make_preview_command(context))), *_make_module_lines(list_manifest, context, resolution)]


def make_header_text(list_line: list[str]) -> str:
    """모듈 표를 실행 파일에 넣는 헤더. 한 줄이 문자열 하나라 컴파일러의 리터럴 길이 상한에 닿지 않는다."""
    literals = [line.replace("\\", "\\\\").replace('"', '\\"').replace("\t", "\\t") for line in list_line]
    return "\n".join(["// AUTO-GENERATED by Scripts/generators/resolve_modules.py — do not edit.", "#pragma once", "",
                      '#include "Core/Base/TypeAliases.h"', "", "namespace sw::config", "{",
                      "    /** @brief 이 빌드의 모듈 표 줄입니다(끝은 nullptr). 정적 모듈 구성은 비어 있다. */",
                      "    inline constexpr const utf8* kArrBuildModuleTableLine[] = {",
                      *(f'        "{literal}",' for literal in literals),
                      "        nullptr", "    };", "} // namespace sw::config"]) + "\n"


def apply_toggle(list_manifest: list[ModuleManifest], toggle: str) -> list[ModuleManifest]:
    """`<이름>=on|off` 를 프로젝트의 켜기 / 끄기 표에 덮은 사본."""
    name, separator, value = toggle.partition("=")
    if not separator or value not in ("on", "off"):
        raise GeneratorError(SUBJECT, f"--preview takes <module>=on|off, got '{toggle}'")
    return [replace(manifest, list_override=(*((key, enabled) for key, enabled in manifest.list_override if key != name), (name, value == "on")))
            if manifest.name == PROJECT_MODULE else manifest for manifest in list_manifest]


class ResolveModulesCommand(Command):
    name = "resolve-modules"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--output", type=Path, help="쓸 파일(<빌드>/Intermediate/Config/ModuleResolution.cmake). 옆에 읽은 입력 목록 .deps 를 쓴다")
        parser.add_argument("--header", type=Path, help="쓸 모듈 표 헤더(<빌드>/Intermediate/Generated/sw/config/ModuleTable.gen.h)")
        parser.add_argument("--preview", default="", help="<모듈>=on|off 를 덮어 해석한 `module` 줄만 표준 출력에 낸다(파일을 쓰지 않는다)")
        parser.add_argument("--platform", required=True, help="SW_PLATFORM_NAME")
        parser.add_argument("--configuration", required=True, help="SW_CONFIGURATION_NAME")
        parser.add_argument("--target-type", required=True, choices=("Game", "Client", "Server"), help="SW_TARGET_TYPE")
        parser.add_argument("--static-rhi-backend", default="", help="정적 모듈 구성이 링크할 백엔드 — auto 나 쿠킹 표 이름(캐시 SW_SHIPPING_RHI_BACKEND). 주면 정적 모듈 구성이다")
        parser.add_argument("--prune-unused-kits", action="store_true", help="SW_BUILD_UNUSED_KITS=OFF — 게임 의존으로 닿지 않는 키트를 끈다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        static_rhi_backend, static_rhi_module = "", ""
        if args.static_rhi_backend:
            static_rhi_backend, static_rhi_module = resolve_static_rhi_backend(args.platform, args.static_rhi_backend, CookContractConfig.load(context.root))
        build = BuildModuleContext(args.platform, args.configuration, args.target_type, GAME_NAME, static_rhi_backend, static_rhi_module, args.prune_unused_kits)
        if args.preview:
            list_manifest = apply_toggle(read_module_manifests(context.root / SOURCE_FOLDER), args.preview)
            print("\n".join(_make_module_lines(list_manifest, build, resolve_build_modules(list_manifest, build))))
            return ExitCode.PASSED
        if args.output is None or args.header is None:
            raise GeneratorError(SUBJECT, "--output and --header are required without --preview")
        output_dir = args.output.parent
        require_build_output_dir(output_dir)
        require_build_output_dir(args.header.parent)
        with record_read_files(context.root, output_dir) as read_files:
            list_manifest = read_module_manifests(context.root / SOURCE_FOLDER)
            resolution = resolve_build_modules(list_manifest, build)
            write_generated_file(args.output, make_cmake_text(list_manifest, build, resolution), tag=TAG, report_unchanged=False,
                                 summary=f"{len(resolution.list_active)} of {len(list_manifest)} modules active")
            write_generated_file(args.header, make_header_text(make_table_lines(list_manifest, build, resolution)), tag=TAG, report_unchanged=False)
        write_input_list(args.output.with_suffix(".deps"), read_files, tag=TAG)
        return ExitCode.PASSED
