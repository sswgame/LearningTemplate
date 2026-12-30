"""
cpp-style 회귀 검사: 반복문 중괄호(규칙 17) · 범위 검사 차례(규칙 18) · if 초기식(규칙 19) · PROPERTY 칸의 상수 기본값은 선언 자리(규칙 20) · if/else 중괄호(규칙 21) · case 중괄호(규칙 22) · 시설 대신 쓴 표준 함수(규칙 23) · 앞 선언으로 충분한 헤더 include(규칙 28) · 순수 인터페이스의 내보내기 매크로(규칙 30).
생성자 초기화 목록이 PROPERTY 칸에 상수를 넣으면 걸리고, 인자 값 · 비트필드 · 선언 기본값과 다른 값은 안 걸린다.

실행: python -X utf8 Scripts/Test/lint/test_cpp_style.py (CTest `Scripts.CppStyle`). 저장소 파일을 읽지 않는다(색인 테스트는 임시 저장소를 만든다).
"""

from __future__ import annotations

import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.cpp_text import strip_code  # noqa: E402
from common.git import run_git  # noqa: E402
from lint.rules import cpp_statements  # noqa: E402
from lint.rules.cpp_types import collect_header_uses, collect_provided_names, find_candidates, find_unused_includes  # noqa: E402
from lint.source_facts import collect_classes  # noqa: E402
from lint.rules.cpp_statements import find_pending_property_ctor_problems  # noqa: E402
from lint.rules.cpp_types import (PROPERTY_CTOR_PENDING, extract_header_property_defaults, find_bit_field_run_problems, find_bool_flag_problems,  # noqa: E402
                                                find_declaration_order_problems, find_property_ctor_problems, inspect_property_ctor_constants)
from lint.rules.cpp_statements import (BANNED_CALL, find_case_brace_problems, find_facility_ban_problems, find_if_brace_problems, find_if_init_problems,  # noqa: E402
                                                   find_loop_brace_problems, find_range_check_problems, find_statement_end)
from lint.rules.cpp_types import find_free_function_problems, find_pure_interface_export_problems  # noqa: E402

HEADER = """REFLECT( Category = "Test" )
class Turret
{
public:
    Turret( float32 speed );
    Turret();

private:
    PROPERTY() float32 _speed;
    PROPERTY() int32 _count{ 2 };
    PROPERTY() int32 _index;
    PROPERTY() uint8 _bOn : 1;
    float32 _plain;
};
"""


def _problem_lines(source: str, header: str = HEADER) -> list[int]:
    """`.cpp` 는 짝 헤더의 색인 사실로, 헤더는 그 파일만으로 판정한 줄."""
    is_header = source is header
    list_local, list_pending = inspect_property_ctor_constants("Source/Engine/Turret.h" if is_header else "Source/Engine/Turret.cpp", strip_code(source), source)
    classes = extract_header_property_defaults("Source/Engine/Turret.h", header)
    list_constant = [(line, *key.split("|", 2)) for line, key, _, _ in list_pending]
    return sorted([line for line, _ in list_local] + [line for line, _ in find_property_ctor_problems(list_constant, classes)])


class PropertyCtorDefaultTest(unittest.TestCase):
    def test_constant_in_init_list_is_flagged(self) -> None:
        source = "Turret::Turret()\n    : _speed{ 3.5f }\n    , _index( constant::InvalidIndex::kInt32 )\n{\n}\n"
        self.assertEqual(_problem_lines(source), [2, 3])

    def test_repeating_declaration_default_is_flagged(self) -> None:
        self.assertEqual(_problem_lines("Turret::Turret() : _count{ 2 } {}\n"), [1])

    def test_inline_header_ctor_is_flagged(self) -> None:
        header = HEADER.replace("    Turret();\n", "    Turret() : _speed{ 1.0f } {}\n")
        self.assertEqual(_problem_lines(header, header), [6])

    def test_allowed_shapes_pass(self) -> None:
        source = ("Turret::Turret( float32 speed )\n    : _speed{ speed * 2.0f }\n    , _count{ 5 }\n    , _bOn{ SW_TRUE }\n    , _plain{ 1.0f }\n{\n}\n"
                  "Turret::Turret() : _index{ makeIndex() } {}\nvoid aim() { const int32 a = b ? Turret( 1.0f ) : Turret(); }\n")
        self.assertEqual(_problem_lines(source), [])

    def test_field_emitted_by_a_list_macro_is_a_data_field(self) -> None:
        """목록 매크로의 줄이 낸 칸(`SW_AUTOMATION_WATCH_RULE_LIST`)은 몸통에 `PROPERTY` 글자가 없다. 짝 헤더 · 헤더 안 생성자 둘 다 그 칸을 본다."""
        rows = ("#define TURRET_LIST( X ) \\\n    X( charge, float32, () ) \\\n    X( label, string, ( Tooltip = \"a, b\" ) )\n"
                "#define TURRET_FIELD( name, Type, propertyArguments ) \\\n    PROPERTY propertyArguments                 \\\n        Type _##name{};\n")
        header = rows + "class Turret\n{\n    Turret();\n\n    TURRET_LIST( TURRET_FIELD )\n};\n"
        self.assertEqual(_problem_lines("Turret::Turret()\n    : _charge{}\n    , _label{}\n{\n}\n", header), [2, 3])
        inline = header.replace("    Turret();\n", "    Turret() : _charge{} {}\n")
        self.assertEqual(_problem_lines(inline, inline), [9])

    def test_state_only_property_is_not_a_data_field(self) -> None:
        """인자가 `NoSave` · `CustomSave` 하나뿐이면 칸이 아니라 생성자가 값을 준다. 쓰임을 함께 적은 `NoSave` 는 칸이다."""
        header = HEADER.replace("    float32 _plain;\n", "    float32 _plain;\n    PROPERTY( NoSave ) float32 _scratch;\n    PROPERTY( CustomSave )\n    int32 _step;\n"
                                                         "    PROPERTY( NoSave, ReadOnly ) int32 _shown;\n")
        source = "Turret::Turret()\n    : _scratch{ 0.0f }\n    , _step{ 0 }\n    , _shown{ 0 }\n{\n}\n"
        self.assertEqual(_problem_lines(source, header), [4])

    def test_delegate_alias_after_macro_line_is_collected(self) -> None:
        """`;` 없는 별칭 매크로 정의 줄 다음의 별칭도 모은다(선언은 줄로 이어 읽는다). 파일 글에서 뽑은 선언(색인의 사실)을 이어도 같은 이름이다."""
        output = ("#define SW_DECLARE_DELEGATE( ReturnType, DelegateName, ... ) using DelegateName = sw::Delegate<ReturnType( __VA_ARGS__ )>\n"
                  "using OnHit = sw::Delegate<void()>;\nusing OnHitAlias = OnHit;\nSW_DECLARE_DELEGATE( void, OnDone );\nusing Other = vector<int32>;\n")
        set_name = frozenset({"Delegate", "DelegateName", "OnHit", "OnHitAlias", "OnDone"})
        self.assertEqual(cpp_statements.collect_delegate_names(output), set_name)
        list_alias = cpp_statements.extract_delegate_aliases("Source/X/A.h", "void run()\n{\n    use( a );\n}\n" + output)
        self.assertEqual(len(list_alias), 5)   # 매크로 정의 줄 · 별칭 셋 · 선언 매크로 하나
        self.assertEqual(cpp_statements.collect_delegate_names("\n".join(list_alias)), set_name)

    def test_header_facts_survive_runs_on_other_files(self) -> None:
        """파일 하나만 보는 실행(커밋 훅 · lint-shape 탐침)이 다른 짝 헤더의 색인을 버리지 않는다. 다음 저장소 전체 실행이 헤더를 다시 뽑지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)   # 색인 뿌리(`build/Cache/Lint`)는 메인 작업 폴더다
            for name in ("A", "B"):
                (root / "Source/X").mkdir(parents=True, exist_ok=True)
                (root / f"Source/X/{name}.h").write_text(HEADER.replace("Turret", name), encoding="utf-8")
                (root / f"Source/X/{name}.cpp").write_text(f"{name}::{name}() : _count{{ 2 }} {{}}\n", encoding="utf-8")

            def run(list_name: list[str]) -> tuple[int, list[str]]:
                found = {f"Source/X/{name}.cpp": [(1, f"{name}|_count|2", PROPERTY_CTOR_PENDING, "")] for name in list_name}
                with mock.patch.object(cpp_statements, "extract_header_property_defaults", wraps=extract_header_property_defaults) as extract:
                    count = len(find_pending_property_ctor_problems(root, found))
                return count, sorted(call.args[0] for call in extract.call_args_list)

            self.assertEqual(run(["A", "B"]), (2, ["Source/X/A.h", "Source/X/B.h"]))
            self.assertEqual(run(["A"]), (1, []))
            self.assertEqual(run(["A", "B"]), (2, []))   # 고치기 전에는 B.h 를 다시 뽑았다


REFLECTED ="""REFLECT( Category = "Test", Tooltip = "a (b)" )
struct SW_API Sample
{
    REFLECT_BODY();

    Sample();

    PROPERTY( Tooltip = "x = 1" )
    int32 _value;

private:
    void step();
    PROPERTY( Name = "_position" )
    float3& getPositionRef();
    float32 _hidden;
    uint8 _bA : 1;
    PROPERTY( Tooltip = "k = 2" )
    int32 _between;
    uint8 _bB : 1;

    REFLECT()
    struct Inner
    {
        Inner();
        int32 _x;
    };
};
"""


class ReflectedClassTest(unittest.TestCase):
    """머리에 `REFLECT( … )` 가 붙은 클래스 · 중첩 구조체도 클래스로 읽어 선언 순서 · 비트필드 판정을 받는다."""

    def problems(self, path: str = "Source/Engine/Sample.h") -> list[int]:
        code = strip_code(REFLECTED)
        lines = REFLECTED.split("\n")
        found = []
        for info in collect_classes(code):
            found += find_declaration_order_problems(info) + find_bit_field_run_problems(info, lines, path)
        return sorted(line for line, _ in found)

    def test_reflected_classes_are_parsed(self) -> None:
        self.assertEqual(sorted(info.name for info in collect_classes(strip_code(REFLECTED))), ["Inner", "Sample"])

    def test_order_and_bit_run_are_checked(self) -> None:
        # 9: public 칸이 생성자 뒤 · 11: private 구역에 함수(PROPERTY 접근자는 칸)와 칸이 섞임 · 19: `_between` 이 비트필드 묶음을 끊음 · 25: 중첩 public 칸이 생성자 뒤
        self.assertEqual(self.problems(), [9, 11, 19, 25])

    def test_test_samples_may_break_bit_runs(self) -> None:
        self.assertEqual(self.problems("Test/Unit/Engine/Sample.h"), [9, 11, 25])



def _lines_of(found: list[tuple[int, str]]) -> list[int]:
    return [line for line, _ in found]


ANNOTATED = """class Queue
{
    Queue();

    bool _bPlain SW_GUARDED_BY( _mutex );
    bool _bBraced SW_GUARDED_BY( _mutex ){ false };
    bool _bAssigned SW_GUARDED_BY( _mutex ) = false;
    bool _bKept SW_GUARDED_BY( _mutex ); // NOLINT(sw-bool-flag): reason
    uint8 _bA : 1 SW_GUARDED_BY( _mutex );
    int32 _between SW_GUARDED_BY( _mutex );
    uint8 _bB : 1 SW_GUARDED_BY( _mutex );
    mutex _mutex;
};
"""


class AnnotatedMemberTest(unittest.TestCase):
    """이름 뒤에 잠금 매크로가 붙은 칸도 깃발 · 비트필드 · PROPERTY 기본값 판정을 받는다."""

    def test_bool_flags_and_bit_runs_are_seen(self) -> None:
        info = collect_classes(strip_code(ANNOTATED))[0]
        lines = ANNOTATED.split("\n")
        self.assertEqual(_lines_of(find_bool_flag_problems(info, lines)), [5, 6, 7])
        self.assertEqual(_lines_of(find_bit_field_run_problems(info, lines, "Source/Engine/Queue.h")), [11])

    def test_property_default_is_read(self) -> None:
        header = HEADER.replace("PROPERTY() int32 _count{ 2 };", "PROPERTY() int32 _count SW_GUARDED_BY( _mutex ){ 2 };")
        self.assertEqual(extract_header_property_defaults("Source/Engine/Turret.h", header)["Turret"]["_count"].strip(), "2")


class LoopBraceTest(unittest.TestCase):
    def test_loops_without_braces_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    for ( int32 i = 0; i < n; ++i )\n        sum += i;\n    while ( pop() )\n        ++count;\n"
                          "    for ( auto& item : list )\n        if ( item ) use( item );\n}\n")
        self.assertEqual(_lines_of(find_loop_brace_problems(code)), [3, 5, 7])

    def test_loops_with_braces_and_do_while_pass(self) -> None:
        code = strip_code("void f()\n{\n    for ( int32 i = 0; i < n; ++i )\n    {\n        sum += i;\n    }\n    do\n    {\n        step();\n    } while ( more() );\n"
                          "    while ( pop() ) {}\n    // for ( x ) y;\n    log( \"while ( a ) b;\" );\n    SW_FOR_EACH( x );\n}\n")
        self.assertEqual(find_loop_brace_problems(code), [])

    def test_statement_end_takes_whole_if_else(self) -> None:
        code = "if ( a ) b(); else if ( c ) { d(); } else e( [] { return 1; } ); tail();"
        self.assertEqual(code[:find_statement_end(code, 0)], code[:-len(" tail();")])


PURE_INTERFACE = """namespace sw
{
    struct SW_API IServerService
    {
        IServerService()          = default;
        virtual ~IServerService() = default;

        IServerService( const IServerService& )            = delete;
        IServerService& operator=( const IServerService& ) = delete;

        [[nodiscard]] virtual expected<void> startService( const IServerService::Context& context ) = 0;
        virtual int32 getConnectionCount() const = 0;
    };
}
"""


def _pure_interface_lines(source: str) -> list[int]:
    return [line for info in collect_classes(strip_code(source)) for line, _ in find_pure_interface_export_problems(info)]


class PureInterfaceExportTest(unittest.TestCase):
    """규칙 30: 순수 인터페이스(순수 가상 · `= default` · `= delete` 만)에 내보내기 매크로를 붙이지 않는다(6dc328a348 의 Debug 링크 실패)."""

    def test_exported_pure_interface_is_flagged(self) -> None:
        self.assertEqual(_pure_interface_lines(PURE_INTERFACE), [4])
        self.assertEqual(len(_pure_interface_lines(PURE_INTERFACE.replace("struct SW_API", "struct alignas( 16 ) SW_GAME_API"))), 1)
        nested = "struct Outer\n{\n    struct SW_KIT_API IInner\n    {\n        virtual ~IInner() = default;\n        virtual void f() = 0;\n    };\n};\n"
        self.assertEqual(_pure_interface_lines(nested), [4])

    def test_interface_with_definitions_keeps_macro(self) -> None:
        for marker, replacement in (("struct SW_API", "struct"),
                                    ("virtual int32 getConnectionCount() const = 0;", "virtual int32 getConnectionCount() const = 0;\n        REFLECT_BODY();"),
                                    ("virtual int32 getConnectionCount() const = 0;", "virtual int32 getConnectionCount() const = 0;\n        SW_SUBSYSTEM_SLOT( IServerService, Optional, GameVisible );"),
                                    ("virtual ~IServerService() = default;", "virtual ~IServerService();"),
                                    ("virtual int32 getConnectionCount() const = 0;", "static IServerService* findDefault();"),
                                    ("virtual int32 getConnectionCount() const = 0;", "static int32 s_count;"),
                                    ("virtual int32 getConnectionCount() const = 0;", "int32 countTwice() const { return 2; }")):
            source = PURE_INTERFACE.replace(marker, replacement)
            self.assertNotEqual(source, PURE_INTERFACE)
            self.assertEqual(_pure_interface_lines(source), [], replacement)

    def test_tag_type_without_pure_virtual_passes(self) -> None:
        tag = "struct SW_API IConfig\n{\n    IConfig() = default;\n    virtual ~IConfig() = default;\n};\n"
        self.assertEqual(_pure_interface_lines(tag), [])

    def test_static_constant_keeps_interface_pure(self) -> None:
        source = PURE_INTERFACE.replace("virtual int32 getConnectionCount() const = 0;", "static constexpr uint32 kLimit = 4;")
        self.assertEqual(_pure_interface_lines(source), [4])


class RangeCheckTest(unittest.TestCase):
    def test_reversed_range_checks_are_flagged(self) -> None:
        code = strip_code("bool f()\n{\n    if ( x >= 0 && x <= 9 ) {}\n    const bool b = p->_n > kMin && p->_n < kMax;\n"
                          "    return value >= static_cast<int32>( lo ) && value < hi;\n}\n")
        self.assertEqual(_lines_of(find_range_check_problems(code)), [3, 4, 5])

    def test_reading_order_and_other_shapes_pass(self) -> None:
        code = strip_code("bool f()\n{\n    if ( 0 <= x && x <= 9 ) {}\n    if ( a + x >= 0 && x <= 9 ) {}\n    if ( x >= 0 && y <= 9 ) {}\n"
                          "    if ( x >= 0 && x << 2 ) {}\n    log( \"x >= 0 && x <= 9\" );\n    return x > 0 && xy < 9;\n}\n")
        self.assertEqual(find_range_check_problems(code), [])


class IfInitTest(unittest.TestCase):
    def test_if_init_statements_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    if ( auto it = map.find( k ); it != map.end() ) {}\n    else if ( const int32 n = count(); n > 0 ) {}\n}\n")
        self.assertEqual(_lines_of(find_if_init_problems(code)), [3, 4])

    def test_plain_conditions_and_lambda_bodies_pass(self) -> None:
        code = strip_code("void f()\n{\n    if ( run( [] { step(); return 1; } ) ) {}\n    if ( a; ) {}\n    log( \"if ( a; b )\" );\n"
                          "    if ( c == L'\"' && d ) {}\n    for ( int32 i = 0; i < n; ++i ) {}\n}\n")
        self.assertEqual(_lines_of(find_if_init_problems(code)), [4])


class IfBraceTest(unittest.TestCase):
    @staticmethod
    def find(text: str) -> list[int]:
        return _lines_of(find_if_brace_problems(strip_code(text), text))

    def test_mixed_chains_and_single_line_blocks_are_flagged(self) -> None:
        text = ("void f()\n{\n    if ( a )\n        x();\n    else\n    {\n        y();\n        z();\n    }\n"
                "    if ( b )\n    {\n        w();\n    }\n    if ( c )\n        log( 1,\n             2 );\n}\n")
        self.assertEqual(self.find(text), [4, 11, 15])

    def test_consistent_chains_pass(self) -> None:
        text = ("void f()\n{\n    if ( a )\n        x();\n    else if ( b )\n        y();\n    else\n        z();\n"
                "    if ( c )\n    {\n        // 까닭\n        w();\n    }\n    if ( d )\n    {\n        if ( e ) v();\n    }\n    if ( g ) {}\n}\n")
        self.assertEqual(self.find(text), [])

    def test_open_head_at_file_end_does_not_hang(self) -> None:
        self.assertEqual(self.find("void f()\n{\n    if ( a"), [])


class CaseBraceTest(unittest.TestCase):
    def test_cases_without_blocks_next_to_blocks_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    switch ( k )\n    {\n        case A:\n            x();\n            break;\n        case B:\n            y();\n            z();\n            break;\n"
                          "        case C:\n        {\n            w();\n            break;\n        }\n        default:\n            break;\n    }\n}\n")
        self.assertEqual(_lines_of(find_case_brace_problems(code)), [5, 8, 17])

    def test_single_statement_cases_and_nested_switches_pass(self) -> None:
        code = strip_code("void f()\n{\n    switch ( k )\n    {\n        case A:\n        case B:\n            x();\n            break;\n        case C:\n            return Foo::kBar;\n"
                          "        default:\n            switch ( j )\n            {\n                case D:\n                    return 1;\n            }\n            break;\n    }\n}\n")
        self.assertEqual(find_case_brace_problems(code), [])


class FacilityBanTest(unittest.TestCase):
    def test_banned_calls_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    std::function<void()> g;\n    const auto now = std::chrono::steady_clock::now();\n    const char* p = getenv( \"HOME\" );\n"
                          "    int32 n = atoi( p );\n    std::abort();\n    std::scoped_lock<mutex> lock{ m };\n}\n")
        self.assertEqual([line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")], [3, 4, 5, 6, 7, 8])

    def test_comments_strings_and_member_calls_pass(self) -> None:
        code = strip_code("void f()\n{\n    // std::function 은 쓰지 않는다\n    log( \"std::abort()\" );\n    request.abort();\n    reader.atoi( x );\n"
                          "    scoped_lock<mutex> lock{ m };\n    const Duration d = std::chrono::milliseconds( 3 );\n}\n")
        self.assertEqual(find_facility_ban_problems(code, "Source/A.cpp"), [])

    def test_never_list_calls_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    std::fprintf( stderr, \"x\" );\n    assert( p );\n    int32 r = rand();\n    std::system( \"ls\" );\n"
                          "    void* h = dlopen( \"a.so\", 0 );\n    sscanf( s, \"%d\", &n );\n    auto f = std::async( g );\n"
                          "    void* m = ::malloc( 4 );\n    Foo* q = new Foo();\n    std::fputs( \"x\", stdout );\n}\n")
        list_finding = find_facility_ban_problems(code, "Source/A.cpp")
        self.assertEqual([line for line, *_ in list_finding], [3, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12])
        # 예외 열쇠는 종류까지 적는다 — 한 종류의 구현 파일이 다른 금지까지 통째로 빠지지 않는다.
        self.assertEqual([key for *_, key in list_finding][:3], ["Source/A.cpp|printf", "Source/A.cpp|stderr", "Source/A.cpp|assert"])

    def test_wrapped_primitive_pairs_are_flagged(self) -> None:
        # 장치가 감싼 원시 함수의 짝(쓰기 · 지우기 · 플랫폼 이름)도 읽기와 같이 짚는다(사용자 결정 2026-12-19).
        code = strip_code("void f()\n{\n    (void)::setenv( a, b, 1 );\n    unsetenv( a );\n    SetEnvironmentVariableW( a, b );\n    FreeLibrary( h );\n"
                          "    void* s = GetProcAddress( h, n );\n    QueryPerformanceFrequency( &f );\n    const float64 c = std::cos( x );\n    const float64 t = ::atan2( y, x );\n"
                          "    pid_t p = fork();\n    GetModuleHandleExW( flags, pAddress, &h );\n}\n")
        self.assertEqual([line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")], [3, 4, 5, 6, 7, 8, 9, 10, 11, 12])

    def test_engine_facility_calls_and_member_names_pass(self) -> None:
        code = strip_code("void f()\n{\n    (void)Process::trySetEnvironment( a, b );\n    const float32 s = MathUtil::sin( x );\n    pool.free( p );\n"
                          "    allocator->free( p );\n    const float64 a = MathUtil::atan2( y, x );\n    library.findSymbol( n );\n}\n")
        self.assertEqual(find_facility_ban_problems(code, "Source/A.cpp"), [])

    def test_never_list_member_calls_and_engine_macros_pass(self) -> None:
        code = strip_code("void f()\n{\n    // printf( \"x\" ) 는 쓰지 않는다\n    static_assert( kOk );\n    SW_ASSERT( p );\n    (void)std::snprintf( buf, 4, \"x\" );\n"
                          "    random.rand();\n    library.dlopen( x );\n    sw_placement_new( pSlot ) Foo();\n    void* operator new( size_t size );\n    const char* t = \"new Foo\";\n}\n")
        self.assertEqual(find_facility_ban_problems(code, "Source/A.cpp"), [])

    def test_std_containers_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    std::vector<int32> a;\n    std::array<int32, 2> b;\n    std::unordered_multimap<int32, int32> c;\n"
                          "    std::queue<size_t> d;\n    const std::string& e = j.key();\n    std::basic_string<utf8> g;\n}\n")
        self.assertEqual([line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")], [3, 4, 5, 6, 7, 8])

    def test_engine_containers_pass(self) -> None:
        code = strip_code("void f()\n{\n    // std::vector 와 같다\n    vector<int32> a;\n    sw::array<int32, 2> b;\n    string_view c;\n"
                          "    pair<int32, int32> d;\n    std::vector_like e;\n    const char* t = \"std::map\";\n}\n")
        self.assertEqual(find_facility_ban_problems(code, "Source/A.cpp"), [])

    def test_std_names_with_engine_types_are_flagged(self) -> None:
        # 자체 형식 · 창구가 있는 표준 이름 하나씩(사용자 지시 2026-12-26). 줄마다 한 번 걸린다.
        list_line = ["std::thread::id i{};", "std::this_thread::yield();", "std::jthread t;", "std::condition_variable_any c;", "std::condition_variable c;", "std::call_once( o, f );", "std::once_flag o;",
                     "std::string_view v;", "std::wstring_view v;", "std::pair<int32, int32> p;", "auto p = std::make_pair( a, b );", "std::unique_ptr<T> p;", "auto p = std::make_shared<T>();",
                     "std::weak_ptr<T> p;", "std::memcpy( d, s, 4 );", "::memmove( d, s, 4 );", "memset( d, 0, 4 );", "if ( std::memcmp( a, b, 4 ) == 0 )", "x = std::sqrt( y );", "x = ::expf( y );",
                     "x = fabsf( y );", "x = logf( y );", "x = log2f( y );", "x = std::min( a, b );", "x = std::max<size_t>( a, b );", "b = std::isfinite( x );", "std::sort( a, b );", "std::stable_sort( v.begin(), v.end(), f );",
                     "b = std::any_of( v.begin(), v.end(), f );", "b = std::none_of( p->_list.begin(), p->_list.end(), f );", "std::reverse( v.begin(), v.end() );",
                     "v.erase( std::remove_if( v.begin(), v.end(), f ), v.end() );", "std::reverse( a[i].begin(), a[i].end() );"]
        code = strip_code("\n".join(list_line) + "\n")
        self.assertEqual([line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")], list(range(1, len(list_line) + 1)))

    def test_raw_source_sites_are_flagged(self) -> None:
        # 부른 자리는 sw::source_location 하나로 받는다(사용자 지시 2026-12-26). `__LINE__` 은 매크로가 이름을 이어 붙이는 데 필요하고, 서명 매크로는 형식 이름을 읽는 데 쓴다.
        list_line = ["f( __FILE__ );", "f( __func__ );", "f( __FUNCTION__ );", "f( __builtin_FILE() );", "f( __builtin_FUNCTION() );", "std::source_location l;"]
        code = strip_code("\n".join(list_line) + "\n")
        self.assertEqual([line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")], list(range(1, len(list_line) + 1)))
        passing = strip_code("sw::source_location l = source_location::current();\nint SW_CONCAT( a, __LINE__ );\nf( __PRETTY_FUNCTION__ );\n// __FILE__\nlog( \"__func__\" );\n")
        self.assertEqual(find_facility_ban_problems(passing, "Source/A.cpp"), [])

    def test_std_atomic_values_are_flagged(self) -> None:
        code = ("void f()\n{\n    std::atomic<bool> b{ false };\n    std::atomic<sw::pair<int, int>> pair;\n    std::atomic_flag flag;\n}\n"
                "static_assert( std::atomic<uint32>::is_always_lock_free );\nvoid g() { std::atomic_thread_fence( std::memory_order_seq_cst ); sw::atomic<int32> n{ 0 }; }\n")
        self.assertEqual([line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")], [3, 4, 5])

    def test_std_names_without_engine_types_pass(self) -> None:
        code = strip_code("thread::id i = ThreadUtil::getCurrentThreadID();\ncondition_variable c;\nstring_view v;\npair<int32, int32> p = make_pair( a, b );\nMemory::copy( d, s, 4 );\n"
                          "x = MathUtil::sqrt( y ) + MathUtil::min( a, b );\nVectorUtil::sort( v );\nstd::any_of( v.begin(), itEnd, f );\nauto it = std::find_if( v.begin(), v.end(), f );\n"
                          "std::is_sorted( v.begin(), v.end() );\nstd::move( v );\nstd::log10( x );\nstd::numeric_limits<int32>::max();\nstd::reverse( v.begin() + 1, v.end() );\nstd::minmax( a, b );\n"
                          "std::lower_bound( v.begin(), v.end(), x );\nstd::copysign( a, b );\nstd::basic_string_view<T> t;\n")
        self.assertEqual(find_facility_ban_problems(code, "Source/A.cpp"), [])

    def test_hand_split_loops_and_std_optional_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    size_t start = 0;\n    while ( start < text.size() )\n    {\n        size_t end = text.find( '\\n', start );\n"
                          "        if ( end == string_view::npos )\n            end = text.size();\n        use( text.substr( start, end - start ) );\n        start = end + 1;\n    }\n"
                          "    std::optional<int32> o;\n}\n")
        self.assertEqual(sorted(line for line, *_ in find_facility_ban_problems(code, "Source/A.cpp")), [4, 12])

    def test_one_shot_token_reads_and_engine_split_pass(self) -> None:
        code = strip_code("void f()\n{\n    for ( size_t i = 0; i < n; )\n    {\n        size_t keyEnd = i + 1;\n        const size_t close = tpl.find( '}', keyEnd );\n"
                          "        key = tpl.substr( keyEnd, close - keyEnd );\n        keyEnd = close + 1;\n    }\n"
                          "    for ( const string_view line : StringUtil::split( text, \"\\n\" ) )\n    {\n        use( line );\n    }\n    sw::optional<int32> o;\n}\n")
        self.assertEqual(find_facility_ban_problems(code, "Source/A.cpp"), [])

    def test_banned_call_first_letter_filter_matches_plain_pattern(self) -> None:
        # 첫 글자로 거른 BANNED_CALL 이 거르기 전 꼴과 같은 자리 · 갈래를 내는가. 겹칠 만한 이름(std:: 뒤 C 함수, 멤버 호출, 붙은 낱말)을 섞는다.
        plain = re.compile(r"\bstd::(?:(?P<function>function\b)|(?P<clock>chrono::(?:steady_clock|system_clock|high_resolution_clock)\b)|(?P<abort>abort\s*\()"
                           r"|(?P<lock>(?:mutex|shared_mutex|recursive_mutex|timed_mutex|lock_guard|unique_lock|scoped_lock|shared_lock)\b)"
                           r"|(?P<atomic>atomic(?:\s*<(?!(?:[^<>;]|<[^<>;]*>)*>\s*::)|_(?!(?:thread|signal)_fence\b)\w+))"
                           r"|(?P<async>async\b)|(?P<optional>optional\b)|(?P<trig>(?:(?:a?(?:sin|cos|tan)|atan2|sqrt|fabs|floor|ceil|round|pow|exp|log2?|fmod)f?|abs|min|max|clamp|is(?:nan|inf|finite))\s*[(<])"
                           r"|(?P<container>(?:vector|array|deque|list|forward_list|(?:unordered_)?(?:multi)?(?:map|set)|queue|priority_queue|stack|basic_string|w?string|u(?:8|16|32)string)\b)"
                           r"|(?P<thread>(?:thread|jthread|this_thread)\b)|(?P<condition>(?:condition_variable(?:_any)?|cv_status)\b)|(?P<once>(?:call_once|once_flag)\b)"
                           r"|(?P<view>w?string_view\b)|(?P<pair>(?:make_)?pair\b)|(?P<location>source_location\b)|(?P<sort>(?:stable_)?sort\s*\()"
                           r"|(?P<smartptr>(?:unique_ptr|shared_ptr|weak_ptr|make_unique|make_shared|enable_shared_from_this|(?:static|const)_pointer_cast)\b)"
                           r"|(?P<range>(?:any_of|all_of|none_of|count_if|reverse|remove(?:_if)?)\s*\(\s*(?P<list>[\w.:>()-]+?)(?:\.|->)begin\(\)\s*,\s*(?P=list)(?:\.|->)end\(\)))"
                           r"|(?<![\w.>])(?P<getenv>(?:(?:secure_|_w?)?getenv(?:_s)?|_w?dupenv_s|GetEnvironmentVariable\w*)\s*\()"
                           r"|(?<![\w.>])(?P<setenv>(?:(?:un)?setenv|_?w?putenv(?:_s)?|SetEnvironmentVariable\w*)\s*\()|(?<![\w.>])(?P<atoi>(?:ato(?:i|l|ll|f)|(?:str|wcs)to(?:u?ll?|[fd]|ld|u?imax))\s*\()"
                           r"|(?<![\w.>])(?:(?P<printf>(?:f|v|vf|w|fw)?printf\s*\()|(?P<bytes>mem(?:cpy|move|set|cmp)\s*\()|(?P<stderr>stderr\b)|(?P<stdout>stdout\b)|(?P<assert>assert\s*\()|(?P<rand>s?rand\s*\()"
                           r"|(?P<system>(?:_?w?system|_?w?popen|CreateProcess\w*|posix_spawnp?|fork|exec[lv]p?e?)\s*\()"
                           r"|(?P<osclock>(?:QueryPerformance(?:Counter|Frequency)|clock_gettime|gettimeofday|GetTickCount(?:64)?|timeGetTime)\s*\()"
                           r"|(?P<dlopen>(?:dlopen|dlsym|dlclose|dlerror|LoadLibrary\w*|FreeLibrary|GetProcAddress|GetModuleHandleEx\w*)\s*\()|(?P<sscanf>(?:sw|s)scanf(?:_s)?\s*\()"
                           r"|(?P<malloc>(?:malloc|calloc|realloc|_aligned_(?:malloc|realloc|free)|aligned_alloc|posix_memalign)\s*\()"
                           r"|(?P<sourcefile>__(?:FILE__|func__|FUNCTION__|builtin_(?:FILE|LINE|COLUMN|FUNCTION|source_location))(?!\w))"
                           r"|(?P<new>new\s+(?!\()[A-Za-z_:]))"
                           r"|(?P<libm>(?<![\w>)\]])::(?:a?(?:sin|cos|tan)|atan2|sqrt|fabs|floor|ceil|round|pow|exp|log2?|fmod)f?\s*\(|(?<![\w.>:])(?:a?(?:sin|cos|tan)|atan2|sqrt|fabs|floor|ceil|round|pow|exp|log2?|fmod)f\s*\()")
        code = ("std::function<void()> f; xstd::vector<int> v; ::std::map<a,b> m; std::chrono::steady_clock::now(); std::abort(); std::system( \"x\" );"
                " std::getenv( \"A\" ); std::atoi( s ); obj.rand(); p->malloc( 4 ); srand( 1 ); _wsystem( L\"x\" ); swscanf( a ); vfprintf( f ); fputs( a, stderr ); p->stdout; stdout_like;"
                " LoadLibraryW( n ); dlsym( h ); calloc( 1, 2 ); new Foo; new ( p ) Foo; renew Foo; assert( x ); secure_getenv( \"B\" ); atoll( s );"
                " std::u16string s; std::unordered_multiset<int> u; std::optional<int> o; std::atomic<int> n; std::atomic_flag g; std::atomic<int>::is_always_lock_free; std::atomic_thread_fence( m ); std::async( f ); std::scoped_lock l; mystd::list<int> q;"
                " ::setenv( a, b, 1 ); unsetenv( a ); _wputenv_s( a, b ); SetEnvironmentVariableW( a, b ); GetEnvironmentVariableW( a, b, 0 ); _wgetenv( a );"
                " dlclose( h ); FreeLibrary( h ); GetProcAddress( h, n ); _aligned_free( p ); CreateProcessW( a ); fork(); execv( p, a ); _popen( c );"
                " QueryPerformanceCounter( &c ); clock_gettime( 0, &t ); timeGetTime(); std::sin( x ); ::atan2( y, x ); cosf( x ); MathUtil::sin( x );"
                " pool.free( p ); env.setenv( a ); v.sin( x ); a[0]::cos( x ); std::strtoul( s, e, 10 ); strtod( s, e ); wcstoll( s, e, 0 ); mystrtol( s );"
                " std::thread::id i; std::this_thread::yield(); std::condition_variable_any c; std::call_once( o, f ); std::string_view v; std::make_pair( a, b );"
                " std::shared_ptr<T> p; std::memcpy( d, s, 4 ); ::memset( d, 0, 4 ); memcmp( a, b, 4 ); x.memcpy( d ); std::min<size_t>( a, b ); std::isnan( x ); ::sqrtf( x );"
                " expf( x ); logf( x ); log2f( x ); q.logf( x ); q.floorf( x ); std::stable_sort( a, b ); std::any_of( v.begin(), v.end(), f ); std::any_of( v.begin(), it, f ); std::remove( p->_a.begin(), p->_a.end(), 0 );"
                " std::source_location l; f( __FILE__, __func__ ); x__FILE__; __builtin_LINE(); __builtin_LINES();")
        list_expected = [(match.start(), match.lastgroup) for match in plain.finditer(code)]
        self.assertEqual([(match.start(), match.lastgroup) for match in BANNED_CALL.finditer(code)], list_expected)
        self.assertGreater(len(list_expected), 40)


CATALOG = "#pragma once\n#include \"Core/Entry.h\"\nnamespace sw\n{\nclass ModuleCatalog\n{\npublic:\n    int32 getCount() const;\n};\n} // namespace sw\n"
ENTRY = "#pragma once\nnamespace sw\n{\nstruct ModuleEntry\n{\n    int32 _id;\n};\nenum class EModuleType : uint8 { kGame };\n} // namespace sw\n"


def _forward_candidates(header: str, catalog: str = CATALOG) -> list[str]:
    """`Host/<로더>.h`(@p header) 가 `Host/<카탈로그>.h`(@p catalog) 를 include 한다. 카탈로그는 `Core/<항목>.h` 를 거쳐 끌어온다."""
    texts = {"Host/Loader.h": header, "Host/Catalog.h": catalog, "Core/Entry.h": ENTRY}
    edges = {"Host/Loader.h": ["Host/Catalog.h"], "Host/Catalog.h": ["Core/Entry.h"], "Core/Entry.h": []}
    provided = {path: collect_provided_names(text) for path, text in texts.items()}
    result = find_candidates(edges, [("Host/Loader.h", "Host/Catalog.h")], {"Host/Loader.h": collect_header_uses(header)}, provided.get)
    return result.get(("Host/Loader.h", "Host/Catalog.h"), [])


class UnusedIncludeTest(unittest.TestCase):
    """규칙 28: include 한 헤더(와 그것만 끌어오는 헤더)의 이름을 하나도 안 쓰면 지운다."""

    def unused(self, header: str, pch_closure: frozenset = frozenset(), name: str = "Host/Loader.h") -> bool:
        texts = {name: header, "Host/Catalog.h": CATALOG, "Core/Entry.h": ENTRY}
        edges = {name: ["Host/Catalog.h"], "Host/Catalog.h": ["Core/Entry.h"], "Core/Entry.h": []}
        provided = {path: collect_provided_names(text) for path, text in texts.items()}
        pair = (name, "Host/Catalog.h")
        return find_unused_includes(edges, [pair], {name: collect_header_uses(header)}, provided.get, set(pch_closure)) == [pair]

    def test_unused_include_is_reported(self) -> None:
        self.assertTrue(self.unused("class Loader { int32 _count; };"))
        self.assertFalse(self.unused("class Loader { ModuleCatalog* _pCatalog; };"), "a name of the included header")
        self.assertFalse(self.unused("class Loader { ModuleEntry _entry; };"), "a name only it brings in")
        self.assertFalse(self.unused("class Loader { int32 count() { return T::make()->getCount(); } };"), "a member read without the type name")
        self.assertFalse(self.unused("class Loader {};", pch_closure=frozenset({"Host/Catalog.h"})), "the PCH already reads it")
        self.assertFalse(self.unused("class Loader {};", name="Host/LoaderFwd.h"), "an umbrella header")

    def test_struct_pointer_alias_is_a_provided_name(self) -> None:
        self.assertEqual(collect_provided_names("using VkDevice = struct VkDevice_T*;")["others"], ["VkDevice"])


class ForwardDeclarationTest(unittest.TestCase):
    """규칙 28: 앞 선언으로 충분한 include 만 후보다. 완전한 형식이 필요한 쓰임이 하나라도 있으면 후보가 아니다(거짓 후보가 커밋을 막는다)."""

    LOADER = "#pragma once\n#include \"Host/Catalog.h\"\nnamespace sw\n{\nclass Loader\n{\npublic:\n{body}\n}};\n}} // namespace sw\n"

    def loader(self, body: str) -> list[str]:
        return _forward_candidates(self.LOADER.replace("{body}", body).replace("}}", "}"))

    def test_pointer_reference_and_declaration_are_candidates(self) -> None:
        self.assertEqual(self.loader("    bool load( const ModuleCatalog& catalog );\n    ModuleCatalog* _pCatalog = nullptr;"), ["ModuleCatalog"])
        self.assertEqual(self.loader("    ModuleCatalog makeCatalog() const;\n    void use( ModuleCatalog catalog );"), ["ModuleCatalog"])

    def test_complete_type_uses_are_not_candidates(self) -> None:
        self.assertEqual(self.loader("    ModuleCatalog _catalog;"), [], "값 멤버는 정의가 필요하다")
        self.assertEqual(self.loader("    int32 count( const ModuleCatalog& catalog ) const { return catalog.getCount(); }"), [], "인라인 본문이 매개변수를 쓴다")
        self.assertEqual(self.loader("    int32 count() const { return _pCatalog->getCount(); }\n    ModuleCatalog* _pCatalog = nullptr;"), [],
                         "인라인 본문이 포인터 멤버를 쓴다")
        self.assertEqual(self.loader("    vector<ModuleCatalog> _listCatalog;"), [], "템플릿 인자")
        self.assertEqual(self.loader("    PROPERTY() ModuleCatalog* _pCatalog = nullptr;"), [], "리플렉션은 가리키는 형식을 읽는다")
        self.assertEqual(self.loader("    int32 count() const { return sizeof( ModuleCatalog ); }"), [], "sizeof 는 정의가 필요하다")
        self.assertEqual(self.loader("    bool load( const ModuleCatalog& catalog = {} );"), [], "기본 인자 `= {}` 는 값을 만든다")
        self.assertEqual(self.loader("    bool load( const ModuleCatalog& catalog = ModuleCatalog() );"), [], "기본 인자 `= X()` 는 값을 만든다")
        self.assertEqual(self.loader("    bool load( const ModuleCatalog& catalog = ModuleCatalog{} );"), [], "기본 인자 `= X{}` 는 값을 만든다")
        self.assertEqual(self.loader("    bool load( const ModuleCatalog* pCatalog = nullptr );"), ["ModuleCatalog"], "널 포인터 기본값은 값을 만들지 않는다")

    def test_base_class_is_not_a_candidate(self) -> None:
        for head in ("class Loader : public ModuleCatalog\n", "class Loader : public Other, public ModuleCatalog\n", "class Loader : public ModuleCatalog, public Other\n"):
            header = self.LOADER.replace("class Loader\n", head).replace("{body}", "    void load();").replace("}}", "}")
            self.assertEqual(_forward_candidates(header), [], f"상속은 정의가 필요하다: {head.strip()}")

    def test_other_names_from_the_include_drop_the_candidate(self) -> None:
        self.assertEqual(self.loader("    void load( const ModuleCatalog& catalog, EModuleType type );"), [], "include 로만 닿는 열거")
        self.assertEqual(self.loader("    void load( const ModuleCatalog& catalog );\n    ModuleEntry _entry;"), [], "헤더가 기대는 전이 include 의 이름")
        self.assertEqual(self.loader("    void load( const ModuleCatalog& catalog );\n    ModuleEntry* _pEntry = nullptr;\n    friend class ModuleEntry;"), [],
                         "friend 선언은 이름 찾기에 이름을 내지 않아 헤더가 여전히 include 에 기댄다")
        template = CATALOG.replace("class ModuleCatalog", "template <typename T>\nclass ModuleCatalog")
        self.assertEqual(_forward_candidates(self.LOADER.replace("{body}", "    void load( const ModuleCatalog<int32>& catalog );").replace("}}", "}"), template), [],
                         "클래스 템플릿은 `class X;` 로 앞 선언할 수 없다")


class FreeFunctionTest(unittest.TestCase):
    HEADER = "namespace sw\n{\n    enum class Mode : uint8\n    {\n        A,\n    };\n{body}\n} // namespace sw\n"

    def names(self, body: str, path: str = "Source/X/A.h") -> list[str]:
        return [key.partition("|")[2] for *_, key in find_free_function_problems(strip_code(self.HEADER.replace("{body}", body)), path)]

    def test_free_functions_in_headers_are_flagged(self) -> None:
        self.assertEqual(self.names("    SW_API void reset( Foo& foo );"), ["reset"])
        self.assertEqual(self.names("    void Reset( Foo& foo );"), ["Reset"], "대문자로 시작하는 이름")
        self.assertEqual(self.names("    template <typename T>\n    inline T* find( const Foo& foo )\n    {\n        return nullptr;\n    }"), ["find"])
        self.assertEqual(self.names("    inline void reset( Foo& foo ) {}", "Source/X/A.inl"), ["reset"])
        self.assertEqual(self.names("    bool isLit( Mode mode );\n    const utf8* toString( Mode mode );"), ["isLit", "toString"], "열거만 다루는 함수도 형식의 멤버다")

    def test_exempt_shapes_pass(self) -> None:
        self.assertEqual(self.names("    struct Foo\n    {\n        static void run();\n        friend bool operator==( const Foo& a, const Foo& b );\n    };"), [])
        self.assertEqual(self.names("    bool operator==( const Foo& a, const Foo& b );\n    string to_string( const Foo& foo );\n    void swap( Foo& a, Foo& b );"), [])
        self.assertEqual(self.names("    inline void Foo::run()\n    {\n    }", "Source/X/A.inl"), [], "멤버의 바깥 정의")
        self.assertEqual(self.names("    void reset( Foo& foo );", "Source/X/A.cpp"), [], ".cpp 는 규칙 3 이 본다")


if __name__ == "__main__":
    unittest.main()
