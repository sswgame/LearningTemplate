"""
키트 뼈대(create-kit 의 일반 · 온라인 키트)의 C++ 이 지금 저장소의 API 와 맞는지 빌드 없이 본다.

뼈대는 글이라 엔진 형식의 이름 · 자리가 바뀌어도 아무 빌드도 깨지지 않는다(키트 이름 상수가 다른 헤더로 옮겨진 뒤 온라인 뼈대가 조용히 낡았다).
파일마다 include 를 저장소에서 끝까지 따라가, 쓴 이름(대문자로 시작하는 이름 · 부르는 함수)이 그 헤더들이나 뼈대 자신에 있는지 대조한다.
"""

from __future__ import annotations

import functools
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_constants import CPP_PAIR_SUFFIXES  # noqa: E402
from common.compile_database import QUOTED_INCLUDE  # noqa: E402
from common.cpp_text import CPP_COMMENT_PATTERN, CPP_IDENTIFIER, CPP_LITERAL_PATTERN  # noqa: E402
from common.namespace_blocks import merge_text  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402

PCH = "Engine/pch.h"   # GameFramework 모듈이 쓰는 pch
NOISE = re.compile(rf'{CPP_COMMENT_PATTERN}|{CPP_LITERAL_PATTERN}|^\s*#\s*include[^\n]*', re.S | re.M)
USED_NAME = re.compile(r"(?<![\w$])([A-Z]\w+)|(?<![\w$])([a-z]\w*)\s*\(")
KEYWORDS = frozenset({"if", "for", "while", "switch", "return", "sizeof", "catch", "static_assert", "decltype", "alignof"})
DLL_API_RULES = "cmake/Modules/Build/TargetCompileRules.cmake"
DLL_API_MACRO_LIST = re.compile(r"set\(list_macro ([^)]*)\)")


def _read_dll_api_macros() -> frozenset[str]:
    """내보내기 매크로(`SW_KIT_API` · `…_EXTERN_TEMPLATE`) 이름. 값은 CMake 가 컴파일 정의로 주어 어느 헤더에도 정의가 없다(`sw_get_dll_api_macros`)."""
    text = (get_project_root() / DLL_API_RULES).read_text(encoding="utf-8")
    names = frozenset(name for group in DLL_API_MACRO_LIST.findall(text) for name in CPP_IDENTIFIER.findall(group))
    if not names:
        raise RuntimeError(f"{DLL_API_RULES}: sw_get_dll_api_macros 의 매크로 목록을 읽지 못했다")
    return names


def _scan_text(text: str) -> tuple[frozenset[str], tuple[str, ...]]:
    """글 하나의 (낱말, 따옴표 include)."""
    return frozenset(CPP_IDENTIFIER.findall(text)), tuple(QUOTED_INCLUDE.findall(text))


@functools.cache
def _scan_repository_include(include: str) -> tuple[frozenset[str], tuple[str, ...]] | None:
    """저장소의 include 뿌리(`Source/` · 개발 구성의 `Test/`)에 있는 헤더의 `_scan_text`. 없으면 None.
    뼈대 파일마다 같은 엔진 헤더 닫힘(pch 아래 수백 개)을 다시 읽고 훑지 않게 프로세스에 한 번만 본다(테스트 하나 안에서 저장소는 바뀌지 않는다)."""
    for root in ("Source", "Test"):
        path = get_project_root() / root / include
        if path.is_file():
            return _scan_text(path.read_text(encoding="utf-8", errors="replace"))
    return None


def _scan_included_file(include: str, include_path: str, map_file: dict[str, str]) -> tuple[frozenset[str], tuple[str, ...]] | None:
    """include 의 `_scan_text`. 뼈대 안의 파일(`include_path` 머리)이면 뼈대에서, 아니면 저장소에서 읽는다. 없으면 None."""
    if include.startswith(include_path + "/"):
        text = map_file.get(include[len(include_path) + 1:])
        return None if text is None else _scan_text(text)
    return _scan_repository_include(include)


def find_problems(map_file: dict[str, str], include_path: str, tag: str, set_own: set[str]) -> list[str]:
    """
    `map_file` 은 키트 폴더 기준 경로 → 글, `include_path` 는 키트 폴더의 include 머리(`Game/Framework/Kits/<묶음>/<이름>`), `tag` 는 키트 이름(그 이름이 든 것은 뼈대 자신의 것),
    `set_own` 은 키트 이름이 들지 않은 뼈대 자신의 이름이다.
    """
    list_problem: list[str] = []
    set_dll_api_macro = _read_dll_api_macros()
    for relative, text in map_file.items():
        if not relative.endswith(CPP_PAIR_SUFFIXES):
            continue
        set_known: set[str] = set(set_dll_api_macro)
        set_seen: set[str] = set()
        list_pending = QUOTED_INCLUDE.findall(text)
        for include in list_pending:
            if _scan_included_file(PCH if include == "pch.h" else include, include_path, map_file) is None:
                list_problem.append(f"{relative}: include '{include}' 가 없다")
        while list_pending:
            include = list_pending.pop()
            include = PCH if include == "pch.h" else include
            if include in set_seen:
                continue
            set_seen.add(include)
            scanned = _scan_included_file(include, include_path, map_file)
            if scanned is None:
                continue   # 생성 헤더 · 외부 헤더 — 뼈대가 직접 적은 것은 위에서 봤다
            set_known.update(scanned[0])
            list_pending.extend(scanned[1])
        for match in USED_NAME.finditer(NOISE.sub(" ", text)):
            name = match.group(1) or match.group(2)
            if name not in KEYWORDS | set_own and tag not in name and tag[0].lower() + tag[1:] not in name and name not in set_known:
                list_problem.append(f"{relative}: '{name}' 이 include 한 어느 헤더에도 없다")
    return sorted(set(list_problem))


def find_split_namespace_files(map_file: dict[str, str]) -> list[str]:
    """합칠 수 있는 `namespace sw` 블록이 남은 뼈대 파일(CppStyle.md — 파일마다 블록 하나). 뼈대 글은 저장소에 없어 `cpp-style` 린트가 보지 못한다."""
    return sorted(relative for relative, text in map_file.items() if relative.endswith(CPP_PAIR_SUFFIXES) and merge_text(text)[1])


def find_naming_problems(map_file: dict[str, str], kit_root: str, tag: str) -> list[str]:
    """
    뼈대를 `kit_root`(저장소 기준 `Source/…/<키트>`) 아래 파일처럼 이름 린트(naming-words)에 다시 넣는다 — 뼈대 글은 저장소에 없어 커밋 훅이 보지 못하고,
    뼈대로 만든 키트마다 같은 금지 낱말 · 끝말이 새로 들어온다. 키트 이름(`tag`)이 든 이름은 낱말 표에 없는 것이 당연해 뺀다. 새 파일이라 기준선은 0 이다.
    """
    from lint.lint_rule import SourceFile, find_rules

    rule = find_rules(get_project_root())["naming-words"]
    lowered = tag[0].lower() + tag[1:]
    list_problem: list[str] = []
    for relative, text in sorted(map_file.items()):
        path = f"{kit_root}/{relative}"
        rows = (rule.inspect(SourceFile(path, text)) if rule.selects(path) else []) + rule.names.classify_path(path)
        # "kept" 줄은 예외 칸이 판정을 막았다는 표시다(낡은 예외 판정용) — 문제로 세지 않는다
        list_problem += [row.hint for row in rows if row.rule != "kept" and tag not in row.name and lowered not in row.name]
    return list_problem
