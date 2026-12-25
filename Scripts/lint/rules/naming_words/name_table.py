"""
Scripts/lint/rules/naming_words/name_table.py

naming-words 의 낱말 표(`Config/Lint/NamingWords.json`)를 읽어 이름 하나 · 파일 하나를 판정하는 `NameTable` 과 그 행(`Row`). 규칙 설명은 `naming_words.py` 머리에 있다.
"""

from __future__ import annotations

import collections
import functools
import re
from typing import Iterable, Mapping, NamedTuple, Sequence

from common.project_paths import CODE_ROOTS, is_test_path, to_source_form
from common.cpp_text import CPP_IDENTIFIER, match_brace
from lint.lint_scope import is_under
from lint.name_collection import (CMAKE_FUNCTION_SHAPE, ENUM_CLASS_DECLARATION, is_cmake_path, is_external_name, list_path_names, PYTHON_SHAPES,
                                  split_lower_words, split_words)
from lint.rule_tables import get_table_path


CONFIG_PATH = get_table_path("naming-words")   # 안내 글이 가리키는 낱말 표
NAME_RULES = ("verb", "term", "phrase", "predicate", "lookup", "word", "kind", "component", "suffix", "interface", "exception", "cmake-verb", "timing")   # 이름마다 한 줄씩 모으는 판정(같은 이름은 처음 자리 하나만)
KEEP_SECTIONS = ("_keep", "_acronymKeep", "_timingAccessorKeep")   # 이름 하나씩의 예외. 판정을 막은 줄은 inspect 가 "kept" 줄로 돌려준다(낡은 줄 판정)
#: 약어 표기 판정의 낱말: 약어 복수(`PSOs` · `IDs`)를 먼저, 그다음 대문자 덩어리 · 첫 대문자 낱말 · 소문자 낱말
ACRONYM_WORD = re.compile(r"[A-Z]{2,}s(?![a-z])|[A-Z]+(?![a-z])|[A-Z][a-z0-9]*|[a-z0-9]+")


def find_bad_words(name: str, acronyms: set[str]) -> list[str]:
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


FUNCTION = re.compile(r"\b(_?([a-z][a-z0-9]*)[A-Z]\w*)\s*\(")   # (이름, 앞 단어)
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
SHIPPING_HEADER_SKIP_PARTS = ("/Editor/", "/Dev/")   # 배포에서 빠지는 모듈 · 폴더(`SW_DEV_ONLY_SOURCE_PATTERNS`). 테스트는 `is_test_path`
COMPONENT_SUFFIX = "Component"


class Row(NamedTuple):
    rule: str   # 판정(`NAME_RULES` · banned · acronym)
    name: str
    hint: str   # 경로로 시작하는 안내
    path: str
    key: str = ""   # 기준선 종류의 둘째 마디 — 막은 낱말 · 구절 · 끝말 · 동사(없으면 판정 이름만)

    @property
    def kind(self) -> str:
        return f"{self.rule}:{self.key}" if self.key else self.rule


def find_first_base(bases: str | None) -> str:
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
def collapse_blank_runs(code: str) -> str:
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
        # 합성어가 하나도 없는 이름(대부분)은 엮은 정규식 한 번으로 거르고, 맞는 이름만 하나씩 지운다(첫 지우기는 원래 글에 맞아야 일어난다)
        self.keep_term_exact = [(term.lower(), re.compile(re.escape(term), re.I)) for term in self.keep_terms]
        self.any_keep_term = _compile_any(pattern for _, pattern in self.keep_term_exact)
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
        self.scoped = table.get("_scopedWords", {})
        self.externals = [re.compile(pattern) for pattern in table.get("_externalPatterns", ())]
        self.external_paths = table.get("_externalPaths", ())
        # 파이썬 snake_case 이름도 같은 합성어로 본다(`RequiredNameFields` 는 `required_name_fields` 도 덮는다)
        self.keep_term_patterns = [re.compile(re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_?", re.escape(term)), re.I) for term in self.keep_terms]
        self.acronyms = {item.upper() for item in table.get("_acronyms", ())}
        self.acronym_keep = table.get("_acronymKeep", {})
        self.any_keep_term_pattern = _compile_any(self.keep_term_patterns)
        # 이름만으로 정해지는 것(경로 · 예외 줄과 무관) — 같은 이름이 수백 파일에 나와 이름마다 한 번만 낸다
        self.map_unknown: dict[tuple[str, bool], tuple[str, ...]] = {}   # (이름, 함수인가) → 낱말 표에 없는 낱말
        self.map_bad_words: dict[str, list[str]] = {}
        self.map_keep = {"_keep": self.keep, "_acronymKeep": self.acronym_keep, "_timingAccessorKeep": self.timing_keep}
        self.set_kept: set[tuple[str, str]] = set()   # (칸, 이름) — 판정을 막은 예외 줄. 낡은 줄 판정이 읽는다

    @functools.cached_property
    def map_run_names(self) -> dict[str | None, list[tuple[int, str]]]:
        """
        첫 덩어리 → (표 차례, 이름). 파일마다 옛 이름 천여 개를 돌지 않고 글의 덩어리 집합과 교집합만 본다. C++ 를 볼 때만 만든다
        (문서 · 스크립트만 스테이지한 커밋 훅이 옛 이름 수천 개를 훑지 않게).
        """
        map_run: dict[str | None, list[tuple[int, str]]] = collections.defaultdict(list)
        for index, name in enumerate(self.banned_names):
            map_run[match.group(0) if (match := WORD_RUN.match(name)) else None].append((index, name))
        return map_run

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
        list_candidate = tuple(name for _, name in sorted(item for run in (self.map_run_names.keys() & set_run) | {None} for item in self.map_run_names.get(run, ())))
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
                list_row.append(Row("suffix", name, f"{path}: '{name}' {problem} — {self.suffix_rules[suffix]['hint']}", path, suffix))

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
                if (roots := rule.get("bannedUnder")) and name.endswith(suffix) and is_under(to_source_form(path), roots) and not any(word in name for word in rule.get("keepCompounds", ())):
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
        return [Row("banned", name, f"{path}: 옛 이름 '{name}' — {self.banned_names[name]}", path) for name in self.find_banned_names(code)] if self.banned_names else []

    def classify_code(self, path: str, code: str) -> list[Row]:
        """C++ 글 하나(주석 · 문자열을 지운 것)의 위반 — word 밖의 판정."""
        list_row: list[Row] = []

        def record(rule: str, name: str, hint: str, key: str = "") -> None:
            if not self.keeps(name):
                list_row.append(Row(rule, name, f"{path}: {hint}", path, key))

        list_row += self.classify_banned(path, code)
        code = collapse_blank_runs(code)   # 옛 이름은 위에서 원래 글로 본다 — 빈칸이 든 이름(`class X`)은 빈칸 수까지 맞춘다
        for word, name in dict.fromkeys(_collect_words(code)):
            if self.keeps(name):
                continue
            if word in self.banned_verbs:
                record("verb", name, f"함수 앞 단어 '{word}'({name}) 는 금지 동사다 — {self.banned_verbs[word]}", word)
            words = split_words(name, function=True)
            if len(words) > 1 and words[-1] in ("For", "Of") and words[0] not in self.lookup_words:
                record("lookup", name, f"'{name}' 는 동사 없는 For · Of 게터다 — get · find · findOrAdd · compute 로 시작한다(_lookupWords)")
        for match in ENUM_CLASS_DECLARATION.finditer(code):
            name = match.group(1)
            if name.endswith("Type"):
                record("kind", name, f"열거형 '{name}' 의 끝이 Type 이다 — 값의 갈래는 …Kind(NamingCpp, 언리얼 E…Kind · 유니티 …Kind). 프로토콜 · 외부 API 의 자기 용어면 _keep 에 이유와 함께")
        list_type = [(match.group(1), find_first_base(match.group(2)), match.end()) for match in TYPE_DEFINITION.finditer(code)]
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
        for kind, name in dict.fromkeys(list_name):
            if kind != "function" or self.keeps(name):
                continue
            words = split_lower_words(name, kind)
            if cmake and words[:1] == ["sw"]:
                words = words[1:]
            if words and words[0] in self.banned_verbs and not (cmake and words[0] in self.cmake_verbs):
                list_row.append(Row("verb", name, f"{path}: 함수 앞 단어 '{words[0]}'({name}) 는 금지 동사다 — {self.banned_verbs[words[0]]}", path, words[0]))
        if path.endswith(".py"):
            for match in PYTHON_CLASS_HEAD.finditer(text):
                name, bases = match.group(1), [base.strip().split(".")[-1] for base in match.group(2).split(",")]
                if any(base.endswith(("Error", "Exception")) for base in bases) and not name.endswith("Error") and not self.keeps(name):
                    list_row.append(Row("exception", name, f"{path}: 예외 클래스 '{name}' 는 Error 로 끝난다(PEP 8 · docs/agents/NamingCpp.md Python). 오류가 아닌 멈춤 신호면 _keep 에 까닭과 함께", path))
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
                    list_row.append(Row("cmake-verb", name, f"{path}: CMake 함수 '{name}' 의 본문에 {detail} — {rule['hint']}", path, verb))
        return list_row

    def classify_terms(self, path: str, list_name: Iterable[tuple[str, str]]) -> list[Row]:
        """C++ 밖의 이름(스크립트 선언 · 파일 · 폴더 이름)의 금지 명사 · 구절 — C++ 코드는 `classify_code` 가 모든 식별자에서 본다."""
        list_row: list[Row] = []
        if not (self.banned_terms or self.banned_phrases) or is_under(path, self.external_paths):
            return list_row
        for _, name in dict.fromkeys(list_name):
            if (found := self.find_term(name)) is not None and not self.keeps(name):
                list_row.append(Row(found[0], name, f"{path}: {self.describe_term(name, found)}", path, found[1]))
        return list_row

    def find_word_problem(self, kind: str, name: str, path: str) -> tuple[str, str] | None:
        """word 판정 — 이름의 모든 낱말이 낱말 표(`_words` 의 a 업계 · b 게임)에 있는가. 어긋나면 (안내, 범위 낱말 — 표에 없는 낱말이면 빈 글)이다.
        `_scopedWords` 의 낱말은 `paths` 아래에서만 받거나 `exceptPaths` 아래에서 받지 않는다(게임의 walk 는 맞고 엔진의 walk 는 순회다). 표준 합성어(`_keepTerms`) · 바깥 이름(`_externalPatterns`) · `_keep` 은 뺀다."""
        if self.keeps(name) or is_external_name(name, self.externals) or is_under(path, self.external_paths):
            return None
        if name in self.banned_names and not path.startswith(CODE_ROOTS):   # C++ 의 옛 이름은 classify_code 가 코드 전체에서 본다
            return f"{path}: 옛 이름 '{name}' — {self.banned_names[name]}", ""
        if kind == "function" and is_cmake_path(path) and CMAKE_FUNCTION_SHAPE.fullmatch(name) is None:
            return f"{path}: CMake 함수 '{name}' 는 sw_snake_case 여야 한다(docs/agents/NamingCpp.md — 내장 명령 꼴 + 우리 접두, 약어도 소문자)", ""
        shape = PYTHON_SHAPES.get(kind) if path.endswith(".py") else None
        if shape is not None and shape[0].fullmatch(name) is None:
            return f"{path}: 파이썬 이름 '{name}' 가 PEP 8 꼴이 아니다 — {shape[1]}(docs/agents/NamingCpp.md). 바깥 덮어쓰기(setUp · do_POST)는 _keep", ""
        for word in self.find_unknown_words(kind, name):
            if word not in self.scoped:
                return (f"{path}: '{name}' 의 낱말 '{word}' 가 낱말 표에 없다 — 언리얼 · 유니티 · Godot · 일반 용어와 대조한 뒤 {CONFIG_PATH} 의 "
                        f"_words(a 업계 · b 게임)에 올리거나 업계 낱말로 바꾼다"), ""
            scope = self.scoped[word]
            list_scope_path = (path, to_source_form(path))   # 단위 테스트는 제 자리 줄과 비춘 모듈 폴더의 낱말 범위를 함께 따른다
            if "paths" in scope and not any(is_under(scope_path, scope["paths"]) for scope_path in list_scope_path):
                return f"{path}: '{name}' 의 낱말 '{word}' 는 {' · '.join(scope['paths'])} 에서만 쓴다 — {scope['hint']}", word
            if any(is_under(scope_path, scope.get("exceptPaths", ())) for scope_path in list_scope_path) and not any(compound in name for compound in scope.get("keepCompounds", ())):
                return f"{path}: '{name}' 의 낱말 '{word}' 는 {' · '.join(scope['exceptPaths'])} 에서 쓰지 않는다 — {scope['hint']}", word
        return None

    def find_unknown_words(self, kind: str, name: str) -> tuple[str, ...]:
        """@p name 의 낱말 가운데 낱말 표에 없는 것(차례대로). 표준 합성어(`_keepTerms`)는 먼저 지운다."""
        key = (name, kind == "function")
        found = self.map_unknown.get(key)
        if found is None:
            stripped = name
            if self.any_keep_term_pattern.search(name):
                for term in self.keep_term_patterns:
                    stripped = term.sub("_", stripped)
            found = self.map_unknown[key] = tuple(word for word in split_lower_words(stripped, kind) if word not in self.known)
        return found

    def find_acronym_words(self, name: str) -> list[str]:
        """`find_bad_words` 를 이름마다 한 번만 낸다."""
        found = self.map_bad_words.get(name)
        if found is None:
            found = self.map_bad_words[name] = find_bad_words(name, self.acronyms)
        return found

    def classify_words(self, path: str, list_name: Iterable[tuple[str, str]]) -> list[Row]:
        return [Row("word", name, found[0], path, found[1]) for kind, name in dict.fromkeys(list_name) if (found := self.find_word_problem(kind, name, path)) is not None]

    def classify_acronyms(self, path: str, code: str) -> list[Row]:
        """약어를 첫 글자만 대문자로 쓴 이름 — 파일 · 폴더 이름과 C++ 식별자."""
        list_row: list[Row] = []
        for segment in path.rsplit(".", 1)[0].split("/")[1:]:
            name = segment.split(".")[0]
            if (list_bad := self.find_acronym_words(name)) and not self.keeps(name, "_acronymKeep"):
                list_row.append(Row("acronym", name, f"{path}: 경로 낱말 '{name}' 의 약어는 모두 대문자({', '.join(list_bad)}) — NamingCpp Acronyms", path))
        for name in sorted(set(CPP_IDENTIFIER.findall(code))):
            if (list_bad := self.find_acronym_words(name)) and not self.keeps(name, "_acronymKeep"):
                list_row.append(Row("acronym", name, f"{path}: '{name}' 의 약어는 모두 대문자({', '.join(list_bad)}) — 바깥 이름 · 데이터 철자면 {CONFIG_PATH} 의 _acronymKeep 에 까닭과 함께", path))
        return list_row

    def classify_path(self, path: str) -> list[Row]:
        """경로 이름(파일 · 폴더)의 word · term · phrase."""
        list_name = list_path_names(path)
        return self.classify_words(path, list_name) + self.classify_terms(path, list_name)

    def find_concept_problems(self) -> list[str]:
        """개념표의 동의어마다 그것을 막는 줄이 있는가 — 개념표는 판정을 따로 두지 않는다(같은 층에 막는 모델은 하나)."""
        set_term = {term.lower() for term in self.banned_terms}
        list_problem: list[str] = []
        for concept, entry in self.concepts.items():
            for synonym in entry["synonyms"]:
                if synonym.lower() not in set_term and synonym not in self.banned_phrases and synonym.lower() not in self.scoped and synonym.lower() not in self.banned_verbs:
                    list_problem.append(f"{CONFIG_PATH}: _concepts '{concept}' 의 동의어 '{synonym}' 를 막는 줄이 없다 — _bannedTerms · _bannedPhrases · _scopedWords · _banned 의 하나에 올린다")
        return list_problem

    def find_scope_problems(self) -> list[str]:
        """범위 낱말(`_scopedWords`)이 `_words` 에도 있는가 — 있으면 아는 낱말이라 범위 판정이 돌지 않는다(`erase` 의 범위 줄이 그렇게 죽어 있었다)."""
        return [f"{CONFIG_PATH}: '{word}' 가 _words 와 _scopedWords 에 함께 있어 범위 판정이 돌지 않는다 — _words 에서 뺀다" for word in sorted(self.scoped) if word in self.known]


def _compile_any(patterns: Iterable[re.Pattern]) -> re.Pattern:
    """@p patterns 가운데 하나라도 맞는지 한 번에 묻는 정규식(대소문자 무시). 비면 아무것도 맞지 않는다."""
    return re.compile("|".join(f"(?:{pattern.pattern})" for pattern in patterns) or r"(?!)", re.I)


@functools.lru_cache(maxsize=256)
def _compile_banned_names(list_name: tuple[str, ...]) -> re.Pattern:
    return re.compile(r"\b(" + "|".join(map(re.escape, list_name)) + r")\b")
