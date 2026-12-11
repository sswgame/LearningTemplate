"""
Scripts/generators/resolve_modules.py

빌드 쪽 모듈 해석 한 벌. 매니페스트(`common/module_manifest.py` 가 읽고 검사한 모델)를 이 구성(플랫폼 · 구성 · 빌드 타깃 · 정적 RHI)으로 해석해
켜짐 · 꺼진 까닭 · 적재 순서 · `Bin/Modules` 에 둘 매니페스트를 `ModuleResolution.cmake` 로 쓴다. CMake(`cmake/Modules/Build/ModuleManifest.cmake`)는 그 파일을
include 해 전역 속성을 얻을 뿐 규칙을 다시 들지 않는다. 언리얼 UBT 가 `.Build.cs` · `.uplugin` 을 한 번 해석해 빌드에 넘기는 자리다.

런타임 해석(`Engine/Module/ModuleCatalog.cpp` 의 `ModuleCatalog::resolve`)은 남는다. App 은 실행 대상(Client · Server)으로 다시 해석하고 에디터 모듈 창은
켜고 끄기를 미리 보기 때문이다(언리얼 `FPluginManager` 자리). 두 해석이 같은지는 `ModuleCatalogTest.BuildAndRuntimeAgree` 가 `ResolvedModules.txt` 로 견준다.

configure 의 구성 값은 project() 뒤에 정해지므로 run-generators(project() 앞)와 따로 `sw_resolve_module_manifests` 가 부른다.

  python -m Scripts resolve-modules --output <빌드>/generated/sw/config/ModuleResolution.cmake --platform Windows --configuration Dev --target-type Game --game-name Hub
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from pathlib import Path

from common.script_command import Command, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.module_manifest import FOLLOWER_KINDS, ModuleManifest, collect_dependency_closure, read_module_manifests  # noqa: E402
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
    list_catalog: list[str] = field(default_factory=list)   # `Bin/Modules` 에 둘 매니페스트(정적 구성은 비어 있다)
    map_kind_order: dict[str, list[str]] = field(default_factory=dict)   # 종류마다 꺼진 것까지 의존 순서로


def parse_version(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def sort_by_dependency(list_name: list[str], map_by_name: dict[str, ModuleManifest]) -> list[str]:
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


def decide_activation(list_manifest: list[ModuleManifest], context: BuildModuleContext, resolution: BuildModuleResolution) -> None:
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
        elif context.static_rhi_module and manifest.kind == "RHI" and name != context.static_rhi_module:
            resolution.map_reason[name] = f"not the linked RHI backend (SW_SHIPPING_RHI_BACKEND={context.static_rhi_backend})"
        else:
            resolution.list_active.append(name)


def collect_unused_kits(list_active: list[str], map_by_name: dict[str, ModuleManifest]) -> list[str]:
    """켜진 키트 가운데 쓰는 모듈(키트가 아닌 켜진 모듈 · 프로젝트가 켠 키트)에서 의존과 키트 짝(공유 키트를 쓰면 `Game_Server_<X>` · `Game_Client_<X>` 도)으로 닿지 않는 것(이름 순).
    에디터 확장 · 개발 기능(FOLLOWER_KINDS)은 쓰는 쪽이 아니다. 키트가 쓰이지 않으면 따라 꺼진다(`deactivate_extensions`)."""
    map_override = dict(map_by_name[PROJECT_MODULE].list_override) if PROJECT_MODULE in map_by_name else {}
    list_seed = [name for name in list_active
                 if map_by_name[name].kind not in ("Kit", *FOLLOWER_KINDS) or (map_by_name[name].kind == "Kit" and map_override.get(name, False))]
    set_reached = collect_dependency_closure(list_seed, map_by_name, include_kit_pairs=True)
    return sorted(name for name in list_active if map_by_name[name].kind == "Kit" and name not in set_reached)


def deactivate_extensions(map_by_name: dict[str, ModuleManifest], resolution: BuildModuleResolution) -> None:
    """의존(EditorModule · 키트)이 꺼진 에디터 확장 · 개발 기능(FOLLOWER_KINDS)을 끈다(오류가 아니다, 런타임 `ModuleCatalog::resolve` 와 같다). 의존이 쓰지 않아 뺀 키트면
    확장도 뺀 목록에 든다. 확장이 확장에 의존할 수 있어 바뀌는 것이 없을 때까지 돈다."""
    changed = True
    while changed:
        changed = False
        for name in list(resolution.list_active):
            if map_by_name[name].kind not in FOLLOWER_KINDS:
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


def require_active_dependencies(map_by_name: dict[str, ModuleManifest], resolution: BuildModuleResolution) -> None:
    """켜진 모듈의 의존은 매니페스트가 있고 · 켜져 있고 · `_minVersion` 이상이어야 한다. 아니면 구성을 세운다."""
    for name in resolution.list_active:
        manifest = map_by_name[name]
        for dependency, min_version in zip(manifest.list_dependency, manifest.list_dependency_min_version):
            if dependency not in map_by_name:
                raise GeneratorError(manifest.path, f"Module '{name}' depends on '{dependency}', which has no manifest (missing module)")
            if dependency in resolution.map_reason:
                raise GeneratorError(manifest.path, f"Module '{name}' depends on '{dependency}', which is {resolution.map_reason[dependency]}")
            if parse_version(map_by_name[dependency].version) < parse_version(min_version):
                raise GeneratorError(manifest.path, f"Module '{name}' needs '{dependency}' {min_version} or later, but {map_by_name[dependency].version} is present")


def collect_catalog(map_by_name: dict[str, ModuleManifest], resolution: BuildModuleResolution) -> list[str]:
    """`Bin/Modules` 에 둘 매니페스트. 쓰지 않아 뺀 키트는 두지 않고(런타임에는 그 규칙이 없다), 남긴 것의 의존이 빠졌으면 그것도 뺀다.
    카탈로그가 스스로 닫혀 있어야 런타임 해석이 "의존 매니페스트 없음" 으로 지지 않는다(서버 빌드의 Game_Client_* 가 뺀 키트에 의존하는 꼴)."""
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
    decide_activation(list_manifest, context, resolution)
    if context.prune_unused_kits:
        resolution.list_unused = collect_unused_kits(resolution.list_active, map_by_name)
        for name in resolution.list_unused:
            resolution.map_reason[name] = f"not used by {context.game_name} (SW_BUILD_UNUSED_KITS=OFF)"
            resolution.list_active.remove(name)
    deactivate_extensions(map_by_name, resolution)
    require_active_dependencies(map_by_name, resolution)
    resolution.list_load_order = sort_by_dependency(resolution.list_active, map_by_name)
    if not context.static_rhi_module:   # 실행이 매니페스트를 읽어 모듈을 올리는 구성만(정적 구성은 링크가 정했다)
        resolution.list_catalog = collect_catalog(map_by_name, resolution)
    for kind in sorted({manifest.kind for manifest in list_manifest}):
        resolution.map_kind_order[kind] = sort_by_dependency([manifest.name for manifest in list_manifest if manifest.kind == kind], map_by_name)
    return resolution


def make_cmake_text(list_manifest: list[ModuleManifest], resolution: BuildModuleResolution) -> str:
    """CMake 가 include 하는 전역 속성 줄. 쓰는 곳: `ModuleActivation.cmake` · `ModuleTargets.cmake` · `ModuleRegistry.cmake` · `RHIBackends.cmake` 의 `SW_MODULE_<이름>_*`."""
    lines = ["# AUTO-GENERATED by Scripts/generators/resolve_modules.py — do not edit.", ""]

    def add(name: str, value: object) -> None:
        lines.append(f'set_property(GLOBAL PROPERTY {name} "{to_cmake_value(value)}")')

    add("SW_MODULE_NAMES", resolution.list_name)
    for manifest in list_manifest:
        prefix = f"SW_MODULE_{manifest.name}"
        add(f"{prefix}_FILE", manifest.path.as_posix())
        add(f"{prefix}_DIR", manifest.path.parent.as_posix())
        add(f"{prefix}_KIND", manifest.kind)
        add(f"{prefix}_TARGETS", manifest.list_target)
        add(f"{prefix}_DEPENDENCIES", manifest.list_dependency)
        add(f"{prefix}_ACTIVE", "OFF" if manifest.name in resolution.map_reason else "ON")
        add(f"{prefix}_REASON", resolution.map_reason.get(manifest.name, ""))
    add("SW_MODULE_LOAD_ORDER", resolution.list_load_order)
    add("SW_MODULE_CATALOG", resolution.list_catalog)
    for kind, list_name in resolution.map_kind_order.items():
        add(f"SW_MODULE_ORDER_{kind}", list_name)
    return "\n".join(lines) + "\n"


class ResolveModulesCommand(Command):
    name = "resolve-modules"
    help = "모듈 매니페스트를 이 구성으로 해석해 ModuleResolution.cmake 를 쓴다(sw_resolve_module_manifests 가 부른다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--output", type=Path, required=True, help="쓸 파일(<빌드>/generated/sw/config/ModuleResolution.cmake). 옆에 읽은 입력 목록 .deps 를 쓴다")
        parser.add_argument("--platform", required=True, help="SW_PLATFORM_NAME")
        parser.add_argument("--configuration", required=True, help="SW_CONFIGURATION_NAME")
        parser.add_argument("--target-type", required=True, choices=("Game", "Client", "Server"), help="SW_TARGET_TYPE")
        parser.add_argument("--game-name", required=True, help="SW_GAME_NAME(꺼진 까닭 글)")
        parser.add_argument("--static-rhi-backend", default="", help="정적 모듈 구성의 SW_SHIPPING_RHI_BACKEND")
        parser.add_argument("--static-rhi-module", default="", help="그 백엔드의 모듈 이름. 주면 정적 모듈 구성이다")
        parser.add_argument("--prune-unused-kits", action="store_true", help="SW_BUILD_UNUSED_KITS=OFF — 게임 의존으로 닿지 않는 키트를 끈다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        output_dir = args.output.parent
        require_build_output_dir(output_dir)
        build = BuildModuleContext(args.platform, args.configuration, args.target_type, args.game_name, args.static_rhi_backend, args.static_rhi_module, args.prune_unused_kits)
        with record_read_files(context.root, output_dir) as read_files:
            list_manifest = read_module_manifests(context.root / "Source")
            resolution = resolve_build_modules(list_manifest, build)
            write_generated_file(args.output, make_cmake_text(list_manifest, resolution), tag=TAG, report_unchanged=False,
                                 summary=f"{len(resolution.list_active)} of {len(list_manifest)} modules active")
        write_input_list(args.output.with_suffix(".deps"), read_files, tag=TAG)
        return ExitCode.PASSED
