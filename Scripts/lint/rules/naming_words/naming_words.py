"""
Scripts/lint/rules/naming_words/naming_words.py

이름이 업계 용어(언리얼 · 유니티 · Godot · 일반 프로그래밍)를 쓰는지 표(`Config/Lint/NamingWords.json`)와 대조한다.

왜 린트인가. 이름이 업계 용어인지는 형식이 말할 수 없다. 표 없이 눈에 띈 이름만 고치면 `drain` · `Since` 처럼 같은 일에 새 낱말이
계속 들어온다(2026-11-07). 예전 검사는 함수 첫 단어와 형식 끝 단어만 봐서, 이름 가운데의 금지어(`hasPendingWork` · `XMLFields::readProperties`)와
3인칭 문장형 술어(`shouldDrawBatchInPass`) · 동사 없는 게터(`materialGroupFor`)가 그대로 통과했다(2026-11-12 Source 전체 점검 약 470 건).

규칙:
- verb — 함수 첫 단어가 금지 동사(`_banned`)면 실패한다. 파이썬 · 셸 · CMake 함수도 본다(CMake 는 `sw_` 다음 낱말, `_cmakeVerbs` 의 동사는 cmake-verb 가 본다).
- term: 금지 명사(`_bannedTerms`)는 모든 식별자(함수 · 형식 · 멤버 · 지역)의 모든 단어에서 본다. 표준 합성어(`WorkArea`, Win32 `SPI_GETWORKAREA`)는 `_keepTerms`.
  스크립트 선언(파이썬 · 셸 · CMake)과 파일 · 폴더 이름도 본다 — C++ 만 보던 사이 `fingerprint` · `tier` 가 스크립트 · CMake 에 남았다(2026-11-27 N11).
- phrase — 여러 낱말 금지(`_bannedPhrases`, `LiveReload` · `FixedLayout`)는 낱말이 이어 나오는 이름을 term 과 같은 자리에서 막는다. 낱말 하나로는 `live` · `fixed` 가 옳은 뜻도 있다. keep-old-name
- predicate — `bool` 을 돌려주는 함수의 첫 단어가 3인칭 동사(끝이 s)면 `_predicateWords`(언리얼 `Is · Has · Can · Should · Uses · Needs · Requires · Supports …`)여야 한다.
- lookup: 끝 단어가 `For` · `Of` 인 함수는 조회 동사(`_lookupWords`: get · find · compute …)로 시작해야 한다(`materialGroupFor` 는 "찾거나 만든다" 를 숨겼다).
- kind: 값의 갈래를 고르는 열거형(`enum class`)은 끝이 `Kind` 다. `…Type` 은 C++ · 리플렉션 형식을 뜻한다(NamingCpp). 프로토콜 · 외부 API 의 자기 용어(`HTTP2FrameType`)는 `_keep`.
  낱말 표는 낱말 하나씩만 봐서 열거형 끝말 모양을 막지 못했다 — 2026-11-19 24 개를 전수 개명한 뒤 새로 들어오지 않게 둔다.
- component — `…Component` 를 이어받은 형식(정의의 첫 기반 이름이 `Component` 로 끝난다)은 이름도 `Component` 로 끝나고, 컴포넌트가 아닌 형식은 `Component` 로
  끝나지 않는다(언리얼 `U…Component` · 유니티 `Component` 파생 관례 — docs/agents/NamingCpp.md "컴포넌트 이름"). 둘을 함께 보면 "끝이 Component 인 기반 = 컴포넌트" 가
  귀납으로 성립해 파일 하나만 보고 판정한다. 접미가 빠진 컴포넌트(옛 말 따라가기 AI 조종자)가 있었다(TypeNamingAudit 2026-11-21). `Component` 로 시작하는 이름(`ComponentHandle`)은 해당 없음.
- suffix — 형식 끝말의 모양(`_suffixRules`): 기반 끝말이 이름을 정하거나(`baseNeedsName` — Subsystem), 이름 끝말이 기반을 정하거나(`nameNeedsBase` — System),
  멤버 짝이 있어야 하거나(`members` — Codec 은 write/read · encode/decode), 템플릿 · 코드 상수 표에 쓰지 않거나(`notTemplate` · `notConstantTable` — Def 는 Desc),
  같은 헤더의 주인 형식 옆에 두지 않는다(`notBesideOwner` — `TUtil` 은 `T` 의 멤버), 비복사 + 소멸자 해제 형식이면 접두가 정해지거나(`raiiPrefix` — `…Scope` 는 `Scoped…`),
  어떤 뿌리 아래에서는 못 쓰거나(`bannedUnder` — 게임 쪽 `…Stage`), 별칭 꼬리로 못 쓴다(`aliasTail` — `Fn` · `Func`). 낱말 표는 끝말이 무엇과 짝인지 보지 못한다.
- interface — `REFLECT( Interface )` 형식(상태 없는 리플렉션 인터페이스)은 `I` + 대문자로 시작한다(NamingCpp 인터페이스 규칙). 상태가 붙는 것은 생성 코드의 `static_assert` 가 막고,
  이름은 형식이 말하지 못해 여기서 본다 — 역할을 베이스로 만들어 `I` 없는 계약(옛 체력 원천 베이스)이 생겼던 자리다.
- word — 모든 선언 이름(형식 · 열거자 · 별칭 · 함수 · 멤버 · 상수 · 변수 · 매크로)과 `Source` 의 파일 · 폴더 이름, 스크립트(`Scripts` · `.claude/hooks` ·
  `.claude/skills` · `cmake` 의 함수 · 클래스 · 상수 · CLI 명령 · 규칙 id · CMake 함수 · 옵션 · 파일 · 폴더 이름)의 모든 낱말이 낱말 표
  (`_words` 의 a 업계 · b 게임)에 있어야 한다. 앞 규칙들은 함수 첫 단어 · 형식 끝 단어만 허용 표로 봐서, 멤버 · 파일 이름 · 이름 가운데의 조어
  (`SceneWalkKey` · `aimAtMark` · `parkHistory`)가 들어왔다(2026-11-13). 함수 첫 단어 · 형식 끝 단어 허용 표(함수 첫 단어 1100 · 형식 끝 단어 1240)는
  2026-11-18 지웠다 — 본 낱말을 모두 올린 허용 목록(`two` · `from` · `days`)이 되어 동사 · 접미 규율을 더는 지키지 못했고, 선언의 첫 · 끝 낱말은 이 규칙이 본다. 문맥에 따라 맞기도 틀리기도 한 낱말은 `_scopedWords` 가 쓸 경로(`paths`)나
  쓰지 않을 경로(`exceptPaths`, 그 안에서도 받는 합성어 `keepCompounds`)를 정한다(게임의 walk 는 맞고 엔진의 walk 는 순회다). 바깥 철자(`PFN_` · `VK_` · ImGui 깃발)는 `_externalPatterns`, 받아 온 스킬은 `_externalPaths` 가 뺀다.
  파이썬 이름의 PEP 8 꼴(모듈 · 함수 snake_case, 클래스 PascalCase, 상수 UPPER_CASE — docs/agents/NamingCpp.md)도 여기서 막는다.
  CMake 함수는 `sw_snake_case` 꼴만 받는다(내장 명령 꼴 + 우리 접두 — Qt qt_add_executable · KDE ecm_add_test). CMake 함수 꼴은 cmake 밖
  (Source · Test · ThirdParty 감싸기 · 뿌리 CMakeLists, vcpkg 포트 제외)의 정의도 본다. 전수 집계는 `py -3 -m Scripts naming-census`.
- exception — 예외를 잇는 파이썬 클래스(기반이 `…Error` · `…Exception`)는 이름이 `Error` 로 끝난다(PEP 8). 멈춤 신호(`RunStop`)는 `_keep`.
- cmake-verb — CMake 함수 `sw_<동사>_…` 의 본문 모양(`_cmakeVerbs`): `require` 는 FATAL_ERROR 로 멈추고, `check` 는 PARENT_SCOPE 로 결과를 돌려주고 멈추지 않는다
  (find_package(REQUIRED) · CheckXXX). 이름이 하는 일을 말해야 부르는 쪽이 결과를 받을지 정한다.
- timing — 배포에 컴파일되는 헤더(`Source/Core` · `Foundation` · `Engine` · `GameFramework` 의 `DevTools` · `Editor` · `Dev` 밖)에 `get…(Nanoseconds|Microseconds|Milliseconds)`
  꼴 접근자를 선언하면 실패한다 — 감시 값 재료로 프레임마다 시계를 읽어 칸에 쌓고 공개 접근자로 읽는 모양이 배포에 남았다(2026-11-21 `GameModeComponent::getLastStepMicroseconds`).
  시간은 프로파일러 구간(`SW_PROFILE_SCOPE`)으로 재고 감시 값이 그 구간을 읽는다. 시계 형식 자체 · 계산한 예산처럼 측정이 아닌 이름은 `_timingAccessorKeep` 에 까닭과 함께.
- 이름 하나씩의 예외는 `_keep`, 전수 개명한 옛 이름은 이름 이력 표(`Config/Lint/NamingWordsBannedNames.json` 의 `_bannedNames`, C++ 는 주석 · 문자열 밖 코드, 스크립트는 선언 · 파일 · CLI 명령 이름을 본다).
- 개념표(`_concepts` — 개념 → 고른 낱말 · 동의어)는 판정을 따로 두지 않는다. 동의어마다 막는 줄(`_banned` · `_bannedTerms` · `_bannedPhrases` · `_scopedWords`)이 있어야 하고,
  `naming-census` 가 개념마다 동의어 수를 낸다.

기준선(`Scripts/lint/rules/naming_words/NamingWordsBaseline.json`): 파일 → 판정 종류(`term:Tier` · `word:spec` 처럼 판정과 막은 낱말) → 이름 수. 판정을 넓히거나 낱말을 막을 때 지금 이름은
기준선에 두고 새 이름만 멈춘다(magic-literals 와 같은 래칫). 기준선에 없는 파일 · 종류는 0 이라, 이미 0 인 판정은 예전처럼 모두 실패다. 줄면 `--ratchet`, 올리는 것은 통합의 `--accept` 뿐이다.

`py -3 -m Scripts lint naming-words [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import collections
import functools
import json
from typing import Any, Iterable, Mapping, Sequence

from common.project_paths import CODE_ROOTS, is_test_path
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.cpp_text import strip_comments_and_strings
from lint.banned_names import BANNED_NAMES_END_KEY, get_banned_new_name
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, list_files_with_text, read_parent_texts, read_staged_renames, read_text
from lint.name_collection import (collect_declarations, collect_path_names, collect_script_declarations, declares_names, list_file_names,
                                  split_lower_words)
from lint.rule_tables import Baseline, ExceptionTable, get_table_path
from lint.rules.naming_words.name_table import (collapse_blank_runs, CONFIG_PATH, find_bad_words, find_first_base, KEEP_SECTIONS, NAME_RULES,
                                                NameTable, Row)


def find_banned_names_end_problem(banned: Mapping[str, str]) -> list[str]:
    """이름 이력 표의 끝 표지가 맨 끝 줄이 아니면 실패 한 줄. 표지 뒤에 붙은 줄은 다음 병합에서 다시 쉼표 없이 이어 붙는다(빠진 쉼표는 JSON 읽기가 멈춘다)."""
    names = list(banned)
    if names and names[-1] == BANNED_NAMES_END_KEY:
        return []
    after = names[names.index(BANNED_NAMES_END_KEY) + 1:] if BANNED_NAMES_END_KEY in names else []
    return [f"[banned-names-end] {get_table_path('naming-words', 'BannedNames')}: 끝 표지 \"{BANNED_NAMES_END_KEY}\" 가 맨 끝 줄이 아니다"
            + (f" — 표지 뒤의 {', '.join(after)} 를 표지 위로 옮긴다" if after else " — 표지 줄이 없다")]


def find_banned_names_cycle_problem(banned: Mapping[str, str]) -> list[str]:
    """
    이름 이력 표에서 옛 이름 → 새 이름을 따라가다 처음 이름으로 돌아오는 고리(A → B → A, A → A)마다 실패 한 줄.
    고리 안의 이름은 모두 금지라 어느 쪽으로 써도 린트가 막는다. 개명을 되돌리고 앞 줄을 남기거나 두 갈래가 반대로 바꾸면 생긴다.
    """
    map_next = {old: new for old, advice in banned.items() if (new := get_banned_new_name(advice)) is not None and new in banned}
    list_problem: list[str] = []
    set_done: set[str] = set()
    for start in map_next:
        list_path: list[str] = []
        name: str | None = start
        while name is not None and name not in set_done and name not in list_path:
            list_path.append(name)
            name = map_next.get(name)
        if name is not None and name in list_path:
            cycle = list_path[list_path.index(name):]
            list_problem.append(f"[banned-names-cycle] {get_table_path('naming-words', 'BannedNames')}: 옛 이름이 서로를 새 이름으로 짚는다 "
                                f"({' → '.join([*cycle, name])}) — 지금 쓰는 이름의 줄을 지운다")
        set_done.update(list_path)
    return list_problem
BASELINE_COMMENT = ("naming-words 의 기준선 — 파일 → 판정 종류(판정:막은 낱말) → 이름 수. 판정을 넓히거나 낱말을 막을 때 지금 이름만 둔다. "
                    "줄면 `py -3 -m Scripts lint naming-words --ratchet`, 올리는 것은 통합의 `--accept <파일 · 폴더>` 뿐이다(손으로 고치지 않는다).")


def _list_problems(rows: Iterable[Row]) -> list[str]:
    """판정마다 이름 하나에 한 줄(처음 자리) — 줄 머리는 판정 이름(`[verb]`), 옛 이름 · 약어는 머리가 없다."""
    map_hint: dict[tuple[str, str], str] = {}
    for row in rows:
        map_hint.setdefault((row.rule, row.name), row.hint)
    return [f"[{rule}] {hint}" if rule in NAME_RULES else hint for (rule, _), hint in sorted(map_hint.items(), key=lambda item: item[0])]


def _count_rows(rows: Iterable[Row]) -> dict[str, dict[str, int]]:
    """파일 → 판정 종류 → 이름 수(기준선이 세는 것)."""
    map_name: dict[str, dict[str, set[str]]] = collections.defaultdict(lambda: collections.defaultdict(set))
    for row in rows:
        map_name[row.path][row.kind].add(row.name)
    return {path: {kind: len(names) for kind, names in sorted(kinds.items())} for path, kinds in map_name.items()}


def _compare_rows(rows: Sequence[Row], baseline: Baseline, list_path: Iterable[str], map_old: Mapping[str, str]) -> tuple[list[Row], list[str]]:
    """기준선을 넘은 (파일, 종류)의 줄과 줄어든 종류의 안내 — 기준선에 없는 파일 · 종류는 0 이다."""
    set_over: set[tuple[str, str]] = set()
    list_lowered: list[str] = []
    for path, kind, limit, count in baseline.find_changes(_count_rows(rows), list_path, map_old):
        if count > limit:
            set_over.add((path, kind))
        else:
            list_lowered.append(baseline.describe_lowered(path, kind, limit, count, NamingWordsRule.id))
    return [row for row in rows if (row.path, row.kind) in set_over], list_lowered


class NamingWordsRule(LintRule):
    id = "naming-words"
    group = "이름"
    blocks = "표에 없는 낱말(모든 이름 · 파일 · 폴더의 모든 낱말) · 금지 동사 · 금지 명사 · 금지 구절 · 끝말 모양 · 금지 이름 · 약어 표기(모두 대문자)"
    why_not_type = "업계 용어인지는 형식이 말하지 못한다"
    tables = ("", "BannedNames", "Baseline")
    caches_inspect = True

    @functools.cached_property
    def names(self) -> NameTable:
        return NameTable({**self.read_table(), "_bannedNames": self.read_table("BannedNames")["_bannedNames"]})

    def selects(self, path: str) -> bool:
        return declares_names(path) or (is_test_path(path) and path.endswith(ENGINE_CPP_SUFFIXES))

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
        if file.path.endswith(ENGINE_CPP_SUFFIXES) and not file.path.startswith(CODE_ROOTS):   # 통합 테스트 드라이버 · 픽스처는 일부러 규칙을 어기지만 옛 API 이름은 빌드를 깬다
            return self.names.classify_banned(file.path, file.code_with_macros)
        if not file.path.startswith(CODE_ROOTS) or not file.path.endswith(ENGINE_CPP_SUFFIXES):
            list_name = list_file_names(file.path, file.text)
            return self.with_kept(file.path, self.names.classify_words(file.path, list_name) + self.names.classify_script(file.path, file.text, list_name))
        code = file.code_with_macros
        compact = collapse_blank_runs(code)
        return self.with_kept(file.path, self.names.classify_code(file.path, code) + self.names.classify_words(file.path, list_file_names(file.path, compact))
                              + self.names.classify_acronyms(file.path, compact))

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

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Row]]) -> list[str]:
        list_row = self.collect_rows(scope, found)
        baseline = Baseline.load(self.root, self.id)
        map_old = read_staged_renames(self.root, scope) if scope.list_file else {}
        list_over, list_lowered = _compare_rows(list_row, baseline, scope.list_file, map_old)
        table = ExceptionTable(CONFIG_PATH, self.read_table(), KEEP_SECTIONS)
        for section, name in {*self.names.set_kept, *((row.key, row.name) for rows in found.values() for row in rows if row.rule == "kept")}:
            table.mark_used(section, name)
        list_missing = baseline.list_missing(set(scope.list_file)) if scope.whole_repo else []
        return (_list_problems(list_over) + list_lowered + list_missing + self.names.find_concept_problems() + self.names.find_scope_problems() + table.list_problems(scope.whole_repo)
                + find_banned_names_end_problem(self.names.banned_names) + find_banned_names_cycle_problem(self.names.banned_names))

    baseline_comment = BASELINE_COMMENT

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        return _count_rows(self.collect_rows(scope, found))

    def self_check(self) -> None:
        def find_code_problems(code: str, table: Mapping, path: str = "a.h") -> dict[str, set[str]]:
            map_name: dict[str, set[str]] = {rule: set() for rule in (*NAME_RULES, "banned")}
            for row in NameTable(table).classify_code(path, strip_comments_and_strings(code)):
                map_name[row.rule].add(row.name)
            return map_name

        def find_word_problems(list_name: Iterable[tuple[str, str, str]], table: Mapping) -> dict[str, str]:
            names = NameTable({"_banned": {}, **table})
            return {name: found[0] for kind, name, path in list_name if (found := names.find_word_problem(kind, name, path)) is not None}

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
        assert find_code_problems("enum class PacketType : uint8 { A }; enum class PacketKind { A }; enum OldType { B }; struct ValueType {};", table)["kind"] == {"PacketType"}   # enum class 만 본다 — 구조체 · 옛 enum 은 다른 규칙 몫  # keep-old-name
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
        assert find_first_base("public sw::Map<Key, Value>, private Other") == "Map" and find_first_base(None) == ""
        name_problems = _list_problems(NameTable(table).classify_code("a.h", strip_comments_and_strings(bad)))
        assert len(name_problems) == 6 and "[verb] a.h: " in "".join(name_problems) and any("materialGroupFor" in line for line in name_problems), name_problems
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

        code = strip_comments_and_strings("#define SW_SCENE_WATCH 1\nenum class Mode { Idle, Walk };\nusing Alias = int;\nstruct SceneWalkKey {};\n"
                         "void hoverMark( int outbChanged, const Foo& inoutListCrumb ) { float _walkSpeed = 1; const int kMaxCount = 2; }")
        declared = set(collect_declarations(code))
        for item in (("macro", "SW_SCENE_WATCH"), ("enumerator", "Walk"), ("alias", "Alias"), ("type", "SceneWalkKey"), ("function", "hoverMark"),
                     ("variable", "outbChanged"), ("variable", "inoutListCrumb"), ("member", "_walkSpeed"), ("constant", "kMaxCount")):
            assert item in declared, (item, declared)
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
        found = find_word_problems([(kind, name, "Scripts/lint/scene_key.py") for kind, name in collect_script_declarations("Scripts/lint/scene_key.py", script)]
                               + [("file", "SceneKey", "Scripts/lint/SceneKey.py"), ("file", "SceneKey", "cmake/SceneKey.cmake")], table_words | {"_words": {"a": ["max", "scene", "key", "hover", "mark"], "b": []}})
        assert set(found) == {"kSceneKey", "hoverScene", "SceneKey"} and "Scripts/lint/SceneKey.py" in found["SceneKey"], found   # PEP 8 꼴 — CMake 파일 이름은 보지 않는다
        found = find_word_problems([("file", "scene_key", "Scripts/verify/scene_key.py"), ("command", "scene-key", "Scripts/__main__.py")],
                               table_words | {"_words": {"a": ["scene", "key"], "b": []}, "_bannedNames": {"scene_key": "key_scene", "scene-key": "key-scene"}})
        assert set(found) == {"scene_key", "scene-key"} and "key_scene" in found["scene_key"], found   # 스크립트의 옛 이름
        found = find_word_problems([("function", "sw_scene_key", "cmake/a.cmake"), ("function", "sw_sceneKey", "cmake/a.cmake"), ("function", "scene_key", "Source/CMakeLists.txt")],
                               table_words | {"_words": {"a": ["sw", "scene", "key"], "b": []}})
        assert set(found) == {"sw_sceneKey", "scene_key"} and all("sw_snake_case" in hint for hint in found.values()), found   # CMake 함수 꼴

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
                                     ("AssetFootprint", "Source/Game/Framework/a.h", "Source/Editor/Common/a.h"),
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
        rows_now = [Row("term", "tierA", "a.py: x", "a.py", "Tier"), Row("term", "tierB", "a.py: y", "a.py", "Tier"), Row("word", "fooSpec", "b.h: z", "b.h", "spec")]
        baseline = Baseline("t.json", {"_comment": "t", "_files": {"a.py": {"term:Tier": 2}, "b.h": {"word:spec": 1}}})
        assert _compare_rows(rows_now, baseline, ["a.py", "b.h"], {}) == ([], [])
        over, lowered = _compare_rows([*rows_now, Row("term", "tierC", "a.py: w", "a.py", "Tier"), Row("verb", "drainX", "c.py: v", "c.py", "drain")], baseline, ["a.py", "b.h", "c.py"], {})
        assert {row.name for row in over} == {"tierA", "tierB", "tierC", "drainX"} and lowered == [], over   # 늘어난 종류는 그 종류 이름을 모두 보인다, 기준선 밖은 0
        over, lowered = _compare_rows(rows_now[:1], baseline, ["a.py", "b.h"], {})
        assert over == [] and len(lowered) == 2 and "term:Tier 2 -> 1" in lowered[0], lowered
        assert _compare_rows([Row("term", "tierA", "n.py: x", "n.py", "Tier")], Baseline("t.json", {"_comment": "t", "_files": {"o.py": {"term:Tier": 1}}}), ["n.py"], {"n.py": "o.py"}) == ([], [])   # 옮긴 파일은 옛 기준선을 잇는다

        concept_table = dict(table, _concepts={"Result": {"word": "Result", "synonyms": ["Verdict"]}, "GUID": {"word": "GUID", "synonyms": ["UUID"]}})
        assert NameTable(concept_table).find_concept_problems() == [f"{CONFIG_PATH}: _concepts 'GUID' 의 동의어 'UUID' 를 막는 줄이 없다 — _bannedTerms · _bannedPhrases · _scopedWords · _banned 의 하나에 올린다"]

        acronyms = {"ID", "JSON", "UV", "PSO", "UI"}
        assert find_bad_words("AssetId", acronyms) == ["Id"]
        assert find_bad_words("jsonText", acronyms) == []
        assert find_bad_words("JsonRoundTrip", acronyms) == ["Json"]
        assert find_bad_words("countMaterialPSOs", acronyms) == []
        assert find_bad_words("Uint32", acronyms) == []
        assert find_bad_words("Idle", acronyms) == []
        assert find_bad_words("_pUiSystem", acronyms) == ["Ui"]
        assert find_bad_words("gv_editorUiScale", acronyms) == []
        assert find_bad_words("kArrUv2", acronyms) == ["Uv2"]
