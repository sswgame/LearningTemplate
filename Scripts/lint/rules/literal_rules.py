"""
Scripts/lint/rules/literal_rules.py

숫자 · 매크로 수를 보는 규칙 — 매직 리터럴(`magic-literals`, 0 을 지킨다), 배포 분기 매크로(`dev-macros`, 기준선 래칫).
"""

from __future__ import annotations

import collections
import functools
import re
from dataclasses import dataclass
from typing import Mapping

from common.command_output import Problem
from common.cpp_text import BRACE
from common.project_constants import DEV_FOLDERS_FILE, ENGINE_CPP_SUFFIXES
from common.project_paths import CODE_ROOTS, SKIP_THIRD_PARTY, SOURCE_ROOT, is_test_path
from common.repo_index import LintScope, read_staged_renames
from generators.config_headers import is_dev_type_path, load_tables
from lint.lint_rule import Baseline, LintRule, SourceFile


# ------------------------------------------------------------------------------
# 숫자 리터럴 규칙. `Source` 의 C++ 에서 `-1` · 실수 · 두 자리 이상 정수 · 16진수를 모아 어디에 있는지(생성물 · 테스트 · 표 줄 · 리플렉션 메타 ·
# 이름 붙은 정의 · 형식 번호 · 일반 코드)로 나눈다. 정본 규칙은 `docs/agents/CppStyle.md Constants`.
#
# 리터럴 하나가 매직인지는 형식이 가르지 못한다(`0.5f` 는 절반이고 `0.35f` 는 튜닝이다). 그래서 일반 코드(`code` 장소)에서 흔한 수학 값이 아닌
# 리터럴을 줄마다 막는다 — 새 값에 이름을 붙이거나(`XxxInternal::k…`) 데이터(PROPERTY · 카탈로그)로 옮긴다.
# 기준선은 없다(사용자 결정 2026-12-28): 남은 1181 개를 0 으로 줄인 뒤 표를 지웠다. 파일마다의 허용 수를 두면 그 수만큼 다시 쌓인다.
# 잘못 세는 꼴은 표에 올리지 않고 아래 판정(장소 · 흔한 값)을 고치고 `--self-check` 사례를 더한다.
#
# 세지 않는 것(오탐 유형은 `--self-check` 가 고정한다): 테스트 · 생성물 · 리플렉션 메타 · 표 줄 · 이름 붙은 정의 · 형식 번호 · 컴파일 단언 · 등록 문장 장소,
# 흔한 수학 값(`COMMON_FLOAT` — 0 · 1 · 2 · 0.5), 모든 비트 마스크(`0xFF…`), 비트 이동 폭(`<< 16`), 뜻이 산술 · 운영체제 계약인 `-1`(방향 · 파일 기술자).
#
#     py -3 -m Scripts lint magic-literals --all              # 저장소 전체
#     py -3 -m Scripts lint magic-literals --self-check
# ------------------------------------------------------------------------------
MAGIC_LITERAL_ADVICE = "이름 붙은 상수(XxxInternal · 소유 타입)나 데이터(PROPERTY · 카탈로그)로 옮긴다"

# 단항 `-1`(뺄셈 `x - 1` 은 아니다): 앞이 여는 괄호 · 쉼표 · 대입 · 비교 · return · 삼항 · 중괄호 · 논리 연산(`&& -1 <= x`)이다.
MINUS_ONE = re.compile(r"(?:(?<=[(,=<>?:{\[])|(?<=&&)|(?<=\|\|)|(?<=return)|(?<=\breturn ))\s*-\s*1\b(?![.\deEfFxX'])")
# 셋째 갈래는 정수부 없는 실수(`.35f`) — 앞의 `.` 는 수의 일부라 앞 글자(낱말 · `.`)만 막는다
FLOAT = re.compile(r"(?<![\w.])\d+\.\d*(?:[eE][+-]?\d+)?[fF]?(?![\w.])|(?<![\w.])\d+[eE][+-]?\d+[fF]?(?![\w.])|(?<![\w.])\.\d+(?:[eE][+-]?\d+)?[fF]?(?![\w.])")
HEX = re.compile(r"(?<![\w.])0[xX][0-9A-Fa-f']+[uUlL]*(?![\w.])")
# 앞이 `\` 면 문자 상수의 탈출(`L'\0'` — strip_code 는 접두 붙은 문자 상수를 지우지 못한다)이라 수가 아니다.
INTEGER = re.compile(r"(?<![\w.'\\])\d[\d']+[uUlL]*(?![\w.'])")
DIGIT = re.compile(r"\d")
SHIFT_WIDTH = re.compile(r"(?:<<|>>)=?\s*$")
# 이름 뒤의 배열 차원(`kArrStep[] = {` · `kArrStep[4]{`)도 이름 붙은 정의다.
NAMED_DEFINITION = re.compile(r"\b(?:constexpr|const)\b[^=;()]*\bk[A-Z]\w*\s*(?:\[[^\]=;]*\]\s*)*(?:=|\{)")
FORMAT_NAME = re.compile(r"\bk\w*(?:Version|Magic|Tag|Revision)\b")
REFLECTION_META = re.compile(r"\b(?:PROPERTY|REFLECT|FUNCTION|ENUM|ENUMERATOR|EVENT)\s*\(")
# 컴파일 단언의 기대값(`static_assert( sizeof( PackHeader ) == 96, … )`)은 배치 · 범위를 못 박는 검사 값이다 — 단언 글과 함께 리터럴로 둔다(CppStyle.md Constants).
STATIC_ASSERT = re.compile(r"\bstatic_assert\s*\(")
# 형식 별칭(`using Table = NetMessageTable<…, NetMessageBodyDesc<struct NetSessionServerTickMessage, 0x00, …>>;`)은 별칭 이름과 줄의 이름표가 템플릿 인자의 뜻을 말한다.
TYPE_ALIAS = re.compile(r"^\s*using\s+\w+\s*=")
# 네임스페이스 범위의 매크로 문장(`SW_EDITOR_REGISTER( T, A, { "a", 300 } );` · `SW_GLOBAL_VARIABLE( int32, gv_x, 30, "…" );`)은 선언이다 — 함수 몸통
# 밖이라 실행문일 수 없고 첫 인자들이 이름을 준다. 등록 줄이 이름 · 순서 · 기본값을 한 줄에 적는 표의 행이다. 매크로 목록을 두지 않고 자리로 가른다(매크로를 더해도 고칠 곳이 없다).
# 매크로 없이 적은 등록자 객체(`static const EditorPreferencesAutoRegister<T> s_t{ "a", "A", 100, nullptr };`)도 같은 등록 줄이다.
SCOPE_REGISTRATION = re.compile(r"^\s*(?:SW_[A-Z0-9_]+\s*\(|static\s+const\s+\w*AutoRegister\b)")
NAMESPACE_HEAD = re.compile(r"\b(?:namespace|extern)\b[^;{}()=]*$")   # `extern "C"` 는 문자열이 지워져 `extern` 만 남는다
STATEMENT_BREAK = re.compile(r"[;{}]")
# 열거자에 적은 값(`ReliableOverflow = 10,`)은 와이어 · 저장 형식 번호다. 열거자 이름이 뜻을 말하고, 줄 순서에 묻히지 않게 일부러 적는다.
ENUMERATOR_VALUE = re.compile(r"^\s*[A-Z]\w*\s*=\s*(?:\d[\d']*|0[xX][0-9A-Fa-f']+)[uUlL]*\s*,?\s*$")
TABLE_ROW = re.compile(r"^\s*\{.*\}\s*,?\s*$")
# 칸의 기본값: 선언(`float32 _speed{ 3.5f };` · 배열 칸 `int32 _stats[kCount]{ 50, 50 };`)과 생성자 초기화 목록(`, _speed{ 3.5f }`). 튜닝 값의 정본 자리다
# (PROPERTY · 설정 · 카탈로그 칸 — CppStyle.md Constants "조절 값은 데이터다") — 칸 이름이 뜻을 말한다. 단 `-1` 은 '없음' 표지라 여기서도 센다.
FIELD_DEFAULT = re.compile(r"^\s*(?!return\b)(?:[\w:<>,\*&]+\s+)+_\w+\s*(?:\[[^\]]*\]\s*)*(?:\{[^;{}]*\}|=\s*[^;=]+)\s*;|^\s*[:,]\s*_\w+\s*[{(][^;]*[})]\s*,?\s*$")
# 에디터 자체 테스트의 파일 이름 꼴(docs/agents/NamingCpp.md `<대상>SelfTests.cpp`)이다. `Source` 아래에 있어도 입력값 · 기대값을 적는 테스트다.
SELF_TEST_SUFFIX = "SelfTests.cpp"
# 규칙이 세는 장소. 이름 붙은 정의 · 표 줄 · 형식 번호 · 칸 기본값 · 컴파일 단언 · 등록 문장은 이미 이름이나 표가 뜻을 말한다.
COUNTED_PLACE = "code"
# 스크립트가 짓는 C++ 데이터 표(이름 꼬리 `.generated.` 로 가르지 않는다 — 그 이름의 손 파일이 규칙을 비켜 간다). 생성기를 더하면 여기에 적는다.
GENERATED_DATA_FILES = frozenset({"Source/Engine/Rendering/Renderer/Lighting/LTCTableData.generated.inl"})   # Scripts/assets/make_ltc_table.py
# 흔한 수학 값 — 0 · 1 · 2 · 절반은 이름이 뜻을 더하지 않는다(`kHalf = 0.5f` 는 별칭이다). 0.25 · 10 · 100 은 넣지 않는다: 튜닝과 섞인다.
COMMON_FLOAT = frozenset({0.0, 1.0, 2.0, 0.5})
ALL_BITS_HEX = re.compile(r"0[xX](?:F|f)+[uUlL]*$")
# `-1` 줄의 뜻 — 위에서부터 처음 맞는 줄이 이긴다. 참이면 산술 · 외부 계약(운영체제 · C API, 부호 · 방향)이라 세지 않고, 거짓이면 표지라 센다.
MINUS_ONE_RULES: tuple[tuple[bool, re.Pattern[str]], ...] = (
    (True, re.compile(r"\b\w*(?:Fd|fd|FD|Descriptor)\w*\s*(?:\[\d\])?\s*(?:=|==|!=|\{)\s*-\s*1\b|MultiByteToWideChar|WideCharToMultiByte")),   # os-contract
    (False, re.compile(r"\bk[A-Z]\w*\s*(?:=|\{)\s*-\s*1\b")),   # named-sentinel
    (False, re.compile(r"\w*(?:Max|Limit|Cap|Stock|Quota|Budget|Remaining|Uses|Charges)\w*\s*(?:=|==|!=|\{|\()\s*-\s*1\b|-\s*1\b.*//.*(?:무제한|무한|제한 없|끝낼 때까지|unlimited|infinite)", re.I)),   # unlimited
    (False, re.compile(r"\w*(?:Price|Default|Override|Fallback|Inherit)\w*\s*(?:=|==|!=|\{|\()\s*-\s*1\b", re.I)),   # use-default
    (False, re.compile(r"-\s*1\b.*//.*(?:없음|없으면|없다|아니|none|not found)", re.I)),   # index-sentinel
    (False, re.compile(r"\w*(?:Index|ID|Id|Slot|Handle|Cursor|Selected|Found|Hovered|Active|Current|Target|Node|Row|Column|Entry|Pos)\w*\s*(?:=|==|!=|\{)\s*-\s*1\b|\(\s*-\s*1\s*\)\s*;")),   # index-sentinel
    (False, re.compile(r"\w*(?:Last|First|Prev|Previous|Next|Nanoseconds|Seconds|Milliseconds|Time|Hour|Day|Frame|Tick|Round|Code|Number)\w*\s*(?:=|==|!=|\{)\s*-\s*1\b")),   # not-yet-known
    (True, re.compile(r"\?\s*1\s*:\s*-\s*1\b|\?\s*-\s*1\s*:\s*[01]\b|-\s*1\s*:\s*[01]\b|\bclamp\s*\([^;]*-\s*1\s*,\s*1\b|nextInt\s*\(\s*-\s*1\b")),   # direction
    (False, re.compile(r"\breturn\s+-\s*1\s*;|\?[^;]*:\s*-\s*1\b")),   # not-found-return
    # 끝 갈래는 변화량 구조체의 칸(`decision._selfDelta._incomingCount = -1;`) — 이름의 `Delta` 가 증감임을 말한다
    (True, re.compile(r"\b(?:Vec\d|Vector\d|Point\d?|[Dd]irection|[Aa]xis|[Ss]ign|[Ss]cale|[Ss]tep|[Dd]elta|[Oo]ffset|dir)\w*(?:\s+\w+)?\s*[({=][^;]*-\s*1\b|\*\s*-\s*1\b"
                      r"|\w*Delta\w*(?:(?:\.|->)\w+)+\s*=\s*-\s*1\b")),   # direction
)


@dataclass(frozen=True)
class LiteralRow:
    """리터럴 하나입니다."""

    line: int      # 1 부터 세는 줄 번호
    category: str      # minus-one · float · hex · integer
    value: str
    place: str     # generated · test · reflection-meta · static-assert · named-definition · registration · format · table-row · field-default · code
    common: bool   # 흔한 수학 값 · 모든 비트 마스크 · 비트 이동 폭 · 산술 `-1` — 세지 않는다

    @property
    def counted(self) -> bool:
        if self.common:
            return False
        return self.place == COUNTED_PLACE or (self.place == "field-default" and self.category == "minus-one")


def _find_statement_place(line: str, b_namespace_scope: bool = False) -> str | None:
    """
    문장 머리가 제 값의 이름 · 뜻을 말하는 문장의 장소입니다(아니면 None). 문장이 여러 줄이면 닫힐 때까지 그 장소가 이어진다 —
    줄마다 따로 보던 때는 이름 붙은 표의 둘째 줄 · 여러 줄 `PROPERTY` 의 뒷줄 · 여러 줄 `static_assert` 가 일반 코드로 세였다.
    @p b_namespace_scope 는 줄이 함수 · 클래스 몸통 밖에서 시작한다는 뜻이다(`SCOPE_REGISTRATION`).
    """
    if REFLECTION_META.search(line) is not None:
        return "reflection-meta"
    if STATIC_ASSERT.search(line) is not None:
        return "static-assert"
    if NAMED_DEFINITION.search(line) is not None or TYPE_ALIAS.match(line) is not None:
        return "named-definition"
    if b_namespace_scope and SCOPE_REGISTRATION.match(line) is not None:
        return "registration"
    return None


def _classify_place(relative: str, line: str, in_call: bool = False, statement_place: str | None = None) -> str:
    """
    리터럴이 놓인 장소입니다. 생성물 · 테스트가 가장 먼저(줄 모양과 무관하게 옮기지 않는다).
    @p in_call 은 줄이 아직 닫히지 않은 괄호 안(여러 줄에 걸친 호출 인자)에서 시작한다는 뜻이다. 그 안의 `{ … },` 줄은 이름 붙은 표의 행이 아니라
    호출에 넘기는 중괄호 목록이라 일반 코드로 센다(`beginHeaderTable( "##id", { { "Weight", flags, 0.6f }, … } )` 의 0.6f 가 빠져 기준선이 거짓으로 줄었다).
    @p statement_place 는 이 줄이 든 문장의 장소다(`_find_statement_place` — 없으면 이 줄만 보고 찾는다).
    """
    if ".gen." in relative or "/Generated/" in relative or relative in GENERATED_DATA_FILES:
        return "generated"
    if is_test_path(relative) or relative.endswith(SELF_TEST_SUFFIX):
        return "test"
    statement_place = statement_place or _find_statement_place(line)
    if statement_place is not None:
        return statement_place
    if FORMAT_NAME.search(line) is not None or ENUMERATOR_VALUE.match(line) is not None:
        return "format"
    if TABLE_ROW.match(line) is not None:
        return "code" if in_call else "table-row"
    if FIELD_DEFAULT.match(line) is not None:
        return "field-default"
    return "code"


def _is_arithmetic_minus_one(line: str) -> bool:
    """`-1` 한 줄이 산술 · 외부 계약인가(맞는 줄이 없으면 표지로 센다)."""
    return next((is_arithmetic for is_arithmetic, pattern in MINUS_ONE_RULES if pattern.search(line) is not None), False)


def _is_common_float(value: str) -> bool:
    try:
        return float(value.rstrip("fF")) in COMMON_FLOAT
    except ValueError:
        return False


def _find_literals(file: SourceFile) -> list[LiteralRow]:
    """파일 하나의 리터럴을 모읍니다. 주석 · 문자열 · 전처리 줄은 보지 않는다."""
    list_row: list[LiteralRow] = []
    paren_depth = 0                  # 앞 줄까지 열린 괄호 수 — 주석 · 문자열은 file.code 가 지웠다
    held: str | None = None          # 앞 줄이 열어 둔 문장의 장소(`_find_statement_place`)
    held_depth = 0                   # 그 문장이 연 괄호 · 중괄호 수
    list_scope: list[bool] = []      # 열린 중괄호마다 네임스페이스 것인가 — 모두 참이면 함수 · 클래스 몸통 밖이다
    previous = ""                    # 바로 앞의 빈 줄 아닌 줄(`namespace sw` 다음 줄의 `{`)
    for index, line in enumerate(file.code.split("\n")):
        in_call = paren_depth > 0 and held is None
        if held is None:
            held = _find_statement_place(line, paren_depth == 0 and all(list_scope))
            held_depth = 0
        statement_place = held
        opened = line.count("(") - line.count(")")
        paren_depth = max(0, paren_depth + opened)
        for match in BRACE.finditer(line):
            if match.group() == "}":
                del list_scope[-1:]
                continue
            head = STATEMENT_BREAK.split(line[: match.start()])[-1]
            list_scope.append(NAMESPACE_HEAD.search(head if head.strip() else previous) is not None)
        if line.strip():
            previous = line
        if held is not None:
            held_depth = max(0, held_depth + opened + line.count("{") - line.count("}"))
            if held_depth == 0 and (held != "named-definition" or ";" in line):   # 이름 붙은 정의는 `=` 뒤에서 줄이 바뀌어도 `;` 까지다
                held = None
        if DIGIT.search(line) is None:   # 글자마다 isdigit 을 묻던 것이 이 규칙 시간의 6 할이었다 — 줄을 고르는 패턴은 모두 `\d` 를 요구한다
            continue
        place = _classify_place(file.path, line, in_call, statement_place)

        def add_row(category: str, value: str, common: bool) -> None:
            list_row.append(LiteralRow(index + 1, category, value, place, common))

        for _ in MINUS_ONE.finditer(line):
            add_row("minus-one", "-1", _is_arithmetic_minus_one(file.lines[index]))   # 뜻은 주석까지 본다(`// 무제한`)
        masked = MINUS_ONE.sub(lambda match: " " * len(match.group(0)), line)
        for match in FLOAT.finditer(masked):
            add_row("float", match.group(0), _is_common_float(match.group(0)))
        masked = FLOAT.sub(lambda match: " " * len(match.group(0)), masked)
        for match in HEX.finditer(masked):
            add_row("hex", match.group(0), ALL_BITS_HEX.match(match.group(0)) is not None)
        masked = HEX.sub(lambda match: " " * len(match.group(0)), masked)
        for match in INTEGER.finditer(masked):
            add_row("integer", match.group(0), SHIFT_WIDTH.search(masked[: match.start()]) is not None)
    return list_row


# --- 규칙 ------------------------------------------------------------------------------------------

def _list_magic_literals(file: SourceFile) -> list[tuple[int, str, str]]:
    """이름 없이 일반 코드에 놓인 리터럴의 (줄 번호, 종류, 값)."""
    return [(row.line, row.category, row.value) for row in _find_literals(file) if row.counted]


class MagicLiteralsRule(LintRule):
    id = "magic-literals"
    group = "모양"
    blocks = "일반 코드의 이름 없는 숫자 리터럴"
    why_not_type = "리터럴이 매직인지는 형식이 가르지 못한다"
    caches_inspect = True

    roots = CODE_ROOTS
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> list[tuple[int, str, str]]:
        return _list_magic_literals(file)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str, str]]]) -> list[Problem]:
        """리터럴마다 한 줄이다. 허용 수가 없어 하나도 통과하지 못한다."""
        return [Problem(f"[{category}] {value} — {MAGIC_LITERAL_ADVICE}", path, line)
                for path in scope.list_file if self.selects(path) for line, category, value in found.get(path, ())]

    def self_check(self) -> None:
        arr_case: tuple[tuple[str, bool], ...] = (
            ("static constexpr int32 kNoTeam = -1;", False),
            ("int32 _stock{ -1 }; // 무제한", False),
            ("int64 _priceOverride = -1;", False),
            ("int32 selectedIndex = -1;", False),
            ("    return -1;", False),
            ("const Vec3 down( 0.0f, -1, 0.0f );", True),
            ("int32 fileDescriptor{ -1 };", True),
            ("int32 _lastLogHour{ -1 };", False),
            ("return found ? index : -1;", False),
            ("pushEvent( Type::Sidestep, player, -1 );", False),
            ("foo( a, -1 );", False),
        )
        for line, expected in arr_case:
            assert _is_arithmetic_minus_one(line) == expected, f"'{line}' -> arithmetic should be {expected}"
        list_row = _find_literals(SourceFile("Source/Sample.cpp", "int32 last = size - 1;\nint32 none = -1; // -1 in a comment\nfloat32 half = 0.5f;\nuint32 mask = 0xFF;\n"))
        assert [row.category for row in list_row] == ["minus-one", "float", "hex"], "subtraction and comments are not literals"
        assert _classify_place("Test/Unit/Engine/Foo/TestFoo.cpp", "x = 42;") == "test", "tests are their own place"
        assert _classify_place("Source/Game/Kits/Admin/Editor/AdminToolSelfTests.cpp", "x = 42;") == "test", "an editor self test is a test wherever it lives"
        assert _classify_place("Source/Game/Kits/Admin/Editor/AdminToolPanel.cpp", "x = 42;") == "code", "only the self-test file name is a test"
        assert _classify_place("Source/Engine/Foo.cpp", "PROPERTY( Min = 10 )") == "reflection-meta", "reflection metadata is its own place"
        assert _classify_place("Source/Engine/Foo.cpp", "SW_EDITOR_REGISTER( T, A, { kID, 300 } );") == "code", "a macro statement is a registration only at namespace scope"

        assert _list_magic_literals(SourceFile("Source/Sample.cpp", "int32 a = 0;\nx = speed * 0.35f;\n")) == [(2, "float", "0.35f")], "a counted literal carries its line"

        # 세지 않는 오탐 유형 — 하나씩 고정한다.
        def counted_values(code: str) -> list[str]:
            return [row.value for row in _find_literals(SourceFile("Source/Sample.cpp", code)) if row.counted]

        assert counted_values("x = 0.0f + 1.0 * 2.0f - 0.5f;") == [], "common math floats (0 · 1 · 2 · 0.5) are not counted"
        assert counted_values("x = speed * 0.35f;") == ["0.35f"], "a tuning float is counted"
        assert counted_values("x = speed * .35f + .5f;") == [".35f"], "정수부 없는 실수도 센다(0.5 꼴은 흔한 값이라 빠진다)"
        assert counted_values("m = v & 0xFFFFFFFFu; n = w & 0xFF;") == [], "all-bits masks are not counted"
        assert counted_values("m = v & 0x7F;") == ["0x7F"], "a partial mask is counted"
        assert counted_values("x = ( a << 16 ) | ( b >> 24 ); y <<= 8;") == [], "shift widths are not counted"
        assert counted_values("x = a * 16;") == ["16"], "a multiplier is counted"
        assert counted_values("if ( *p == L'\\0' ) {}") == [], "an escaped char literal is not a number"
        assert counted_values("const Vec3 down( 0.0f, -1, 0.0f );") == [], "direction -1 is arithmetic"
        assert counted_values("static constexpr float32 kSpeed = 3.5f;") == [], "a named definition is not counted"
        assert counted_values("static constexpr float64 kArrStep[] = { 1.0, 15.0, 30.0 };") == [], "a named array definition is not counted"
        assert counted_values("static constexpr float64 kArrStep[3]{ 1.0, 15.0, 30.0 };") == [], "a sized named array definition is not counted"
        assert counted_values("    { 3.5f, 12, 0x10 },") == [], "an initializer table row is not counted"
        assert counted_values("static constexpr Row kArrRow[] = {\n    { 3.5f, 12 },\n};") == [], "a row of a named table is not counted"
        assert counted_values("beginTable( \"##t\",\n    { { \"Weight\", 0, 0.6f },\n      { \"Name\" } },\n    flags );") == ["0.6f"], "a braced list passed to a call is code"
        assert counted_values("foo( a );\n    { 3.5f, 12 },") == [], "a closed call does not leak into the next line"
        assert counted_values("constexpr auto kArrRow = EnumArray<Type, Row>::makeKeyed( {\n    { Type::A, 3.5f },\n} );") == [], "a row of a named table built by a call is not counted"
        assert counted_values("int32 _target = -1;") == ["-1"], "an index sentinel -1 is counted"
        assert counted_values("io.check( 0 <= a && -1 <= b );") == ["-1"], "-1 after a logical operator is unary"
        assert counted_values("        float32 _walkSpeed{ 3.5f }; ///< 걷기 속도") == [], "a field default is the tuning value's home"
        assert counted_values("        , _walkSpeed{ 3.5f }") == [], "a constructor initializer is the PROPERTY default's home"
        assert counted_values("        int32 _target{ -1 };") == ["-1"], "a -1 field default is still a sentinel"
        assert counted_values("        int32 _arrBaseStat[kStatCount]{ 50, 50, 50 };") == [], "an array field default is a field default"
        assert counted_values("        Duration _arrTime[kTierCount]{ Duration::fromSeconds( 0.6 ), Duration::fromSeconds( 1.3 ) };") == [], "an array field default may call a unit constructor"
        assert counted_values("        arrStat[kStatCount] = 50;") == ["50"], "assigning an array element is code"
        assert counted_values("decision._selfDelta._incomingCount = -1;") == [], "a field of a delta struct is arithmetic"
        assert counted_values("decision._incomingCount = -1;") == ["-1"], "a plain field set to -1 is a sentinel"
        assert counted_values("        pilot._heat = 3.5f;") == ["3.5f"], "assigning a member in a body is code"
        assert counted_values("        return _speed = 3.5f;") == ["3.5f"], "return is not a type"
        assert counted_values("return a < b ? -1 : 1;") == [], "a sign ternary is arithmetic"
        assert counted_values("        ReliableOverflow = 10, ///< 넘쳤다") == [], "an enumerator's wire value is a format number"
        assert counted_values("        x = 10;") == ["10"], "assigning a local is code, not an enumerator"
        assert counted_values("static constexpr uint32 kArrUpper[] = { 0x00C5, 0x0181,\n    0x0220, 0x01FE };\nx = 0x10;") == ["0x10"], "a wrapped line of a named table is that table"
        assert counted_values("static const GUID kSubFormat = {\n    0x00000003,\n    0x0010,\n    { 0x80, 0x00 } };") == [], "member lines of a named aggregate are that definition"
        assert counted_values("static constexpr float32 kSpeed =\n    3.5f;\nx = 3.5f;") == ["3.5f"], "a named definition runs to its semicolon"
        assert counted_values("    PROPERTY( Min = 0.0,\n              Max = 32767.0 )\n    float32 _order{ 3.5f };") == [], "a wrapped PROPERTY is reflection metadata"
        assert counted_values("    Heavy ENUMERATOR( Data = { 3.5f,\n              12 } ),") == [], "an enumerator's Data is declared next to its name"
        assert counted_values("static_assert( sizeof( PackHeader ) == 96, \"text\" );") == [], "a static_assert pins a layout value"
        assert counted_values("static_assert( kSlotA == kSlot0 + 10 &&\n               kSlotB == kSlot0 + 11,\n               \"text\" );\nx = 11;") == ["11"], "a wrapped static_assert ends at its parenthesis"
        assert counted_values("using Table = NetMessageTable<kRange,\n    NetMessageBodyDesc<struct TickMessage, 0x0E, NetChannelType::Unreliable, Body>>;") == [], "a type alias names its template arguments"
        assert counted_values("namespace sw\n{\n    namespace\n    {\n        SW_EDITOR_REGISTER( T, EditorAboutPopup, { kID, 9500 } );\n    }\n}") == [], "a namespace-scope macro statement is a registration"
        assert counted_values("namespace sw\n{\n    static const FooAutoRegister<Bar> s_bar{ kID, 300 };\n}") == [], "a namespace-scope registrar object is a registration"
        assert counted_values("void f()\n{\n    static const FooAutoRegister<Bar> s_bar{ kID, 300 };\n}") == ["300"], "a registrar object in a function body is not a registration"
        assert counted_values("SW_GLOBAL_VARIABLE_RANGE( int32, gv_holdFrames, 120,\n                          \"text\", 0, 100 );\nvoid f()\n{\n    g( 120 );\n}") == ["120"], \
            "a global variable macro names its default, and the registration ends at its parenthesis"
        assert counted_values("namespace sw\n{\n    void f()\n    {\n        SW_ASSERT( count < 16 );\n    }\n    SW_EDITOR_REGISTER( T, A, { kID, 300 } );\n}") == ["16"], \
            "a macro call in a function body is code, and the scope closes with the body"
        assert counted_values("namespace sw\n{\n    struct A\n    {\n        SW_SLOT( 16 );\n    };\n}") == ["16"], "a macro in a class body is not a registration"
        assert counted_values("extern \"C\"\n{\n    SW_EXPORT_TABLE( kTable, 64 );\n}") == [], "an extern block is namespace scope"
        assert counted_values("list.forEach( [&]( Item& item )\n{\n    static constexpr float32 kSpeed = 3.5f;\n    item._heat = 4.5f;\n} );") == ["4.5f"], \
            "a named definition inside a lambda argument is still named"


# ------------------------------------------------------------------------------
# 배포 분기 래칫. Dev · Editor 종류 밖(런타임 모듈) C++ 에서 배포 구성으로 갈리는 자리를 파일마다 종류별로 센다.
# - `if-shipping`: `SW_SHIPPING` 을 묻는 전처리 조건 줄(`#if defined( SW_SHIPPING )` · `#if !defined( SW_SHIPPING )` · `#ifdef` · `#ifndef` · `#elif`)
# - `k-shipping`: 코드의 `build::kShipping`
# - `dev-only-function`: 코드의 `SW_DEV_ONLY_FUNCTION`(정의하는 `#define` 줄은 세지 않는다)
#
# 개발 기능은 매크로로 배포에서 접지 않고 배포에 들지 않는 Dev 모듈(DevTools · GameFrameworkDev, 표의 `Dev/` 폴더)로 옮긴다(docs/agents/CppStyle.md "Build configuration switches").
# 옮기기 전까지 수가 기준선(`Scripts/lint/tables/DevMacrosBaseline.json`)보다 늘면 커밋이 멈추고, 줄면 `--ratchet` 으로 낮춘다(`Baseline` 형식).
# `#if SW_DO_CHECKS` 와 `SW_PROFILE_*` 는 세지 않는다. 핫 경로에서 지우는 검사 · 계측이라 매크로로 남긴다(언리얼 `DO_CHECK` · `STATS` 자리).
#
# Dev · Editor 종류 판정은 `Config/Build/DevFolders.json` 하나를 읽는다(배포가 짓지 않는 자리와 같은 표). 경로를 여기 다시 적지 않는다.
#
#     py -3 -m Scripts lint dev-macros                    # 래칫 검사
#     py -3 -m Scripts lint dev-macros --ratchet          # 줄어든 파일의 기준선을 낮춘다
#     py -3 -m Scripts lint dev-macros --self-check
# ------------------------------------------------------------------------------
DEV_MACRO_GROWN_ADVICE = "개발 기능은 Dev 모듈(DevTools · GameFrameworkDev)이나 DevFolders.json 의 `Dev/` 폴더로 옮긴다. 핫 경로 검사는 SW_DO_CHECKS 로 둔다"
DEV_MACRO_TYPES = ("if-shipping", "k-shipping", "dev-only-function")

IF_SHIPPING = re.compile(r"^[ \t]*#[ \t]*(?:if|ifdef|ifndef|elif)\b[^\n]*\bSW_SHIPPING\b", re.M)
CODE_PATTERNS = (("k-shipping", re.compile(r"\bkShipping\b")), ("dev-only-function", re.compile(r"\bSW_DEV_ONLY_FUNCTION\b")))


def _count_dev_macro_types(file: SourceFile) -> dict[str, int]:
    """세는 종류별 수(0 인 종류는 적지 않는다)."""
    counter: collections.Counter[str] = collections.Counter()
    counter["if-shipping"] = len(IF_SHIPPING.findall(file.code_with_macros))
    for category, pattern in CODE_PATTERNS:
        counter[category] = len(pattern.findall(file.code))
    return {category: counter[category] for category in DEV_MACRO_TYPES if counter[category] > 0}


class DevMacrosRule(LintRule):
    id = "dev-macros"
    group = "래칫"
    blocks = "런타임 모듈(Dev · Editor 밖)의 배포 분기(SW_SHIPPING · kShipping · SW_DEV_ONLY_FUNCTION)가 파일마다 늘어남"
    why_not_type = "같은 DLL 안의 배포 분기는 형식이 가르지 못한다. Dev 모듈로 옮기는 동안 늘지 않게만 막는다"
    tables = ("Baseline",)
    inputs = (DEV_FOLDERS_FILE,)
    caches_inspect = True
    baseline_comment = ("배포 분기 래칫 기준선(Scripts/lint/rules/literal_rules.py). 런타임 모듈 파일마다 SW_SHIPPING 조건 줄 · kShipping · SW_DEV_ONLY_FUNCTION 수다. "
                        "늘면 커밋이 멈추고, 줄면 `py -3 -m Scripts lint dev-macros --ratchet` 으로 낮춘다. 손으로 올리지 않는다.")

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    @functools.cached_property
    def dev_tables(self) -> dict[str, list[str]]:
        return load_tables(self.root)

    def selects(self, path: str) -> bool:
        return super().selects(path) and not is_dev_type_path(path, self.dev_tables)

    def inspect(self, file: SourceFile) -> dict[str, int]:
        return _count_dev_macro_types(file)

    def evaluate(self, scope: LintScope, found: Mapping[str, dict[str, int]]) -> list[Problem]:
        """늘면 옮기기를, 줄면 기준선 낮추기를 요구한다. 저장소 전체일 때는 고르지 않는 파일(지웠거나 Dev 로 옮긴 파일)의 기준선 줄도 낸다."""
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = baseline.compare(found, list_path, read_staged_renames(self.root, scope), DEV_MACRO_TYPES, lambda _: DEV_MACRO_GROWN_ADVICE, self.id) if list_path else []
        return list_problem + (baseline.list_missing(set(list_path)) if scope.whole_repo else [])

    def self_check(self) -> None:
        tables = {"_devModuleRoots": ["Dev/Tools/", "Dev/Game/"], "_devFolderAllowed": ["Engine/World/Scene/Dev/", "Game/Samples/"],
                  "_editorFolderAllowed": ["Game/Framework/Kits/"]}
        for path, expected in (("Source/Dev/Tools/A.cpp", True), ("Source/Dev/Game/B.h", True), ("Source/Engine/World/Scene/Dev/C.cpp", True),
                               ("Source/Engine/World/Scene/Scene.cpp", False), ("Source/Game/Samples/Hub/Client/Dev/D.cpp", True), ("Source/Game/Samples/Hub/E.cpp", False),
                               ("Source/Game/Framework/Kits/Feature/X/Editor/F.cpp", True), ("Source/Game/Framework/Kits/Feature/X/G.cpp", False),
                               ("Source/Game/Framework/Runtime/Editor/H.cpp", False), ("Source/Engine/DevToolsLike.cpp", False)):
            assert is_dev_type_path(path, tables) == expected, f"{path}: dev type should be {expected}"
        text = ("#if !defined( SW_SHIPPING )\n#  ifdef SW_SHIPPING\n#elif defined( SW_DEBUG ) && !defined( SW_SHIPPING )\n#if defined( SW_SHIPPING_BUILD )\n"
                "#if SW_DO_CHECKS\n// #if defined( SW_SHIPPING )\nif constexpr ( build::kShipping ) {}\nconst char* p = \"kShipping\";\n"
                "#define SW_DEV_ONLY_FUNCTION [[maybe_unused]]\nSW_DEV_ONLY_FUNCTION void f();\n")
        assert _count_dev_macro_types(SourceFile("Source/Engine/A.cpp", text)) == {"if-shipping": 3, "k-shipping": 1, "dev-only-function": 1}, \
            "only shipping conditions and code uses count (not comments, strings, other macros or the #define)"
