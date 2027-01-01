"""
Scripts/lint/rules/convention_rules.py

규칙 문서의 줄마다 무엇이 지키는지(강제 · 기계 검출 · 사람 판정) 세고, 기계 검출이 찾은 위반을 파일:줄로 낸다(`convention-audit`, 린트 `conventions`).
"""

from __future__ import annotations

import argparse
import collections
import functools
import hashlib
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Iterable, Iterator, Mapping

from common.command_output import Problem, Severity, output
from common.comment_text import CODE_FENCE
from common.cpp_text import DIRECTIVE, SKIP_FOLDERS, find_function_spans, get_line_of, match_brace, match_paren
from common.project_paths import CODE_ROOTS, SOURCE_ROOT
from common.repo_index import LintScope, list_repo_files, read_text
from common.run_process import ExitCode, flat_map_in_interpreters
from common.script_command import Command, ScriptContext
from lint.lint_rule import LintRule, SourceFile, find_rules

# ------------------------------------------------------------------------------
# 규칙 문서 — 목록 줄과 표의 행 하나가 규칙 하나다(표 머리 · 구분선 · 코드 블록은 뺀다). 분류표를 따로 두지 않고 문서에서 센다.
# - 강제: 줄이 린트 · 컴파일이 막는다고 적었거나 강제 검출기(`Detector.blocks`)가 가리킨다.
# - 기계 검출: 강제가 아닌 검출기가 가리킨다. 일부만 강제된 줄도 여기다.
# - 사람 판정: 나머지.
# 검출기는 규칙 줄을 글이 아니라 지문으로 가리킨다. 줄의 글이 바뀌면 그 지문이 문서에 없어 린트가 멈춘다 — 검출기가 새 글과 맞는지 보고 `convention-audit --lines` 가 찍는
# 새 지문을 적는다.
# shortcut: 목록 · 표가 아닌 문단의 규칙은 세지 않는다, 문단의 규칙에 검출기를 붙이게 되면 문단도 읽는다.
# ------------------------------------------------------------------------------
RULE_FOLDER = "docs/agents/"
RULE_FILES = ("AGENTS.md", "CLAUDE.md")
BLOCKED, DETECTED, JUDGED = CATEGORIES = ("강제", "기계 검출", "사람 판정")
_RULE_LINE = re.compile(r"^\s*(?:(?:[-*]|\d+\.)\s+\S|\|)")
_TABLE_BORDER = re.compile(r"^\s*\|[\s|:-]+$")
_BLOCK_MARK = re.compile(r"강제|static_assert|#error|컴파일 오류|컴파일되지 않|컴파일이 막")


@dataclass(frozen=True)
class RuleLine:
    line: int
    digest: str
    text: str


def _is_rule_document(path: str) -> bool:
    return path in RULE_FILES or (path.startswith(RULE_FOLDER) and path.endswith(".md"))


def read_rule_lines(text: str) -> list[RuleLine]:
    """규칙 문서 글의 규칙 줄. 지문은 빈칸 차이를 보지 않는다."""
    list_rule: list[RuleLine] = []
    in_fence = False
    for number, line in enumerate(text.split("\n"), 1):
        if CODE_FENCE.match(line):
            in_fence = not in_fence
        elif in_fence or not _RULE_LINE.match(line):
            continue
        elif _TABLE_BORDER.match(line):
            list_rule.pop()   # 구분선 바로 위는 표의 머리다
        else:
            words = " ".join(line.split())
            list_rule.append(RuleLine(number, hashlib.sha1(words.encode("utf-8")).hexdigest()[:8], words))
    return list_rule


# ------------------------------------------------------------------------------
# 검출기 — 규칙 줄 하나를 어긴 자리를 글에서 찾는 식. 더할 때 고치는 곳은 `DETECTORS` 의 한 항목이다(걸리는 예 · 통과하는 예가 필수 칸이라 테스트가 따라온다).
# `blocks` 는 위반이 0 이라 린트로 올린 것이고 커밋을 막는다. 나머지는 명령만 내고, 위반이 0 이 되면 명령이 올리라고 알린다.
# 표본에서 오탐이 많은 규칙은 검출기를 두지 않는다(사람 판정). C++ 이름의 접두어 · 동사는 `naming-census` 가 본다.
# ------------------------------------------------------------------------------
CPP_SUFFIXES = (".h", ".cpp")
SHADER_FOLDER = "Content/engine/resource/shaders/"
TEXT_SUFFIXES = (*CPP_SUFFIXES, ".hlsl", ".hlsli", ".py", ".cmake", "CMakeLists.txt")
SHADER: dict[str, Any] = {"roots": ("Content/",), "suffixes": (".hlsl", ".hlsli", ".h"), "example_path": SHADER_FOLDER + "a.hlsl"}
SHADER_HEADER: dict[str, Any] = {"roots": ("Content/",), "suffixes": (".hlsli", ".h"), "example_path": SHADER_FOLDER + "a.hlsli"}
PYTHON: dict[str, Any] = {"roots": ("Scripts/",), "suffixes": (".py",), "skip": ("rules/convention_rules.py",), "example_path": "Scripts/common/a.py"}
CMAKE: dict[str, Any] = {"roots": ("",), "suffixes": (".cmake", "CMakeLists.txt"), "example_path": "cmake/a.cmake"}


@dataclass(frozen=True)
class Detector:
    id: str
    rule: str                                     # 규칙 줄 — `<문서>@<지문>`
    message: str
    find: Callable[[SourceFile], Iterable[int]]   # 어긴 자리(글의 위치)
    bad: str                                      # 걸리는 예
    good: str                                     # 통과하는 예
    blocks: bool = False
    roots: tuple[str, ...] = (SOURCE_ROOT,)
    suffixes: tuple[str, ...] = CPP_SUFFIXES
    skip: tuple[str, ...] = ()                    # 경로에 이 토막이 있으면 뺀다(그 일의 정본이 있는 자리)
    example_path: str = "Source/Engine/A.cpp"

    @property
    def document(self) -> str:
        return self.rule.partition("@")[0]

    @property
    def digest(self) -> str:
        return self.rule.partition("@")[2]

    def selects(self, path: str) -> bool:
        return path.startswith(self.roots) and path.endswith(self.suffixes) and not any(part in path for part in (*SKIP_FOLDERS, *self.skip))

    def find_lines(self, file: SourceFile) -> list[int]:
        return sorted({get_line_of(file.text, index) for index in self.find(file)})


def _match(pattern: str, view: str = "code") -> Callable[[SourceFile], Iterator[int]]:
    """정규식 하나로 찾는다. @p view 는 `SourceFile` 의 글(`code` · `code_with_macros` · `text`), 자리는 맞은 묶음이고 묶음이 없으면 맞은 글의 시작이다."""
    compiled = re.compile(pattern, re.M)
    return lambda file: (match.start(match.lastindex or 0) for match in compiled.finditer(getattr(file, view)))


def _match_without_comment(pattern: str, above: int) -> Callable[[SourceFile], Iterator[int]]:
    """@p pattern 가운데 그 줄과 위 @p above 줄에 주석이 없는 것."""
    find_all = _match(pattern)

    def find(file: SourceFile) -> Iterator[int]:
        for index in find_all(file):
            line = get_line_of(file.text, index)
            if not any("//" in row or "*/" in row for row in file.lines[max(0, line - 1 - above):line]):
                yield index

    return find


_ANONYMOUS = re.compile(r"\bnamespace\s*\{")
_INTERNAL_TYPE = re.compile(r"\b(?:struct|class)\s+\w*Internal\b[^;{]*\{")
_PARALLEL_CALL = re.compile(r"(?:\.|->|::)(parallelFor\w*)\s*\(")
_SHADER_FUNCTION = re.compile(r"^(?!\s*return\b)[ \t]*(?:\w+[ \t]+)+(\w+)[ \t]*\(", re.M)
_SHADER_OUT = re.compile(r"(?<=[(,])\s*(out|inout)\s+[^,()]*?\b(\w+)\s*(?:\[[^\]]*\]\s*)?(?=[,):])")
_SW_NAMESPACE = re.compile(r"^namespace\s+sw\b[\w:\s]*\{", re.M)
_SW_UNEXPECTED = re.compile(r"(?<![\w:])sw::unexpected\s*\(")


def _list_anonymous_blocks(file: SourceFile) -> list[tuple[int, int]]:
    """비어 있지 않은 익명 네임스페이스의 (여는 `{`, 닫는 `}`)."""
    list_block = [(match.end() - 1, match_brace(file.code, match.end() - 1)) for match in _ANONYMOUS.finditer(file.code)]
    return [(start, end) for start, end in list_block if file.code[start + 1:end].strip()]


def _is_at_depth_zero(code: str, start: int, index: int) -> bool:
    return code.count("{", start, index) == code.count("}", start, index)


def _find_loose_helpers(file: SourceFile) -> Iterator[int]:
    """자유 함수가 둘 이상인데 `XxxInternal` 이 없는 익명 블록."""
    for start, end in _list_anonymous_blocks(file):
        if _INTERNAL_TYPE.search(file.code, start, end):
            continue
        list_free = [span for span in find_function_spans(file.code[start + 1:end]) if "#" not in span.name and _is_at_depth_zero(file.code, start + 1, start + 1 + span.open_index)]
        if len(list_free) > 1:
            yield start


def _get_branch(code: str, index: int) -> tuple[int, ...]:
    """@p index 를 감싼 전처리 갈래(`#if` · `#else` …)의 자리 — 값이 같으면 같은 갈래다."""
    list_open: list[int] = []
    for match in DIRECTIVE.finditer(code, 0, index):
        if match.group(1).startswith("if"):
            list_open.append(match.start())
        elif match.group(1).startswith("el") and list_open:
            list_open[-1] = match.start()
        elif match.group(1) == "endif" and list_open:
            list_open.pop()
    return tuple(list_open)


def _find_repeated_anonymous_blocks(file: SourceFile) -> Iterator[int]:
    """같은 전처리 갈래의 둘째 익명 블록부터."""
    set_branch: set[tuple[int, ...]] = set()
    for start, _ in _list_anonymous_blocks(file):
        branch = _get_branch(file.code_with_macros, start)
        if branch in set_branch:
            yield start
        set_branch.add(branch)


def _find_sw_unexpected(file: SourceFile) -> Iterator[int]:
    for match in _SW_NAMESPACE.finditer(file.code):
        yield from (found.start() for found in _SW_UNEXPECTED.finditer(file.code, match.end(), match_brace(file.code, match.end() - 1)))


def _find_silent_parallel_calls(file: SourceFile) -> Iterator[int]:
    """람다를 받는 병렬 호출 가운데 위 일곱 줄과 호출 글에 주석이 없는 것. 본문이 다른 자리의 함수(`SW_DELEGATE_METHOD` · 작업 구조체)면 주석도 거기 있어 보지 않는다."""
    for match in _PARALLEL_CALL.finditer(file.code):
        close = match_paren(file.code, match.end() - 1)
        line = get_line_of(file.text, match.start())
        list_row = file.lines[max(0, line - 8):get_line_of(file.text, close)]
        if "]" in file.code[match.end():close] and "SW_DELEGATE_METHOD" not in file.code[match.end():close] and not any("//" in row or "*/" in row for row in list_row):
            yield match.start(1)


def _find_shader_free_functions(file: SourceFile) -> Iterator[int]:
    """구조체 밖에서 정의한 `형식 이름( … ) {`(이름에 `::` 없음). 진입점(`VSMain` · `PSMain` …)은 뺀다."""
    for match in _SHADER_FUNCTION.finditer(file.code):
        close = match_paren(file.code, match.end() - 1)
        if not match.group(1).endswith("Main") and re.match(r"\s*\{", file.code[close + 1:close + 200]) and _is_at_depth_zero(file.code, 0, match.start()):
            yield match.start(1)


def _find_shader_out_names(file: SourceFile) -> Iterator[int]:
    return (match.start(2) for match in _SHADER_OUT.finditer(file.code) if not re.match(match.group(1) + r"(?![a-z])", match.group(2)))


_SHADER_NUMBER = r"(?:float|int|uint|bool|half|min16float|double)\d?(?:x\d)?"

DETECTORS: tuple[Detector, ...] = (
    # --- C++ ------------------------------------------------------------------------------------------------------------------
    Detector("tu-helper-internal", "docs/agents/CppStyle.md@3357262b", "익명 네임스페이스의 자유 함수가 둘 이상이다 — TU 이름을 딴 `XxxInternal` 구조체 하나에 둔다", _find_loose_helpers,
             "namespace\n{\n    int a()\n    {\n    }\n    int b()\n    {\n    }\n}\n",
             "namespace\n{\n    struct AInternal\n    {\n        static int a()\n        {\n        }\n        static int b()\n        {\n        }\n    };\n    int c()\n    {\n    }\n}\n",
             roots=CODE_ROOTS, suffixes=(".cpp",)),
    Detector("anonymous-namespace-once", "docs/agents/CppStyle.md@b8d72500", "같은 전처리 갈래에 익명 네임스페이스가 또 있다 — 하나로 합친다", _find_repeated_anonymous_blocks,
             "namespace\n{\n    int a;\n}\nnamespace\n{\n    int b;\n}\n", "#if A\nnamespace\n{\n    int a;\n}\n#else\nnamespace\n{\n    int a;\n}\n#endif\n", roots=CODE_ROOTS, suffixes=(".cpp",)),
    Detector("static-free-function", "docs/agents/CppStyle.md@b8d72500", "자유 `static` 함수 — 익명 네임스페이스로 옮긴다", _match(r"^static\s+[\w:<>,*& \t]+\([^;{}=]*\)\s*(?:noexcept\s*)?\{"),
             "static int a( int x )\n{\n}\n", "struct A\n{\n    static int a()\n    {\n    }\n};\n", roots=CODE_ROOTS, suffixes=(".cpp",)),
    Detector("constant-alias", "docs/agents/CppStyle.md@428f0b83", "다른 상수의 같은 이름 별칭 — 쓰는 곳이 원본을 부른다", _match(r"\bconstexpr\s+[\w:<> ]+\s(k(?!MemoryTag\b|AssetType\b|Subsystem)\w+)\s*=\s*(?!T[A-Z]\w*::|\w*Traits::)[\w:]+::\1\s*;"),
             "constexpr int32 kLimit = Base::kLimit;\n", "constexpr int32 kLimit = Base::kOther;\nstatic constexpr MemoryTag kMemoryTag = Base::kMemoryTag;\nstatic constexpr bool kWraps = TPolicy::kWraps;\n", roots=CODE_ROOTS),
    Detector("shared-forward-declaration", "docs/agents/CommonStructures.md@2ee136c8", "공용 값 형식의 손 앞 선언 — `Core/CoreFwd.h` · `Engine/Base/EngineFwd.h`",
             _match(r"^[ \t]*(?:class|struct)\s+(?:SW_\w+\s+)?(AbsolutePath|Duration|AssetID|StateIO)\s*;"), "class Duration;\n", "class DurationRange;\nclass Duration\n{\n};\n",
             roots=CODE_ROOTS, skip=("Core/CoreFwd.h", "Engine/Base/EngineFwd.h")),
    Detector("optional-ternary", "docs/agents/CommonStructures.md@fe35076b", "`has_value() ? … : nullopt` — `transform` · `transformWith`", _match(r"has_value\(\)\s*(?:==\s*true\s*)?\?\s*(?:sw::)?optional<[^;]*:\s*(?:sw::)?nullopt\b"),
             "return _run.has_value() ? optional<int32>( _run->getX() ) : nullopt;\n", "return _run.transform( &Run::getX );\nreturn key.has_value() ? find( *key ) : nullopt;\n", roots=CODE_ROOTS),
    Detector("erase-begin", "docs/agents/CommonStructures.md@abc76d4f", "앞에서 지우기 — `VectorUtil::pushKeepingLast` · `keepLast`", _match(r"\b([\w.\->]+)\.erase\(\s*\1\.begin\(\)\s*(?:\)\s*;[^{]{0,120}?\1\.(?:push_back|emplace_back)\(|,\s*\1\.begin\(\)\s*\+[^;]*\1\.size\(\)\s*-)"),
             "if ( _list.size() == 3 )\n    _list.erase( _list.begin() );\n_list.push_back( x );\n", "_list.erase( _list.begin() );\nVectorUtil::keepLast( _list, 3 );\n", roots=CODE_ROOTS, skip=("Core/Algorithm/VectorUtil.h", "Core/Container/")),
    Detector("nearest-by-hand", "docs/agents/CommonStructures.md@1e4c617a", "손으로 고르는 가장 가까운 하나 — `NearestList`", _match(r"^[ \t]*((?:nearest|closest|best)\w*Distance\w*\s*=\s*[\w.]*[dD]istance\w*\s*;)"),
             "nearestDistance = distance;\n", "nearest.offer( item, distance );\nfloat32 bestDistance = maxDistance;\n"),
    Detector("next-id-by-hand", "docs/agents/CommonStructures.md@3b3ca2cd", "손 `_nextID++` — `IDAllocator`", _match(r"\b_next\w*ID\w*\s*\+\+|\+\+\s*_next\w*ID\w*"), "return _nextItemID++;\n", "return _idAllocator.allocate();\n",
             skip=("Core/Identity/IDAllocator.h", "Network/Connection/")),
    Detector("round-by-cast", "docs/agents/CommonStructures.md@e58d18ad", "0.5 를 더해 자르기 — `MathUtil::roundToIntClamped` · `roundToInt`", _match(r"static_cast<\s*u?int\w*\s*>\s*\([^;]*\+\s*0?\.5f?\s*\)\s*[;,)]"),
             "const int32 x = static_cast<int32>( value + 0.5f );\n", "const int32 x = static_cast<int32>( ( value + 0.5f ) * scale );\n"),
    Detector("narrow-size-write", "docs/agents/CommonStructures.md@6da7764f", "쓰는 길이를 잘라 좁힌다 — `WriteLimits::narrowLength`",
             _match(r"(?:\bwrite(?:Uint32|Value|<\s*uint32\s*>)?|<<)\s*\(?\s*static_cast<\s*uint32\s*>\(\s*[\w.\->()]+\.size\(\)\s*\)"),
             "archive << static_cast<uint32>( list.size() );\n", "const uint32 count = static_cast<uint32>( list.size() );\n"),
    Detector("owner-chain", "docs/agents/CommonStructures.md@fa748cb2", "소유자를 거친 손 조회 — `Component::findOwnerScene` · `findManager`", _match(r"getOwner\(\)(?:\.|->)get(?:Manager|PrimarySceneComponent)\(\)"),
             "getOwner().getManager();\n", "findManager();\n", roots=("Source/Game/",), example_path="Source/Game/A.cpp"),
    Detector("catalog-null-check", "docs/agents/CommonStructures.md@38e34461", "규칙 상태의 카탈로그 없음 검사 — 참조를 받는 생성자로 만든다", _match(r"if\s*\(\s*_pCatalog\s*==\s*nullptr\s*\)"),
             "if ( _pCatalog == nullptr )\n    return;\n", "if ( pCatalog == nullptr )\n    return;\n", roots=("Source/Game/",), skip=("Component.", "/Server/"), example_path="Source/Game/A.cpp"),
    Detector("world-origin-by-hand", "docs/agents/CommonStructures.md@d38f5aed", "원점 변환을 손으로 — `SceneComponent::setZeroOriginPosition`", _match(r"\bset(?:World|Local)Position\([^;]*[oO]rigin(?:\(\))?\.toLocal\b"),
             "setLocalPosition( origin.toLocal( p ) );\n", "setZeroOriginPosition( p );\nplay( sound, manager.getWorldOrigin().toLocal( p ) );\n", roots=("Source/Game/",), example_path="Source/Game/A.cpp"),
    Detector("os-header", "docs/agents/CppStyle.md@8d576f8b", "`PlatformOSHeaders.h` 가 이미 드는 OS 헤더를 직접 include 한다",
             _match(r"^[ \t]*#[ \t]*include[ \t]*<((?:[wW]indows|dlfcn|fcntl|pthread|unistd|sys/(?:mman|select|stat|time|types|wait|eventfd|inotify))\.h)>", "text"),
             "#include <unistd.h>\n", "#include \"Core/Base/PlatformOSHeaders.h\"\n#include <sys/epoll.h>\n", skip=("PlatformOSHeaders.h",)),
    Detector("sw-unexpected", "docs/agents/CppStyle.md@cf4bce18", "`namespace sw` 안의 `sw::unexpected(` — `unexpected(`", _find_sw_unexpected,
             "namespace sw\n{\n    return sw::unexpected( e );\n}\n", "using namespace sw;\nreturn sw::unexpected( e );\n", roots=CODE_ROOTS),
    Detector("placement-new", "docs/agents/CppStyle.md@046f4388", "맨 배치 생성 — `sw_placement_new`", _match(r"::\s*new\s*\("), "::new ( p ) T();\n", "sw_placement_new( p ) T();\n", roots=CODE_ROOTS, skip=("Core/Base/expected.h", "Core/Memory/")),
    Detector("exit-code-literal", "docs/agents/CppStyle.md@46308ffb", "종료 코드를 수로 적었다 — `ProcessExitCodes.json` 의 이름", _match(r"(?<![\w.>])(?:std::|::)?(?:_?exit|_Exit|quick_exit|ExitProcess)\s*\(\s*\d"),
             "std::_Exit( 3 );\n", "std::_Exit( ProcessExitCode::kCrash );\nlayer.exit( 3 );\n", roots=CODE_ROOTS),
    Detector("std-unique", "docs/agents/CppStyle.md@5c5bcd5c", "목록 전체의 `std::unique` — `VectorUtil::sortUnique` · `removeRepeated`", _match(r"\bstd::unique\s*\(\s*([\w.\->]+)\.begin\(\)\s*,\s*\1\.end\(\)"), "std::unique( list.begin(), list.end() );\n", "std::unique( first, list.end() );\n",
             roots=CODE_ROOTS, skip=("Core/Algorithm/", "Core/Container/")),
    Detector("count-as-none", "docs/agents/CppStyle.md@58243a6f", "끝 표식 `Count` 를 초기값으로 — `optional<E>` 나 실제 열거자", _match(r"(?<![=!<>])=\s*([\w:]+::Count)\s*;"), "Mode _mode = Mode::Count;\n",
             "constexpr uint32 kCount = static_cast<uint32>( Mode::Count );\nconst bool bUnknown = mode == Mode::Count;\n"),
    Detector("parallel-without-note", "docs/agents/CppStyle.md@37e942c2", "병렬 본문이 읽는 것 · 제 칸 · 공유 쓰기를 적은 주석이 없다", _find_silent_parallel_calls,
             "_pTask->parallelFor( count, [this]( uint32 i )\n{\n    run( i );\n} );\n", "_pTask->parallelFor( count, [this]( uint32 i )\n{\n    // 읽기: 입력. 쓰기: 제 칸 하나\n    run( i );\n} );\n", skip=("Core/Task/",)),
    Detector("byte-unit-literal", "docs/agents/CppStyle.md@2ff83bea", "바이트 단위를 수로 적었다 — `constant::memory::`", _match(r"\b1024\w*\s*\*\s*1024\b"), "constexpr uint64 kSize = 4 * 1024 * 1024;\n",
             "constexpr uint64 kSize = 4 * constant::memory::kBytesPerMegabyte;\n"),
    Detector("compiler-macro", "docs/agents/CppStyle.md@eaf73047", "맨 플랫폼 · 컴파일러 매크로 — `SW_PLATFORM_*` · `SW_COMPILER_*`",
             _match(r"^[ \t]*#[ \t]*(?:if|elif|ifdef|ifndef)\b[^\n]*\b(_WIN32|_WIN64|_MSC_VER|__clang__|__GNUC__|__linux__|__ANDROID__|__EMSCRIPTEN__|_M_X64|_M_ARM64|__x86_64__|__aarch64__)\b", "code_with_macros"),
             "#if defined( _MSC_VER )\n#endif\n", "#if SW_COMPILER_MSVC\n#endif\n", roots=CODE_ROOTS, skip=("TargetMacroCheck.h",)),
    Detector("watch-getter", "docs/agents/CppStyle.md@493b6e41", "필드 하나를 돌려주는 감시 getter — 그 필드에 `PROPERTY( Watch = … )`",
             _match(r"\b(FUNCTION)\(\s*Watch\b[^)]*\)\s*(?:\[\[nodiscard\]\]\s*)?(?:bool|u?int(?:8|16|32|64)|float(?:32|64))\s+\w+\(\)\s*const\s*(?:noexcept\s*)?\{\s*return\s+_\w+;\s*\}"),
             "FUNCTION( Watch = \"a\" )\nint32 getA() const { return _a; }\n", "FUNCTION( Watch = \"a\" )\nint32 getA() const { return _a + _b; }\nFUNCTION( Watch = \"b\" )\nPhase getPhase() const { return _phase; }\n"),
    Detector("defer-without-reason", "docs/agents/Gameplay.md@8c3613cd", "미루는 까닭이 없다 — 호출 자리에 한 줄 적거나 프레임 시스템으로 옮긴다", _match_without_comment(r"\bdeferPostTickOnComponent\s*\(", 4),
             "context.deferPostTickOnComponent( *this, body );\n", "// 사건: 문이 열릴 때 한 번\ncontext.deferPostTickOnComponent( *this, body );\n", skip=("GameObject/Tick/", "Object/Component/Component")),
    Detector("test-term", "CLAUDE.md@f477b229", "`시험` — 업계 용어 `테스트`", _match(r"(?<!승급 )시험(?!음|대\b|\s*(?:해\s*본|해\s*보|삼아))", "text"), "// 시험이 만든 값\n", "// 테스트가 만든 값\n// 시험해 본 값\n// 승급 시험\n",
             roots=(SOURCE_ROOT, "Test/", "Scripts/", "cmake/", SHADER_FOLDER), suffixes=TEXT_SUFFIXES, skip=(*PYTHON["skip"], "Progression/")),
    Detector("std-filesystem", "docs/agents/AssetLoading.md@98046f64", "`std::filesystem` — `PlatformFileUtil`", _match(r"\bstd\s*::\s*filesystem\b"), "std::filesystem::exists( p );\n", "PlatformFileUtil::exists( p );\n", roots=CODE_ROOTS, blocks=True),
    Detector("with-editor", "docs/agents/FolderLayout.md@c36ad078", "`WITH_EDITOR` 갈래 — 에디터 기능은 `Source/Editor` 나 키트의 `Editor/` 에 둔다", _match(r"\bWITH_EDITOR\b", "code_with_macros"), "#if WITH_EDITOR\n#endif\n",
             "#if SW_DEV\n#endif\n", roots=CODE_ROOTS, blocks=True),
    Detector("list-clipper", "docs/agents/EditorUI.md@9c6756b9", "`ImGuiListClipper` 를 바로 쓴다 — `EditorVirtualList`", _match(r"\bImGuiListClipper\b"), "ImGuiListClipper clipper;\n", "EditorVirtualList list;\n", skip=("EditorVirtualList",), blocks=True),
    Detector("get-instance", "docs/agents/CppStyle.md@c56dd82e", "`getInstance()` — `getSubsystem<T>()`", _match(r"::getInstance\s*\(\s*\)|\bstatic\s[^;{}()]*\bgetInstance\s*\("), "Foo::getInstance();\n", "document.getInstance();\n", blocks=True),
    # --- 셰이더 ---------------------------------------------------------------------------------------------------------------
    Detector("shader-short-name", "docs/agents/NamingCpp.md@cf835fa2", "뜻이 없는 지역 · 매개변수 이름", _match(r"(?:\b" + _SHADER_NUMBER + r"|\b[A-Z]\w*)[ \t]+([a-zA-Z]|idx|inst|dtid)\b(?=\s*(?:[=;,)]|\[\s*\w*\s*\]))"),
             "float t = 1.0;\n", "float time = 1.0;\nreturn t;\n", **SHADER),
    Detector("shader-out-prefix", "docs/agents/NamingCpp.md@392fcd17", "`out` / `inout` 매개변수 이름이 그 낱말로 시작하지 않는다", _find_shader_out_names, "void f( out float3 color )\n", "void f( out float3 outColor, inout Ray inoutRay )\n", **SHADER),
    Detector("shader-free-function", "docs/agents/NamingCpp.md@de0b80c6", "공유 헤더의 자유 함수 — 구조체의 멤버로 옮긴다", _find_shader_free_functions, "float getDepth( float2 uv )\n{\n}\n", "float Depth::get( float2 uv )\n{\n}\n", **SHADER_HEADER),
    Detector("shader-array-prefix", "docs/agents/NamingCpp.md@86e785a6", "고정 크기 지역 배열 이름이 `arr` 로 시작하지 않는다",
             _match(r"^[ \t]+(?:const[ \t]+|static[ \t]+)*" + _SHADER_NUMBER + r"[ \t]+(?!_|arr[A-Z]|k[A-Z]|g_|s_)(\w+)\s*\[\s*\w+\s*\]\s*[;=]"), "    float weight[4];\n", "    float arrWeight[4];\n    float _arrWeight[4];\n", **SHADER),
    Detector("shader-numthreads", "docs/agents/NamingCpp.md@82f1ce6c", "`[numthreads]` — `SW_NUMTHREADS( x, y, z )`", _match(r"\[\s*numthreads\b"), "[numthreads( 8, 8, 1 )]\n", "SW_NUMTHREADS( 8, 8, 1 )\n", blocks=True, **SHADER),
    # --- CMake · Python ---------------------------------------------------------------------------------------------------------
    Detector("cmake-macro", "docs/agents/NamingCpp.md@b1b03b72", "윗줄에 까닭이 없는 `macro()` — `function()` 과 `PARENT_SCOPE`", _match(r"(?:\A|^(?![ \t]*#)[^\n]*\n)[ \t]*(macro)\s*\(", "text"), "function(sw_b)\nendfunction()\nmacro(sw_a)\n", "function(sw_a)\nendfunction()\n# 호출자 범위에서 find_package 를 불러야 한다\nmacro(sw_b)\n", blocks=True, **CMAKE),
    Detector("python-check-name", "docs/agents/NamingCpp.md@2314515c", "`check_` 함수 — `find_<what>_problems` · `require_` · `validate_`", _match(r"^[ \t]*def (_?check_)", "text"), "def check_names() -> None:\n",
             "def find_name_problems() -> list[str]:\n", blocks=True, **PYTHON),
)


def find_violations(file: SourceFile, list_detector: Iterable[Detector]) -> list[tuple[int, str]]:
    """@p file 에서 찾은 (줄, 검출기 id)."""
    return sorted((line, detector.id) for detector in list_detector if detector.selects(file.path) for line in detector.find_lines(file))


def find_stale_rules(map_digest: Mapping[str, Iterable[str]]) -> list[Problem]:
    """검출기가 가리키는 줄이 @p map_digest(문서 → 지문)에 없는 것. 없는 문서는 보지 않는다."""
    return [Problem(f"검출기 `{detector.id}`({detector.message})가 가리키는 규칙 줄 {detector.digest} 이 바뀌었거나 없다", detector.document,
                    fix=f"새 글과 맞는지 보고 `py -3 -m Scripts convention-audit --lines` 의 지문을 {Path(__file__).name} 에 적는다")
            for detector in DETECTORS if detector.document in map_digest and detector.digest not in map_digest[detector.document]]


class ConventionsRule(LintRule):
    id = "conventions"
    group = "모양"
    blocks = "규칙 문서가 금지한 꼴(강제 검출기) · 검출기가 가리키는 규칙 줄이 바뀐 것"
    why_not_type = "언어 · 표준 라이브러리가 주는 이름과 셰이더 · CMake · Python 의 꼴이라 형식으로 못 막고, 문서 글은 컴파일러가 보지 않는다"
    caches_inspect = True

    def selects(self, path: str) -> bool:
        return _is_rule_document(path) or any(detector.blocks and detector.selects(path) for detector in DETECTORS)

    def inspect(self, file: SourceFile) -> list[Any]:
        if _is_rule_document(file.path):
            return [rule.digest for rule in read_rule_lines(file.text)]
        return [list(found) for found in find_violations(file, (detector for detector in DETECTORS if detector.blocks))]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Any]]) -> list[Problem]:
        map_digest = {path: list_digest for path, list_digest in found.items() if _is_rule_document(path)}
        if scope.whole_repo:
            map_digest = {**{detector.document: [] for detector in DETECTORS}, **map_digest}   # 지운 문서도 낡은 가리킴이다
        map_message = {detector.id: detector.message for detector in DETECTORS}
        return find_stale_rules(map_digest) + [Problem(f"{map_message[detector_id]}({detector_id})", path, line) for path, list_found in found.items() if path not in map_digest
                                               for line, detector_id in list_found]

    def self_check(self) -> None:
        for detector in DETECTORS:
            assert detector.selects(detector.example_path), detector.id
            assert detector.find_lines(SourceFile(detector.example_path, detector.bad)), f"{detector.id}: 걸리는 예를 놓쳤다"
            assert not detector.find_lines(SourceFile(detector.example_path, detector.good)), f"{detector.id}: 통과하는 예를 잡았다"


# ------------------------------------------------------------------------------
# 명령 `convention-audit`
# ------------------------------------------------------------------------------
def _audit_file(root: Path, list_id: tuple[str, ...], path: str) -> list[tuple[str, int, str]]:
    """파일 하나의 위반(피클하려고 모듈 최상위에 둔다)."""
    text = read_text(root / path, errors="replace", encoding="utf-8-sig")
    if text is None:
        raise FileNotFoundError(path)
    return [(path, *found) for found in find_violations(SourceFile(path, text), (detector for detector in DETECTORS if detector.id in list_id))]


def classify_rules(list_rule: Iterable[RuleLine], document: str, list_rule_id: Iterable[str]) -> list[tuple[RuleLine, str, str]]:
    """규칙 줄마다 (줄, 분류, 지키는 검출기 id). @p list_rule_id 는 린트 규칙 id 다 — 줄이 백틱으로 적었으면 강제다."""
    map_detector: dict[str, list[Detector]] = collections.defaultdict(list)
    for detector in DETECTORS:
        if detector.document == document:
            map_detector[detector.digest].append(detector)
    set_mark = {f"`{rule_id}`" for rule_id in list_rule_id}
    list_result: list[tuple[RuleLine, str, str]] = []
    for rule in list_rule:
        list_detector = map_detector.get(rule.digest, [])
        if any(not detector.blocks for detector in list_detector):
            category = DETECTED
        elif list_detector or _BLOCK_MARK.search(rule.text) or any(mark in rule.text for mark in set_mark):
            category = BLOCKED
        else:
            category = JUDGED
        list_result.append((rule, category, " · ".join(detector.id for detector in list_detector)))
    return list_result


class ConventionAuditCommand(Command):
    """
    규칙 문서(docs/agents/*.md · AGENTS.md · CLAUDE.md)의 줄마다 무엇이 지키는지와, 기계 검출이 찾은 위반을 낸다.

      py -3 -m Scripts convention-audit                     위반 모두와 검출기 · 문서별 수
      py -3 -m Scripts convention-audit owner-chain         검출기 하나의 위반
      py -3 -m Scripts convention-audit --summary           수만
      py -3 -m Scripts convention-audit --lines             규칙 줄마다 분류 · 지문(검출기를 더하거나 고칠 때 적는다)

    위반은 실패가 아니다(커밋을 막는 것은 린트 conventions 의 강제 검출기다). 검출기가 가리키는 규칙 줄이 바뀌었으면 실패로 끝난다.
    """

    name = "convention-audit"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("detectors", nargs="*", metavar="검출기", help="볼 검출기 id(없으면 모두)")
        parser.add_argument("--summary", action="store_true", help="위반 줄 없이 수만 낸다")
        parser.add_argument("--lines", action="store_true", help="규칙 줄마다 분류 · 지문을 낸다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_detector = [detector for detector in DETECTORS if not args.detectors or detector.id in args.detectors]
        if unknown := set(args.detectors) - {detector.id for detector in DETECTORS}:
            self.parser.error(f"없는 검출기 {', '.join(sorted(unknown))}(있는 것: {', '.join(detector.id for detector in DETECTORS)})")
        list_file = list_repo_files(context.root)
        map_rule = {path: read_rule_lines(read_text(context.root / path) or "") for path in list_file if _is_rule_document(path)}
        map_class = {path: classify_rules(list_rule, path, find_rules(context.root)) for path, list_rule in map_rule.items()}
        if args.lines:
            for path, list_class in map_class.items():
                for rule, category, detector_ids in list_class:
                    output.data(f"{path}:{rule.line}: {category}{f'({detector_ids})' if detector_ids else ''} {rule.digest} {rule.text[:100]}")
            return ExitCode.PASSED

        list_path = [path for path in list_file if any(detector.selects(path) for detector in list_detector)]
        list_found = flat_map_in_interpreters(functools.partial(_audit_file, context.root, tuple(detector.id for detector in list_detector)), list_path)
        map_message = {detector.id: detector.message for detector in list_detector}
        if not args.summary:
            for path, line, detector_id in list_found:
                output.data(Problem(map_message[detector_id], path, line, severity=Severity.WARNING, code=detector_id).format())
        violation_count = collections.Counter(detector_id for _, _, detector_id in list_found)
        output.data(f"\n검출기 {len(list_detector)} 개, 위반 {len(list_found)} 곳")
        for detector in list_detector:
            note = "  (린트)" if detector.blocks else "" if violation_count[detector.id] else "  (0 곳 — blocks=True 로 린트에 올린다)"
            output.data(f"  {violation_count[detector.id]:5} {detector.id}{note}")
        if not args.detectors:
            output.data("\n규칙 줄 " + " · ".join(CATEGORIES))
            total = collections.Counter(category for list_class in map_class.values() for _, category, _ in list_class)
            for path, list_class in map_class.items():
                count = collections.Counter(category for _, category, _ in list_class)
                output.data("  " + " ".join(f"{count[category]:5}" for category in CATEGORIES) + f"  {path}")
            output.data("  " + " ".join(f"{total[category]:5}" for category in CATEGORIES) + f"  모두 {total.total()}")
        list_stale = find_stale_rules({path: [rule.digest for rule in list_rule] for path, list_rule in map_rule.items()})
        for problem in list_stale:
            output.problem(problem)
        return ExitCode.FAILURE if list_stale else ExitCode.PASSED
