"""
Scripts/lint/rules/code_patterns/domain_names.py

id 도메인 이름(`scratch` · 원본 뿌리 · `automation` · `autosave`)을 코드가 글자로 적은 자리를 찾는다.

왜 린트인가. 이름은 `Config/Build/ContentFolders.json` 의 `_kindFolders` · `_domainRoles` 표 하나가 정하고, C++ 은 `AssetPaths::getDomainName( AssetDomainRole::… )`,
파이썬은 `common.content_roots.load_domain_roles` 로만 묻는다. 그래도 문자열 리터럴 `"scratch/…"` 는 형식이 막지 못한다(어느 글이 도메인 이름인지 컴파일러는 모른다).
상수 이름은 금지 이름 표가 막고, 이 갈래는 리터럴 글을 막는다.

- 보는 모양: 따옴표 바로 뒤가 도메인 이름 그대로이거나 `이름/` 으로 시작하는 리터럴. 주석은 보지 않는다.
- `automation` · `autosave` 는 메타 키 · 환경설정 이름 같은 다른 뜻으로 흔히 쓰여 `이름/` 꼴(경로)만 본다. 나머지 역할은 이름 그대로도 본다.
- 보는 곳: Source 의 C++ 와 Scripts 의 .py. 테스트(C++ 은 `is_test_path`, 스크립트는 `tests/` 폴더)는 기대 값을 글자로 적어 두므로 보지 않는다.
- 같은 낱말의 다른 뜻(애니메이션 코덱 이름 `raw` 등)은 `Scripts/lint/rules/code_patterns/CodePatterns.json` 의 `_domainName`(`경로|리터럴` → 까닭)에 적는다.

`py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import functools
import io
import re
import tokenize
from typing import Mapping

from common.content_roots import AUTOSAVE, AUTOMATION, load_domain_roles
from common.cpp_text import CPP_TOKEN, get_line_of
from common.project_constants import CPP_PAIR_SUFFIXES
from common.project_paths import is_test_path
from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope
from lint.rule_tables import ExceptionTable

PATH_ONLY_ROLES = frozenset({AUTOMATION, AUTOSAVE})   # 다른 뜻으로 흔한 낱말 — 경로 꼴만 본다
PYTHON_STRING_HEAD = re.compile(r"^[rRbBuUfF]*('''|\"\"\"|'|\")")
FORMAT_TEXT_START = getattr(tokenize, "FSTRING_START", -1)   # 3.12 미만에는 없다(f 글이 STRING 하나다)
FORMAT_TEXT_PIECE = getattr(tokenize, "FSTRING_MIDDLE", -1)


def _make_name_patterns(map_name: Mapping[str, str]) -> tuple[frozenset[str], tuple[str, ...]]:
    """(그대로 맞출 이름, `이름/` 앞머리) — 역할 → 이름 표에서 만든다."""
    exact = frozenset(name for role, name in map_name.items() if role not in PATH_ONLY_ROLES and "/" not in name)
    prefixes = tuple(sorted({name + "/" for name in map_name.values()}))
    return exact, prefixes


def _match_literal(body: str, exact: frozenset[str], prefixes: tuple[str, ...]) -> str:
    """리터럴 글 @p body 가 걸리면 걸린 도메인 글(이름 · `이름/`), 아니면 빈 글."""
    if body in exact:
        return body
    return next((prefix for prefix in prefixes if body.startswith(prefix)), "")


def _find_cpp_literals(text: str, exact: frozenset[str], prefixes: tuple[str, ...]) -> list[tuple[int, str]]:
    """C++ 글의 (줄, 걸린 글). 주석 · 문자 상수는 건너뛰고 문자열 글(`body`)만 본다."""
    list_hit: list[tuple[int, str]] = []
    for match in CPP_TOKEN.finditer(text):
        body = match.group("body")
        hit = _match_literal(body, exact, prefixes) if body is not None else ""
        if hit:
            list_hit.append((get_line_of(text, match.start()), hit))
    return list_hit


def _find_python_literals(text: str, exact: frozenset[str], prefixes: tuple[str, ...]) -> list[tuple[int, str]]:
    """파이썬 글의 (줄, 걸린 글). 문자열 토큰만 본다(주석은 토큰이 다르다). 토큰으로 읽지 못하는 글은 빈 목록이다(구문 오류는 다른 검사가 낸다)."""
    list_hit: list[tuple[int, str]] = []
    previous_type = tokenize.ENCODING
    try:
        for token in tokenize.generate_tokens(io.StringIO(text).readline):
            hit = ""
            if token.type == tokenize.STRING and (head := PYTHON_STRING_HEAD.match(token.string)) is not None:
                hit = _match_literal(token.string[head.end():len(token.string) - len(head.group(1))], exact, prefixes)
            elif token.type == FORMAT_TEXT_PIECE and previous_type == FORMAT_TEXT_START:
                # 3.12 부터 f 글은 토막 토큰이다 — 첫 토막의 앞머리만 본다(`{…}` 가 뒤에 오면 이름 그대로인지 모른다)
                hit = next((prefix for prefix in prefixes if token.string.startswith(prefix)), "")
            if hit:
                list_hit.append((token.start[0], hit))
            previous_type = token.type
    except (tokenize.TokenError, SyntaxError):
        return []
    return list_hit


def _find_problems(found: Mapping[str, list[tuple[int, str]]], table: ExceptionTable, whole_repo: bool = True) -> list[str]:
    list_problem = [f"{path}:{line}: 도메인 이름 '{hit}' 를 글자로 적었다 — C++ 은 `AssetPaths::getDomainName( AssetDomainRole::… )`, 파이썬은 "
                    f"`common.content_roots.load_domain_roles` 로 묻는다(이름은 Config/Build/ContentFolders.json 의 _kindFolders · _domainRoles 하나다."
                    f" 같은 낱말의 다른 뜻이면 {table.hint('_domainName')})"
                    for path, list_hit in found.items() for line, hit in list_hit if not table.allows("_domainName", f"{path}|{hit}")]
    return list_problem + table.list_problems(whole_repo)


class DomainNamesPart(RulePart):
    key = "domainNames"

    def selects(self, path: str) -> bool:
        in_cpp = path.startswith("Source/") and path.endswith(CPP_PAIR_SUFFIXES) and not is_test_path(path)
        in_python = path.startswith("Scripts/") and path.endswith(".py") and "/tests/" not in path   # 스크립트 테스트는 `tests/` 폴더에 둔다
        return in_cpp or in_python

    @functools.cached_property
    def name_patterns(self) -> tuple[frozenset[str], tuple[str, ...]]:
        return _make_name_patterns(load_domain_roles(self.root))

    def inspect(self, file: SourceFile) -> list[tuple[int, str]]:
        exact, prefixes = self.name_patterns
        # 따옴표 바로 뒤의 이름만 걸리므로 그 모양이 없는 파일은 토큰으로 나누지 않는다(`raw` 는 `draw` 안에도 있어 낱말만 보면 거의 모든 파일을 나눈다)
        if not any(quote + name.rstrip("/") in file.text for name in prefixes for quote in ("\"", "'")):
            return []
        if file.path.endswith(".py"):
            return _find_python_literals(file.text, exact, prefixes)
        return _find_cpp_literals(file.text, exact, prefixes)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str]]]) -> list[str]:
        return _find_problems(found, self.load_exceptions("_domainName"), scope.whole_repo)

    def self_check(self) -> None:
        # 저장소 표를 읽지 않는다 — 가짜 이름으로 짠다.
        exact, prefixes = _make_name_patterns({"Scratch": "tmpa", "ImportSource": "srcb", "ImportScratch": "tmpa/imp", AUTOMATION: "keepc", AUTOSAVE: "autod"})
        assert exact == frozenset({"tmpa", "srcb"}) and prefixes == ("autod/", "keepc/", "srcb/", "tmpa/", "tmpa/imp/"), (exact, prefixes)
        cpp = ('const char* a = "tmpa";\n'
               'string b = "tmpa/imp/x";\n'
               '// "srcb/c" 는 주석이다\n'
               'f( "keepc" ); g( "keepc/x" );\n'
               'h( "tmpax" ); k( "srcb" );\n')
        assert _find_cpp_literals(cpp, exact, prefixes) == [(1, "tmpa"), (2, "tmpa/"), (4, "keepc/"), (5, "srcb")], _find_cpp_literals(cpp, exact, prefixes)
        python = ('A = "tmpa"\n'
                  "B = f'srcb/{x}'\n"
                  '# "autod/x" 주석\n'
                  'C = ("autod", "autod/y", "tmpab")\n')
        assert _find_python_literals(python, exact, prefixes) == [(1, "tmpa"), (2, "srcb/"), (4, "autod/")], _find_python_literals(python, exact, prefixes)
        table = ExceptionTable.make(self.id, _domainName={"Source/A.h|srcb": "다른 뜻"})
        assert _find_problems({"Source/A.h": [(3, "srcb")]}, table) == [], "예외 줄은 통과한다"
        assert len(_find_problems({"Source/B.h": [(3, "srcb")]}, ExceptionTable.make(self.id, _domainName={}))) == 1, "예외 밖은 걸린다"
        stale = _find_problems({}, ExceptionTable.make(self.id, _domainName={"Source/A.h|srcb": "다른 뜻"}))
        assert len(stale) == 1 and "낡은 예외" in stale[0], "더는 걸리지 않는 줄은 낡은 예외다"
