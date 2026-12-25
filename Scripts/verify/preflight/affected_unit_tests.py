"""
바뀐 파일에 기대는 단위 테스트 TU 고르기. 갈래 병합 검사(`merge-branch`)와 묶음 검증의 `changed` 단계가 함께 쓴다.

닿음은 tidy 와 같은 역 포함 표(`IncludeIndex.find_including_units`)로 센다. 상한을 넘으면 가까운 것부터 고르고(`Reach.rank`), 같은 자리면 이름 차례다.
"""

from __future__ import annotations

from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path

from common.compile_database import HEADER_EXTENSIONS, INCLUDE_INDEX_CACHE_DIR, QUOTED_INCLUDE, SOURCE_EXTENSIONS, IncludeIndex
from common.git import get_main_working_tree
from common.project_paths import UNIT_TEST_ROOT

# 닿는 테스트 상한. merge-branch 는 묶음마다 App 을 한 번 띄우고(기동 · 케이스 몇 초) 60 이면 몇 분이다.
# 더 넓게 닿는 공용 헤더 변경은 전체 실행과 같아 묶음 검증의 cpu 단계에 맡긴다.
DEPENDENT_TEST_LIMIT = 60
HEADER_SUFFIXES = HEADER_EXTENSIONS | {".inl"}


@dataclass(frozen=True)
class Reach:
    distance: int   # 건넌 포함 · 링크 수
    origin: str     # 닿게 한 바뀐 파일(저장소 기준 경로)
    guessed: bool   # 바뀐 .cpp 가 포함하는 헤더에서 출발한 근사(그 헤더의 정의가 이 .cpp 에 있으리라는 짐작)

    @property
    def rank(self) -> tuple[bool, int]:
        """가까운 차례의 열쇠. 근사로 닿은 것은 거리와 관계없이 짝 헤더 · 바뀐 헤더로 닿은 것 뒤다(공용 헤더를 포함하는 .cpp 는 거의 모든 테스트에 거리 2 로 닿는다)."""
        return self.guessed, self.distance


@dataclass(frozen=True)
class DependentSelection:
    changed: list[str]     # 바뀐 테스트(그대로 돈다)
    dependent: list[str]   # 바뀐 소스에 기대는 테스트, 가까운 차례 · 같은 자리는 이름 차례
    limit: int

    def list_run(self) -> list[str]:
        return [*self.changed, *self.dependent[:self.limit]]

    def count_dropped(self) -> int:
        return max(0, len(self.dependent) - self.limit)

    def describe(self) -> str:
        return (f"바뀐 테스트 {len(self.changed)} · 닿는 테스트 {len(self.dependent)} · 뺀 것 {self.count_dropped()}"
                f"(상한 {self.limit}, 넘은 것은 묶음 검증 cpu 단계가 돈다)")


def select_nearest(list_changed: Sequence[str], map_rank: Mapping[str, tuple[bool, int]], limit: int = DEPENDENT_TEST_LIMIT) -> DependentSelection:
    """@p map_rank(테스트 → `Reach.rank`)에서 바뀐 테스트를 빼고 가까운 차례로 늘어놓는다."""
    set_changed = set(list_changed)
    list_dependent = sorted((name for name in map_rank if name not in set_changed), key=lambda name: (map_rank[name], name))
    return DependentSelection(list(dict.fromkeys(list_changed)), list_dependent, limit)


def find_include_index_cache(tree_root: Path) -> Path:
    """닿는 테스트를 고르는 역 포함 표의 캐시 폴더(본 트리 `build/Cache/IncludeIndexCache`, `IncludeIndex` 의 cache_folder). merge-branch 와 changed 단계가 같은 캐시를 나눈다.
    캐시 없이는 부를 때마다 C++ 파일 7700 개를 모두 연다(2026-12-25 changed 단계에서 7~23 초, 캐시가 있으면 0.5 초)."""
    return get_main_working_tree(tree_root) / INCLUDE_INDEX_CACHE_DIR


def _list_pair_headers(path: str, tree_root: Path) -> list[str]:
    """.cpp 의 짝 헤더(같은 폴더 · 같은 이름, tidy `select_entries` 와 같은 짝) 가운데 있는 것."""
    return [Path(path).with_suffix(suffix).as_posix() for suffix in sorted(HEADER_EXTENSIONS) if (tree_root / Path(path).with_suffix(suffix)).is_file()]


def _list_included_sources(path: str, tree_root: Path) -> list[str]:
    """@p path 가 따옴표로 포함하는 `Source/` 헤더 가운데 있는 것."""
    file = tree_root / path
    if not file.is_file():
        return []
    return [f"Source/{include}" for include in QUOTED_INCLUDE.findall(file.read_text(encoding="utf-8", errors="replace"))
            if Path(include).suffix.lower() in HEADER_SUFFIXES and (tree_root / "Source" / include).is_file()]


def _add_start(map_start: dict[str, tuple[int, str]], header: str, distance: int, origin: str) -> None:
    if header not in map_start or map_start[header][0] > distance:
        map_start[header] = (distance, origin)


def _find_linked_units(map_start: Mapping[str, tuple[int, str]], index: IncludeIndex, tree_root: Path) -> dict[str, tuple[int, str]]:
    """@p map_start 를 포함하는 .cpp, 그리고 닿은 Source .cpp 의 짝 헤더를 포함하는 .cpp(바뀐 헤더 → 구현 .cpp → 그 짝 헤더를 쓰는 쪽). 링크는 한 번만 건넌다 — 더 건너면 거의 모든 테스트에 닿는다."""
    map_unit = index.find_including_units(map_start, tree_root)
    map_link: dict[str, tuple[int, str]] = {}
    for unit, (distance, origin) in map_unit.items():
        if unit.startswith("Source/"):
            for header in _list_pair_headers(unit, tree_root):
                if header not in map_start:
                    _add_start(map_link, header, distance + 1, origin)
    for unit, reach in index.find_including_units(map_link, tree_root).items():
        if unit not in map_unit or map_unit[unit][0] > reach[0]:
            map_unit[unit] = reach
    return map_unit


def find_dependent_tests(list_changed: Sequence[str], index: IncludeIndex, tree_root: Path) -> dict[str, Reach]:
    """
    바뀐 파일에 닿는 단위 테스트 TU(`Test/Unit/…` .cpp) → 가장 가까운 닿음. 바뀐 테스트 TU 자신은 뺀다.
    바뀐 헤더(.h · .hpp · .inl)와 바뀐 .cpp 의 짝 헤더에서 출발하고, 닿은 구현 .cpp 의 짝 헤더로 한 번 더 건넌다(`_find_linked_units`).
    짝이 아닌 헤더의 선언을 바뀐 .cpp 에서 정의한 경우는 그 .cpp 가 포함하는 Source 헤더에서 출발해 근사한다(`Reach.guessed`).
    """
    map_exact: dict[str, tuple[int, str]] = {}
    map_guess: dict[str, tuple[int, str]] = {}
    for name in list_changed:
        suffix = Path(name).suffix.lower()
        if suffix in HEADER_SUFFIXES:
            _add_start(map_exact, name, 0, name)
        elif suffix in SOURCE_EXTENSIONS and name.startswith("Source/"):
            for header in _list_pair_headers(name, tree_root):
                _add_start(map_exact, header, 0, name)
            for header in _list_included_sources(name, tree_root):
                _add_start(map_guess, header, 0, name)
    map_reach = {unit: Reach(distance, origin, True) for unit, (distance, origin) in _find_linked_units(map_guess, index, tree_root).items()}
    map_reach |= {unit: Reach(distance, origin, False) for unit, (distance, origin) in _find_linked_units(map_exact, index, tree_root).items()}
    set_changed = set(list_changed)
    return {unit: reach for unit, reach in sorted(map_reach.items()) if unit.startswith(UNIT_TEST_ROOT) and unit not in set_changed}
