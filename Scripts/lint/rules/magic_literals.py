"""
Scripts/lint/rules/magic_literals.py

숫자 리터럴 래칫. `Source` 의 C++ 에서 `-1` · 실수 · 두 자리 이상 정수 · 16진수를 모아 어디에 있는지(생성물 · 테스트 · 표 줄 · 리플렉션 메타 ·
이름 붙은 정의 · 형식 번호 · 일반 코드)로 나눈다. 정본 규칙은 `docs/agents/CppStyle.md Constants`.

왜 래칫인가. 리터럴 하나가 매직인지는 형식이 가르지 못한다(`0.5f` 는 절반이고 `0.35f` 는 튜닝이다). 그래서 모든 줄을 막지 않고, 일반 코드
(`code` 장소)에서 흔한 수학 값이 아닌 리터럴의 파일마다 종류별 수를 기준선(`Config/Rules/Lint/MagicLiteralsBaseline.json`)에 두고:
- 수가 기준선보다 늘면 커밋이 멈춘다 — 새 값에 이름을 붙이거나(`XxxInternal::k…`) 데이터(PROPERTY · 카탈로그)로 옮긴다.
- 수가 줄면 기준선도 같이 낮춰야 커밋이 선다(`--ratchet` 이 낮추기만 한다) — 옮긴 자리에 다시 리터럴이 들어오지 못한다.
- 기준선을 올리는 길은 `--accept <파일…>` 하나다(통합에서 합친 브랜치가 규칙 전 코드를 가져올 때). diff 에 그대로 보인다.

세지 않는 것(오탐 유형은 `--self-check` 가 고정한다): 테스트 · 생성물 · 리플렉션 메타 · 표 줄 · 이름 붙은 정의 · 형식 번호 장소, 흔한 수학 값
(`COMMON_FLOAT` — 0 · 1 · 2 · 0.5), 모든 비트 마스크(`0xFF…`), 비트 이동 폭(`<< 16`), 뜻이 산술 · 운영체제 계약인 `-1`(방향 · 파일 기술자).

    py -3 -m Scripts lint magic-literals                    # 래칫 검사(저장소 전체)
    py -3 -m Scripts lint magic-literals --ratchet          # 줄어든 파일의 기준선을 낮춘다(올리지 않는다)
    py -3 -m Scripts lint magic-literals --accept <파일…>   # 그 파일의 기준선을 지금 수로(올리는 유일한 길)
    py -3 -m Scripts lint magic-literals --self-check
"""

from __future__ import annotations

import collections
import re
from dataclasses import dataclass
from typing import Mapping

from common.project_paths import CODE_ROOTS, is_test_path
from common.project_constants import ENGINE_CPP_SUFFIXES
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, read_staged_renames
from lint.rule_tables import Baseline


GROWN_ADVICE = "이름 붙은 상수(XxxInternal · 소유 타입)나 데이터(PROPERTY · 카탈로그)로 옮긴다"
RATCHET_COMMAND = "py -3 -m Scripts lint magic-literals --ratchet"
KINDS = ("minus-one", "float", "integer", "hex")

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
REFLECTION_META = re.compile(r"\b(?:PROPERTY|REFLECT|FUNCTION|ENUM|EVENT)\s*\(")
# 열거자에 적은 값(`ReliableOverflow = 10,`)은 와이어 · 저장 형식 번호다. 열거자 이름이 뜻을 말하고, 줄 순서에 묻히지 않게 일부러 적는다.
ENUMERATOR_VALUE = re.compile(r"^\s*[A-Z]\w*\s*=\s*(?:\d[\d']*|0[xX][0-9A-Fa-f']+)[uUlL]*\s*,?\s*$")
TABLE_ROW = re.compile(r"^\s*\{.*\}\s*,?\s*$")
# 칸의 기본값: 선언(`float32 _speed{ 3.5f };`)과 생성자 초기화 목록(`, _speed{ 3.5f }`). 튜닝 값의 정본 자리다(PROPERTY · 설정 · 카탈로그 칸 —
# CppStyle.md Constants "Tuning values are data") — 칸 이름이 뜻을 말한다. 단 `-1` 은 '없음' 표지라 여기서도 센다.
FIELD_DEFAULT = re.compile(r"^\s*(?!return\b)(?:[\w:<>,\*&]+\s+)+_\w+\s*(?:\{[^;{}]*\}|=\s*[^;=]+)\s*;|^\s*[:,]\s*_\w+\s*[{(][^;]*[})]\s*,?\s*$")
# 래칫이 세는 장소. 이름 붙은 정의 · 표 줄 · 형식 번호 · 칸 기본값은 이미 이름이나 표가 뜻을 말한다.
COUNTED_PLACE = "code"
# 스크립트가 짓는 C++ 데이터 표(이름 꼬리 `.generated.` 로 가르지 않는다 — 그 이름의 손 파일이 래칫을 비켜 간다). 생성기를 더하면 여기에 적는다.
GENERATED_DATA_FILES = frozenset({"Source/Engine/Renderer/Lighting/LTCTableData.generated.inl"})   # Scripts/content_baking/make_ltc_table.py
# 흔한 수학 값 — 0 · 1 · 2 · 절반은 이름이 뜻을 더하지 않는다(`kHalf = 0.5f` 는 별칭이다). 0.25 · 10 · 100 은 넣지 않는다: 튜닝과 섞인다.
COMMON_FLOAT = frozenset({0.0, 1.0, 2.0, 0.5})
ALL_BITS_HEX = re.compile(r"0[xX](?:F|f)+[uUlL]*$")
# `-1` 줄의 뜻 — 위에서부터 처음 맞는 줄이 이긴다. 참이면 산술 · 외부 계약(운영체제 · C API, 부호 · 방향)이라 래칫이 세지 않고, 거짓이면 표지라 센다.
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
    (True, re.compile(r"\b(?:Vec\d|Vector\d|Point\d?|[Dd]irection|[Aa]xis|[Ss]ign|[Ss]cale|[Ss]tep|[Dd]elta|[Oo]ffset|dir)\w*(?:\s+\w+)?\s*[({=][^;]*-\s*1\b|\*\s*-\s*1\b")),   # direction
)


@dataclass(frozen=True)
class LiteralRow:
    """리터럴 하나입니다."""

    kind: str      # minus-one · float · hex · integer
    value: str
    place: str     # generated · test · reflection-meta · format · named-definition · table-row · field-default · code
    common: bool   # 흔한 수학 값 · 모든 비트 마스크 · 비트 이동 폭 · 산술 `-1` — 래칫이 세지 않는다

    @property
    def counted(self) -> bool:
        if self.common:
            return False
        return self.place == COUNTED_PLACE or (self.place == "field-default" and self.kind == "minus-one")


def classify_place(relative: str, line: str, in_call: bool = False) -> str:
    """
    리터럴이 놓인 장소입니다. 생성물 · 테스트가 가장 먼저(줄 모양과 무관하게 옮기지 않는다).
    @p in_call 은 줄이 아직 닫히지 않은 괄호 안(여러 줄에 걸친 호출 인자)에서 시작한다는 뜻이다. 그 안의 `{ … },` 줄은 이름 붙은 표의 행이 아니라
    호출에 넘기는 중괄호 목록이라 일반 코드로 센다(`beginHeaderTable( "##id", { { "Weight", flags, 0.6f }, … } )` 의 0.6f 가 빠져 기준선이 거짓으로 줄었다).
    """
    if ".gen." in relative or "/Generated/" in relative or relative in GENERATED_DATA_FILES:
        return "generated"
    if is_test_path(relative):
        return "test"
    if REFLECTION_META.search(line) is not None:
        return "reflection-meta"
    if FORMAT_NAME.search(line) is not None or ENUMERATOR_VALUE.match(line) is not None:
        return "format"
    if NAMED_DEFINITION.search(line) is not None:
        return "named-definition"
    if TABLE_ROW.match(line) is not None:
        return "code" if in_call else "table-row"
    if FIELD_DEFAULT.match(line) is not None:
        return "field-default"
    return "code"


def is_arithmetic_minus_one(line: str) -> bool:
    """`-1` 한 줄이 산술 · 외부 계약인가(맞는 줄이 없으면 표지로 센다)."""
    return next((is_arithmetic for is_arithmetic, pattern in MINUS_ONE_RULES if pattern.search(line) is not None), False)


def is_common_float(value: str) -> bool:
    try:
        return float(value.rstrip("fF")) in COMMON_FLOAT
    except ValueError:
        return False


def find_literals(file: SourceFile) -> list[LiteralRow]:
    """파일 하나의 리터럴을 모읍니다. 주석 · 문자열 · 전처리 줄은 보지 않는다."""
    list_row: list[LiteralRow] = []
    paren_depth = 0       # 앞 줄까지 열린 괄호 수 — 주석 · 문자열은 file.code 가 지웠다
    b_named_call = False  # 열린 괄호가 이름 붙은 정의의 것이다(`constexpr auto kArrRow = makeKeyedEnumTable<…>( {` — 행이 그 표의 행이다)
    for index, line in enumerate(file.code.split("\n")):
        in_call = paren_depth > 0 and not b_named_call
        if paren_depth == 0:
            b_named_call = NAMED_DEFINITION.search(line) is not None
        paren_depth = max(0, paren_depth + line.count("(") - line.count(")"))
        b_named_call = b_named_call and paren_depth > 0
        if DIGIT.search(line) is None:   # 글자마다 isdigit 을 묻던 것이 이 규칙 시간의 6 할이었다 — 줄을 고르는 패턴은 모두 `\d` 를 요구한다
            continue
        place = classify_place(file.path, line, in_call)

        def add_row(kind: str, value: str, common: bool) -> None:
            list_row.append(LiteralRow(kind, value, place, common))

        for _ in MINUS_ONE.finditer(line):
            add_row("minus-one", "-1", is_arithmetic_minus_one(file.lines[index]))   # 뜻은 주석까지 본다(`// 무제한`)
        masked = MINUS_ONE.sub(lambda match: " " * len(match.group(0)), line)
        for match in FLOAT.finditer(masked):
            add_row("float", match.group(0), is_common_float(match.group(0)))
        masked = FLOAT.sub(lambda match: " " * len(match.group(0)), masked)
        for match in HEX.finditer(masked):
            add_row("hex", match.group(0), ALL_BITS_HEX.match(match.group(0)) is not None)
        masked = HEX.sub(lambda match: " " * len(match.group(0)), masked)
        for match in INTEGER.finditer(masked):
            add_row("integer", match.group(0), SHIFT_WIDTH.search(masked[: match.start()]) is not None)
    return list_row


# --- 래칫 ------------------------------------------------------------------------------------------

def count_kinds(file: SourceFile) -> dict[str, int]:
    """래칫이 세는 종류별 수입니다(0 인 종류는 적지 않는다 — 기준선 JSON 이 짧고 diff 가 읽힌다)."""
    counter = collections.Counter(row.kind for row in find_literals(file) if row.counted)
    return {kind: counter[kind] for kind in KINDS if counter[kind] > 0}


class MagicLiteralsRule(LintRule):
    id = "magic-literals"
    group = "래칫"
    blocks = "일반 코드의 이름 없는 숫자 리터럴이 파일마다 늘어남"
    why_not_type = "리터럴이 매직인지는 형식이 가르지 못한다"
    tables = ("Baseline",)
    caches_inspect = True

    roots = CODE_ROOTS
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = frozenset({"ThirdParty"})

    def inspect(self, file: SourceFile) -> dict[str, int]:
        return count_kinds(file)

    def evaluate(self, scope: LintScope, found: Mapping[str, dict[str, int]]) -> list[str]:
        """늘었으면 이름 붙이기를, 줄었으면 기준선 낮추기를 요구한다(옮긴 파일은 옛 경로의 기준선을 잇는다). 없는 파일의 기준선은 저장소 전체일 때만 센다."""
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = baseline.compare(found, list_path, read_staged_renames(self.root, scope), KINDS, lambda _: GROWN_ADVICE, RATCHET_COMMAND) if list_path else []
        return list_problem + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])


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
            ("pushEvent( Kind::Sidestep, player, -1 );", False),
            ("foo( a, -1 );", False),
        )
        for line, expected in arr_case:
            assert is_arithmetic_minus_one(line) == expected, f"'{line}' -> arithmetic should be {expected}"
        list_row = find_literals(SourceFile("Source/Sample.cpp", "int32 last = size - 1;\nint32 none = -1; // -1 in a comment\nfloat32 half = 0.5f;\nuint32 mask = 0xFF;\n"))
        assert [row.kind for row in list_row] == ["minus-one", "float", "hex"], "subtraction and comments are not literals"
        assert classify_place("Test/Unit/Engine/Foo/TestFoo.cpp", "x = 42;") == "test", "tests are their own place"
        assert classify_place("Source/Engine/Foo.cpp", "PROPERTY( Min = 10 )") == "reflection-meta", "reflection metadata is its own place"

        # 래칫이 세지 않는 오탐 유형 — 하나씩 고정한다.
        def counted_values(code: str) -> list[str]:
            return [row.value for row in find_literals(SourceFile("Source/Sample.cpp", code)) if row.counted]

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
        assert counted_values("constexpr auto kArrRow = makeKeyedEnumTable<Kind, Row>( {\n    { Kind::A, 3.5f },\n} );") == [], "a row of a named table built by a call is not counted"
        assert counted_values("int32 _target = -1;") == ["-1"], "an index sentinel -1 is counted"
        assert counted_values("io.check( 0 <= a && -1 <= b );") == ["-1"], "-1 after a logical operator is unary"
        assert counted_values("        float32 _walkSpeed{ 3.5f }; ///< 걷기 속도") == [], "a field default is the tuning value's home"
        assert counted_values("        , _walkSpeed{ 3.5f }") == [], "a constructor initializer is the PROPERTY default's home"
        assert counted_values("        int32 _target{ -1 };") == ["-1"], "a -1 field default is still a sentinel"
        assert counted_values("        pilot._heat = 3.5f;") == ["3.5f"], "assigning a member in a body is code"
        assert counted_values("        return _speed = 3.5f;") == ["3.5f"], "return is not a type"
        assert counted_values("return a < b ? -1 : 1;") == [], "a sign ternary is arithmetic"
        assert counted_values("        ReliableOverflow = 10, ///< 넘쳤다") == [], "an enumerator's wire value is a format number"
        assert counted_values("        x = 10;") == ["10"], "assigning a local is code, not an enumerator"
