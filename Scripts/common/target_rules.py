"""
Scripts/common/target_rules.py

타깃 경계 — 타깃 · 모듈마다 include 하면 안 되는 헤더를 표(`Config/Rules/Layers/TargetLayers.toml`)와 매니페스트에서 낸다. 린트 `layers` 의 `targets` 갈래가 읽는다.

`Source/` 가 모든 타깃의 include 루트라 Core 가 `Engine/...` 을, 키트가 매니페스트에 적지 않은 키트를 include 해도 헤더만 쓰면 컴파일 · 링크가 된다.
직접 include 만 봐서는 모자라 include 그래프를 끝까지 따라간다(`find_target_problems`). 타깃 경계는 귀납되지 않는다 — Engine 헤더는 RHI 를 include 해도 되지만
게임 코드는 그 Engine 헤더를 거쳐서도 RHI 를 보면 안 된다.

- `[guard]` 가드 → 막는 접두어, `[guardFolder]` 가드 → 막는 폴더 이름, `[allow]` 막은 접두어 안에서 여는 헤더, `[devAllow]` 게임 `Dev/` · 테스트 파일에만 여는 접두어.
- `[target]` 가드 → 그 가드를 받는 `Source/` 폴더(가장 긴 접두어가 이긴다). 키트 · 에디터 확장 · 게임 · 개발 기능은 적지 않는다 — 매니페스트 종류의 가드와
  모듈별 가드(`module/<이름>`, `_listDependency` 전이 폐쇄 밖 모듈의 헤더)를 받는다. `none` 은 막는 것이 없는 폴더다.
- `serverbuild` · `clientbuild` 는 그 대상 구성이 짓는 파일(그 가드가 막는 자리와 `[notBuilt]` 밖이고, 모듈이면 `_listTarget` 에 그 대상이 있는 파일)에 더한다.
"""

from __future__ import annotations

import json
import re
from collections.abc import Mapping, Sequence
from dataclasses import dataclass, field
from pathlib import Path

from common.config_file import ConfigError, require_config, require_table, require_value
from common.cpp_text import strip_code
from common.include_closure import ANY_INCLUDE_PATTERN
from common.layer_boundary import IMGUI_HEADER_NODE, IMGUI_INCLUDE, LayerBoundaryRules
from common.module_manifest import ModuleManifest, collect_dependency_closure, read_module_manifests
from common.project_constants import CPP_HEADER_SUFFIXES
from common.project_paths import SOURCE_ROOT, is_test_path, list_files_under, to_source_form

TARGET_LAYERS_FILE = "Config/Rules/Layers/TargetLayers.toml"
TARGET_FOLDER_FILE = "Config/Rules/Build/TargetFolders.json"
MODULE_KINDS = {"Kit", "EditorExtension", "Game", "DevFeature"}   # 모듈별 가드를 받는 종류
CONFIG_GUARD_TARGET = {"serverbuild": "Server", "clientbuild": "Client"}   # 구성 가드 → 매니페스트 `_listTarget` 낱말
NO_GUARD_NAME = "none"
MODULE_GUARD_GROUP = "module"
TEST_FRAMEWORK_ROOT = "Test/Framework/"   # 개발 구성의 Core 가 함께 짓는 테스트 틀(Source/Core/CMakeLists.txt)
TEST_FRAMEWORK_FOLDER = "Core"
UNIT_TEST_ROOT = "Test/Unit/"
CHECKED_ROOTS = (SOURCE_ROOT, UNIT_TEST_ROOT, TEST_FRAMEWORK_ROOT)   # 모듈 타깃이 짓는 자리
PCH_ENTRY = "pch.h"   # `sw_add_pch_entry_folder` 가 타깃의 `Engine/pch.h` 나 `Core/pch.h` 로 넘긴다
ENGINE_PCH = "Engine/pch.h"
INTERFACE_FOLDER = "Interface"   # 서버가 보는 창구 폴더(FolderLayout 4 절)
CORE_PCH = "Core/pch.h"
GENERATED_INLINE_SUFFIX = ".cpp.gen.inl"   # .cpp 의 REFLECT 가 끝에서 include 하는 생성 파일 — 저장소에 없어 그 파일이 include 하는 헤더로 바꿔 읽는다
GENERATED_INLINE_TYPE_INCLUDE = "Engine/World/Object/HasSerializeState.h"   # ReflectionParser `CodeGenerator` 가 쓰는 줄
GENERATED_INLINE_ENUM_INCLUDE = "Foundation/Reflection/TypeDesc.h"
REFLECTED_TYPE = re.compile(r"\bREFLECT\s*\(")


def read_guard_rules(table: dict, rule_file: Path, target_folder_file: Path) -> dict[str, list[str]]:
    """`[guard]` 가드 이름 → 막는 접두어. 서버 가드에는 서버가 짓지 않는 엔진 폴더(CMake 가 소스를 빼는 표의 칸)를 더한다. 가드와 빼기가 따로 적은 목록을 읽어 어긋나면 서버가 짓지 않는 헤더를 읽어 링크에서야 드러났다."""
    map_rule: dict[str, list[str]] = dict(require_value(table, "guard", dict, rule_file))
    list_server_prefix = require_value(map_rule, "serverbuild", list, rule_file)
    require_value(map_rule, "clientbuild", list, rule_file)
    map_engine_folder = require_value(require_table(target_folder_file), "_serverExcludedEngineFolders", dict, target_folder_file)
    if not map_engine_folder or not all(prefix.startswith(SOURCE_ROOT + "Engine/") and prefix.endswith("/") for prefix in map_engine_folder):
        raise ConfigError(target_folder_file, "_serverExcludedEngineFolders 는 비지 않은 `Source/Engine/<폴더>/` 목록이어야 한다")
    map_rule["serverbuild"] = [*list_server_prefix, *(prefix[len(SOURCE_ROOT):-1] for prefix in map_engine_folder)]
    return map_rule


def is_under_prefix(header: str, prefix: str) -> bool:
    """@p header 가 @p prefix 폴더 안이거나 @p prefix 그 파일이면 참이다(`[guard]` 줄은 폴더도, 헤더 한 장도 된다)."""
    return header == prefix or header.startswith(prefix + "/")


def is_blocked_by(header: str, guard_name: str, prefix: str) -> bool:
    """가드 @p guard_name 의 접두어 @p prefix 가 @p header 를 막는가. 서버가 짓지 않는 엔진 폴더의 `Interface/` 는 서버도 짓는다(CMake `ExcludedSources.cmake` 와 같은 판정)."""
    if guard_name == "serverbuild" and prefix.startswith("Engine/") and header.startswith(f"{prefix}/{INTERFACE_FOLDER}/"):
        return False
    return is_under_prefix(header, prefix)


def is_under_folder_name(header: str, set_folder_name: set[str]) -> bool:
    """@p header 의 폴더 마디 중 하나가 @p set_folder_name 에 있으면 참이다(파일 이름은 보지 않는다)."""
    return any(segment in set_folder_name for segment in header.split("/")[:-1])


def extract_manifest(path: str, text: str) -> list | None:
    """린트 색인에 둘 매니페스트 사실 `[이름, 종류, 의존 이름들, 대상들]`. 깨진 매니페스트는 None — 읽기 오류는 configure 가 멈춘다.
    커밋 훅은 스테이지 밖 파일을 열지 못해 `read_module_manifests` 대신 색인(`index_cache`)의 요약으로 읽는다."""
    try:
        data = json.loads(text)
        return [data["_name"], data["_kind"], [entry["_name"] for entry in data.get("_listDependency", [])], data.get("_listTarget", [])]
    except (ValueError, KeyError, TypeError):
        return None


def make_manifest(path: str, name: str, kind: str, list_dependency: Sequence[str], list_target: Sequence[str] = ()) -> ModuleManifest:
    """include 경계가 쓰는 칸(이름 · 종류 · 폴더 · 의존 · 대상)만 채운 매니페스트 — 형식 검사 · 기본값은 configure(`read_module_manifests`)의 몫이다."""
    return ModuleManifest(Path(path), name, kind, Path(path).parent.relative_to(SOURCE_ROOT.rstrip("/")).as_posix(), "", (), (), tuple(list_target), True,
                          tuple(list_dependency), (), ())


def get_guard_name(module: ModuleManifest) -> str:
    """모듈별 가드 이름 — 게임은 이름이 모두 SWGame 이라 `Game/Samples/<폴더>` 의 폴더 이름으로 가른다."""
    return f"SWGame_{module.folder.rsplit('/', 1)[-1]}" if module.kind == "Game" else module.name


def compute_closure(module: ModuleManifest, map_by_name: dict[str, ModuleManifest]) -> set[str]:
    """@p module 이 볼 수 있는 모듈 폴더 — 자기와 `_listDependency` 의 전이 폐쇄. 없는 모듈은 매니페스트 해석(`sw_resolve_module_manifests`)이 멈추므로 여기서는 건너뛴다."""
    set_name = collect_dependency_closure(module.list_dependency, map_by_name, include_kit_pairs=False)
    return {module.folder} | {map_by_name[name].folder for name in set_name if name in map_by_name}


def find_owner(header: str, list_folder: Sequence[str]) -> str | None:
    """헤더를 가진 모듈 폴더 — 가장 긴 접두어가 이긴다(`NetSimulation/Editor` 는 `NetSimulation` 안이지만 따로다). @p list_folder 는 긴 것부터 정렬돼 있다."""
    return next((folder for folder in list_folder if header.startswith(folder + "/")), None)


def collect_header_owners(list_header: Sequence[str], list_module: list[ModuleManifest]) -> dict[str, str]:
    """헤더 → 그것을 가진 모듈별 가드 대상 모듈의 폴더. 그런 모듈 밖 헤더는 없다."""
    list_folder = sorted((module.folder for module in list_module if module.kind in MODULE_KINDS), key=len, reverse=True)
    return {header: owner for header in list_header if (owner := find_owner(header, list_folder)) is not None}


def collect_module_closures(list_module: list[ModuleManifest]) -> dict[str, set[str]]:
    """모듈별 가드 이름(`module/<이름>`) → 그 모듈이 보는 모듈 폴더."""
    map_by_name = {module.name: module for module in list_module if module.kind != "Game"}
    return {f"{MODULE_GUARD_GROUP}/{get_guard_name(module)}": compute_closure(module, map_by_name) for module in list_module if module.kind in MODULE_KINDS}


def collect_guards(source_dir: Path, map_rule: dict[str, list[str]], map_allow: dict[str, list[str]], map_folder: dict[str, list[str]],
                   list_module: list[ModuleManifest], rule_file: Path) -> dict[str, list[str]]:
    """가드 이름 → 막는 헤더. 없는 폴더 · 헤더를 적은 낡은 줄은 멈춘다(옮긴 파일의 줄이 남아 아무것도 막지 않는 꼴)."""
    list_header = sorted(path.relative_to(source_dir).as_posix() for path in list_files_under(source_dir) if path.suffix in CPP_HEADER_SUFFIXES)
    list_stale = [prefix for list_prefix in map_rule.values() for prefix in list_prefix if not (source_dir / prefix).exists()]
    if list_stale:
        raise ConfigError(rule_file, f"폴더가 없는 가드 줄: {', '.join(sorted(set(list_stale)))} — 표에서 지우세요")
    list_unknown_allow = [guard_name for guard_name in map_allow if guard_name not in map_rule]
    if list_unknown_allow:
        raise ConfigError(rule_file, f"[allow] 에 [guard] 에 없는 가드: {', '.join(sorted(list_unknown_allow))}")
    list_missing_allow = [header for list_allowed in map_allow.values() for header in list_allowed if not (source_dir / header).is_file()]
    if list_missing_allow:
        raise ConfigError(rule_file, f"[allow] 의 헤더가 없다: {', '.join(sorted(set(list_missing_allow)))} — 표를 고치세요")
    list_unknown_folder_guard = [guard_name for guard_name in map_folder if guard_name not in map_rule]
    if list_unknown_folder_guard:
        raise ConfigError(rule_file, f"[guardFolder] 에 [guard] 에 없는 가드: {', '.join(sorted(list_unknown_folder_guard))}")
    set_present_folder = {segment for header in list_header for segment in header.split("/")[:-1]}
    list_stale_folder = [name for list_name in map_folder.values() for name in list_name if name not in set_present_folder]
    if list_stale_folder:
        raise ConfigError(rule_file, f"[guardFolder] 의 폴더 이름을 가진 헤더가 없다: {', '.join(sorted(set(list_stale_folder)))} — 표에서 지우세요")
    map_guard: dict[str, list[str]] = {}
    for guard_name, list_prefix in map_rule.items():
        set_allowed = set(map_allow.get(guard_name, []))
        set_folder_name = set(map_folder.get(guard_name, []))
        map_guard[guard_name] = [header for header in list_header
                                 if (any(is_blocked_by(header, guard_name, prefix) for prefix in list_prefix) or is_under_folder_name(header, set_folder_name)) and header not in set_allowed]
    map_owner = collect_header_owners(list_header, list_module)
    for guard_name, set_visible in collect_module_closures(list_module).items():
        map_guard[guard_name] = sorted(header for header, owner in map_owner.items() if owner not in set_visible)
    return map_guard


def collect_dev_allow_headers(map_rule: dict[str, list[str]], map_dev_allow: dict[str, list[str]], map_guard: dict[str, list[str]], rule_file: Path) -> dict[str, list[str]]:
    """가드 이름 → `Dev/` · 테스트 파일에 여는 헤더(`[devAllow]` 접두어 아래 막힌 헤더). 가드가 막지 않는 접두어는 낡은 줄이라 멈춘다."""
    list_stale = [f"{guard_name}: {prefix}" for guard_name, list_prefix in map_dev_allow.items() for prefix in list_prefix if prefix not in map_rule.get(guard_name, [])]
    if list_stale:
        raise ConfigError(rule_file, f"[devAllow] 에 가드가 막지 않는 접두어: {', '.join(sorted(list_stale))} — 표에서 지우세요")
    return {guard_name: [header for header in map_guard[guard_name] if any(is_under_prefix(header, prefix) for prefix in list_prefix)]
            for guard_name, list_prefix in sorted(map_dev_allow.items())}


@dataclass(frozen=True)
class TargetRules:
    """표와 매니페스트를 읽은 값 — 파일마다 받는 가드와 막는 헤더를 낸다(`find_denied`)."""
    map_rule: dict[str, list[str]]                     # 가드 이름 → 막는 접두어(표 그대로)
    map_folder: dict[str, list[str]]                   # 가드 이름 → 막는 폴더 이름
    map_not_built: dict[str, list[str]]                # 구성 가드 → 그 구성이 타깃째 짓지 않는 폴더
    map_guard: dict[str, set[str]]                     # 가드 이름 → 막는 헤더(`Source/` 기준)
    map_dev_allow: dict[str, set[str]]                 # 가드 이름 → `Dev/` · 테스트 파일에 여는 헤더
    list_target_folder: list[tuple[str, str]]          # (`Source/` 폴더, 가드 이름), 긴 폴더부터
    list_module: list[ModuleManifest]                  # 폴더 긴 것부터
    map_union: dict[tuple[tuple[str, ...], bool], frozenset[str]] = field(default_factory=dict)   # (가드 이름, 개발 파일) → 막는 헤더

    def find_denied(self, path: str) -> tuple[tuple[str, ...], frozenset[str]] | None:
        """저장소 기준 @p path 의 (가드 이름, 막는 헤더). 모듈 밖이고 `[target]` 에도 없으면 None."""
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        if path.startswith(TEST_FRAMEWORK_ROOT):
            relative = f"{TEST_FRAMEWORK_FOLDER}/{path.removeprefix(TEST_FRAMEWORK_ROOT)}"
        module = next((module for module in self.list_module if relative.startswith(module.folder + "/")), None)
        if module is not None and module.kind in MODULE_KINDS:
            list_guard = [module.kind.lower(), f"{MODULE_GUARD_GROUP}/{get_guard_name(module)}"]
        else:
            guard_name = next((guard for folder, guard in self.list_target_folder if relative.startswith(folder + "/")), None)
            if guard_name is None:
                return None
            if guard_name == NO_GUARD_NAME:
                return (), set()
            list_guard = [guard_name]
        for config_guard, target in CONFIG_GUARD_TARGET.items():   # 그 구성이 짓는 파일만 구성 가드를 받는다
            if config_guard == "clientbuild" and (is_test_path(path) or "Dev" in path.split("/")[:-1]):
                continue   # 클라이언트 구성은 배포뿐이라 테스트 · `Dev/` 를 짓지 않는다
            b_excluded = (any(is_blocked_by(relative, config_guard, prefix) for prefix in (*self.map_rule[config_guard], *self.map_not_built[config_guard]))
                          or is_under_folder_name(relative, set(self.map_folder.get(config_guard, []))))
            if not b_excluded and (module is None or target in module.list_target):
                list_guard.append(config_guard)
        key = (tuple(list_guard), is_test_path(path) or "Dev" in path.split("/")[:-1])
        if key not in self.map_union:   # 같은 타깃의 파일 수천 개가 같은 합집합을 쓴다
            set_denied: set[str] = set().union(*(self.map_guard[guard] for guard in list_guard))
            if key[1]:
                set_denied -= set().union(*(self.map_dev_allow.get(guard, set()) for guard in list_guard))
            self.map_union[key] = frozenset(set_denied)
        return key[0], self.map_union[key]


def read_target_rules(project_root: Path, list_module: list[ModuleManifest] | None = None) -> TargetRules:
    """@p list_module 이 없으면 매니페스트를 디스크에서 읽는다."""
    rule_file = project_root / TARGET_LAYERS_FILE
    table = require_config(rule_file)
    map_rule = read_guard_rules(table, rule_file, project_root / TARGET_FOLDER_FILE)
    map_folder = require_value(table, "guardFolder", dict, rule_file)
    source_dir = project_root / "Source"
    if list_module is None:
        list_module = read_module_manifests(source_dir)
    map_guard = collect_guards(source_dir, map_rule, require_value(table, "allow", dict, rule_file), map_folder, list_module, rule_file)
    map_dev_allow = collect_dev_allow_headers(map_rule, require_value(table, "devAllow", dict, rule_file), map_guard, rule_file)
    map_target = require_value(table, "target", dict, rule_file)
    map_not_built = require_value(table, "notBuilt", dict, rule_file)
    for config_guard in CONFIG_GUARD_TARGET:
        require_value(map_not_built, config_guard, list, rule_file)
    list_unknown = [guard for guard in map_target if guard != NO_GUARD_NAME and guard not in map_rule]
    list_stale = [folder for list_folder in (*map_target.values(), *map_not_built.values()) for folder in list_folder if not (source_dir / folder).is_dir()]
    if list_unknown or list_stale:
        raise ConfigError(rule_file, f"[target] 에 [guard] 에 없는 가드({', '.join(list_unknown)}), [target] · [notBuilt] 에 없는 폴더({', '.join(list_stale)})")
    list_target_folder = sorted(((folder, guard) for guard, list_folder in map_target.items() for folder in list_folder), key=lambda pair: len(pair[0]), reverse=True)
    return TargetRules(map_rule, map_folder, map_not_built, {name: set(headers) for name, headers in map_guard.items()}, {name: set(headers) for name, headers in map_dev_allow.items()},
                            list_target_folder, sorted(list_module, key=lambda module: len(module.folder), reverse=True))


def extract_includes(text: str) -> list[str]:
    """C++ 글의 include 글. 생성 파일(`.cpp.gen.inl`)은 저장소에 없어 그 파일이 include 하는 헤더로 바꾼다 — `REFLECT` 타입이 있는 .cpp 는 엔진 헤더,
    열거만 있으면 Foundation 의 선언 헤더다(ReflectionParser `CodeGenerator::makeInlineText`)."""
    list_include = [quoted or angled for quoted, angled, _ in ANY_INCLUDE_PATTERN.findall(text) if quoted or angled]   # 꺾쇠로 쓴 저장소 헤더도 같은 경계를 받는다
    if not any(include.endswith(GENERATED_INLINE_SUFFIX) for include in list_include):
        return list_include
    generated = GENERATED_INLINE_TYPE_INCLUDE if REFLECTED_TYPE.search(strip_code(text)) else GENERATED_INLINE_ENUM_INCLUDE
    return [generated if include.endswith(GENERATED_INLINE_SUFFIX) else include for include in list_include]


def resolve_include(path: str, include: str, set_denied: set[str], set_file: set[str]) -> str | None:
    """저장소 기준 @p path 의 `#include "include"` 가 가리키는 저장소 파일. 저장소에 없는 ImGui 계열 헤더는 잎 노드, 그 밖(생성 헤더 · 바깥 헤더)은 None."""
    if include.endswith(GENERATED_INLINE_SUFFIX):   # 글을 읽지 않고 include 글만 준 호출자(테스트)는 타입이 있는 쪽으로 본다
        include = GENERATED_INLINE_TYPE_INCLUDE
    if include == PCH_ENTRY:
        return SOURCE_ROOT + (CORE_PCH if ENGINE_PCH in set_denied else ENGINE_PCH)
    for candidate in (SOURCE_ROOT + include, "Test/" + include, path.rsplit("/", 1)[0] + "/" + include):
        if candidate in set_file:
            return candidate
    return IMGUI_HEADER_NODE if IMGUI_INCLUDE.search(include) else None


def compute_reach_masks(map_edge: Mapping[str, Sequence[str]], map_bit: Mapping[str, int]) -> dict[str, int]:
    """파일 → include 를 따라 닿는 파일의 비트 마스크. include 가드가 끊는 상호 include 는 강한 연결 요소로 묶는다(Tarjan)."""
    map_mask: dict[str, int] = {}
    map_order: dict[str, int] = {}
    map_low: dict[str, int] = {}
    list_stack: list[str] = []
    set_on_stack: set[str] = set()
    for root in map_edge:
        if root in map_order:
            continue
        list_work: list = []
        pending: str | None = root
        while pending is not None or list_work:
            if pending is not None:
                map_order[pending] = map_low[pending] = len(map_order)
                list_stack.append(pending)
                set_on_stack.add(pending)
                list_work.append((pending, iter(map_edge.get(pending, ()))))
                pending = None
            node, iterator = list_work[-1]
            child = next(iterator, None)
            if child is not None:
                if child not in map_order:
                    pending = child
                elif child in set_on_stack:
                    map_low[node] = min(map_low[node], map_order[child])
                continue
            list_work.pop()
            if list_work:
                parent = list_work[-1][0]
                map_low[parent] = min(map_low[parent], map_low[node])
            if map_low[node] != map_order[node]:
                continue
            list_member = []
            while not list_member or list_member[-1] != node:
                list_member.append(list_stack.pop())
                set_on_stack.discard(list_member[-1])
            mask = 0
            for member in list_member:
                for target in map_edge.get(member, ()):
                    mask |= (1 << map_bit[target]) | map_mask.get(target, 0)
            for member in list_member:
                map_mask[member] = mask
    return map_mask


def find_route(start: str, map_edge: Mapping[str, Sequence[str]], set_denied_path: set[str]) -> list[str]:
    """@p start 에서 막힌 파일까지의 가장 짧은 include 사슬(막힌 파일에 닿는 것을 아는 자리에서 부른다)."""
    map_parent: dict[str, str] = {start: ""}
    list_queue = [start]
    for node in list_queue:
        for child in map_edge.get(node, ()):
            if child in set_denied_path:
                route = [child, node]
                while map_parent[route[-1]]:
                    route.append(map_parent[route[-1]])
                return route[::-1]
            if child not in map_parent:
                map_parent[child] = node
                list_queue.append(child)
    raise ValueError(f"{start} 는 막힌 파일에 닿지 않는다")


def find_target_problems(map_include: Mapping[str, Sequence[str]], rules: TargetRules, layers: LayerBoundaryRules | None = None) -> list[str]:
    """@p map_include(저장소 기준 C++ 파일 → include 글)에서 막힌 헤더에 닿는 파일. 같은 마지막 include 줄에 걸린 파일은 한 줄로 모은다(가장 짧은 사슬 하나와 파일 수).
    @p layers 를 주면 층 · 폴더 · 에디터 View 가드(`layer_boundary`)도 같은 그래프로 본다."""
    set_file = set(map_include) | {SOURCE_ROOT + header for headers in rules.map_guard.values() for header in headers}
    if layers:
        set_file = set_file.union(*layers.map_guard.values())
    list_problem: list[str] = []
    map_denied: dict[str, tuple[tuple[str, ...], frozenset[str]]] = {}
    map_layer_name: dict[str, tuple[str, ...]] = {}
    for path in sorted(map_include):
        b_shared_header = path.startswith(TEST_FRAMEWORK_ROOT) and path.endswith(CPP_HEADER_SUFFIXES)   # 테스트 틀 헤더는 include 하는 TU 의 타깃이 판정한다
        if path.startswith(CHECKED_ROOTS) and not b_shared_header:
            denied = rules.find_denied(path)
            if denied is None:
                list_problem.append(f"{path}: {TARGET_LAYERS_FILE} 의 [target] 에 없는 폴더다 — 받을 가드를 적는다(막는 것이 없으면 {NO_GUARD_NAME})")
            elif denied[1]:
                map_denied[path] = denied
            list_layer_name = layers.find_guards(path) if layers else ()
            if list_layer_name:
                map_layer_name[path] = list_layer_name
    map_edge = {path: [target for include in list_include
                       if not (include == PCH_ENTRY and layers and layers.has_layer_pch(path))
                       and (target := resolve_include(path, include, map_denied.get(path, ((), set()))[1], set_file)) is not None]
                for path, list_include in map_include.items()}
    map_bit = {path: index for index, path in enumerate(sorted(set_file | {target for list_target in map_edge.values() for target in list_target}))}
    map_mask = compute_reach_masks(map_edge, map_bit)
    map_denied_mask: dict[tuple[frozenset[str], tuple[str, ...]], tuple[set[str], int]] = {}   # (타깃이 막는 헤더, 층 가드) → (막는 파일, 마스크)
    map_hit: dict[tuple[str, str], list[tuple[list[str], tuple[str, ...], tuple[str, ...]]]] = {}
    for path in sorted(map_denied.keys() | map_layer_name.keys()):
        list_guard, set_denied = map_denied.get(path, ((), frozenset()))
        list_layer_name = map_layer_name.get(path, ())
        key = (set_denied, list_layer_name)
        if key not in map_denied_mask:
            set_path = {SOURCE_ROOT + header for header in set_denied}.union(*(layers.map_guard[name] for name in list_layer_name))
            map_denied_mask[key] = (set_path, sum(1 << map_bit[target] for target in set_path if target in map_bit))
        set_path, mask = map_denied_mask[key]
        if not map_mask.get(path, 0) & mask:
            continue
        route = find_route(path, map_edge, set_path)
        map_hit.setdefault((route[-2], route[-1]), []).append((route, list_guard, list_layer_name))
    for (_, header), list_hit in sorted(map_hit.items()):
        route, list_guard, list_layer_name = min(list_hit, key=lambda hit: (len(hit[0]), hit[0][0]))
        list_cause = ([guard for guard in list_guard if header.removeprefix(SOURCE_ROOT) in rules.map_guard[guard]]
                      + [name for name in list_layer_name if header in layers.map_guard[name]])
        more = f" (같은 include 줄에 걸린 파일 {len(list_hit)} 개)" if len(list_hit) > 1 else ""
        list_problem.append(f"{route[0]}: 가드 {' · '.join(list_cause)} 가 막는 `{header}` 에 닿는다{more} — {' -> '.join(route)}. 필요한 것을 아래로 내리거나 의존을 뒤집는다"
                            f"(층 · View 가드는 Config/Rules/Layers/<모듈>Layers.toml, 타깃 가드는 {TARGET_LAYERS_FILE}, 모듈 가드는 _listDependency)")
    return list_problem
