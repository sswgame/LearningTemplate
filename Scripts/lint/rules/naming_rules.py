"""
Scripts/lint/rules/naming_rules.py

이름 규칙 — 낱말 표 대조(`naming-words`, 표 읽기 `NameTable`)와 이름 계약(`naming-contracts`).
"""

from __future__ import annotations

import collections
import functools
import json
import re
from typing import Any, Iterable, Mapping, NamedTuple, Sequence

from common.command_output import Problem
from common.cpp_text import CPP_IDENTIFIER, match_brace, strip_code, strip_comments_and_strings
from common.project_constants import ENGINE_CPP_SUFFIXES, is_shader_source
from common.project_paths import CODE_ROOTS, DEV_FOLDER, EDITOR_FOLDER, SKIP_THIRD_PARTY, SOURCE_ROOT, is_test_path, to_source_form
from common.repo_index import LintScope, is_under, list_files_with_text, list_repo_files, open_facts, read_parent_texts, read_staged_renames, read_text
from lint.lint_rule import BANNED_NAMES_END_KEY, Baseline, ExceptionTable, LintRule, SourceFile, get_banned_new_name, get_table_path
from lint.source_facts import (CMAKE_FUNCTION_SHAPE, FunctionDeclaration, PYTHON_SHAPES, TOOL_SOURCE_SUFFIXES, collect_container_declarations, collect_declarations,
                               collect_functions, collect_identifiers, collect_path_names, collect_script_declarations, declares_names, is_cmake_path, is_external_name, is_shader_path, list_file_names, list_path_names,
                               split_lower_words, split_words)


# ------------------------------------------------------------------------------
# naming-words 의 낱말 표(`Scripts/lint/tables/NamingWords.json`)를 읽어 이름 하나 · 파일 하나를 판정하는 `NameTable` 과 그 행(`Row`). 규칙 설명은 `naming_rules.py` 머리에 있다.
# ------------------------------------------------------------------------------
CONFIG_PATH = get_table_path("naming-words")   # 안내 글이 가리키는 낱말 표
NAME_RULES = ("verb", "term", "phrase", "predicate", "lookup", "word", "component", "suffix", "interface", "exception", "cmake-verb", "timing", "prefix")   # 이름마다 한 줄씩 모으는 판정(같은 이름은 처음 자리 하나만)
KEEP_SECTIONS = ("_keep", "_acronymKeep", "_timingAccessorKeep")   # 이름 하나씩의 예외. 판정을 막은 줄은 inspect 가 "kept" 줄로 돌려준다(낡은 줄 판정)
#: 약어 표기 판정의 낱말: 약어 복수(`PSOs` · `IDs`)를 먼저, 그다음 대문자 덩어리 · 첫 대문자 낱말 · 소문자 낱말
ACRONYM_WORD = re.compile(r"[A-Z]{2,}s(?![a-z])|[A-Z]+(?![a-z])|[A-Z][a-z0-9]*|[a-z0-9]+")


def _find_bad_words(name: str, acronyms: set[str]) -> list[str]:
    """@p name 안에서 약어(`_acronyms`)를 첫 글자만 대문자로 쓴 낱말들(`Json` · `Id` · `FourCc`). `gv_` 이름은 보지 않는다. 규칙은 `docs/agents/NamingCpp.md` Acronyms."""
    if name.startswith("gv_") or re.search(r"[a-z]", name) is None:
        return []
    list_bad = []
    for part in name.split("_"):
        for word in ACRONYM_WORD.findall(part):
            letters = re.sub(r"\d+$", "", word)
            if len(letters) >= 2 and letters[0].isupper() and letters[1:].islower() and letters.upper() in acronyms:
                list_bad.append(word)
    return list_bad


FUNCTION = re.compile(r"\b(([a-z][a-z0-9]*)[A-Z]\w*)\s*\(")   # (이름, 앞 단어) — `_startupExtension( … )` 처럼 `_` 로 시작하는 것은 칸의 초기화 · 호출이라 함수 이름이 아니다
BOOL_FUNCTION = re.compile(r"\bbool\s+(?:\w+::)*(_?[a-z][A-Za-z0-9]*)\s*\(")
BLANK_RUN = re.compile(r"[ \t]{2,}")
WORD_RUN = re.compile(r"\w+")   # `\b` 사이의 글자 덩어리 — 옛 이름이 맞을 수 있는 자리는 그 이름의 첫 덩어리와 같은 덩어리에서만 시작한다
#: 기반 목록이 있는 형식 정의(`class X : public Y {`) — 전방 선언(`class X;`)은 `{` 가 없어 빠진다. 기반 목록은 둘째 무리(없으면 None)
TYPE_DEFINITION = re.compile(r"\b(?:class|struct)\s+(?:(?:SW_\w+|alignas\s*\([^)]*\)|\[\[[^\]]*\]\])\s+)*([A-Za-z_]\w*)\s*(?:final\s*)?(?::(?!:)\s*([^{;()]*))?\{")
TEMPLATE_TYPE = re.compile(r"\btemplate\s*<[^;{]*?>\s*(?:class|struct)\s+(?:SW_\w+\s+)*([A-Za-z_]\w*)\s*(?:final\s*)?[:{]")
CONSTANT_TABLE = re.compile(r"\bconstexpr\s+(?:const\s+)?(?:\w+::)*([A-Za-z_]\w*)\s+[A-Za-z_]\w*\s*\[")   # 코드 상수 표 `constexpr XDef kTable[] =`
OWNER_DECLARATION = re.compile(r"\bnamespace\s+([A-Za-z_]\w*)\s*\{")
#: 별칭 이름 — `using X = …` 과 함수 포인터 `typedef R (*X)(…)`
TYPE_ALIAS = re.compile(r"\busing\s+([A-Za-z_]\w*)\s*=|\btypedef\b[^;{}]*?\(\s*(?:\w+::)*\*\s*([A-Za-z_]\w*)\s*\)\s*\(")
REFLECT_INTERFACE_TYPE = re.compile(r"\bREFLECT\(\s*Interface\b[^)]*\)\s*(?:class|struct)\s+(?:SW_\w+\s+)*([A-Za-z_]\w*)")
TIMING_ACCESSOR = re.compile(r"(?<![\w.>:])(get[A-Z]\w*(?:Nanoseconds|Microseconds|Milliseconds))\s*\(")   # 선언 자리만 — `x.get…(` · `p->get…(` · `A::get…(` 부르기는 뺀다
PYTHON_CLASS_HEAD = re.compile(r"^[ \t]*class[ \t]+([A-Za-z_]\w*)[ \t]*\(([^)]*)\)", re.M)
CMAKE_FUNCTION_BODY = re.compile(r"^[ \t]*function\s*\(\s*(sw_[a-z0-9_]+)(.*?)^[ \t]*endfunction\s*\(", re.M | re.S | re.I)
SHIPPING_HEADER_ROOTS = ("Source/Core/", "Source/Foundation/", "Source/Engine/", "Source/Game/Framework/")
SHIPPING_HEADER_SKIP_PARTS = (f"/{EDITOR_FOLDER}/", f"/{DEV_FOLDER}/")   # 배포에서 빠지는 모듈 · 폴더(`SW_DEV_ONLY_SOURCE_PATTERNS`). 테스트는 `is_test_path`
COMPONENT_SUFFIX = "Component"
VARIABLE_TYPES = ("member", "constant", "variable")
_NAME_HEAD = r"(?:s_|t_|_)?"                                # 범위 접두어
_TYPE_HEAD = r"(?:k|pInOut|pOut|inout|out|pp|p)"            # 형식 접두어 앞에 오던 머리 — 뒤 낱말은 대문자로 시작한다
#: 어떤 형식이든 막는 접두어 꼴(갈래 → 꼴 · 안내)
SHAPE_PREFIXES = {
    "kb": (re.compile(_NAME_HEAD + r"kb[A-Z]"), "상수는 `k` 뒤에 `b` · `p` 없이 뜻만 적는다(`kShipping`)"),
    "num": (re.compile(_NAME_HEAD + r"(?:num|kNum)[A-Z]"), "개수 변수는 `xCount` 다(`threadCount` · `kShardCount` — NamingCpp One verb per concept 아래 개수 줄)"),
}
#: 선언 형식을 보고 막는 이름(`collect_container_declarations` 의 갈래 → 안내)
CONTAINER_HINT = {
    "list": "목록은 `list` + 단수(`_listItem` · `outListItem`)",
    "arr": "고정 배열은 `arr` + 단수(`_arrCorner` · `kArrRange`)",
    "map": "연관 컨테이너는 `map` + 내용(`_mapIDToName`)",
    "unique": "집합은 `unique` + 단수(`_uniqueOutputID`)",
    "outb": "bool 출력 인자는 `outb…` · `inoutb…`(`outbChanged`)",
}
CONTAINER_PREFIXED = re.compile(_NAME_HEAD + rf"(?:(?:list|arr|map|unique)|{_TYPE_HEAD}(?:List|Arr|Map|Unique))[A-Z0-9]")
UNIQUE_PREFIXED = re.compile(_NAME_HEAD + rf"(?:unique|{_TYPE_HEAD}Unique)[A-Z0-9]")   # 복수를 받는 접두어(NamingCpp Pointers and containers)
CONTAINER_TAIL = {"list", "array", "map", "set"}   # 접두어 대신 꼬리로 적은 컨테이너(`itemList` · `idToNameMap`)
LINK_WORDS = {"by", "in", "of", "to", "for", "with", "at", "from", "per", "on", "under"}   # 앞 낱말이 이름의 명사다(`itemsByID`)
PLURAL_ENDINGS = (("ies", "y"), ("ves", "f"), ("es", ""), ("s", ""))   # 복수 끝 → 단수 끝(앞에서부터 맞는 것 모두 본다)


class Row(NamedTuple):
    rule: str   # 판정(`NAME_RULES` · banned · acronym)
    name: str
    hint: str
    path: str
    key: str = ""   # 기준선 종류의 둘째 마디 — 막은 낱말 · 구절 · 끝말 · 동사(없으면 판정 이름만)

    @property
    def category(self) -> str:
        return f"{self.rule}:{self.key}" if self.key else self.rule


def _list_head_words(words: Sequence[str]) -> list[str]:
    """이름의 낱말 가운데 명사 자리 — 마지막 낱말과, 이음말(`itemsByID` 의 By) 앞 낱말."""
    return [words[-1]] + [words[index - 1] for index, word in enumerate(words) if index and word in LINK_WORDS][:1]


def _find_first_base(bases: str | None) -> str:
    """기반 목록 글(`public sw::Foo<T>, private Bar`)의 첫 기반의 짧은 이름(`Foo`)입니다. 없으면 빈 글입니다."""
    if not bases:
        return ""
    text = bases
    while True:   # 템플릿 인자를 안쪽부터 지운다 — 인자의 쉼표가 기반 구분으로 읽히지 않게
        stripped = re.sub(r"<[^<>]*>", "", text)
        if stripped == text:
            break
        text = stripped
    words = [word for word in re.findall(r"[A-Za-z_]\w*", text.split(",")[0]) if word not in ("public", "protected", "private", "virtual")]
    return words[-1] if words else ""


def _find_component_problem(name: str, first_base: str) -> str | None:
    """component 규칙 — 이름과 첫 기반의 `Component` 접미가 어긋나면 그 안내입니다."""
    base_is_component = first_base.endswith(COMPONENT_SUFFIX)
    if base_is_component and not name.endswith(COMPONENT_SUFFIX):
        return f"컴포넌트 '{name}'(기반 {first_base})의 이름이 Component 로 끝나지 않는다 — [수식어][기전]Component 로 바꾼다(docs/agents/NamingCpp.md 컴포넌트 이름)"
    if name.endswith(COMPONENT_SUFFIX) and name != COMPONENT_SUFFIX and not base_is_component:
        return f"'{name}' 는 컴포넌트가 아닌데(첫 기반 {first_base or '없음'}) 이름이 Component 로 끝난다 — 하는 일 이름으로 바꾸거나 Component 를 잇는다"
    return None


def _is_non_copyable_raii(name: str, body: str) -> bool:
    """형식 몸통이 복사를 지우고 일하는 소멸자(`= default` 아님)를 두는가 — 선언만으로 보는 RAII 모양."""
    escaped = re.escape(name)
    if re.search(rf"\b{escaped}\s*\(\s*const\s+{escaped}\s*(?:<[^()]*>)?\s*&\s*\w*\s*\)\s*=\s*delete", body) is None:
        return False
    destructor = re.search(rf"~\s*{escaped}\s*\(\s*\)[^;{{]*", body)
    return destructor is not None and "default" not in destructor.group(0)


def _is_third_person_verb(word: str) -> bool:
    """3인칭 단수 동사 꼴(끝이 s)이면 true — s 로 끝나는 명사 · 명령형(`focus` · `axis` · `atlas` · `class`)은 뺀다."""
    return word.endswith("s") and not word.endswith(("ss", "us", "is", "as", "os"))


def _collect_words(code: str) -> list[tuple[str, str]]:
    """코드(주석 · 문자열을 뺀 글)의 (함수 앞 단어, 이름) — 선언과 호출 모두."""
    return [(word, name) for name, word in FUNCTION.findall(code)]


@functools.lru_cache(maxsize=1)
def _collapse_blank_runs(code: str) -> str:
    """지운 주석 · 들여쓰기가 남긴 빈칸 연속을 한 칸으로 — 판정 정규식 여럿이 글의 절반인 빈칸을 저마다 훑지 않는다. 줄 바꿈은 남고 판정은 자리 · 줄을 쓰지 않는다."""
    return BLANK_RUN.sub(" ", code)


def _is_shipping_header(path: str) -> bool:
    """배포 구성이 짓는 엔진 층 헤더인가 — timing 판정의 범위."""
    return path.endswith((".h", ".inl")) and path.startswith(SHIPPING_HEADER_ROOTS) and not is_test_path(path) and not any(part in path for part in SHIPPING_HEADER_SKIP_PARTS)


class NameTable:
    """낱말 표(`NamingWords.json`)와 이름 이력(`_bannedNames`)을 판정이 묻기 좋게 편 것."""

    def __init__(self, table: Mapping) -> None:
        self.banned_verbs = table["_banned"]
        self.banned_terms = table.get("_bannedTerms", {})
        self.banned_phrases = table.get("_bannedPhrases", {})
        # (구절, 붙여 쓴 글, 낱말) — 붙인 글을 이름마다 구절 수만큼 다시 만들지 않는다
        list_phrase = [(phrase, [word.lower() for word in split_words(phrase)]) for phrase in self.banned_phrases]
        self.phrases = [(phrase, "".join(words), words) for phrase, words in list_phrase]
        self.keep_terms = table.get("_keepTerms", [])
        # 합성어가 하나도 없는 이름(대부분)은 엮은 정규식 한 번으로 거르고, 맞는 이름만 하나씩 지운다(첫 지우기는 원래 글에 맞아야 일어난다).
        # 하나씩 지우는 정규식은 처음 쓸 때 짓는다 — 합성어마다 둘씩 86 개를 표를 읽을 때 지으면 커밋 훅마다 13 ms 였다
        self.any_keep_term = _compile_any(map(re.escape, self.keep_terms))
        self.lowered_terms = {term.lower(): term for term in self.banned_terms}
        self.predicate_words = set(table.get("_predicateWords", []))
        self.lookup_words = set(table.get("_lookupWords", []))
        self.keep = table["_keep"]
        self.timing_keep = table.get("_timingAccessorKeep", {})
        self.suffix_rules = table.get("_suffixRules", {})
        self.cmake_verbs = table.get("_cmakeVerbs", {})
        self.concepts = table.get("_concepts", {})
        self.banned_names = table.get("_bannedNames", {})
        self.map_term: dict[str, tuple[str, str] | None] = {}   # 이름 → (판정, 금지 낱말 · 구절) — 같은 식별자가 파일마다 수백 번 나와 `_keepTerms` 지우기를 이름마다 한 번만 한다
        words = table.get("_words", {"a": (), "b": ()})
        self.known = {*words["a"], *words["b"]}
        self.irregular_plurals = table.get("_irregularPlurals", {})
        self.mass_plurals = set(table.get("_massPlurals", ()))
        self.scoped = table.get("_scopedWords", {})
        self.externals = [re.compile(pattern) for pattern in table.get("_externalPatterns", ())]
        self.external_paths = table.get("_externalPaths", ())
        # 파이썬 snake_case 이름도 같은 합성어로 본다(`RequiredNameFields` 는 `required_name_fields` 도 덮는다)
        self.keep_term_sources = [re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_?", re.escape(term)) for term in self.keep_terms]
        self.acronyms = {item.upper() for item in table.get("_acronyms", ())}
        self.acronym_keep = table.get("_acronymKeep", {})
        self.any_keep_term_pattern = _compile_any(self.keep_term_sources)
        # 이름만으로 정해지는 것(경로 · 예외 줄과 무관) — 같은 이름이 수백 파일에 나와 이름마다 한 번만 낸다
        self.map_unknown: dict[tuple[str, bool], tuple[str, ...]] = {}   # (이름, 함수인가) → 낱말 표에 없는 낱말
        self.map_bad_words: dict[str, list[str]] = {}
        self.map_keep = {"_keep": self.keep, "_acronymKeep": self.acronym_keep, "_timingAccessorKeep": self.timing_keep}
        self.set_kept: set[tuple[str, str]] = set()   # (칸, 이름) — 판정을 막은 예외 줄. 낡은 줄 판정이 읽는다

    @functools.cached_property
    def keep_term_exact(self) -> list[tuple[str, re.Pattern]]:
        return [(term.lower(), re.compile(re.escape(term), re.I)) for term in self.keep_terms]

    @functools.cached_property
    def keep_term_patterns(self) -> list[re.Pattern]:
        return [re.compile(source, re.I) for source in self.keep_term_sources]

    @functools.cached_property
    def joined_banned_names(self) -> list[tuple[str | None, str]]:
        """
        덩어리 하나가 아닌 옛 이름(`A::b` …)의 (첫 덩어리, 이름). 덩어리 하나인 이름(거의 모두)은 글의 덩어리 집합과의 교집합이 바로 답이라 나누어 담지 않는다
        (옛 이름 1 만 2 천 개를 첫 덩어리로 나누는 데 커밋 훅마다 17 ms 였다). C++ 를 볼 때만 만든다(문서 · 스크립트만 스테이지한 커밋 훅이 옛 이름을 훑지 않게).
        """
        return [(match.group(0) if (match := WORD_RUN.match(name)) else None, name) for name in self.banned_names if not (name.isascii() and name.isidentifier())]

    def keeps(self, name: str, section: str = "_keep") -> bool:
        """@p name 이 이름 하나씩의 예외 칸 @p section 에 있으면 참이고, 쓴 줄로 남긴다."""
        if name not in self.map_keep[section]:
            return False
        self.set_kept.add((section, name))
        return True

    def find_banned_names(self, code: str) -> list[str]:
        """
        @p code 의 옛 이름(`\\b(이름|…)\\b` 의 차례대로) — 옛 이름 천여 개를 엮은 정규식을 파일마다 모든 자리에서 돌리지 않고, 글의 덩어리(`WORD_RUN`)에 첫 덩어리가
        있는 이름만 엮어 돈다. 이름이 맞는 자리는 늘 그 이름의 첫 덩어리와 같은 덩어리이므로(`\\b` 로 시작한다) 뺀 이름은 어디서도 맞지 않고, 표 차례를 지켜
        엮어 겹친 이름(`YawUtil` · `YawUtil::fromWorld`)도 전체를 엮은 것과 같은 것을 고른다. 첫 글자가 덩어리 글자가 아닌 이름(첫 덩어리 None)은 늘 엮는다.
        """
        set_run = set(WORD_RUN.findall(code))
        set_hit = self.banned_names.keys() & set_run
        set_hit |= {name for run, name in self.joined_banned_names if run is None or run in set_run}
        list_candidate = tuple(name for name in self.banned_names if name in set_hit) if set_hit else ()
        return [match.group(1) for match in _compile_banned_names(list_candidate).finditer(code)] if list_candidate else []

    def find_phrase(self, name: str) -> str | None:
        """@p name 의 낱말이 금지 구절(`_bannedPhrases`)의 낱말을 차례대로 이어 담으면 그 구절."""
        if not self.phrases:
            return None
        squashed = name.lower().replace("_", "")
        list_word: list[str] | None = None
        for phrase, joined, phrase_words in self.phrases:
            if joined not in squashed:   # 낱말 쪼개기 전에 거르는 빠른 길
                continue
            list_word = list_word if list_word is not None else [word.lower() for word in split_words(name)]
            count = len(phrase_words)
            if any(list_word[index:index + count] == phrase_words for index in range(len(list_word) - count + 1)):
                return phrase
        return None

    def find_term_word(self, name: str) -> str | None:
        """@p name 의 단어 가운데 금지 명사가 있으면 그 단어(표 철자)입니다. 표준 합성어(`_keepTerms`)는 먼저 지운다."""
        stripped = name
        if self.any_keep_term.search(name):
            for lowered_term, pattern in self.keep_term_exact:
                if lowered_term in stripped.lower():
                    stripped = pattern.sub("", stripped)
        for word in split_words(stripped):
            if word.lower() in self.lowered_terms:
                return self.lowered_terms[word.lower()]
        return None

    def find_term(self, name: str) -> tuple[str, str] | None:
        """(term · phrase, 막은 낱말 · 구절) — 이름마다 한 번 계산한다."""
        if name not in self.map_term:
            term = self.find_term_word(name) if self.banned_terms else None
            phrase = None if term is not None else self.find_phrase(name)
            self.map_term[name] = ("term", term) if term is not None else ("phrase", phrase) if phrase is not None else None
        return self.map_term[name]

    def describe_term(self, name: str, found: tuple[str, str]) -> str:
        rule, word = found
        if rule == "term":
            return f"'{name}' 에 금지 명사 '{word}' 가 있다 — {self.banned_terms[word]}"
        return f"'{name}' 에 금지 구절 '{word}' 가 있다 — {self.banned_phrases[word]}"

    def classify_suffixes(self, path: str, code: str, list_type: Sequence[tuple[str, str, int]]) -> list[Row]:
        """suffix 판정 — 형식 끝말과 기반 · 멤버 · 꼴의 짝(`_suffixRules`)."""
        list_row: list[Row] = []

        def record(suffix: str, name: str, problem: str) -> None:
            if not self.keeps(name):
                list_row.append(Row("suffix", name, f"'{name}' {problem} — {self.suffix_rules[suffix]['hint']}", path, suffix))

        set_defined: set[str] = set()
        for name, first_base, end in list_type:
            set_defined.add(name)
            for suffix, rule in self.suffix_rules.items():
                if rule.get("baseNeedsName") and first_base.endswith(suffix) and not name.endswith(suffix):
                    record(suffix, name, f"의 기반 {first_base} 가 {suffix} 인데 이름이 {suffix} 로 끝나지 않는다")
                if (base := rule.get("nameNeedsBase")) and name.endswith(suffix) and name != suffix and not first_base.endswith(base):
                    record(suffix, name, f"는 {suffix} 로 끝나는데 첫 기반({first_base or '없음'})이 {base} 가 아니다")
                if (pairs := rule.get("members")) and name.endswith(suffix) and name != suffix:
                    body = code[end - 1:match_brace(code, end - 1) + 1]
                    if not any(all(re.search(rf"\b{member}\w*\s*\(", body) for member in pair) for pair in pairs):
                        record(suffix, name, f"에 {' · '.join('/'.join(pair) for pair in pairs)} 멤버 짝이 없다")
                # 아래 둘은 이름이 끝말 그 자체인 중첩 형식(`MaterialCache::Scope`)도 본다
                if (prefix := rule.get("raiiPrefix")) and name.endswith(suffix) and not name.startswith(prefix):
                    if _is_non_copyable_raii(name, code[end - 1:match_brace(code, end - 1) + 1]):
                        record(suffix, name, f"는 비복사 + 소멸자 해제(RAII)인데 {prefix} 로 시작하지 않는다")
                if (roots := rule.get("bannedUnder")) and name.endswith(suffix) and (is_under(path, roots) or is_under(to_source_form(path), roots)) and not any(word in name for word in rule.get("keepCompounds", ())):
                    record(suffix, name, f"는 {' · '.join(roots)} 의 형식인데 끝말이 {suffix} 다")
        for suffix, rule in self.suffix_rules.items():
            if tail := rule.get("aliasTail"):
                for match in TYPE_ALIAS.finditer(code):
                    name = match.group(1) or match.group(2)
                    if name.endswith(suffix):
                        record(suffix, name, f"는 별칭 꼬리가 {suffix} 다 — {tail} 로 쓴다")
            if rule.get("notTemplate"):
                for match in TEMPLATE_TYPE.finditer(code):
                    if match.group(1).endswith(suffix):
                        record(suffix, match.group(1), f"는 템플릿인데 끝말이 {suffix} 다")
            if rule.get("notConstantTable"):
                for match in CONSTANT_TABLE.finditer(code):
                    if match.group(1).endswith(suffix):
                        record(suffix, match.group(1), f"가 코드 상수 표의 칸인데 끝말이 {suffix} 다")
            if rule.get("notBesideOwner") and path.endswith(".h"):
                set_owner = set_defined | set(OWNER_DECLARATION.findall(code))
                for name in sorted(set_owner):
                    if name.endswith(suffix) and name[:-len(suffix)] in set_defined:
                        record(suffix, name, f"가 같은 헤더의 주인 형식 {name[:-len(suffix)]} 옆에 있다")
        return list_row

    def classify_banned(self, path: str, code: str) -> list[Row]:
        """C++ 글 하나(주석 · 문자열을 지운 것)의 옛 이름. 코드 뿌리 밖 테스트(`Test/Integration`)도 엔진 API 를 부르므로 이 판정은 받는다."""
        return [Row("banned", name, f"옛 이름 '{name}' — {self.banned_names[name]}", path) for name in self.find_banned_names(code)] if self.banned_names else []

    def classify_code(self, path: str, code: str) -> list[Row]:
        """C++ 글 하나(주석 · 문자열을 지운 것)의 위반 — word 밖의 판정."""
        list_row: list[Row] = []

        def record(rule: str, name: str, hint: str, key: str = "") -> None:
            if not self.keeps(name):
                list_row.append(Row(rule, name, hint, path, key))

        list_row += self.classify_banned(path, code)
        code = _collapse_blank_runs(code)   # 옛 이름은 위에서 원래 글로 본다 — 빈칸이 든 이름(`class X`)은 빈칸 수까지 맞춘다
        for word, name in dict.fromkeys(_collect_words(code)):
            if self.keeps(name):
                continue
            if word in self.banned_verbs:
                record("verb", name, f"함수 앞 단어 '{word}'({name}) 는 금지 동사다 — {self.banned_verbs[word]}", word)
            words = split_words(name, function=True)
            if len(words) > 1 and words[-1] in ("For", "Of") and words[0] not in self.lookup_words:
                record("lookup", name, f"'{name}' 는 동사 없는 For · Of 게터다 — get · find · findOrAdd · compute 로 시작한다(_lookupWords)")
        list_type = [(match.group(1), _find_first_base(match.group(2)), match.end()) for match in TYPE_DEFINITION.finditer(code)]
        for name, first_base, _ in list_type:
            problem = _find_component_problem(name, first_base)
            if problem is not None:
                record("component", name, problem)
        if self.suffix_rules:
            list_row += self.classify_suffixes(path, code, list_type)
        for match in REFLECT_INTERFACE_TYPE.finditer(code):
            name = match.group(1)
            if re.fullmatch(r"I[A-Z]\w*", name) is None:
                record("interface", name, f"REFLECT( Interface ) 형식 '{name}' 는 I + 대문자로 시작한다 — 상태 없는 계약의 이름 규칙(NamingCpp 인터페이스)")
        if _is_shipping_header(path):
            for match in TIMING_ACCESSOR.finditer(code):
                name = match.group(1)
                if not self.keeps(name, "_timingAccessorKeep"):
                    record("timing", name, f"배포 헤더의 시간 접근자 '{name}' — 감시 값 재료면 프로파일러 구간(SW_PROFILE_SCOPE)으로 재고 감시 값이 구간을 읽는다"
                                                 f"(SceneTickScheduler::kComponentTickScopeName). 측정이 아니면 {CONFIG_PATH} 의 _timingAccessorKeep 에 까닭과 함께")
        for name in dict.fromkeys(BOOL_FUNCTION.findall(code)):
            words = split_words(name, function=True)
            first = words[0] if words else ""
            if _is_third_person_verb(first) and first not in self.predicate_words:
                record("predicate", name, f"bool 함수 '{name}' 가 3인칭 문장형('{first}')이다 — is · has · can · should · uses · needs · requires · supports 로(_predicateWords, 언리얼 Is/Has/Uses/Requires…)")
        if self.banned_terms or self.banned_phrases:
            for name in dict.fromkeys(CPP_IDENTIFIER.findall(code)):   # 나온 차례의 고유 이름 — 파일 하나에 같은 이름이 수십 번 나온다
                if not self.keeps(name) and (found := self.find_term(name)) is not None:
                    record(found[0], name, self.describe_term(name, found), found[1])
        return list_row

    def classify_script(self, path: str, text: str, list_name: Iterable[tuple[str, str]]) -> list[Row]:
        """스크립트(파이썬 · 셸 · CMake) 선언의 verb · term · phrase, 파이썬 예외 이름, CMake 동사의 본문 모양."""
        list_row = self.classify_terms(path, list_name)
        cmake = is_cmake_path(path)
        for category, name in dict.fromkeys(list_name):
            if category != "function" or self.keeps(name):
                continue
            words = split_lower_words(name, category)
            if cmake and words[:1] == ["sw"]:
                words = words[1:]
            if words and words[0] in self.banned_verbs and not (cmake and words[0] in self.cmake_verbs):
                list_row.append(Row("verb", name, f"함수 앞 단어 '{words[0]}'({name}) 는 금지 동사다 — {self.banned_verbs[words[0]]}", path, words[0]))
        if path.endswith(".py"):
            for match in PYTHON_CLASS_HEAD.finditer(text):
                name, bases = match.group(1), [base.strip().split(".")[-1] for base in match.group(2).split(",")]
                if any(base.endswith(("Error", "Exception")) for base in bases) and not name.endswith("Error") and not self.keeps(name):
                    list_row.append(Row("exception", name, f"예외 클래스 '{name}' 는 Error 로 끝난다(PEP 8 · docs/agents/NamingCpp.md Python). 오류가 아닌 멈춤 신호면 _keep 에 까닭과 함께", path))
        if cmake and self.cmake_verbs:
            for match in CMAKE_FUNCTION_BODY.finditer(text):
                name, body = match.group(1), match.group(2)
                verb = name.split("_")[1] if name.count("_") >= 1 else ""
                rule = self.cmake_verbs.get(verb)
                if rule is None or self.keeps(name):
                    continue
                list_missing = [token for token in rule.get("requires", ()) if token not in body]
                list_forbidden = [token for token in rule.get("forbids", ()) if token in body]
                if list_missing or list_forbidden:
                    detail = " · ".join([*(f"{token} 가 없다" for token in list_missing), *(f"{token} 가 있다" for token in list_forbidden)])
                    list_row.append(Row("cmake-verb", name, f"CMake 함수 '{name}' 의 본문에 {detail} — {rule['hint']}", path, verb))
        return list_row

    def classify_terms(self, path: str, list_name: Iterable[tuple[str, str]]) -> list[Row]:
        """C++ 밖의 이름(스크립트 선언 · 파일 · 폴더 이름)의 금지 명사 · 구절 — C++ 코드는 `classify_code` 가 모든 식별자에서 본다."""
        list_row: list[Row] = []
        if not (self.banned_terms or self.banned_phrases) or is_under(path, self.external_paths):
            return list_row
        for _, name in dict.fromkeys(list_name):
            if (found := self.find_term(name)) is not None and not self.keeps(name):
                list_row.append(Row(found[0], name, self.describe_term(name, found), path, found[1]))
        return list_row

    def find_word_problem(self, category: str, name: str, path: str) -> tuple[str, str] | None:
        """word 판정 — 이름의 모든 낱말이 낱말 표(`_words` 의 a 업계 · b 게임)에 있는가. 어긋나면 (안내, 범위 낱말 — 표에 없는 낱말이면 빈 글)이다.
        `_scopedWords` 의 낱말은 `paths` 아래에서만 받거나 `exceptPaths` 아래에서 받지 않는다(게임의 walk 는 맞고 엔진의 walk 는 순회다). 표준 합성어(`_keepTerms`) · 바깥 이름(`_externalPatterns`) · `_keep` 은 뺀다."""
        if self.keeps(name) or is_external_name(name, self.externals) or is_under(path, self.external_paths):
            return None
        if name in self.banned_names and not path.startswith(CODE_ROOTS):   # C++ 의 옛 이름은 classify_code 가 코드 전체에서 본다
            return f"옛 이름 '{name}' — {self.banned_names[name]}", ""
        if category == "function" and is_cmake_path(path) and CMAKE_FUNCTION_SHAPE.fullmatch(name) is None:
            return f"CMake 함수 '{name}' 는 sw_snake_case 여야 한다(docs/agents/NamingCpp.md — 내장 명령 꼴 + 우리 접두, 약어도 소문자)", ""
        shape = PYTHON_SHAPES.get(category) if path.endswith(".py") else None
        if shape is not None and shape[0].fullmatch(name) is None:
            return f"파이썬 이름 '{name}' 가 PEP 8 꼴이 아니다 — {shape[1]}(docs/agents/NamingCpp.md). 바깥 덮어쓰기(setUp · do_POST)는 _keep", ""
        for word in self.find_unknown_words(category, name):
            if word not in self.scoped:
                return (f"'{name}' 의 낱말 '{word}' 가 낱말 표에 없다 — 언리얼 · 유니티 · Godot · 일반 용어와 대조한 뒤 {CONFIG_PATH} 의 "
                        f"_words(a 업계 · b 게임)에 올리거나 업계 낱말로 바꾼다"), ""
            if (problem := self.find_scoped_problem(word, name, path)) is not None:
                return problem, word
        return None

    def find_scoped_problem(self, word: str, name: str, path: str) -> str | None:
        """범위 낱말 @p word 를 든 이름 @p name 을 @p path 에서 쓸 수 없으면 그 안내입니다."""
        scope = self.scoped[word]
        list_scope_path = (path, to_source_form(path))   # 단위 테스트는 제 자리 줄과 비춘 모듈 폴더의 낱말 범위를 함께 따른다
        if "paths" in scope and not any(is_under(scope_path, scope["paths"]) for scope_path in list_scope_path):
            return f"'{name}' 의 낱말 '{word}' 는 {' · '.join(scope['paths'])} 에서만 쓴다 — {scope['hint']}"
        if any(is_under(scope_path, scope.get("exceptPaths", ())) for scope_path in list_scope_path) and not any(compound in name for compound in scope.get("keepCompounds", ())):
            return f"'{name}' 의 낱말 '{word}' 는 {' · '.join(scope['exceptPaths'])} 에서 쓰지 않는다 — {scope['hint']}"
        return None

    def classify_identifiers(self, path: str, text: str) -> list[Row]:
        """`identifiers` 를 단 범위 낱말(`kind`)은 스크립트 · 도구의 모든 식별자에서 본다 — 선언 이름만 보면 지역 · 매개변수 · 도구의 TS 로 되살아난다."""
        set_word = {word for word, scope in self.scoped.items() if scope.get("identifiers") and is_under(path, scope.get("exceptPaths", ()))}
        if not set_word or is_under(path, self.external_paths):
            return []
        list_row: list[Row] = []
        for name in collect_identifiers(path, text):
            for word in split_lower_words(name, "variable"):
                if word in set_word and (problem := self.find_scoped_problem(word, name, path)) is not None and not self.keeps(name):
                    list_row.append(Row("word", name, problem, path, word))
        return list_row

    def find_unknown_words(self, category: str, name: str) -> tuple[str, ...]:
        """@p name 의 낱말 가운데 낱말 표에 없는 것(차례대로). 표준 합성어(`_keepTerms`)는 먼저 지운다."""
        key = (name, category == "function")
        found = self.map_unknown.get(key)
        if found is None:
            stripped = name
            if self.any_keep_term_pattern.search(name):
                for term in self.keep_term_patterns:
                    stripped = term.sub("_", stripped)
            found = self.map_unknown[key] = tuple(single for word in split_lower_words(stripped, category) if len(single := self.find_singular(word)) > 1 and single not in self.known)
        return found

    def find_singular(self, word: str) -> str:
        """@p word 가 아는 낱말 · 범위 낱말의 복수 꼴이면 그 단수, 아니면 @p word 그대로 — 함수 · 열거자 이름의 복수(`collectItems`)마다 표에 줄을 더하지 않는다."""
        if word in self.known or word in self.scoped or len(word) < 3:
            return word[:1] if len(word) == 2 and word[1] == "s" else word   # 한 글자의 복수(`xs`)는 한 글자다 — 한 글자 낱말은 보지 않는다
        list_candidate = [self.irregular_plurals.get(word, "")] + [word[:-len(plural)] + singular for plural, singular in PLURAL_ENDINGS if word.endswith(plural)]
        return next((candidate for candidate in list_candidate if candidate in self.known or candidate in self.scoped), word)

    def find_acronym_words(self, name: str) -> list[str]:
        """`_find_bad_words` 를 이름마다 한 번만 낸다."""
        found = self.map_bad_words.get(name)
        if found is None:
            found = self.map_bad_words[name] = _find_bad_words(name, self.acronyms)
        return found

    def classify_words(self, path: str, list_name: Iterable[tuple[str, str]]) -> list[Row]:
        return [Row("word", name, found[0], path, found[1]) for category, name in dict.fromkeys(list_name) if (found := self.find_word_problem(category, name, path)) is not None]

    def classify_prefixes(self, path: str, code: str, list_name: Iterable[tuple[str, str]]) -> list[Row]:
        """prefix 판정 — 막는 접두어 꼴(`SHAPE_PREFIXES`), 컨테이너 · bool 출력으로 선언했는데 형식 접두어 없이 복수 명사 · `…List` · `…Map` · `…Set` 으로 지은 이름, 접두어 뒤가 복수 명사인 이름."""
        list_row: list[Row] = []

        def record(key: str, name: str, hint: str) -> None:
            if not self.keeps(name):
                list_row.append(Row("prefix", name, f"'{name}' — {hint}(docs/agents/NamingCpp.md Pointers and containers)", path, key))

        for category, name in dict.fromkeys(list_name):
            if category in VARIABLE_TYPES:
                for key, (shape, hint) in SHAPE_PREFIXES.items():
                    if shape.match(name):
                        record(key, name, hint)
        for key, name, declared_type in dict.fromkeys(collect_container_declarations(code)):
            if is_shader_source(path) and name.startswith(("_", "g_")):
                continue   # 구조체 필드 · 전역은 C++ 가 이름으로 묶는다(NamingCpp "String-bound names")
            if key == "outb":
                record(key, name, CONTAINER_HINT[key])
            elif CONTAINER_PREFIXED.match(name) is None:
                if self.is_plural_name(name):
                    record(key, name, CONTAINER_HINT[key])
            elif key != "unique" and UNIQUE_PREFIXED.match(name) is None and self.has_plural_head_word(name, declared_type):
                record(key, name, f"{CONTAINER_HINT[key]} — 접두어 뒤 명사도 단수다")
        return list_row

    def is_plural_name(self, name: str) -> bool:
        """@p name 이 복수 명사(`_items` · `itemsByID`)나 컨테이너 꼬리(`itemList`)로 지은 이름인가. `list` · `outSet` 처럼 컨테이너 자체를 부르는 낱말 하나와 바이트 버퍼(`…Bytes`)는 아니다."""
        words = split_lower_words(name, "variable")
        if not words or words[-1] == "bytes":
            return False
        return (len(words) > 1 and words[-1] in CONTAINER_TAIL) or any(self._is_plural_word(word) for word in _list_head_words(words))

    def has_plural_head_word(self, name: str, declared_type: str) -> bool:
        """접두어가 붙은 이름 @p name(`_list<이름>s`)의 명사가 복수인가. 원소 형식 이름의 낱말(`RootConstants` → `_arrRootConstants`)과 단위 · 불가산 낱말(`_massPlurals`)은 아니다."""
        words = split_lower_words(name, "variable")
        if not words or words[-1] == "bytes":
            return False
        set_allowed = self.mass_plurals | {word for identifier in CPP_IDENTIFIER.findall(declared_type) for word in split_lower_words(identifier, "type")}
        return any(word not in set_allowed and self._is_plural_word(word) for word in _list_head_words(words))

    def _is_plural_word(self, word: str) -> bool:
        """@p word 를 단수로 되돌린 낱말이 표에 있는가 — 복수 꼴 자체가 표에 있어도(`names` · `keys`) 복수다."""
        return word in self.irregular_plurals or any(word.endswith(plural) and (word[:-len(plural)] + singular in self.known or word[:-len(plural)] + singular in self.scoped) for plural, singular in PLURAL_ENDINGS)

    def classify_acronyms(self, path: str, code: str) -> list[Row]:
        """약어를 첫 글자만 대문자로 쓴 이름 — 파일 · 폴더 이름과 C++ 식별자."""
        list_row: list[Row] = []
        for segment in path.rsplit(".", 1)[0].split("/")[1:]:
            name = segment.split(".")[0]
            if (list_bad := self.find_acronym_words(name)) and not self.keeps(name, "_acronymKeep"):
                list_row.append(Row("acronym", name, f"경로 낱말 '{name}' 의 약어는 모두 대문자({', '.join(list_bad)}) — NamingCpp Acronyms", path))
        for name in sorted(set(CPP_IDENTIFIER.findall(code))):
            if (list_bad := self.find_acronym_words(name)) and not self.keeps(name, "_acronymKeep"):
                list_row.append(Row("acronym", name, f"'{name}' 의 약어는 모두 대문자({', '.join(list_bad)}) — 바깥 이름 · 데이터 철자면 {CONFIG_PATH} 의 _acronymKeep 에 까닭과 함께", path))
        return list_row

    def classify_path(self, path: str) -> list[Row]:
        """경로 이름(파일 · 폴더)의 word · term · phrase."""
        list_name = list_path_names(path)
        return self.classify_words(path, list_name) + self.classify_terms(path, list_name)

    def find_concept_problems(self) -> list[Problem]:
        """개념표의 동의어마다 그것을 막는 줄이 있는가 — 개념표는 판정을 따로 두지 않는다(같은 층에 막는 모델은 하나)."""
        set_term = {term.lower() for term in self.banned_terms}
        list_problem: list[Problem] = []
        for concept, entry in self.concepts.items():
            for synonym in entry["synonyms"]:
                if synonym.lower() not in set_term and synonym not in self.banned_phrases and synonym.lower() not in self.scoped and synonym.lower() not in self.banned_verbs:
                    list_problem.append(Problem(f"_concepts '{concept}' 의 동의어 '{synonym}' 를 막는 줄이 없다 — _bannedTerms · _bannedPhrases · _scopedWords · _banned 의 하나에 올린다", CONFIG_PATH))
        return list_problem

    def find_scope_problems(self) -> list[Problem]:
        """범위 낱말(`_scopedWords`)이 `_words` 에도 있는가 — 있으면 아는 낱말이라 범위 판정이 돌지 않는다(`erase` 의 범위 줄이 그렇게 죽어 있었다)."""
        return [Problem(f"'{word}' 가 _words 와 _scopedWords 에 함께 있어 범위 판정이 돌지 않는다 — _words 에서 뺀다", CONFIG_PATH) for word in sorted(self.scoped) if word in self.known]


def _compile_any(sources: Iterable[str]) -> re.Pattern:
    """정규식 글 @p sources 가운데 하나라도 맞는지 한 번에 묻는 정규식(대소문자 무시). 비면 아무것도 맞지 않는다."""
    return re.compile("|".join(f"(?:{source})" for source in sources) or r"(?!)", re.I)


@functools.lru_cache(maxsize=256)
def _compile_banned_names(list_name: tuple[str, ...]) -> re.Pattern:
    return re.compile(r"\b(" + "|".join(map(re.escape, list_name)) + r")\b")


# ------------------------------------------------------------------------------
# 이름이 업계 용어(언리얼 · 유니티 · Godot · 일반 프로그래밍)를 쓰는지 표(`Scripts/lint/tables/NamingWords.json`)와 대조한다.
#
# 왜 린트인가. 이름이 업계 용어인지는 형식이 말할 수 없다. 표 없이 눈에 띈 이름만 고치면 `drain` · `Since` 처럼 같은 일에 새 낱말이
# 계속 들어온다(2026-11-07). 예전 검사는 함수 첫 단어와 형식 끝 단어만 봐서, 이름 가운데의 금지어(`hasPendingWork` · `XMLFields::readProperties`)와
# 3인칭 문장형 술어(`shouldDrawBatchInPass`) · 동사 없는 게터(`materialGroupFor`)가 그대로 통과했다(2026-11-12 Source 전체 점검 약 470 건).
#
# 규칙:
# - verb — 함수 첫 단어가 금지 동사(`_banned`)면 실패한다. 파이썬 · 셸 · CMake 함수도 본다(CMake 는 `sw_` 다음 낱말, `_cmakeVerbs` 의 동사는 cmake-verb 가 본다).
# - term: 금지 명사(`_bannedTerms`)는 모든 식별자(함수 · 형식 · 멤버 · 지역)의 모든 단어에서 본다. 표준 합성어(`WorkArea`, Win32 `SPI_GETWORKAREA`)는 `_keepTerms`.
#   스크립트 선언(파이썬 · 셸 · CMake)과 파일 · 폴더 이름도 본다 — C++ 만 보던 사이 `fingerprint` · `tier` 가 스크립트 · CMake 에 남았다(2026-11-27).
# - phrase — 여러 낱말 금지(`_bannedPhrases`, `LiveReload` · `FixedLayout`)는 낱말이 이어 나오는 이름을 term 과 같은 자리에서 막는다. 낱말 하나로는 `live` · `fixed` 가 옳은 뜻도 있다. keep-old-name
# - predicate — `bool` 을 돌려주는 함수의 첫 단어가 3인칭 동사(끝이 s)면 `_predicateWords`(언리얼 `Is · Has · Can · Should · Uses · Needs · Requires · Supports …`)여야 한다.
# - lookup: 끝 단어가 `For` · `Of` 인 함수는 조회 동사(`_lookupWords`: get · find · compute …)로 시작해야 한다(`materialGroupFor` 는 "찾거나 만든다" 를 숨겼다).
# - component — `…Component` 를 이어받은 형식(정의의 첫 기반 이름이 `Component` 로 끝난다)은 이름도 `Component` 로 끝나고, 컴포넌트가 아닌 형식은 `Component` 로
#   끝나지 않는다(언리얼 `U…Component` · 유니티 `Component` 파생 관례 — docs/agents/NamingCpp.md "컴포넌트 이름"). 둘을 함께 보면 "끝이 Component 인 기반 = 컴포넌트" 가
#   귀납으로 성립해 파일 하나만 보고 판정한다. 접미가 빠진 컴포넌트(옛 말 따라가기 AI 조종자)가 있었다(2026-11-21 점검). `Component` 로 시작하는 이름(`ComponentHandle`)은 해당 없음.
# - suffix — 형식 끝말의 모양(`_suffixRules`): 기반 끝말이 이름을 정하거나(`baseNeedsName` — Subsystem), 이름 끝말이 기반을 정하거나(`nameNeedsBase` — System),
#   멤버 짝이 있어야 하거나(`members` — Codec 은 write/read · encode/decode), 템플릿 · 코드 상수 표에 쓰지 않거나(`notTemplate` · `notConstantTable` — Def 는 Desc),
#   같은 헤더의 주인 형식 옆에 두지 않는다(`notBesideOwner` — `TUtil` 은 `T` 의 멤버), 비복사 + 소멸자 해제 형식이면 접두가 정해지거나(`raiiPrefix` — `…Scope` 는 `Scoped…`),
#   어떤 뿌리 아래에서는 못 쓰거나(`bannedUnder` — 게임 쪽 `…Stage`), 별칭 꼬리로 못 쓴다(`aliasTail` — `Fn` · `Func`). 낱말 표는 끝말이 무엇과 짝인지 보지 못한다.
# - interface — `REFLECT( Interface )` 형식(상태 없는 리플렉션 인터페이스)은 `I` + 대문자로 시작한다(NamingCpp 인터페이스 규칙). 상태가 붙는 것은 생성 코드의 `static_assert` 가 막고,
#   이름은 형식이 말하지 못해 여기서 본다 — 역할을 베이스로 만들어 `I` 없는 계약(옛 체력 원천 베이스)이 생겼던 자리다.
# - word — 모든 선언 이름(형식 · 열거자 · 별칭 · 함수 · 멤버 · 상수 · 변수 · 구조적 바인딩 · 매크로, 셰이더 선언 포함)과 `Source` 의 파일 · 폴더 이름,
#   `Tools/DCC` 애드온의 패키지 폴더 · 모듈 파일 이름, 스크립트(`Scripts` · `.claude/hooks` ·
#   `.claude/skills` · `cmake` 의 함수 · 클래스 · 상수 · CLI 명령 · 규칙 id · CMake 함수 · 옵션 · 파일 · 폴더 이름)의 모든 낱말이 낱말 표
#   (`_words` 의 a 업계 · b 게임)에 있어야 한다. 앞 규칙들은 함수 첫 단어 · 형식 끝 단어만 허용 표로 봐서, 멤버 · 파일 이름 · 이름 가운데의 조어
#   (`SceneWalkKey` · `aimAtMark` · `parkHistory`)가 들어왔다(2026-11-13). 함수 첫 단어 · 형식 끝 단어 허용 표(함수 첫 단어 1100 · 형식 끝 단어 1240)는
#   2026-11-18 지웠다 — 본 낱말을 모두 올린 허용 목록(`two` · `from` · `days`)이 되어 동사 · 접미 규율을 더는 지키지 못했고, 선언의 첫 · 끝 낱말은 이 규칙이 본다. 문맥에 따라 맞기도 틀리기도 한 낱말은 `_scopedWords` 가 쓸 경로(`paths`)나
#   쓰지 않을 경로(`exceptPaths`, 그 안에서도 받는 합성어 `keepCompounds`)를 정한다(게임의 walk 는 맞고 엔진의 walk 는 순회다). `identifiers` 를 단 낱말(`kind`)은
#   그 경로의 스크립트 · `Tools/` 의 JS · TS 에서 선언 이름뿐 아니라 모든 식별자를 본다(남의 칸 접근 · JS 속성 이름은 뺀다). 바깥 철자(`PFN_` · `VK_` · ImGui 깃발)는 `_externalPatterns`, 받아 온 스킬은 `_externalPaths` 가 뺀다.
#   파이썬 이름의 PEP 8 꼴(모듈 · 함수 snake_case, 클래스 PascalCase, 상수 UPPER_CASE — docs/agents/NamingCpp.md)도 여기서 막는다.
#   CMake 함수는 `sw_snake_case` 꼴만 받는다(내장 명령 꼴 + 우리 접두 — Qt qt_add_executable · KDE ecm_add_test). CMake 함수 꼴은 cmake 밖
#   (Source · Test · ThirdParty 감싸기 · 뿌리 CMakeLists, vcpkg 포트 제외)의 정의도 본다. 전수 집계는 `py -3 -m Scripts naming-census`.
# - exception — 예외를 잇는 파이썬 클래스(기반이 `…Error` · `…Exception`)는 이름이 `Error` 로 끝난다(PEP 8). 멈춤 신호(`RunStop`)는 `_keep`.
# - cmake-verb — CMake 함수 `sw_<동사>_…` 의 본문 모양(`_cmakeVerbs`): `require` 는 FATAL_ERROR 로 멈추고, `check` 는 PARENT_SCOPE 로 결과를 돌려주고 멈추지 않는다
#   (find_package(REQUIRED) · CheckXXX). 이름이 하는 일을 말해야 부르는 쪽이 결과를 받을지 정한다.
# - timing — 배포에 컴파일되는 헤더(`Source/Core` · `Foundation` · `Engine` · `GameFramework` 의 `DevTools` · `Editor` · `Dev` 밖)에 `get…(Nanoseconds|Microseconds|Milliseconds)`
#   꼴 접근자를 선언하면 실패한다 — 감시 값 재료로 프레임마다 시계를 읽어 칸에 쌓고 공개 접근자로 읽는 모양이 배포에 남았다(2026-11-21 `GameModeComponent::getLastStepMicroseconds`).
#   시간은 프로파일러 구간(`SW_PROFILE_SCOPE`)으로 재고 감시 값이 그 구간을 읽는다. 시계 형식 자체 · 계산한 예산처럼 측정이 아닌 이름은 `_timingAccessorKeep` 에 까닭과 함께.
# - prefix — 컨테이너 형식으로 선언한 이름은 형식 접두어 + 단수다(`_listItem` · `kArrRange` · `_mapIDToName` · `_uniqueOutputID`, docs/agents/NamingCpp.md Pointers and containers).
#   사용자가 정한 컨벤션이라 업계 관례(복수 명사)보다 앞선다 — 2026-12-28 에 승인 없이 복수 명사로 바꾼 이름을 되돌리고(2026-12-29) 복수 꼴을 막는다.
#   접두어를 붙여도 복수면 막는다(`_list<이름>s`). 원소 형식 이름의 낱말(`RootConstants _arrRootConstants`), 단위 · 불가산 낱말(`_massPlurals`), `unique` 접두어는 뺀다.
#   bool 출력 인자는 `outb…` 다. 형식을 모르는 `auto` 와 접두어 없는 단수 이름(`path`)은 보지 않는다. 상수 `kb…` 와 개수 변수 `num…`(규칙은 `xCount`)도 막는다.
# - 이름 하나씩의 예외는 `_keep`, 전수 개명한 옛 이름은 이름 이력 표(`Scripts/lint/tables/NamingWordsBannedNames.json` 의 `_bannedNames`, C++ 는 주석 · 문자열 밖 코드, 스크립트는 선언 · 파일 · CLI 명령 이름을 본다).
# - 개념표(`_concepts` — 개념 → 고른 낱말 · 동의어)는 판정을 따로 두지 않는다. 동의어마다 막는 줄(`_banned` · `_bannedTerms` · `_bannedPhrases` · `_scopedWords`)이 있어야 하고,
#   `naming-census` 가 개념마다 동의어 수를 낸다.
#
# 기준선(`Scripts/lint/tables/NamingWordsBaseline.json`): 파일 → 판정 종류(`term:Tier` · `word:spec` 처럼 판정과 막은 낱말) → 이름 수. 판정을 넓히거나 낱말을 막을 때 지금 이름은
# 기준선에 두고 새 이름만 멈춘다(dev-macros 와 같은 래칫). 기준선에 없는 파일 · 종류는 0 이라, 이미 0 인 판정은 예전처럼 모두 실패다. 줄면 `--ratchet`, 올리는 것은 통합의 `--accept` 뿐이다.
#
# `py -3 -m Scripts lint naming-words [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
def find_banned_names_end_problem(banned: Mapping[str, str]) -> list[Problem]:
    """이름 이력 표의 끝 표지가 맨 끝 줄이 아니면 실패 한 줄. 표지 뒤에 붙은 줄은 다음 병합에서 다시 쉼표 없이 이어 붙는다(빠진 쉼표는 JSON 읽기가 멈춘다)."""
    names = list(banned)
    if names and names[-1] == BANNED_NAMES_END_KEY:
        return []
    after = names[names.index(BANNED_NAMES_END_KEY) + 1:] if BANNED_NAMES_END_KEY in names else []
    return [Problem(f"[banned-names-end] 끝 표지 \"{BANNED_NAMES_END_KEY}\" 가 맨 끝 줄이 아니다"
                    + (f" — 표지 뒤의 {', '.join(after)} 를 표지 위로 옮긴다" if after else " — 표지 줄이 없다"), get_table_path("naming-words", "BannedNames"))]


def find_banned_names_cycle_problem(banned: Mapping[str, str]) -> list[Problem]:
    """
    이름 이력 표에서 옛 이름 → 새 이름을 따라가다 처음 이름으로 돌아오는 고리(A → B → A, A → A)마다 실패 한 줄.
    고리 안의 이름은 모두 금지라 어느 쪽으로 써도 린트가 막는다. 개명을 되돌리고 앞 줄을 남기거나 두 갈래가 반대로 바꾸면 생긴다.
    """
    # 안내의 앞머리가 옛 이름인 줄만 정규식으로 본다 — 1 만 2 천 줄마다 맞추면 커밋 훅마다 14 ms 였다
    map_next = {old: new for old, advice in banned.items() if (new := advice.partition(" — ")[0]) in banned and get_banned_new_name(advice) == new}
    list_problem: list[Problem] = []
    set_done: set[str] = set()
    for start in map_next:
        list_path: list[str] = []
        name: str | None = start
        while name is not None and name not in set_done and name not in list_path:
            list_path.append(name)
            name = map_next.get(name)
        if name is not None and name in list_path:
            cycle = list_path[list_path.index(name):]
            list_problem.append(Problem(f"[banned-names-cycle] 옛 이름이 서로를 새 이름으로 짚는다 ({' → '.join([*cycle, name])}) — 지금 쓰는 이름의 줄을 지운다",
                                        get_table_path("naming-words", "BannedNames")))
        set_done.update(list_path)
    return list_problem
BASELINE_COMMENT = ("naming-words 의 기준선 — 파일 → 판정 종류(판정:막은 낱말) → 이름 수. 판정을 넓히거나 낱말을 막을 때 지금 이름만 둔다. "
                    "줄면 `py -3 -m Scripts lint naming-words --ratchet`, 올리는 것은 통합의 `--accept <파일 · 폴더>` 뿐이다(손으로 고치지 않는다).")


def _list_problems(rows: Iterable[Row]) -> list[Problem]:
    """판정마다 이름 하나에 한 줄(처음 자리) — 글 머리는 판정 이름(`[verb]`), 옛 이름 · 약어는 머리가 없다."""
    map_row: dict[tuple[str, str], Row] = {}
    for row in rows:
        map_row.setdefault((row.rule, row.name), row)
    return [Problem(f"[{rule}] {row.hint}" if rule in NAME_RULES else row.hint, row.path) for (rule, _), row in sorted(map_row.items(), key=lambda item: item[0])]


def _count_rows(rows: Iterable[Row]) -> dict[str, dict[str, int]]:
    """파일 → 판정 종류 → 이름 수(기준선이 세는 것)."""
    map_name: dict[str, dict[str, set[str]]] = collections.defaultdict(lambda: collections.defaultdict(set))
    for row in rows:
        map_name[row.path][row.category].add(row.name)
    return {path: {category: len(names) for category, names in sorted(categories.items())} for path, categories in map_name.items()}


def _compare_rows(rows: Sequence[Row], baseline: Baseline, list_path: Iterable[str], map_old: Mapping[str, str]) -> tuple[list[Row], list[Problem]]:
    """기준선을 넘은 (파일, 종류)의 줄과 줄어든 종류의 안내 — 기준선에 없는 파일 · 종류는 0 이다."""
    set_over: set[tuple[str, str]] = set()
    list_lowered: list[Problem] = []
    for path, category, limit, count in baseline.find_changes(_count_rows(rows), list_path, map_old):
        if count > limit:
            set_over.add((path, category))
        else:
            list_lowered.append(baseline.describe_lowered(path, category, limit, count, NamingWordsRule.id))
    return [row for row in rows if (row.path, row.category) in set_over], list_lowered


def _is_tool_source(path: str) -> bool:
    return path.startswith("Tools/") and path.endswith(TOOL_SOURCE_SUFFIXES)


class NamingWordsRule(LintRule):
    id = "naming-words"
    group = "이름"
    blocks = "표에 없는 낱말(모든 이름 · 파일 · 폴더의 모든 낱말) · 금지 동사 · 금지 명사 · 금지 구절 · 끝말 모양 · 금지 이름 · 약어 표기(모두 대문자)"
    why_not_type = "업계 용어인지는 형식이 말하지 못한다"
    tables = ("", "BannedNames", "Baseline")
    caches_inspect = True

    @functools.cached_property
    def word_table(self) -> dict:
        """낱말 표 — `names` 와 `evaluate` 의 예외 판정이 한 번 읽은 것을 함께 쓴다(표 215 KB)."""
        return self.read_table()

    @functools.cached_property
    def names(self) -> NameTable:
        return NameTable({**self.word_table, "_bannedNames": self.read_table("BannedNames")["_bannedNames"]})

    def selects(self, path: str) -> bool:
        return declares_names(path) or is_shader_path(path) or _is_tool_source(path) or (is_test_path(path) and path.endswith(ENGINE_CPP_SUFFIXES))

    def find_table_reach(self, table: str) -> list[str] | None:
        """
        이름 이력 표는 바뀐 옛 이름이 경로나 글에 든 파일에만 닿는다 — 옛 이름은 글 · 경로의 그 철자 그대로만 맞는다(`find_banned_names` · `find_word_problem`).
        이 표는 갈래마다 줄을 더해 커밋 훅이 저장소 전체를 돌던 가장 잦은 까닭이었다. 겹친 이름은 표 차례로 고르므로 남은 이름의 차례가 바뀌면 저장소 전체다.
        """
        if table != self.get_table("BannedNames"):
            return super().find_table_reach(table)
        try:
            new, *list_old = [json.loads(text)["_bannedNames"] for text in [read_text(self.root / table), *read_parent_texts(self.root, table)]]
        except (TypeError, ValueError, KeyError):
            return None
        set_name: set[str] = set()
        for old in list_old:
            if [name for name in old if name in new] != [name for name in new if name in old]:
                return None
            set_name.update(name for name in old.keys() | new.keys() if old.get(name) != new.get(name))
        return list_files_with_text(self.root, set_name)

    def inspect(self, file: SourceFile) -> list[Row]:
        if is_shader_path(file.path):   # 셰이더는 선언 이름의 낱말과 약어 표기를 본다 — include 가드의 낱말은 파일 이름이고 꼴은 `shaders` 린트가 본다
            list_name = [(category, name) for category, name in collect_declarations(file.code_with_macros) if not name.endswith("_HLSLI")]
            return self.with_kept(file.path, self.names.classify_words(file.path, list_name) + self.names.classify_acronyms(file.path, file.code_with_macros))
        if _is_tool_source(file.path):
            return self.with_kept(file.path, self.names.classify_identifiers(file.path, file.text))
        if file.path.endswith(ENGINE_CPP_SUFFIXES) and not file.path.startswith(CODE_ROOTS):   # 통합 테스트 드라이버 · 픽스처는 일부러 규칙을 어기지만 옛 API 이름은 빌드를 깬다
            return self.names.classify_banned(file.path, file.code_with_macros)
        if not file.path.startswith(CODE_ROOTS) or not file.path.endswith(ENGINE_CPP_SUFFIXES):
            list_name = list_file_names(file.path, file.text)
            return self.with_kept(file.path, self.names.classify_words(file.path, list_name) + self.names.classify_script(file.path, file.text, list_name)
                                  + self.names.classify_identifiers(file.path, file.text))
        code = file.code_with_macros
        compact = _collapse_blank_runs(code)
        list_name = list_file_names(file.path, compact)
        return self.with_kept(file.path, self.names.classify_code(file.path, code) + self.names.classify_words(file.path, list_name)
                              + self.names.classify_prefixes(file.path, compact, list_name) + self.names.classify_acronyms(file.path, compact))

    def with_kept(self, path: str, list_row: list[Row]) -> list[Row]:
        """파일 하나의 판정 줄에 그 파일에서 판정을 막은 예외 줄(`kept`)을 붙인다. inspect 는 자식 프로세스에서 돌아 표의 쓴 줄 기록이 부모에 닿지 않는다."""
        list_kept = [Row("kept", name, "", path, section) for section, name in sorted(self.names.set_kept)]
        self.names.set_kept.clear()
        return list_row + list_kept

    def collect_rows(self, scope: LintScope, found: Mapping[str, list[Row]]) -> list[Row]:
        list_row = [row for rows in found.values() for row in rows if row.rule != "kept"]
        for path in scope.list_file:
            list_row += self.names.classify_path(path)
        return list_row

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Row]]) -> list[Problem]:
        list_row = self.collect_rows(scope, found)
        baseline = Baseline.load(self.root, self.id)
        map_old = read_staged_renames(self.root, scope) if scope.list_file else {}
        list_over, list_lowered = _compare_rows(list_row, baseline, scope.list_file, map_old)
        table = ExceptionTable(CONFIG_PATH, self.word_table, KEEP_SECTIONS)
        for section, name in {*self.names.set_kept, *((row.key, row.name) for rows in found.values() for row in rows if row.rule == "kept")}:
            table.mark_used(section, name)
        list_missing = baseline.list_missing(set(scope.list_file)) if scope.whole_repo else []
        return (_list_problems(list_over) + list_lowered + list_missing + self.names.find_concept_problems() + self.names.find_scope_problems() + table.list_problems(scope.whole_repo)
                # 이름 이력 표만 보는 판정이다(표는 규칙의 판에 든다) — 표가 그대로인 커밋은 1 만 2 천 줄을 다시 훑지 않는다
                + self.remember(scope, "banned-names", (), lambda: find_banned_names_end_problem(self.names.banned_names) + find_banned_names_cycle_problem(self.names.banned_names)))

    baseline_comment = BASELINE_COMMENT

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        return _count_rows(self.collect_rows(scope, found))

    def self_check(self) -> None:
        assert self.selects("Content/engine/resource/shaders/a.hlsl") and self.names.classify_acronyms("Content/a.hlsl", "float2 screenUv;"), "shader acronyms are checked"
        assert self.selects("Tools/DCC/a.py") and list_file_names("Tools/DCC/a.py", "class SW_OT_a: ...\ndef makeName(): ...\n") == [("function", "makeName")], "addon names"
        assert list_path_names("Tools/DCC/Blender/pkg/module.py") == [("folder", "pkg"), ("file", "module")], "addon path names below the program folder"
        assert {("variable", "key"), ("variable", "value")} <= set(collect_declarations("for ( const auto& [ key, value ] : map ) {}")), "structured binding names"
        shader_names = {row.name for row in self.inspect(SourceFile("Content/a.hlsl", "#define SW_A_HLSLI\nfloat qzxvAmount;\n")) if row.rule == "word"}
        assert shader_names == {"qzxvAmount"}, "shader declaration words are checked, include guards are not"
        shader_path_names = {row.name for row in self.names.classify_path("Content/engine/resource/shaders/qzxv/wvqz_0a1b2c3d.hlsl") if row.rule == "word"}
        assert shader_path_names == {"qzxv", "wvqz"}, "shader folder and file words are checked — not the content type folder, not the generated content hash"
        assert self.names.classify_path("Content/engine/resource/materials/qzxv/wvqz.material") == [], "only shaders among content files"
        parameter_names = {row.name for row in self.inspect(SourceFile("Content/a.hlsl", "#define SW_A( qzxvFirst, wvqzSecond ) (qzxvFirst)\n#define SW_B (zqxv)\n")) if row.rule == "word"}
        assert parameter_names == {"qzxvFirst", "wvqzSecond"}, "macro parameter words are checked, an object-like macro value is not a parameter"

        def find_code_problems(code: str, table: Mapping, path: str = "a.h") -> dict[str, set[str]]:
            map_name: dict[str, set[str]] = {rule: set() for rule in (*NAME_RULES, "banned")}
            for row in NameTable(table).classify_code(path, strip_comments_and_strings(code)):
                map_name[row.rule].add(row.name)
            return map_name

        def find_word_problems(list_name: Iterable[tuple[str, str, str]], table: Mapping) -> dict[str, str]:
            names = NameTable({"_banned": {}, **table})
            return {name: f"{path}: {found[0]}" for category, name, path in list_name if (found := names.find_word_problem(category, name, path)) is not None}

        table = {"_banned": {"drain": "flush 또는 poll"},
                 "_bannedTerms": {"Verdict": "Result", "Work": "Job"}, "_keepTerms": ["WorkArea"], "_predicateWords": ["is", "has", "uses", "starts"], "_lookupWords": ["get", "find"],
                 "_keep": {"MailboxServiceResult": "이유"}}
        clean = 'struct FooComponent : Component {}; int getValue( int x ); struct MailboxServiceResult {}; // drainEvents() hasWork\nconst char* s = "drainEvents() Verdict"; bool hasValue(); bool setAxisTags(); bool focusPanel(); bool startsWith(); RECT readWorkArea; int getSlotFor( int x );'
        found = find_code_problems(clean, table)
        assert not any(found.values()), found
        bad = 'void drainEvents( int x ); struct FooVerdict {}; bool hasPendingWork(); bool drawsBatch(); int materialGroupFor( int x ); int _verdictCount;'
        found = find_code_problems(bad, table)
        assert found["verb"] == {"drainEvents"}, found
        assert found["term"] == {"FooVerdict", "hasPendingWork", "_verdictCount"}, found
        assert found["predicate"] == {"drawsBatch"}, found
        assert found["lookup"] == {"materialGroupFor"}, found
        shape_code = ("class SW_API FooComponent : public SceneComponent {}; struct BarMover final : public sw::Component {}; struct BazComponent : public Widget<Component> {};"
                                "class ComponentHandle {}; class SW_API Component {}; struct QuxComponent; REFLECT( Interface ) struct IGood { }; REFLECT( Interface ) struct Bad { };")
        shape_found = find_code_problems(shape_code, table)
        assert shape_found["component"] == {"BarMover", "BazComponent"}, shape_found   # 양성: 접미 없는 컴포넌트 · 컴포넌트가 아닌 Component 끝말. 음성: FooComponent · ComponentHandle · 기반 Component · 전방 선언
        assert shape_found["interface"] == {"Bad"}, shape_found   # 양성: I 없는 인터페이스. 음성: IGood
        timing_table = dict(table, _timingAccessorKeep={"getElapsedMicroseconds": "시계 형식"})
        timing_code = ("int64 getLastStepMicroseconds() const { return watch.getElapsedMicroseconds(); } int64 getElapsedMicroseconds() const; uint64 Foo::getPeakNanoseconds();")
        assert find_code_problems(timing_code, timing_table, "Source/Game/Framework/a.h")["timing"] == {"getLastStepMicroseconds"}   # 양성: 배포 헤더의 선언. 음성: 부르기 · 예외 표 · `A::` 정의
        for path in ("Source/Editor/a.h", "Test/Unit/Engine/a.h", "Source/Dev/Tools/a.h", "Source/Engine/a.cpp"):
            assert find_code_problems(timing_code, timing_table, path)["timing"] == set(), path   # 음성: 배포에 없는 모듈 · 테스트 · .cpp
        assert _find_first_base("public sw::Map<Key, Value>, private Other") == "Map" and _find_first_base(None) == ""
        name_problems = _list_problems(NameTable(table).classify_code("a.h", strip_comments_and_strings(bad)))
        assert len(name_problems) == 6 and any(problem.path == "a.h" and problem.message.startswith("[verb] ") for problem in name_problems) and any("materialGroupFor" in problem.message for problem in name_problems), name_problems
        table_names = dict(table, _bannedNames={"CombatHealth": "HealthStateMachine"})
        assert find_code_problems("// CombatHealth\nconst char* s = \"CombatHealth\";", table_names)["banned"] == set(), "주석 · 문자열의 옛 이름은 본다고 하지 않는다"
        assert find_code_problems("CombatHealth health; int getCombatHealthRatio();", table_names)["banned"] == {"CombatHealth"}, "통째 이름만 막는다"
        assert find_banned_names_end_problem({"A": "a", "~": "끝"}) == [] and len(find_banned_names_end_problem({"A": "a", "~": "끝", "B": "b"})) == 1   # 양성: 표지 뒤 줄. 음성: 표지가 끝
        assert len(find_banned_names_end_problem({"A": "a"})) == 1   # 양성: 표지 없음
        assert len(find_banned_names_cycle_problem({"OldA": "OldB — x", "OldB": "OldA — y", "Self": "Self — z", "~": "끝"})) == 2   # 양성: 반대 방향 짝 · 제자리
        assert find_banned_names_cycle_problem({"OldA": "OldB — x", "OldB": "NewC — y", "Gone": "지움 — z"}) == []   # 음성: 끝나는 사슬
        overlap = dict(table, _bannedNames={"YawUtil": "a", "YawUtil::fromWorld": "b", "Gone": "c", "new-names": "d"})
        assert NameTable(overlap).find_banned_names("x = YawUtil::fromWorld( v ); new-names;") == ["YawUtil", "new-names"], "표 차례로 엮은 것과 같다 — 앞 이름(YawUtil)이 이기고, 글에 없는 이름은 엮지 않는다"

        # phrase — 낱말이 이어 나올 때만(양성 liveReload · LiveReloadTarget, 음성 liveOps · reloadLive · oliveReload)
        phrase_table = dict(table, _bannedPhrases={"LiveReload": "HotReload"})  # keep-old-name
        assert find_code_problems("void liveReload(); struct LiveReloadTarget {}; int liveOps; void reloadLive(); int oliveReload;", phrase_table)["phrase"] == {"liveReload", "LiveReloadTarget"}
        assert find_code_problems("int liveOps;", phrase_table)["phrase"] == set()   # 음성: 구절을 빼면 통과

        # suffix — 끝말과 기반 · 멤버 · 꼴의 짝
        suffix_table = dict(table, _suffixRules={"Subsystem": {"baseNeedsName": True, "hint": "h"}, "System": {"nameNeedsBase": "System", "hint": "h"},
                                                  "Codec": {"members": [["write", "read"], ["encode", "decode"]], "hint": "h"},
                                                  "Def": {"notTemplate": True, "notConstantTable": True, "hint": "h"}, "Util": {"notBesideOwner": True, "hint": "h"}})
        suffix_code = ("class AudioSubsystem : public EngineSubsystem {}; class AudioHub : public EngineSubsystem {}; class MoveSystem : public ISceneFrameSystem {};"
                       "class LoneSystem {}; struct PoseCodec { static void write(); static void read(); }; struct BadCodec { static void pack(); };"
                       "template <typename T> struct TableDef {}; struct ItemDef {}; constexpr ColumnDef kColumns[] = {}; struct Yaw {}; struct YawUtil {}; namespace PitchUtil {}")
        found = find_code_problems(suffix_code, suffix_table)["suffix"]
        assert found == {"AudioHub", "LoneSystem", "BadCodec", "TableDef", "ColumnDef", "YawUtil"}, found   # 음성: AudioSubsystem · MoveSystem · PoseCodec · ItemDef · 주인 없는 PitchUtil
        assert find_code_problems(suffix_code, suffix_table, "a.cpp")["suffix"] == found - {"YawUtil"}   # Util 짝은 헤더만

        code = strip_comments_and_strings("#define SW_SCENE_WATCH 1\nenum class Mode { Idle ENUMERATOR( Data = { max( 1, 2 ), nullptr } ), Walk };\nusing Alias = int;\nstruct SceneWalkKey {};\n"
                         "void hoverMark( int outbChanged, const Foo& inoutListCrumb ) { float _walkSpeed = 1; const int kMaxCount = 2; }")
        declared = set(collect_declarations(code))
        for item in (("macro", "SW_SCENE_WATCH"), ("enumerator", "Walk"), ("alias", "Alias"), ("type", "SceneWalkKey"), ("function", "hoverMark"),
                     ("variable", "outbChanged"), ("variable", "inoutListCrumb"), ("member", "_walkSpeed"), ("constant", "kMaxCount")):
            assert item in declared, (item, declared)
        assert ("enumerator", "nullptr") not in declared, "an enumerator's Data is not a name"
        assert split_lower_words("outbChanged", "variable") == ["changed"] and split_lower_words("inoutListCrumb", "variable") == ["crumb"]
        assert split_lower_words("D3D12Vector3D", "type") == ["vector"] and split_lower_words("setAxisTags", "function") == ["set", "axis", "tags"]
        assert collect_path_names("Source/Game/Samples/Walk/WalkPath.h") == [("folder", "Game"), ("folder", "Samples"), ("folder", "Walk"), ("file", "WalkPath")]
        table_words = {"_words": {"a": ["scene", "key", "speed", "area", "mark", "hover", "rc", "at", "panel", "project"], "b": ["ghost"]}, "_keep": {},
                      "_scopedWords": {"walk": {"paths": ["Source/Game/Samples"], "hint": "순회는 iterate"}, "settings": {"exceptPaths": ["Source/Editor"], "keepCompounds": ["ProjectSettings"], "hint": "Preferences"}},
                      "_externalPatterns": [r"^PFN_"], "_externalPaths": [".claude/skills/ponytail"], "_keepTerms": ["WorkArea"]}
        found = find_word_problems([("type", "SceneWalkKey", "Source/Engine/a.h"), ("member", "_walkSpeed", "Source/Game/Samples/b.h"), ("member", "_ghostKey", "Source/a.h"),
                               ("variable", "rcWorkArea", "Source/a.h"), ("alias", "PFN_vkWeirdo", "Source/a.h"), ("function", "aimAtMark", "Source/a.h"),
                               ("folder", "Walk", "Source/Game/Samples/Walk/x.h"), ("member", "_walkSpeed", "Test/Unit/Game/Samples/c.cpp")], table_words)   # 단위 테스트는 비춘 모듈 폴더의 범위
        assert set(found) == {"SceneWalkKey", "aimAtMark"} and "iterate" in found["SceneWalkKey"] and "'aim'" in found["aimAtMark"], found
        found = find_word_problems([("type", "SettingsPanel", "Source/Editor/a.h"), ("type", "SettingsPanel", "Source/Engine/a.h"), ("type", "ProjectSettingsPanel", "Source/Editor/a.h")], table_words)
        assert list(found) == ["SettingsPanel"] and "Source/Editor/a.h" in found["SettingsPanel"], found   # exceptPaths 양성: 에디터의 settings. 음성: 엔진 · 표준 합성어
        script = "MAX_SCENE = 1\nkSceneKey = 2\nclass SceneKey:\n    def hover_mark(self) -> None: ...\n    def hoverScene(self) -> None: ...\n"
        found = find_word_problems([(category, name, "Scripts/lint/scene_key.py") for category, name in collect_script_declarations("Scripts/lint/scene_key.py", script)]
                               + [("file", "SceneKey", "Scripts/lint/SceneKey.py"), ("file", "SceneKey", "cmake/SceneKey.cmake")], table_words | {"_words": {"a": ["max", "scene", "key", "hover", "mark"], "b": []}})
        assert set(found) == {"kSceneKey", "hoverScene", "SceneKey"} and "Scripts/lint/SceneKey.py" in found["SceneKey"], found   # PEP 8 꼴 — CMake 파일 이름은 보지 않는다
        found = find_word_problems([("file", "scene_key", "Scripts/verify/scene_key.py"), ("command", "scene-key", "Scripts/__main__.py")],
                               table_words | {"_words": {"a": ["scene", "key"], "b": []}, "_bannedNames": {"scene_key": "key_scene", "scene-key": "key-scene"}})
        assert set(found) == {"scene_key", "scene-key"} and "key_scene" in found["scene_key"], found   # 스크립트의 옛 이름
        found = find_word_problems([("function", "sw_scene_key", "cmake/a.cmake"), ("function", "sw_sceneKey", "cmake/a.cmake"), ("function", "scene_key", "Source/CMakeLists.txt")],
                               table_words | {"_words": {"a": ["sw", "scene", "key"], "b": []}})
        assert set(found) == {"sw_sceneKey", "scene_key"} and all("sw_snake_case" in hint for hint in found.values()), found   # CMake 함수 꼴

        # identifiers — 스크립트 · 도구의 모든 식별자(지역 · 매개변수 · TS). 남의 칸 접근 · JS 속성 이름 · 주석 · 문자열은 뺀다
        assert self.selects("Tools/a/b.ts") and self.names.classify_identifiers("Tools/a/b.ts", "let lookKind = 1;"), "tool sources are checked"
        scoped = NameTable({"_banned": {}, "_keep": {}, "_scopedWords": {"kind": {"exceptPaths": ["Scripts", "cmake", "Tools"], "identifiers": True, "keepCompounds": ["SymbolKind"], "hint": "h"}}})
        for path, text, expected in (
                ("Scripts/a.py", 'shapeKind = node.kind\nself.lookKind = other.moveKind\ntext = "textKind"  # noteKind\n', ["shapeKind", "lookKind"]),
                ("Tools/a.ts", "const a = (lookKind: number) => ({ kind: x.kind, label: 'textKind' }); // noteKind\nconst b = SymbolKind.Class; const c = /reKind/;", ["lookKind"]),
                ("cmake/a.cmake", 'set(node_kind 1) # noteKind\nmessage("textKind")', ["node_kind"]),
                ("Source/a.py", "shapeKind = 1\n", [])):
            found = [row.name for row in scoped.classify_identifiers(path, text)]
            assert found == expected, (path, found)

        # suffix 의 선언 모양 — RAII …Scope, 게임 쪽 …Stage, 함수 형식 별칭 꼬리
        shape_table = dict(table, _suffixRules={"Scope": {"raiiPrefix": "Scoped", "hint": "h"}, "Stage": {"bannedUnder": ["Source/Game"], "keepCompounds": ["TickStage"], "hint": "h"},
                                                "Fn": {"aliasTail": "Function", "hint": "h"}, "Func": {"aliasTail": "Function", "hint": "h"}})
        raii = ("struct LoadScope { LoadScope( const LoadScope& ) = delete; ~LoadScope(); };"
                "struct Outer { class Scope { public: Scope( const Scope& ) = delete; ~Scope() { release(); } }; };"
                "struct ScopedEditorScope { ScopedEditorScope( const ScopedEditorScope& ) = delete; ~ScopedEditorScope(); };"
                "struct RuleScope { int _root; };"
                "struct PlainScope { ~PlainScope(); };"
                "struct DefaultScope { DefaultScope( const DefaultScope& ) = delete; ~DefaultScope() = default; };")
        assert find_code_problems(raii, shape_table)["suffix"] == {"LoadScope", "Scope"}   # 음성: Scoped… · 값 형식 · 복사 가능 · 기본 소멸자
        stage = "struct RoleStage {}; enum class BossStage { A }; struct TickStage {}; struct RolePhase {};"
        assert find_code_problems(stage, shape_table, "Source/Game/a.h")["suffix"] == {"RoleStage", "BossStage"}
        assert find_code_problems(stage, shape_table, "Source/Engine/a.h")["suffix"] == set()
        alias = "using DrawFn = void (*)( int ); using DrawFunc = Delegate<void()>; typedef int ( *ReadFunc )( int ); using DrawFunction = void (*)(); void call( void ( *pFunc )( int ) );"
        assert find_code_problems(alias, shape_table)["suffix"] == {"DrawFn", "DrawFunc", "ReadFunc"}   # 음성: …Function · 함수 포인터 매개변수

        # 실제 표 — 범위 낱말이 _words 에도 있으면 범위 판정이 돌지 않는다
        real = self.names
        assert real.find_scope_problems() == []
        assert len(NameTable(dict(table, _words={"a": ["lease"], "b": []}, _scopedWords={"lease": {"paths": [], "hint": "h"}})).find_scope_problems()) == 1
        for name, path, bad_path in (("CookLedger", "Source/Game/Framework/Runtime/Online/a.h", "Source/Dev/Tools/a.h"),
                                     ("AssetFootprint", "Source/Game/Framework/a.h", "Source/Editor/Base/a.h"),
                                     ("MatchLease", "Source/Game/Framework/Kits/Feature/Online/a.h", "Source/Core/a.h")):
            assert real.find_word_problem("type", name, path) is None, (name, path)
            assert real.find_word_problem("type", name, bad_path) is not None, (name, bad_path)
        assert real.find_term("CoopSimWorld") == ("term", "Sim") and real.find_term("SimdSimulation") is None

        # 스크립트의 verb · term · phrase · exception · cmake-verb
        script_table = dict(table, _bannedTerms={"Tier": "layer"}, _bannedPhrases={"LiveReload": "HotReload"}, _keep={"RunStop": "멈춤 신호"},  # keep-old-name
                            _cmakeVerbs={"require": {"requires": ["FATAL_ERROR"], "hint": "h"}, "check": {"requires": ["PARENT_SCOPE"], "forbids": ["FATAL_ERROR"], "hint": "h"}})
        names = NameTable(script_table)
        python = ("def drain_queue() -> None: ...\ndef flush_queue() -> None: ...\nTIER_TABLE = 1\nclass LiveReloadWatch:\n    pass\n"
                  "class StageFailed(Exception):\n    pass\nclass CacheBrokenError(RuntimeError):\n    pass\nclass RunStop(Exception):\n    pass\nclass Plain:\n    pass\n")
        rows = names.classify_script("Scripts/a/b.py", python, collect_script_declarations("Scripts/a/b.py", python))
        assert {(row.rule, row.name) for row in rows} == {("verb", "drain_queue"), ("term", "TIER_TABLE"), ("phrase", "LiveReloadWatch"), ("exception", "StageFailed")}, rows
        cmake = ("function(sw_require_tools)\n  message(FATAL_ERROR \"x\")\nendfunction()\nfunction(sw_require_soft)\n  message(WARNING \"x\")\nendfunction()\n"
                 "function(sw_check_cache out)\n  set(${out} 1 PARENT_SCOPE)\nendfunction()\nfunction(sw_check_loud out)\n  message(FATAL_ERROR \"x\")\nendfunction()\n"
                 "function(sw_drain_jobs)\nendfunction()\n")
        rows = names.classify_script("cmake/a.cmake", cmake, collect_script_declarations("cmake/a.cmake", cmake))
        assert {(row.rule, row.name) for row in rows} == {("cmake-verb", "sw_require_soft"), ("cmake-verb", "sw_check_loud"), ("verb", "sw_drain_jobs")}, rows
        assert [row.name for row in names.classify_path("Scripts/verify/tier_table.py") if row.rule == "term"] == ["tier_table"]   # 파일 이름의 금지 명사

        # 기준선 — 지금 수까지는 통과, 하나 늘면 그 종류의 줄, 줄면 래칫 안내
        rows_now = [Row("term", "tierA", "x", "a.py", "Tier"), Row("term", "tierB", "y", "a.py", "Tier"), Row("word", "fooSpec", "z", "b.h", "spec")]
        baseline = Baseline("t.json", {"_comment": "t", "_files": {"a.py": {"term:Tier": 2}, "b.h": {"word:spec": 1}}})
        assert _compare_rows(rows_now, baseline, ["a.py", "b.h"], {}) == ([], [])
        over, lowered = _compare_rows([*rows_now, Row("term", "tierC", "w", "a.py", "Tier"), Row("verb", "drainX", "v", "c.py", "drain")], baseline, ["a.py", "b.h", "c.py"], {})
        assert {row.name for row in over} == {"tierA", "tierB", "tierC", "drainX"} and lowered == [], over   # 늘어난 종류는 그 종류 이름을 모두 보인다, 기준선 밖은 0
        over, lowered = _compare_rows(rows_now[:1], baseline, ["a.py", "b.h"], {})
        assert over == [] and len(lowered) == 2 and "term:Tier 2 -> 1" in lowered[0].message, lowered
        assert _compare_rows([Row("term", "tierA", "x", "n.py", "Tier")], Baseline("t.json", {"_comment": "t", "_files": {"o.py": {"term:Tier": 1}}}), ["n.py"], {"n.py": "o.py"}) == ([], [])   # 옮긴 파일은 옛 기준선을 잇는다

        concept_table = dict(table, _concepts={"Result": {"word": "Result", "synonyms": ["Verdict"]}, "GUID": {"word": "GUID", "synonyms": ["UUID"]}})
        assert NameTable(concept_table).find_concept_problems() == [Problem("_concepts 'GUID' 의 동의어 'UUID' 를 막는 줄이 없다 — _bannedTerms · _bannedPhrases · _scopedWords · _banned 의 하나에 올린다", CONFIG_PATH)]

        acronyms = {"ID", "JSON", "UV", "PSO", "UI"}
        assert _find_bad_words("AssetId", acronyms) == ["Id"]
        assert _find_bad_words("jsonText", acronyms) == []
        assert _find_bad_words("JsonRoundTrip", acronyms) == ["Json"]
        assert _find_bad_words("countMaterialPSOs", acronyms) == []
        assert _find_bad_words("Uint32", acronyms) == []
        assert _find_bad_words("Idle", acronyms) == []
        assert _find_bad_words("_pUiSystem", acronyms) == ["Ui"]
        assert _find_bad_words("gv_editorUiScale", acronyms) == []
        assert _find_bad_words("kArrUv2", acronyms) == ["Uv2"]

        # prefix — 막는 접두어 꼴과 접두어 없이 복수로 지은 컨테이너 이름
        prefix_code = strip_comments_and_strings(
            "struct A { vector<int32> _listItem; vector<int32> _items; mutable vector<int32> _tags SW_GUARDED_BY( _mutex ); float32 _arrCorner[4]; float32 _corners[4]; EnumArray<int32, B> _arrSlot; vector<uint8> _payloadBytes; };"
            "void f( bool& outbChanged, bool& bOutChanged, vector<int32>& outListItem, vector<int32>& outItems, vector<int32>& outList, const unordered_map<int32, vector<pair<int32, int32>>>& rowMap, int32 mapSize );"
            "constexpr bool kbShipping = true; constexpr int32 kNumShards = 4; uint32 numberOfTries = 0; constexpr int32 kRanges[] = { 1 }; unordered_set<int32> itemsByID; string uniqueName; vector<int32> path; int32 items = 0;"
            "const utf8* kNames[] = { a }; utf8 _items[4]; void g( Row ( &outRows )[3], Row ( &outArrRow )[3] ); vector<uint8> itemList; const expected<vector<Row>> rows = 0; shared_ptr<const vector<Row>> _pListRow;")
        prefix_table = dict(table, _words={"a": ["item", "tag", "corner", "range", "row", "path", "by", "id", "changed", "slot", "name", "names"], "b": []})
        prefix_found = {(row.key, row.name) for row in NameTable(prefix_table).classify_prefixes("a.h", prefix_code, collect_declarations(prefix_code))}
        assert prefix_found == {("list", "_items"), ("list", "_tags"), ("arr", "_corners"), ("outb", "bOutChanged"), ("list", "outItems"), ("map", "rowMap"),
                                ("kb", "kbShipping"), ("num", "kNumShards"), ("arr", "kRanges"), ("unique", "itemsByID"),
                                ("arr", "kNames"), ("arr", "outRows"), ("list", "itemList"), ("list", "rows")}, prefix_found   # 음성: 접두어 + 단수 · 접두어 없는 단수 · 컨테이너 자체 이름 · 바이트 버퍼 · 스칼라
        plural_code = strip_comments_and_strings("struct A { vector<Actor> _listItems; Row _arrRows[4]; vector<int32> _listItemsByTag; map<int32, int32> _mapIdToItems; vector<int32> _listTag; "
                                                 "Rows _arrRows2[4]; vector<Tags> _listTags; unordered_set<int32> _uniqueItems; vector<int32> _listFrameTicks; };")
        prefix_table = dict(table, _words={"a": ["item", "tag", "row", "actor", "frame", "tick", "by", "id", "to"], "b": []}, _massPlurals=["ticks"])
        plural_found = {row.name for row in NameTable(prefix_table).classify_prefixes("a.h", plural_code, [])}
        assert plural_found == {"_listItems", "_arrRows", "_listItemsByTag", "_mapIdToItems"}, plural_found   # 음성: 단수 · 원소 형식의 낱말 · unique · 단위 낱말
        plural_table = {"_words": {"a": ["item", "entry", "child", "box", "leaf", "status"], "b": []}, "_keep": {}, "_scopedWords": {"lane": {"paths": ["Source/Game"], "hint": "h"}},
                        "_irregularPlurals": {"children": "child"}}
        found = find_word_problems([("member", "_items", "Source/a.h"), ("member", "_entries", "Source/a.h"), ("member", "_children", "Source/a.h"), ("member", "_boxes", "Source/a.h"),
                                    ("member", "_leaves", "Source/a.h"), ("member", "_statuses", "Source/a.h"), ("member", "_lanes", "Source/Game/a.h"), ("member", "_lanes", "Source/Engine/a.h"),
                                    ("member", "_geese", "Source/a.h"), ("member", "_frameXs", "Source/a.h"), ("member", "_itemIDs", "Source/a.h")], plural_table | {"_words": {"a": ["item", "entry", "child", "box", "leaf", "status", "frame", "id"], "b": []}})
        assert set(found) == {"_lanes", "_geese"} and "Source/Engine/a.h" in found["_lanes"], found   # 복수는 단수가 표에 있으면 받는다 — 범위 낱말의 복수는 그 범위를 따른다


# ------------------------------------------------------------------------------
# 함수 이름의 동사가 약속하는 것과 선언(반환 형식 · 인자 · const)이 어긋나면 막는다. 정본 규칙은 `docs/agents/NamingCpp.md` Function names 다.
#
# 왜 린트인가. 동사의 뜻은 형식이 모른다. `naming-words` 는 낱말이 표에 있는지만 봐서, 멈추지 않는 `require*` 와 실패하는 `get*` 처럼 낱말은 맞고
# 약속이 다른 이름이 통과했다.
#
# 꼴(선언만 보고 정할 수 있는 것):
# - try-out — `get` · `find` · `make` · `compute` · `resolve` · `sample` 이 bool 을 돌려주고 값은 출력 인자(`outX` · `pOutX`)로 준다. `try*` 나 optional 이 맞다.
#   입출력 인자(`inoutX`)만 있는 것은 고친 여부를 돌려주는 자리라 뺀다.
# - mutable-query — `find` · `is` · `has` · `can` · `compute` · `count` · `get` · `peek` 로 시작하는 비 const 멤버 함수. 규칙이 허용하는 꼴은 `_allows_mutable` 이 뺀다.
# - failing-require: `expected` · bool 을 돌려주는 `require*`. `require` 는 멈추고, 오류를 돌려주는 것은 `validate` 다.
# - format-tag — 저장 형식 둘이 같은 네 글자 표(`FormatDesc` · `StateFormatDesc`)를 쓴다. 표가 같으면 서로의 바이트를 거절하지 못한다. 선언이 모듈마다 흩어져
#   컴파일러가 함께 보지 못하므로 저장소 전체 색인으로 본다. 기준선이 없다(0 곳이 아니면 멈춘다).
# - get-or-create — 이름에 `OrAdd` · `AndCache` 가 있거나 `find…Or(Create|Make|Insert|Load|Build)` · `getOr(Load|Make|Insert|Build)…` 다. 동사 표의 낱말은 `getOrCreate`(메모리에서 만든다)와 `load`(원본에서 읽는다)다.
#
# 이름은 처음 선언한 자리가 정하므로 `override` · `final` 선언은 세지 않는다. 형식 밖 정의(`형식::함수`)도 선언이 따로 있어 세지 않는다.
# `finish*` 의 `begin*` 짝은 보지 않는다. 짝이 있는 범위는 begin/end 이고 finish 는 start 의 정상 끝이라(NamingCpp 흐름 동사) 짝이 없는 것이 맞다.
#
# 파일마다 꼴별 선언 수를 기준선(`Scripts/lint/tables/NamingContractsBaseline.json`)에 두고 새 이름만 멈춘다.
#
#     py -3 -m Scripts lint naming-contracts
#     py -3 -m Scripts lint naming-contracts --ratchet          # 개명으로 줄어든 파일의 기준선을 낮춘다
#     py -3 -m Scripts lint naming-contracts --accept <파일…>   # 그 파일의 기준선을 지금 수로(통합에서만)
#     py -3 -m Scripts lint naming-contracts --self-check
# ------------------------------------------------------------------------------
ADVICE = {
    "try-out": "bool 과 출력 인자로 답하면 try* 로 시작하거나 optional 을 돌려준다",
    "mutable-query": "묻는 이름인데 const 가 아니다. const 를 붙이거나 하는 일로 부른다(update · poll · record, 없으면 만들면 getOrCreate, 원본에서 읽어 오면 load)",
    "failing-require": "require 는 멈춘다. 오류를 돌려주면 validate*, 묻는 bool 이면 is* · has*",
    "get-or-create": "없으면 메모리에서 만드는 조회는 getOrCreate*, 원본에서 읽어 오면 load*, 칸 · 블록을 내주면 allocate*. acquire* 는 release* 로 돌려주는 빌림뿐이다",
}
NAME_END = r"(?=[A-Z0-9]|$)"   # `getUp` 은 get 이고 `getaway` 는 아니다
TRY_VERB = re.compile(rf"(?:get|find|make|compute|resolve|sample){NAME_END}")
QUERY_VERB = re.compile(rf"(?:find|is|has|can|compute|count|get|peek){NAME_END}")
REQUIRE_VERB = re.compile(rf"require{NAME_END}")
GET_OR_CREATE_WORD = re.compile(rf"(?:OrAdd|AndCache|^find\w*?Or(?:Create|Make|Insert|Load|Build)|^getOr(?:Load|Make|Insert|Build)){NAME_END}")   # find 는 없을 수 있다는 약속이라 만드는 조회가 아니다
OUTPUT_PARAMETER = re.compile(r"[&*]\s*(?:out[A-Zb]\w*|pp?Out\w*)")   # NamingCpp Parameters 의 출력 인자 이름
MUTABLE_RESULT = re.compile(r"[iI]terator|_reference\b|\bspan\b|[a-z]View\b|^decltype|^auto\b")   # 값으로 돌려줘도 고칠 자리다(`AudioBlockView`). `string_view` 는 읽기만 한다
GET_OR_NAME = re.compile(r"(?:get|find)Or[A-Z]")
FORMAT_TAG = re.compile(r'^\s*(?:static\s+|inline\s+)*constexpr\s+(?:sw::)?(?:State)?FormatDesc\s+\w+\{\s*"(.{4})"', re.M)   # 줄 머리부터 맞춰 주석의 예를 뺀다


class ContractRow(NamedTuple):
    category: str
    label: str   # `형식::함수`
    line: int


def _allows_mutable(function: FunctionDeclaration) -> bool:
    """비 const 여도 되는 조회인가. 고칠 자리를 내주는 것(비 const 참조 · 포인터 · 반복자), 이름이 만들기까지 말하는 것(`getOrCreate`), 파생 칸을 다시 채우는 void `compute`(NamingCpp 값 계산)다."""
    result = function.result
    gives_mutable = (re.search(r"[&*]", result) is not None and not result.startswith("const ")) or MUTABLE_RESULT.search(result) is not None
    return gives_mutable or GET_OR_NAME.match(function.name) is not None or (result == "void" and function.name.startswith("compute"))


def _classify_function(function: FunctionDeclaration) -> list[str]:
    """선언 하나가 어긴 꼴."""
    name, result = function.name, function.result
    if re.search(r"\b(?:override|final|delete)\b", function.tail):
        return []
    list_type: list[str] = []
    if result == "bool" and TRY_VERB.match(name) and any(OUTPUT_PARAMETER.search(parameter) for parameter in function.parameters):
        list_type.append("try-out")
    elif function.owner and not function.is_static and QUERY_VERB.match(name) and re.search(r"\bconst\b", function.tail) is None and not _allows_mutable(function):
        list_type.append("mutable-query")   # try-out 을 고치면 이름이 try* 가 되어 이 꼴에서도 빠진다. 선언 하나를 두 번 세지 않는다
    if REQUIRE_VERB.match(name) and result.split("::")[-1] in ("bool", "expected"):
        list_type.append("failing-require")
    if GET_OR_CREATE_WORD.search(name):
        list_type.append("get-or-create")
    return list_type


def _find_contract_rows(code: str) -> list[ContractRow]:
    """@p code(주석 · 문자열 · 전처리 줄을 지운 글)의 어긋난 선언."""
    return [ContractRow(category, f"{function.owner}::{function.name}" if function.owner else function.name, function.line)
            for function in collect_functions(code) for category in _classify_function(function)]


def _find_shared_format_tags(list_token: Iterable[str]) -> list[Problem]:
    """`표<탭>경로` 토큰 가운데 두 번 넘게 선언한 표의 위반 줄."""
    map_path: dict[str, list[str]] = collections.defaultdict(list)
    for token in list_token:
        tag, path = token.split("\t")
        map_path[tag].append(path)
    return [Problem(f"[format-tag] 저장 형식 표 {tag} 를 {' · '.join(sorted(list_path))} 가 함께 쓴다 — 한쪽에 쓰지 않은 네 글자를 준다(Source/Engine/Base/FormatDesc.h)", min(list_path))
            for tag, list_path in sorted(map_path.items()) if len(list_path) > 1]


class NamingContractsRule(LintRule):
    id = "naming-contracts"
    group = "이름"
    blocks = "동사의 약속과 어긋난 선언(실패하는 get · find, 비 const 조회, 멈추지 않는 require, OrAdd · AndCache)이 파일마다 늘어남, 저장 형식 둘이 같은 네 글자 표를 씀"
    why_not_type = "동사의 뜻은 형식이 모르고, 흩어진 선언의 겹침은 컴파일러가 함께 보지 못한다"
    tables = ("Baseline",)
    caches_inspect = True
    baseline_comment = ("naming-contracts 의 기준선. 파일 → 꼴 → 선언 수. 규칙을 세울 때 있던 이름만 둔다. "
                        "줄면 `py -3 -m Scripts lint naming-contracts --ratchet`, 올리는 것은 통합의 `--accept <파일 · 폴더>` 뿐이다(손으로 고치지 않는다).")

    roots = (SOURCE_ROOT,)   # 테스트 픽스처는 시뮬레이션을 돌려 세는 도우미(`countEvents`)라 const 일 수 없고 API 도 아니다
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY | {"Generated"}

    def inspect(self, file: SourceFile) -> list[ContractRow]:
        return _find_contract_rows(file.code)

    def count_baseline(self, scope: LintScope, found: Mapping[str, list[ContractRow]]) -> dict[str, dict[str, int]]:
        return {path: dict(sorted(collections.Counter(row.category for row in rows).items())) for path, rows in found.items()}

    def evaluate(self, scope: LintScope, found: Mapping[str, list[ContractRow]]) -> list[Problem]:
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_problem: list[Problem] = []
        for path, category, limit, count in baseline.find_changes(self.count_baseline(scope, found), list_path, map_old):
            if count > limit:
                list_problem += [Problem(f"[{category}] {row.label} ({limit} -> {count}) — {ADVICE[category]}(docs/agents/NamingCpp.md)", path, row.line) for row in found[path] if row.category == category]
            else:
                list_problem.append(baseline.describe_lowered(path, category, limit, count, self.id))
        if scope.whole_repo or list_path:
            list_problem += self._find_format_tag_problems()
        return list_problem + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])

    def _find_format_tag_problems(self) -> list[Problem]:
        """커밋 훅도 저장소 전체의 표로 본다. 색인은 바뀐 파일만 다시 읽는다. 표 하나를 한 파일이 두 번 선언해도 토큰의 수로 센다."""
        list_path = [path for path in list_repo_files(self.root) if self.selects(path)]
        summary = open_facts(self.root, "format-tags", [__file__], list_path, lambda _, text: FORMAT_TAG.findall(text), errors="ignore",
                             contribute=lambda path, list_tag: [f"{tag}\t{path}" for tag in list_tag]).summary
        return _find_shared_format_tags(summary.elements())

    def self_check(self) -> None:
        code = (' * 예: `static constexpr StateFormatDesc kStateFormat{ "INVT" };`\n    static constexpr StateFormatDesc kStateFormat{ "INVT" };\n'
                'inline constexpr FormatDesc  kPack{ "SWPK", 1 };\nstatic constexpr StateFormatDesc kSteps{ "AREA", kArrStep };\n')
        assert FORMAT_TAG.findall(code) == ["INVT", "SWPK", "AREA"], FORMAT_TAG.findall(code)
        assert len(_find_shared_format_tags(["INVT\ta.h", "INVT\tb.h", "SWPK\ta.h"])) == 1

        def labels(code: str) -> set[tuple[str, str]]:
            return {(row.category, row.label) for row in _find_contract_rows(strip_code(code))}

        bad = ("namespace sw {\nstruct Foo {\n    [[nodiscard]] bool getValue( int32 id, float3& outValue ) const;\n    static bool makeKey( uint8* pOutKey );\n"
               "    bool isReady() { return _b = true; }\n    const vector<int32>& getRows();\n    SW_API virtual int32 countRows() = 0;\n    uint32 findOrAddSlot( int32 id ) const;\n};\n"
               "bool findHit( const vector<pair<int32, int32>>& rows, Hit& outHit );\nbool getFlag( int32 id, bool& outbSet );\nexpected<void, Error> requireWritable( const Path& path );\nshared_ptr<Foo> loadAndCache( string_view path );\n}\n")
        assert labels(bad) == {("try-out", "Foo::getValue"), ("try-out", "Foo::makeKey"), ("mutable-query", "Foo::isReady"), ("mutable-query", "Foo::getRows"), ("mutable-query", "Foo::countRows"),
                               ("get-or-create", "Foo::findOrAddSlot"), ("try-out", "findHit"), ("try-out", "getFlag"), ("failing-require", "requireWritable"), ("get-or-create", "loadAndCache")}, labels(bad)
        assert labels("Foo* findOrCreateFoo( int32 id );\nFoo* getOrLoadFoo( int32 id );\n") == {("get-or-create", "findOrCreateFoo"), ("get-or-create", "getOrLoadFoo")}
        assert labels("Foo* getOrCreateFoo( int32 id );\nbool isFindOrCreate();\nFoo* findOrNull( int32 id );\n") == set()
        clean = ("struct Foo : Base {\n    Foo() : _x{ 1 } { }\n    bool tryGetValue( float3& outValue ) const;\n    bool getValue( float3& outValue ) const override;\n    vector<int32>& getRows();\n    Foo* findFoo();\n"
                 "    iterator find( int32 key );\n    uint32 getOrCreateSlot( int32 id );\n    void computeNormals();\n    bool resolveHit( float3& inoutPosition ) const;\n    static int32 getCount();\n"
                 "    bool issueTicket( Ticket& outTicket );\n    bool requiresLock() const;\n    void requireOpen() const;\n    int32 getSize() const noexcept { if ( isEmpty() ) { return getOther( _x ); } return 0; }\n};\n"
                 "bool Foo::getValue( float3& outValue ) const { bool findLocal( float3& outX ); return true; }\nvoid run() { struct Local { bool isOpen(); }; }\n")
        assert labels(clean) == set(), labels(clean)
