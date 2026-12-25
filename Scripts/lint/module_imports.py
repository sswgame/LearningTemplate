#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/lint/module_imports.py

Scripts 안 모듈이 거쳐서라도 import 하는 모듈의 파일 — 규칙의 기반(`lint_rule.py`)은 규칙의 입력을, 사실 캐시(`index_cache.py`)는 뽑는 법의 판을 이것으로 정한다.
`lint_rule.py` 에 두면 사실 캐시가 규칙의 기반을 import 해, 기반을 고쳐도 모든 규칙의 캐시가 버려져 저장소 전체를 다시 읽었다.
"""

from __future__ import annotations

import ast
import functools
import re
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parents[1]


# 절대 import 줄(들여 쓴 함수 안 import 포함). AST 로 컴파일하면 커밋 훅마다 모듈 200 개에 약 130 ms 가 들어 줄 글로 읽는다. `extract_imports_ast` 의 답을
# 모두 담는지는 테스트가 본다. 글 안의 import 글을 더 잡는 것은 Scripts 모듈이 아니면 버려지고, 맞아도 색인을 한 번 더 만들 뿐이다.
IMPORT_LINE = re.compile(r"^[ \t]*(?:from[ \t]+(\w[\w.]*)[ \t]+import[ \t]+(\([^)]*\)|[^\n#]*)|import[ \t]+([^\n#]*))", re.MULTILINE)


def extract_imports(text: str) -> list[str]:
    """글 하나가 바로 import 하는 이름들 — `from a import b` 는 `a` 와 `a.b`(하위 모듈일 수 있다), `import a as x` 는 `a`."""
    list_name: list[str] = []
    for match in IMPORT_LINE.finditer(text):
        module, names, plain = match.groups()
        # 괄호 안 줄 주석을 지우고 쉼표로 나눈 뒤 `a as x` 의 앞 낱말만 쓴다.
        body = " ".join(line.split("#")[0] for line in (names or plain).strip("()").replace("\\", " ").splitlines())
        list_alias = [part.split()[0] for part in body.split(",") if part.split()]
        list_name.extend([module, *(f"{module}.{alias}" for alias in list_alias)] if module else list_alias)
    return list_name


def extract_imports_ast(text: str) -> list[str]:
    """`extract_imports` 의 기준 답 — 테스트만 쓴다."""
    list_name: list[str] = []
    for node in ast.walk(ast.parse(text)):
        if isinstance(node, ast.ImportFrom) and node.module and node.level == 0:
            list_name.append(node.module)
            list_name.extend(f"{node.module}.{alias.name}" for alias in node.names)
        elif isinstance(node, ast.Import):
            list_name.extend(alias.name for alias in node.names)
    return list_name


@functools.cache
def _list_direct_imports(module_name: str) -> tuple[str, ...] | None:
    """Scripts 안 모듈 하나가 바로 import 하는 이름들(Scripts 밖 모듈이면 None) — 파일마다 한 번만 읽는다(규칙 스물 몇 개가 같은 도우미를 거친다)."""
    base = SCRIPTS_DIR / module_name.replace(".", "/")
    path = base.with_suffix(".py") if base.with_suffix(".py").is_file() else base / "__init__.py"
    if not path.is_file():
        return None
    return tuple(extract_imports(path.read_text(encoding="utf-8")))


@functools.cache
def list_imported_module_files(module_name: str, set_leaf: frozenset[str] = frozenset()) -> tuple[str, ...]:
    """
    `moduleName`(`lint.rules.cpp_style.cpp_style`)과 그것이 거쳐서라도 import 하는 Scripts 안 모듈의 파일(저장소 기준) — 손으로 적은 의존 목록은 낡는다.
    @p set_leaf 의 모듈은 파일만 넣고 그 import 는 따라가지 않는다.
    """
    set_seen: set[str] = set()
    list_pending = [module_name]
    while list_pending:
        name = list_pending.pop()
        if name in set_seen:
            continue
        list_direct = _list_direct_imports(name)
        if list_direct is None:
            continue   # 표준 · 외부 모듈
        set_seen.add(name)
        if name not in set_leaf:
            list_pending.extend(list_direct)
    return tuple(sorted(path.relative_to(SCRIPTS_DIR.parent).as_posix()
                        for name in set_seen
                        for path in (SCRIPTS_DIR / (name.replace(".", "/") + ".py"), SCRIPTS_DIR / name.replace(".", "/") / "__init__.py") if path.is_file()))


def get_module_file(module_name: str) -> str:
    """`lint.rules.cpp_style.cpp_style` → `Scripts/lint/rules/cpp_style/cpp_style.py`(저장소 기준)."""
    return (SCRIPTS_DIR / (module_name.replace(".", "/") + ".py")).relative_to(SCRIPTS_DIR.parent).as_posix()
