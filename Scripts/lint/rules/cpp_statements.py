"""
Scripts/lint/rules/cpp_statements.py

cpp-style 규칙 — 문장 모양 판정과 규칙 클래스 `CppStyleRule`(형식 쪽 판정은 `cpp_types.py`).
"""

from __future__ import annotations

import functools
import json
import re
from pathlib import Path
from typing import Callable, Mapping

from common.command_output import Problem
from common.cpp_text import NAMESPACE_OPEN, find_anonymous_namespaces, find_gap_list, find_param_list_end, get_line_of, is_our_cpp, match_body_open, match_brace, strip_code, strip_comments_and_strings
from common.include_graph import QUOTED_INCLUDE
from common.project_constants import ONLINE_KIT_ROOT
from common.project_paths import CODE_ROOTS, SOURCE_ROOT, TEST_FRAMEWORK_ROOT, is_test_path, to_source_form
from common.repo_index import LintScope, get_repo_digest, get_repo_file_set, list_folder_files, open_facts
from lint.source_facts import collect_classes, collect_pch_closure, list_sources, open_include_facts, resolve_edges
from lint.lint_rule import ExceptionTable, LintRule, SourceFile
from lint.rules import cpp_types
from lint.rules.cpp_types import (FREE_FUNCTION, Finding, HINT, PROPERTY_CTOR_PENDING, extract_header_property_defaults, find_bit_field_run_problems,
                                  find_bool_flag_problems, find_declaration_order_problems, find_free_function_problems, find_multiple_base_problems,
                                  find_paren_init_problems, find_unmarked_enum_problems,
                                  find_pass_key_base_problems, find_property_ctor_problems, find_pure_interface_export_problems, find_state_mutator_problems,
                                  find_static_owner_problems, find_std_member_problems, inspect_property_ctor_constants)


# ------------------------------------------------------------------------------
# cpp-style 의 문장 · 식 판정 — 반복문 중괄호(규칙 17) · 범위 검사 차례(18) · if 초기식(19) · if/else 중괄호(21) · case 중괄호(22) · 시설이 있는 표준 함수와 쓰지 않는 것(23 ~ 26) · 세 부분 이상인 조건(29). 규칙 설명은 `cpp_statements.py` 머리에 있다.
# ------------------------------------------------------------------------------
CONTROL_HEAD = re.compile(r"(?<![\w.])(if|for|while|switch)\s*(?:constexpr\s*)?\(|(?<![\w.])do\b")
LOOP_HEAD = re.compile(r"(?<![\w.:])(for|while)\s*\(")


def find_statement_end(code: str, index: int) -> int:
    """@p index 에서 시작하는 문장 하나(블록 · 제어문 · 식 문장)가 끝난 바로 뒤 자리입니다. 제어문은 몸통까지, `if` 는 `else` 갈래까지 넣는다."""
    while index < len(code) and code[index].isspace():
        index += 1
    if index >= len(code):
        return index
    if code[index] == "{":
        return match_brace(code, index) + 1
    head = CONTROL_HEAD.match(code, index)
    if head is not None and head.group(1) is not None:
        end = find_statement_end(code, find_param_list_end(code, head.end()) + 1)
        if head.group(1) == "if":
            after = re.compile(r"\s*else\b").match(code, end)
            if after is not None:
                end = find_statement_end(code, after.end())
        return end
    if head is not None:   # do 몸통 while ( … );
        end = find_statement_end(code, head.end())
        tail = re.compile(r"\s*while\s*\(").match(code, end)
        return code.index(";", find_param_list_end(code, tail.end())) + 1 if tail else end
    depth = 0
    for position in range(index, len(code)):
        char = code[position]
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
            if depth < 0:
                return position
        elif char == ";" and depth == 0:
            return position + 1
    return len(code)


def _find_loops_without_braces(code: str) -> list[tuple[int, int]]:
    """중괄호 없는 반복문 몸통의 (머리 `)` 바로 뒤, 몸통 끝) 자리입니다(규칙 17). `do { } while ( … );` 의 꼬리는 몸통이 `;` 라 빠진다."""
    spans = []
    for match in LOOP_HEAD.finditer(code):
        close = find_param_list_end(code, match.end())
        body = close + 1
        while body < len(code) and code[body].isspace():
            body += 1
        if body >= len(code) or code[body] in "{;":
            continue
        spans.append((close + 1, find_statement_end(code, body)))
    return spans


def find_loop_brace_problems(code: str) -> list[tuple[int, str]]:
    """반복문은 늘 중괄호를 둔다(규칙 17)."""
    return [(get_line_of(code, start), "반복문 몸통은 한 줄이어도 중괄호로 감싼다(CppStyle.md Braces)") for start, _ in _find_loops_without_braces(code)]


IF_HEAD = re.compile(r"(?<![\w.])if\s*(?:constexpr\s*)?\(")


def _find_if_init_statements(code: str) -> list[tuple[int, int, int]]:
    """`if ( init; cond )` 의 (`if` 자리, 초기식 끝 `;` 자리, 머리를 닫는 `)` 자리)입니다(규칙 19). 괄호 · 중괄호 안(람다)의 `;` 는 세지 않는다."""
    found = []
    for match in IF_HEAD.finditer(code):
        close = find_param_list_end(code, match.end())
        depth = 0
        for position in range(match.end(), close):
            char = code[position]
            if char in "([{":
                depth += 1
            elif char in ")]}":
                depth -= 1
            elif char == ";" and depth == 0:
                found.append((match.start(), position, close))
                break
    return found


def find_if_init_problems(code: str) -> list[tuple[int, str]]:
    """`if` 초기식을 짚는다(규칙 19)."""
    return [(get_line_of(code, start), "`if` 초기식 대신 앞 줄의 지역 변수로 둔다(`else if` 면 else 를 중괄호로 감싼다, CppStyle.md Layout and branches)")
            for start, _, _ in _find_if_init_statements(code)]


ELSE_HEAD = re.compile(r"\s*else\b")
ELSE_IF_HEAD = re.compile(r"\s*if\s*(?:constexpr\s*)?\(")
NESTED_CONTROL = re.compile(r"(?:if|for|while|switch|do|try)\b")


def _count_statements(code: str, start: int, end: int) -> int:
    """[@p start, @p end) 안 깊이 0 문장 수입니다(블록 · 제어문은 하나). 문장 끝이 앞으로 가지 않으면 멈춘다(짝이 깨진 글 끝에서 돌지 않게)."""
    count = 0
    position = start
    while True:
        while position < end and code[position].isspace():
            position += 1
        if position >= end:
            return count
        statement_end = find_statement_end(code, position)
        if statement_end <= position:
            return count + 1
        count += 1
        position = statement_end


def _read_branch(code: str, raw: str, start: int) -> tuple[int, int, bool, bool]:
    """
    if · else 갈래 몸통의 (시작, 끝, 중괄호인가, 중괄호가 있어야 하는가). 몸통이 한 줄 문장 하나가 아니면(문장 여럿 · 여러 줄 · 주석 · 전처리 줄 · 안쪽 제어문 · 빈 블록)
    중괄호가 있어야 한다. 줄은 원문(@p raw)으로 센다. 지운 주석 · 전처리 줄도 몸통을 여러 줄로 만들기 때문이다.
    """
    body = start
    while body < len(code) and code[body].isspace():
        body += 1
    if body >= len(code):
        return body, body, False, False
    if code[body] == "{":
        close = match_brace(code, body)
        first = body + 1
        while first < close and code[first].isspace():
            first += 1
        single = _count_statements(code, body + 1, close) == 1 and "\n" not in raw[body + 1:close].strip() and NESTED_CONTROL.match(code, first) is None
        return body, close + 1, True, single is False
    end = max(find_statement_end(code, body), body + 1)
    return body, end, False, "\n" in raw[body:end].strip() or NESTED_CONTROL.match(code, body) is not None


def _find_if_chains(code: str, raw: str) -> list[tuple[int, list[tuple[int, int, bool, bool]]]]:
    """`if` / `else if` / `else` 사슬마다 (`if` 자리, 갈래 목록)입니다. `else if` 의 `if` 는 앞 사슬에 들어 따로 세지 않는다."""
    chains = []
    for match in IF_HEAD.finditer(code):
        if re.search(r"\belse\s*$", code[max(0, match.start() - 16):match.start()]):
            continue
        branches = []
        position = find_param_list_end(code, match.end()) + 1
        while True:
            branch = _read_branch(code, raw, position)
            branches.append(branch)
            after = ELSE_HEAD.match(code, branch[1])
            if after is None:
                break
            nested = ELSE_IF_HEAD.match(code, after.end())
            if nested is None:
                branches.append(_read_branch(code, raw, after.end()))
                break
            position = find_param_list_end(code, nested.end()) + 1
        chains.append((match.start(), branches))
    return chains


def find_if_brace_problems(code: str, raw: str) -> list[tuple[int, str]]:
    """한 줄 if 몸통은 중괄호 없이 쓰고, 사슬의 한 갈래가 중괄호를 받으면 모든 갈래가 받는다(규칙 21)."""
    problems = []
    for _, branches in _find_if_chains(code, raw):
        if any(needs for _, _, _, needs in branches):
            problems += [(get_line_of(code, body), "if/else 사슬의 한 갈래가 중괄호를 받으면 모든 갈래가 받는다(CppStyle.md Braces)")
                         for body, _, braced, _ in branches if braced is False]
        else:
            problems += [(get_line_of(code, body), "한 줄 if 몸통은 중괄호 없이 쓴다(CppStyle.md Braces)") for body, _, braced, _ in branches if braced]
    return problems


CASE_LABEL = re.compile(r"(?:case\b|default\s*:)")
LABEL_COLON = re.compile(r"(?<!:):(?!:)")
TRAILING_BREAK = re.compile(r"(?<![\w.])break\s*;\s*\Z")
SWITCH_HEAD = re.compile(r"(?<![\w.])switch\s*\(")


def _find_case_bodies(code: str) -> list[list[tuple[int, int, bool, int]]]:
    """switch 마다 본문 있는 case 의 (라벨 자리, 본문 시작, 중괄호인가, 문장 수) 목록입니다. 안쪽 블록(중첩 switch)의 라벨은 그 switch 가 센다."""
    switches = []
    for match in SWITCH_HEAD.finditer(code):
        opening = match_body_open(code, match.end())
        if opening is None:
            continue
        open_brace = opening.end() - 1
        close = match_brace(code, open_brace)
        labels: list[tuple[int, int]] = []   # (라벨 자리, 라벨 `:` 바로 뒤)
        position = open_brace + 1
        while position < close:
            if code[position] == "{":
                position = match_brace(code, position) + 1
                continue
            label = CASE_LABEL.match(code, position) if code[position - 1].isspace() or code[position - 1] in ";{}:" else None
            if label is None:
                position += 1
                continue
            colon = LABEL_COLON.search(code, label.end() - 1 if label.group().endswith(":") else label.end(), close)
            if colon is None:
                break
            labels.append((position, colon.end()))
            position = colon.end()
        cases = []
        for index, (label_start, body_start) in enumerate(labels):
            body_end = labels[index + 1][0] if index + 1 < len(labels) else close
            count = _count_statements(code, body_start, body_end)
            if count == 0:
                continue
            if count > 1 and TRAILING_BREAK.search(code, body_start, body_end):
                count -= 1   # 끝 `break;` 는 case 를 닫는 말이라 일로 세지 않는다(`x(); break;` 는 문장 하나 꼴)
            first = body_start
            while code[first].isspace():
                first += 1
            cases.append((label_start, body_start, code[first] == "{", count))
        switches.append(cases)
    return switches


def find_case_brace_problems(code: str) -> list[tuple[int, str]]:
    """문장 둘 이상인 case 는 중괄호를 받고, 그러면 본문 있는 case 가 모두 받는다(규칙 22)."""
    problems = []
    for cases in _find_case_bodies(code):
        if any(braced or count > 1 for _, _, braced, count in cases):
            problems += [(get_line_of(code, label), "case 본문이 문장 둘 이상이면 중괄호를 받고, 그러면 본문 있는 case 가 모두 받는다(CppStyle.md Layout and branches)")
                         for label, _, braced, _ in cases if braced is False]
    return problems


# 정규식 하나로 한 번 훑는다(무늬마다 따로 훑으면 저장소 전체에서 1.6 배 느렸다). `std::getenv` · `std::atoi` 는 `::` 뒤 이름 갈래가 잡는다.
# 머리의 앞보기는 갈래들의 첫 글자 모음이다. 자리마다 뒤보기 갈래를 다 돌기 전에 한 글자로 걸러 파일당 5.7 -> 0.5 ms 다. 갈래를 더하면 첫 글자도 넣는다
# (`test_cpp_style` 이 옛 꼴과 결과를 견준다). 장치 하나가 감싼 원시 함수는 읽기 · 쓰기 · 지우기 짝과 플랫폼마다의 이름을 한 갈래에 모두 둔다.
# `free` 는 넣지 않는다: 할당기 멤버(`PoolAllocator::free` · `SpanAllocator::free`)와 글자로 가를 수 없고, 남은 C `free` 는 남의 C API(`__cxa_demangle` ·
# `backtrace_symbols` · emscripten)가 malloc 으로 준 메모리를 돌려주는 자리다.
BANNED_CALL = re.compile(r"(?=[:acdefgltuCFGLmnpQrsSvw_])(?:std::(?<!\wstd::)(?:(?P<function>function\b)|(?P<clock>chrono::(?:steady_clock|system_clock|high_resolution_clock)\b)|(?P<abort>abort\s*\()"
                         r"|(?P<lock>(?:mutex|shared_mutex|recursive_mutex|timed_mutex|lock_guard|unique_lock|scoped_lock|shared_lock)\b)"
                         r"|(?P<atomic>atomic(?:\s*<(?!(?:[^<>;]|<[^<>;]*>)*>\s*::)|_(?!(?:thread|signal)_fence\b)\w+))"
                         r"|(?P<async>async\b)|(?P<optional>optional\b)|(?P<trig>(?:(?:a?(?:sin|cos|tan)|atan2|sqrt|fabs|floor|ceil|round|pow|exp|log2?|fmod)f?|abs|min|max|clamp|is(?:nan|inf|finite))\s*[(<])"
                         r"|(?P<container>(?:vector|array|deque|list|forward_list|(?:unordered_)?(?:multi)?(?:map|set)|queue|priority_queue|stack|basic_string|w?string|u(?:8|16|32)string)\b)"
                         r"|(?P<thread>(?:thread|jthread|this_thread)\b)|(?P<condition>(?:condition_variable(?:_any)?|cv_status)\b)|(?P<once>(?:call_once|once_flag)\b)"
                         r"|(?P<view>w?string_view\b)|(?P<pair>(?:make_)?pair\b)|(?P<location>source_location\b)|(?P<sort>(?:stable_)?sort\s*\()"
                         r"|(?P<smartptr>(?:unique_ptr|shared_ptr|weak_ptr|make_unique|make_shared|enable_shared_from_this|(?:static|const)_pointer_cast)\b)"
                         r"|(?P<range>(?:any_of|all_of|none_of|count(?:_if)?|reverse|remove(?:_if)?)\s*\(\s*(?P<list>[\w.:>()\[\]-]+?)(?:\.|->)begin\(\)\s*,\s*(?P=list)(?:\.|->)end\(\)))"
                         r"|(?<![\w.>])(?:(?P<getenv>(?:(?:secure_|_w?)?getenv(?:_s)?|_w?dupenv_s|GetEnvironmentVariable\w*)\s*\()"
                         r"|(?P<setenv>(?:(?:un)?setenv|_?w?putenv(?:_s)?|SetEnvironmentVariable\w*)\s*\()|(?P<atoi>(?:ato(?:i|l|ll|f)|(?:str|wcs)to(?:u?ll?|[fd]|ld|u?imax))\s*\()"
                         r"|(?P<printf>(?:f|v|vf|w|fw)?printf\s*\()|(?P<bytes>mem(?:cpy|move|set|cmp)\s*\()|(?P<stderr>stderr\b)|(?P<stdout>stdout\b)|(?P<assert>assert\s*\()|(?P<rand>s?rand\s*\()"
                         r"|(?P<system>(?:_?w?system|_?w?popen|CreateProcess\w*|posix_spawnp?|fork|exec[lv]p?e?)\s*\()"
                         r"|(?P<osclock>(?:QueryPerformance(?:Counter|Frequency)|clock_gettime|gettimeofday|GetTickCount(?:64)?|timeGetTime)\s*\()"
                         r"|(?P<dlopen>(?:dlopen|dlsym|dlclose|dlerror|LoadLibrary\w*|FreeLibrary|GetProcAddress|GetModuleHandleEx\w*)\s*\()|(?P<sscanf>(?:sw|s)scanf(?:_s)?\s*\()"
                         r"|(?P<malloc>(?:malloc|calloc|realloc|_aligned_(?:malloc|realloc|free)|aligned_alloc|posix_memalign)\s*\()"
                         r"|(?P<sourcefile>__(?:FILE__|func__|FUNCTION__|builtin_(?:FILE|LINE|COLUMN|FUNCTION|source_location))(?!\w))"
                         r"|(?P<new>new\s+(?!\()[A-Za-z_:]))"
                         r"|(?P<libm>(?<![\w>)\]])::(?:a?(?:sin|cos|tan)|atan2|sqrt|fabs|floor|ceil|round|pow|exp|log2?|fmod)f?\s*\(|(?<![\w.>:])(?:a?(?:sin|cos|tan)|atan2|sqrt|fabs|floor|ceil|round|pow|exp|log2?|fmod)f\s*\())")
BANNED_FACILITY = {
    "function": ("std::function", "Delegate · MulticastDelegate"),
    "clock": ("std::chrono 시계", "MonotonicClock · Stopwatch · Deadline · WallClock"),
    "osclock": ("OS 시계(QueryPerformanceCounter · clock_gettime 류)", "MonotonicClock · WallClock"),
    "abort": ("std::abort", "reportFatalError · SW_LOW_LEVEL_FATAL"),
    "lock": ("std:: 잠금", "sw::mutex · sw::spin_lock 과 scoped_lock.h 가드"),
    "atomic": ("std::atomic", "sw::atomic(형질 조회 `std::atomic<T>::is_always_lock_free` 와 펜스는 둔다)"),
    "getenv": ("getenv 류", "Process::tryReadEnvironment"),
    "setenv": ("setenv · unsetenv · putenv 류", "Process::trySetEnvironment · Process::tryUnsetEnvironment"),
    "atoi": ("atoi · strtol 류", "StringUtil 의 수 읽기(parseInt · parseUint64 · parseDecimalPrefix)"),
    "trig": ("표준 수학 함수", "MathUtil 의 같은 함수(삼각함수의 float32 판은 결정적 구현)"),
    "libm": ("표준 수학 함수", "MathUtil 의 같은 함수(삼각함수의 float32 판은 결정적 구현)"),
    # 아래는 규칙 24(Never 목록)
    "printf": ("printf", "SW_LOG_*_ID · Process::writeStandardOutput"),
    "stderr": ("stderr 직접 쓰기", "internal::LowLevelReportUtil::writeStandardError · SW_LOW_LEVEL_*"),
    "stdout": ("stdout 직접 쓰기", "Process::writeStandardOutput"),
    "assert": ("assert", "SW_ASSERT"),
    "rand": ("rand", "DeterministicRandom32 · SecureRandom"),
    "system": ("system · 프로세스 띄우기", "Process::execute · Process::launch"),
    "dlopen": ("dlopen 류", "DynamicLibrary::loadAt · DynamicLibraryView::findSymbol · DynamicLibrary::findLibraryBaseContaining"),
    "sscanf": ("sscanf", "StringUtil 의 수 읽기 · split"),
    "async": ("std::async", "TaskSubsystem · sw::thread"),
    "malloc": ("malloc 류", "MemoryBlock · LinearAllocator · PoolAllocator"),
    "new": ("raw new", "스마트 포인터 · Core/Container · sw_placement_new"),
    # 규칙 25
    "container": ("std:: 컨테이너", "Core/Container 의 sw::vector · sw::array · sw::map · sw::string 류(std 구성에서는 std 형식 별칭)"),
    # 규칙 26
    "optional": ("std::optional", "sw::optional"),
    # 규칙 23 — 자체 것과 섞이던 표준 이름(사용자 지시 2026-12-26)
    "thread": ("std::thread · std::this_thread", "sw::thread · thread::id · ThreadUtil(getCurrentThreadID · yield) · MonotonicClock::sleep · Process::getUsableProcessorCount"),
    "condition": ("std:: 조건 변수", "sw::condition_variable"),
    "once": ("std::call_once", "함수 지역 static const"),
    "view": ("std::string_view", "sw::string_view · sw::wstring_view"),
    "pair": ("std::pair", "sw::pair · sw::make_pair"),
    "location": ("std::source_location", "sw::source_location"),
    "sourcefile": ("__FILE__ · __func__ 류", "sw::source_location::current() 의 file_name() · function_name() · line()"),
    "smartptr": ("std:: 스마트 포인터", "sw::unique_ptr · sw::shared_ptr · sw::weak_ptr · sw::make_unique · sw::make_shared(Core/Memory/Memory.h)"),
    "bytes": ("memcpy · memmove · memset · memcmp", "Memory::copy · Memory::move · Memory::set · Memory::compare"),
    "sort": ("std::sort · std::stable_sort", "VectorUtil::sort · VectorUtil::sortRange(안정 정렬은 SortStability::Stable)"),
    "range": ("목록 전체를 도는 표준 알고리즘", "ContainerUtil::containsIf · countIf · VectorUtil::allOf · reverse · removeIf · removeValue"),
    "contains": ("`x.find( k ) != x.end()` 비교", "ContainerUtil::contains( x, k )"),
    "epsilon": ("MathUtil 값과 같은 지역 허용 오차", "MathUtil::kEpsilon · kLooseEpsilon · kCoarseEpsilon"),
}
#: 이름이 허용 오차이고 값이 1e-6 · 1e-4 · 1e-3 인 지역 상수(규칙 23 `epsilon`, CppStyle.md Constants). 다른 값 · 하한 · 틈은 걸리지 않는다.
LOCAL_EPSILON = re.compile(r"\bk\w*(?:Epsilon|Tolerance|Slack|Rounding)\w*\s*=\s*(?:1(?:\.0*)?[eE]-0?[346]|0\.000001|0\.0001|0\.001)f?\s*;")
#: 찾은 반복자를 `end()` 와 견주고 버리는 꼴(규칙 23 `contains`). 반복자를 받아 쓰는 자리는 견줌의 앞이 이름 하나라 걸리지 않는다.
_CHAIN_LINK = r"[\w:]+(?:\[[^\[\]]*\]|\(\))?"
DISCARDED_FIND = re.compile(rf"(?<![\w.>:\]\)])(?P<receiver>(?:{_CHAIN_LINK}(?:\.|->))*?{_CHAIN_LINK})(?:\.|->)find\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)\s*(?:!=|==)\s*(?P=receiver)(?:\.|->)c?end\(\)")
# 손으로 쓴 split 반복(규칙 26): 반복문 안에서 구분자를 find 로 찾고(`end = text.find( … )`) `substr( start, end - start )` 로 자른 뒤 `start = end + 1` 로 넘어간다.
HAND_SPLIT_SUBSTR = re.compile(r"\.substr\s*\(\s*(?P<start>\w+)\s*,\s*(?P<end>\w+)\s*-\s*(?P=start)\s*\)")


def _find_hand_split_loops(code: str) -> list[int]:
    """손으로 쓴 split 반복문의 머리 자리입니다(규칙 26). 같은 반복문 안에 find 로 받은 끝 · 그 끝으로 자른 substr · 끝 다음으로 옮긴 시작이 함께 있는 꼴 하나만 본다."""
    if ".substr" not in code:
        return []
    found = []
    for match in LOOP_HEAD.finditer(code):
        opening = match_body_open(code, match.end())
        if opening is None:
            continue
        close = match_brace(code, opening.end() - 1)
        loop = code[match.start():close + 1]
        body = code[opening.end():close]
        for cut in HAND_SPLIT_SUBSTR.finditer(loop):
            start, end = re.escape(cut.group("start")), re.escape(cut.group("end"))
            if re.search(rf"\b(?:size_t|auto|u?int(?:32|64))\s+{start}\s*=", body):
                continue   # 시작이 몸통 안에서 새로 선다 — 이어 가며 자르는 split 이 아니라 한 번 자르는 토큰 읽기다
            if re.search(rf"\b{end}\s*=\s*[^;]*\.find(?:_first_of)?\s*\(\s*'", loop) and re.search(rf"\b{start}\s*=\s*{end}\s*\+\s*1\s*;", loop):
                found.append(match.start())
                break
    return found


def find_facility_ban_problems(code: str, relative: str) -> list[Finding]:
    """엔진 시설이 있는 표준 · C 함수와 손으로 쓴 split 반복을 짚는다(규칙 23~26). 시설 자신의 구현은 `_facilityOwner` 에 `경로|종류`(`BANNED_FACILITY` 의 열쇠 · `split`) → 까닭으로 둔다.
    파일 하나를 통째로 빼지 않는다 — 한 종류의 구현이라는 까닭이 그 파일의 다른 금지까지 덮었다."""
    hint = f"(CppStyle.md Existing facilities). 그 시설의 구현이면 {HINT.format('_facilityOwner')} `경로|종류` 로 적는다"
    list_finding: list[Finding] = []
    matches = [(match.lastgroup, match.start()) for match in BANNED_CALL.finditer(code)]
    if "find(" in code and "end()" in code:
        matches += [("contains", match.start()) for match in DISCARDED_FIND.finditer(code)]
    matches += [("epsilon", match.start()) for match in LOCAL_EPSILON.finditer(code)]
    for facility_type, start in matches:
        name, facility = BANNED_FACILITY[facility_type]
        list_finding.append((get_line_of(code, start), f"{name} 대신 {facility} 를 쓴다{hint}", "_facilityOwner", f"{relative}|{facility_type}"))
    list_finding += [(get_line_of(code, start), f"손으로 쓴 split 반복 대신 StringUtil::split · forEachToken · forEachLine 을 쓴다{hint}", "_facilityOwner", f"{relative}|split")
                     for start in _find_hand_split_loops(code)]
    return list_finding


RANGE_OPERAND = r"(?:[^&|()?:;{}<>=]|::|->|<[\w:\s,*&]*>|\((?:[^()]|\([^()]*\))*\))+?"
RANGE_CHECK = re.compile(r"(?:(?<=[(=,?:;{!])|(?<=&&)|(?<=\|\|)|(?<=\breturn))(?P<lead>\s*)(?P<value>[A-Za-z_][\w.\[\]]*(?:->[\w.\[\]]+)*)\s*(?P<op>>=|>)\s*(?P<low>"
                         + RANGE_OPERAND + r")\s*&&\s*(?P=value)\s*(?:<=|<)(?!<)")


def find_range_check_problems(code: str) -> list[tuple[int, str]]:
    """범위 검사 `value >= kMin && value <= kMax` 를 짚는다(규칙 18). 읽는 차례대로 `kMin <= value && value <= kMax` 로 쓴다."""
    if "&&" not in code:
        return []
    return [(get_line_of(code, match.start("value")), f"범위 검사는 `{match.group('low').strip()} {'<=' if match.group('op') == '>=' else '<'} {match.group('value')} && {match.group('value')} …` 차례로 쓴다"
                                                      "(CppStyle.md Layout and branches)") for match in RANGE_CHECK.finditer(code)]


CONDITION_HEAD = re.compile(r"\b(?:if|while)\b(?:\s*constexpr)?\s*\(")
LOGICAL_OPERATOR = re.compile(r"&&|\|\|")
MAX_CONDITION_OPERATORS = 1   # 부분 둘까지


def _find_long_condition_problems(code: str) -> list[tuple[int, str]]:
    """`&&` · `||` 로 이은 부분이 셋 이상인 `if` · `while` 조건을 짚는다(규칙 29). 람다 몸통 안의 연산자는 세지 않는다."""
    if "&&" not in code and "||" not in code:
        return []
    list_problem: list[tuple[int, str]] = []
    for head in CONDITION_HEAD.finditer(code):
        paren_depth, brace_depth, operator_count, position = 1, 0, 0, head.end()
        while position < len(code) and paren_depth > 0:
            letter = code[position]
            if letter == "{":
                brace_depth += 1
            elif letter == "}":
                brace_depth -= 1
            elif brace_depth == 0:
                if letter == "(":
                    paren_depth += 1
                elif letter == ")":
                    paren_depth -= 1
                elif LOGICAL_OPERATOR.match(code, position):
                    operator_count += 1
                    position += 1
            position += 1
        if operator_count > MAX_CONDITION_OPERATORS:
            list_problem.append((get_line_of(code, head.start()), f"조건의 부분이 {operator_count + 1} 개다 — 부분에 지역 변수로 이름을 붙여 둘 이하로 줄인다(`const bool bX = …;`)"))
    return list_problem


# ------------------------------------------------------------------------------
# C++ 모양 규칙 중 컴파일러가 보지 않는 열을 본다. 규칙 문서만 있고 검사가 없어 어긋남이 퍼졌던 자리다(2026-11-05 — 선언 순서 위반 1240 곳 · bool 깃발 1228 칸).
# 왜 형식이 아니라 린트인가. 여섯 다 C++ 문법으로 막을 수 없다(멤버 순서 · 칸 형식의 선택 · 익명 네임스페이스 수 · 함수가 놓인 타입 · include 자리).
#
# 1. 선언 순서(`docs/agents/CppStyle.md` "Constructors and fields"): public 멤버 변수 → 생성자 · 소멸자 → … → private 함수(따로 된 접근 구역) → private 멤버 변수(마지막).
#    - public 멤버 변수가 함수 뒤에 온다 · private/protected 멤버 변수 뒤에 함수가 온다 · private/protected 함수와 변수가 한 구역에 섞였다.
# 2. 깃발 칸(`docs/agents/CppStyle.md` "bit packing"): 생성자가 있는 형식의 `bool _b<이름>` 멤버 대신 `uint8 _b<이름> : 1`. 주소를 쓰는 칸(ImGui `&b` · 출력 인자) · 여러 스레드가 따로 쓰는
#    이웃 칸(같은 바이트 경합)은 `bool` 로 두고 그 줄에 `NOLINT(sw-bool-flag): <이유>` 를 적는다. 생성자가 없는 형식(집합체 — 중괄호 · 지정 초기화로 만든다)은 보지 않는다:
#    C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않으므로 `bool _bX{ false }` 가 맞다(같은 까닭을 줄마다 적던 예외 주석 550 여 곳을 규칙이 대신 안다).
# 3. 익명 네임스페이스(`docs/agents/CppStyle.md Helpers`): 빈 블록 없음. 블록 수(`.cpp` 에 하나, 전처리 갈래가 갈리면 갈래마다)와 자유 `static` 함수는 이 규칙이 세지 않고 검토가 본다.
# 4. 주인 우선(`docs/agents/CppStyle.md Helpers`): 헤더의 static 함수만 든 타입(이름은 보지 않는다 — Util · Scanner · Rules …)이 같은 헤더의 타입 하나(열거 · 템플릿 · I 인터페이스 제외)를
#    함수 서명 절반 이상에서 받으면, 그 함수는 그 타입의 (static) 멤버다. 주인이 정말 없는 것은 `Scripts/lint/tables/CppStyle.json` 의 `_staticOwner` 에 까닭을 적는다.
# 5. 중괄호 안 헤더 include: X-매크로 표(`.xxx`) · 인라인 본문(`.inl`) 말고는 `#include` 가 이름공간 · 클래스 · 함수 몸통 안에 있으면 안 된다.
#    2026-11-05 — 파일을 합치는 일회용 스크립트가 "마지막 include 뒤" 에 헤더를 붙여 클래스 몸통 · 배열 초기값 안에 들어갔고, 다른 헤더가 먼저 끌어와
#    `#pragma once` 로 비어 있어 컴파일러가 알리지 않았다.
# 6. 끊긴 비트필드 묶음: 같은 접근 구역의 비트필드 사이에 다른 칸이 있으면 묶음마다 바이트를 따로 먹는다(전처리 갈래로 끊긴 것은 보지 않는다).
# 7. 온라인 키트의 프로토콜 표: 키트 서버는 `OnlineProtocolService`, 키트 클라이언트는 `OnlineProtocolClient` 로 선다. 인터페이스 · 기반(`IOnlineServerService` · `OnlineClientService`)을 직접 잇는 것은 C++ 로 막을 수 없다 — 테스트의 가짜가 같은 인터페이스를 이어야 한다.
#    예외는 없다. 계정 클라이언트의 재접속 게이트도 기반(`OnlineServiceClient::holdSessionRequests`)으로 옮겼다(2026-11-07).
# 8. 게임 넷 메시지 표: 넷 키트 · 엔진 세션 · 게임의 메시지는 서술자 표(`NetMessageTable` · `NetTableHandler`, `Foundation/Network/Message/NetMessageTable.h`)로 선다.
#    손 종류 상수(`NetKitMessageRange::kX + n`), 손 마스크(`1u << ( NetXMessage::kY - … )`), 종류 손 디스패치(`context._type ==`)는 마스크에서 종류를 빠뜨리거나
#    메시지를 더하고 와이어 버전을 올리지 않는 결함을 다시 낸다(2026-11-07 — 16 곳). 표가 마스크 · 디스패치 · 와이어 해시를 낸다.
#
# 9. 기반 클래스는 하나(사용자 2026-11-08 — 다중 상속은 최소로): 서브시스템이 창구 인터페이스를 함께 상속하지 않고 구현을 멤버로 들어 건다
#    (`SubsystemCollection::exposeMember` · 모듈 창구 `SW_MODULE_PROVIDER` · `getPublishedProvider`). `enable_shared_from_this` 도 센다(자기 참조는 `weak_ptr` 멤버로 둔다).
#    예외는 `Scripts/lint/tables/CppStyle.json` 의 `_multipleBase` 에 `경로|클래스` → 까닭으로 적는다(플랫폼 COM · 빈 기반 최적화 · 역할 인터페이스 묶음).
#    전체 실행(`--all`)은 더는 없는 예외 자리도 위반으로 센다.
# 10. 상태와 그것을 바꾸는 논리는 한 타입(`docs/agents/CppStyle.md Helpers` — 규칙 4 의 `.cpp` 짝): `.cpp` 에 정의한 상태 타입(공개 칸, 이름이 `…Internal` 아님)의 공개 칸을
#    같은 파일 `…Internal` 의 static 함수가 `const` 아닌 참조 · 포인터(`outX` 이름 말고 — 한 번 채우는 기록은 제외)로 받아 바꾸는 수가 문턱 이상이면 위반이다.
#    문턱 `_stateMutatorMinFunctions` 과 예외 `_stateMutator`(`경로|타입` → 까닭)는 `Scripts/lint/tables/CppStyle.json`, 전체 실행은 낡은 예외도 센다.
# 11. 브라우저 JS 는 C++ 안에 쓰지 않는다(`EM_JS` · `EM_ASYNC_JS` · `EM_ASM…`): 매크로 본문을 C++ 포맷터가 C++ 로 다뤄 `=>` · `!==` 를 띄우고, 브라우저 JS 가 링크 뒤
#    문법 오류로 멈췄다(2026-11-09 — IDBFS 마운트 · URL 열기). 기능 옆 `Web/*.js` Emscripten 라이브러리(addToLibrary)에 두고 C++ 는 `extern "C"` 로 선언한다
#    (PlatformWeb.cmake 가 모두 링크에 넘긴다). 예외는 없다.
# 12. 델리게이트는 `SW_DELEGATE_FUNCTION` · `SW_DELEGATE_METHOD` · `SW_DELEGATE_LAMBDA` 로 붙인다(사용자 2026-11-20): 맨 `X::create<&f>()` · `X::create( 람다 )` 는
#    종류마다 함수를 템플릿 인자로 주는지 생성자 인자로 주는지 달라 모양을 외워야 한다. 매크로가 그 공개 함수로 펼쳐지므로 접근 제어로 막지 못한다.
#    `Core/Delegate/` (맨 API 의 정의 · 구현 · 그 테스트)만 뺀다.
# 13. 패스키는 `PassKey` 를 물려받는다(2026-11-29): 칸 · 함수 없이 인자 없는 생성자를 숨기고 friend 가 있거나 이름이 …Key · …Token · …Fence 인 형식이 바탕을 빠뜨리면
#    값으로 복사돼 멤버에 들고 나갈 수 있다. 어느 빈 형식이 열쇠인지 C++ 이 모르므로 형식으로 못 막는다. 칸이 있는 증표(`RHIChecked*` — 복사가 계약)는 꼴에서 빠진다.
#    열쇠가 아닌 같은 꼴은 `Scripts/lint/tables/CppStyle.json` 의 `_passKey` 에 `경로|클래스` → 까닭으로 적는다.
# 14. 형식이 보이는 `auto`(`docs/agents/CppStyle.md` Types): 초기식이 `this` · 캐스트 · 리터럴 · `new` · `make_unique` · `make_shared` 인 `auto` 변수는 그 형식 이름으로 적는다.
#    `auto` 는 반복자 · 구조적 바인딩 · 람다 · 긴 템플릿 형식에만 둔다. 2026-11-29 clang-tidy readability-qualified-auto 를 기계 적용해 반복자를 `auto*` 로 바꿨다 —
#    SW_ENABLE_STL_CONTAINER 구성의 std 반복자는 포인터가 아니라 깨진다. 같은 문법이 두 쓰임을 다 받으니 형식으로 못 막고, 초기식 꼴로 가린다. 예외는 없다.
# 15. `!` 부정 금지(`docs/agents/CppStyle.md` Booleans): `!x` 대신 `x == false`, 포인터는 `p == nullptr`. readability-implicit-bool-conversion 은 `uint8 _b<이름> : 1`
#    깃발과 부딪혀 껐다. `(void)!call()`(glibc warn_unused_result 를 끄는 관용구)만 뺀다. 포인터를 bool 로 쓰는 `if ( p )` 는 형식 정보가 있어야 가릴 수 있어
#    이 린트가 잡지 못한다(저장소 린트에 libclang AST 길이 없다).
# 16. 시간 길이는 `Duration`(`docs/agents/CppStyle.md` Constants 의 시각 · `Duration` 줄): 이름이 …Seconds · …Delay · …Timeout · …Duration · …Interval · …Cooldown 인
#    실수(float32 · float · float64 · double) 멤버 칸(PROPERTY 이든 아니든) · constexpr 상수 · 함수 인자 · 반환형. 매 프레임 deltaTime 과 그 누적 · 남은 시간 · 시간 위치는
#    실수가 맞아 이름 낱말 표 `_durationFloatNames`(정규식) 로 뺀다. 줄 머리의 `_` 없는 선언은 지역 변수라 보지 않는다.
# 17. 반복문은 늘 중괄호(`docs/agents/CppStyle.md` Braces): `for` · `while` 몸통이 `{` 로 열리지 않으면 짚는다. clang-format InsertBraces 는 `if` 까지 감싸
#    "한 줄 if 는 중괄호 없음" 과 부딪히고, clang-tidy readability-braces-around-statements 도 같은 까닭으로 껐다. `do { } while ( … );` 꼬리는 몸통이 `;` 라 빠진다.
# 18. 범위 검사 차례(`docs/agents/CppStyle.md` Layout and branches): `v >= lo && v <= hi` 를 짚는다. 수직선 차례 `lo <= v && v <= hi` 로 읽게 한다.
#    왼쪽 값 앞이 연산자(`a + v >= lo`)면 묶음이 달라 보지 않는다.
# 19. `if` 초기식 금지(`docs/agents/CppStyle.md` Layout and branches): `if ( init; cond )` 의 머리 괄호 깊이 0 에 `;` 가 있으면 짚는다. 초기식은 앞 줄 지역 변수로 두고,
#    `else if` 는 else 를 중괄호로 감싼다. 합법 C++17 이라 컴파일러가 막지 않는다.
# 20. PROPERTY 칸의 상수 기본값은 선언 자리(`docs/agents/CppStyle.md` Constants "조절 값은 데이터다"): 생성자 초기화 목록이 PROPERTY 칸에 상수를 넣으면 짚는다.
#    생성자는 비트필드와 인자로 계산한 값만 넣는다. 선언 기본값이 있는 칸은 초기화된 것으로 보고, 그와 다른 상수는 생성자마다 다른 값으로 둔다.
#    `.cpp` 는 같은 이름 헤더의 클래스까지 본다(헤더는 `evaluate` 가 `repo_index` 색인으로 읽는다). 어느 칸이 PROPERTY 인지는 리플렉션 매크로라 C++ 형식으로 못 막는다.
# 21. if/else 중괄호(`docs/agents/CppStyle.md` Braces): 몸통이 한 줄 문장 하나면 중괄호 없이 쓰고, 사슬의 한 갈래라도 중괄호가 있어야 하면(문장 여럿 · 여러 줄 · 주석 ·
#    전처리 줄 · 안쪽 제어문 · 빈 블록) 모든 갈래가 받는다. clang-format InsertBraces 는 한 줄 if 까지 감싸 규칙 17 과 같은 까닭으로 쓰지 않는다.
# 22. case 중괄호(`docs/agents/CppStyle.md` Layout and branches): 문장 둘 이상인 case(끝 `break;` 는 세지 않는다)는 중괄호를 받고, 그러면 같은 switch 의 본문 있는 case 가 모두 받는다.
# 23. 엔진 시설이 있는 표준 · C 함수(`docs/agents/CppStyle.md` Existing facilities · Locks): `std::function` · `std::chrono` 시계와 OS 시계(`QueryPerformanceCounter` ·
#    `clock_gettime` 류) · 환경 변수 읽기 · 쓰기 · 지우기(`getenv` · `setenv` · `unsetenv` · `putenv` · `Get/SetEnvironmentVariable` 류) · `atoi` · `strtol` 류 · libm 삼각함수
#    (`std::sin` · `::atan2` · `sinf` 류) · `std::abort` · `std::` 잠금 · `std::atomic` 값(형질 조회 `std::atomic<T>::…` 와 펜스는 둔다).
#    자체 형식 · 창구가 있는 나머지 표준 이름도 같다(사용자 지시 2026-12-26 — 자체 것과 섞이지 않게): `std::thread` · `this_thread` · 조건 변수 · `call_once` · `string_view` · `pair` ·
#    스마트 포인터 · `memcpy` 류 · `MathUtil` 에 있는 수학 함수(`sqrt` · `min` · `isnan` 류) · `std::sort` · 목록 전체를 도는 `any_of` · `all_of` · `none_of` · `count_if` · `reverse` · `remove_if`.
#    마지막 갈래는 `X.begin(), X.end()` 꼴만 짚는다. 일부 구간만 도는 자리와 반복자를 돌려받는 `find_if` 는 표준 알고리즘이 맞는 도구라 두고, 창구가 없는 이름(`std::move` ·
#    `lower_bound` · `fill` · `log10` · 형질)도 둔다.
#    부른 자리는 `sw::source_location` 하나로 받아 `std::source_location` 과 `__FILE__` · `__func__` · `__FUNCTION__` · `__builtin_FILE` 류도 짚는다. `__LINE__`(매크로의 이름 이어 붙이기)과
#    함수 서명 매크로(`__PRETTY_FUNCTION__` · `__FUNCSIG__`, 형식 이름을 읽는다)는 대신할 값이 없어 둔다.
#    std 헤더 include 를 막을 수 없어 형식으로 못 막는다. 시설 자신의 구현(잠금 원시 · 시계 · 환경 읽기 · 치명 보고 · 일부러 죽는 개발 기능)은
#    `Scripts/lint/tables/CppStyle.json` 의 `_facilityOwner`(`경로|종류` → 까닭)에 둔다. 파일을 통째로 빼면 그 파일의 다른 금지까지 빠진다.
# 24. Existing facilities 표의 "쓰지 않는 것" 열(`docs/agents/CppStyle.md`): `printf` · `stderr` · `stdout` 직접 쓰기 · `assert` · `rand` · `system` 과 프로세스 띄우기(`popen` · `CreateProcess` · `fork` · `exec*`) ·
#    `dlopen` 류(`dlsym` · `dlclose` · `LoadLibrary` · `FreeLibrary` · `GetProcAddress`) · `sscanf` · `std::async` · `malloc` 류(정렬 할당 포함) · raw `new`.
#    규칙 23 과 같은 정규식 · 같은 `_facilityOwner` 를 쓴다(로거 · 공유 라이브러리 · CRT 메모리 백엔드가 시설 자신이다). 주석 · 문자열 · 멤버 호출(`x.rand()`)은 보지 않는다.
# 25. `std::` 컨테이너 금지(`docs/agents/CppStyle.md` Existing facilities 의 컨테이너 줄): `Core/Container/` 의 sw 형식을 쓴다. std 구성(`SW_ENABLE_STL_CONTAINER`)에서
#    sw 이름이 std 형식 별칭이라 std 이름을 직접 써도 컴파일러가 막지 않는다. 여러 스레드가 동시에 만지는 고정 버퍼는 레이스 탐지기를 피해 C 배열로 둔다.
#    sw 컨테이너 헤더 자신과 STL · 서드파티 상호 운용 자리는 `_facilityOwner` 에 둔다.
# 26. `std::optional` 과 손으로 쓴 split 반복(`docs/agents/CppStyle.md` Errors 의 `std::optional` 금지, CommonStructures.md "글" 의 나누기 줄): `sw::optional`,
#    `StringUtil::split` · `forEachToken` · `forEachLine` 을 쓴다. split 판정은 좁은 꼴 하나다 — 반복문 안에서 글자 구분자를 find 로 찾고
#    `substr( start, end - start )` 로 자른 뒤 `start = end + 1` 로 넘어간다. 시작 변수가 몸통 안에서 새로 서는 한 번짜리 토큰 읽기는 뺀다.
# 27. 머리 주석의 `@file` 은 실제 파일 이름이다(끝이 맞는 경로도 받는다). 파일을 옮기거나 나눌 때 머리를 그대로 두어 194 곳이 옛 이름을 적고 있었다.
#    이름을 지우면 어긋날 수 없지만 3400 여 파일을 고쳐야 해 다른 갈래와 부딪힌다. `move-source` 는 옮긴 파일의 `@file` 을 새 이름으로 바꾼다.
# 28. 앞 선언으로 충분한 헤더 include(`docs/agents/CppStyle.md` "Includes and layers"): Source 헤더가 include 한 헤더의 클래스를 포인터 · 참조 · 함수 선언의
#    인자 · 반환으로만 쓰면 `class X;` 로 바꾸고 include 는 .cpp 로 옮긴다. 규칙 문서에만 있어 2026-12-12 에 439 헤더 525 곳이 남아 있었다.
#    판정(`lint/rules/cpp_types.py`)은 거짓 후보가 커밋을 막지 않게 보수적이고, include 한 헤더의 글이 필요해 `evaluate` 가 색인으로 낸다.
#    완전한 형식이 필요한데 판정이 못 보는 자리는 `Scripts/lint/tables/CppStyle.json` 의 `_forwardDeclaration` 에 `헤더|include` → 까닭으로 적는다.
# 29. 세 부분 이상인 조건(`docs/agents/CppStyle.md` "C++ style"): `if` · `while` 조건에 `&&` · `||` 가 둘 이상이면 짚는다. 부분에 지역 변수로 이름을 붙여 둘 이하로 줄인다.
#    람다 몸통(`{ … }`) 안의 연산자는 그 조건의 부분이 아니라 세지 않는다. 문서에만 있어 08b3585ef6 이 네 부분짜리 조건을 넣고도 통과했다. 예외는 없다.
# 30. 순수 인터페이스에 내보내기 매크로를 붙이지 않는다(CppStyle.md "DLL 내보내기 매크로"): 함수가 모두 순수 가상 · `= default` · `= delete` 이고 순수 가상이 있는 클래스에
#    `SW_…API` 가 붙으면 짚는다. 가져오는 쪽은 inline 소멸자 · vtable 을 가져오기 심볼로 찾는데, 내보내는 DLL 의 어느 TU 도 그 헤더를 include 하지 않으면 심볼이 없다.
#    합법 C++ 이고 Release 는 인라인으로 가려 Debug 링크에서야 진다(6dc328a348 — IServerService · IAutomationStepContext). 클래스 안 본문 · 본문 없는 선언 · static 멤버 ·
#    선언을 모르는 매크로 줄(`REFLECT_BODY()` · `SW_SUBSYSTEM_SLOT`)이 있으면 매크로가 필요할 수 있어 보지 않는다. 예외는 없다.
# 31. std 로 바꿔 끼우는 컨테이너에는 std 에 없는 공개 멤버 함수를 두지 않는다(`cpp_types.find_std_member_problems`).
# 32. 파일마다 `namespace sw` 블록 하나(`docs/agents/CppStyle.md` Helpers, 사용자 결정 2026-12-25): 같은 이름(전체 경로)의 블록이 둘이면 사이에 무엇이 있든 짚는다. `#if` 갈래는 블록
#    안에 두고, include · 전역 매크로 · std 특수화는 블록 앞이나 뒤로 옮긴다. `namespace sw { namespace internal { … } }` 안쪽 블록도 센다(판정은 `common/cpp_text.py`).
#    블록 뒤에 둔 생성 코드(`.gen.inl`)의 특수화를 써야 해 합칠 수 없는 곳만 예외 `_splitNamespace` 에 까닭과 함께 둔다. 다시 여는 것은 합법 C++ 이라 형식으로 못 막는다.
# 33. 헤더의 자유 함수(`docs/agents/CppStyle.md` Helpers): `.h` · `.inl` 의 이름공간 범위 함수를 짚는다. 규칙 4 는 정적 전용 형식만 보아 자유 함수 421 개가 남아 있었다(2026-12-26).
#    남는 것은 연산자 · std 와 바꿔 끼우는 이름 · 셰이더와 같이 읽는 이름 · `formatstring` 뿐이다(사용자 결정 2026-12-29). 연산자와 한정 없이 부르는 std 이름(`swap` · `begin`/`end` · `to_string`)은
#    판정이 빼고, 나머지는 `_freeFunction` 에 `경로|함수` → 까닭으로 적는다. 자유 함수는 합법 C++ 이라 형식으로 못 막는다.
# 34. `Internal` 꼬리(`docs/agents/NamingCpp.md` C++ 표): `.cpp` 의 TU 도우미 구조체 하나만 `<TU 이름>Internal`(테스트는 `<대상>TestInternal` · `<대상>BenchInternal`)을 쓴다.
#    헤더 형식과 다른 이름의 `…Internal` 은 짚는다. 파일 줄기가 `…Internal` 인 TU 는 그 이름을 쓴다. 이름 짓기는 C++ 로 막을 수 없다. 예외는 없다.
#
# 35. 생성자 초기화 목록의 칸은 중괄호(`docs/agents/CppStyle.md` "Constructors and fields"): `_x( … )` 를 짚는다. 반복자 쌍(`x.begin()` 에서 시작)은 뺀다. 소괄호도 합법 C++ 이라 형식으로 못 막는다.
#    소괄호가 있어야 뜻이 맞는 템플릿 전달 · 할당자 생성은 `_parenInit` 에 `경로|칸` → 까닭으로 적는다.
#
# 36. 원시 포인터는 `p`, bool 은 `b` 접두어(`docs/agents/NamingCpp.md` Pointers and containers). 형식에 이름을 묶는 일은 C++ 가 못 막는다. 예외는 없다.
#
# 37. 이름(`hashed_string`)은 `const hashed_string&` 로 받는다(`docs/agents/NamingCpp.md`). 값으로 받는 것도 합법 C++ 이라 형식으로 못 막는다.
#
# 38. `ENUM()` 없는 열거(`docs/agents/CppStyle.md` Reflection): `Source/` 의 이름 있는 열거 정의를 짚는다. 표식 없는 열거도 합법 C++ 이라 형식으로 못 막는다.
#    반사 단계가 닿지 않는 자리(`cpp_types.NOT_REFLECTED`) · 클래스 템플릿 · 함수 안 · `#if` 아래는 뺀다. 불투명 id 처럼 반사하지 않는 열거는 `_unmarkedEnum` 에 `경로|이름` → 까닭으로 적는다.
#
# `py -3 -m Scripts lint cpp-style` 로 돌리고, 커밋 훅이 staged 파일에 돌린다.
# ------------------------------------------------------------------------------
ONLINE_CORE_FOLDER = ONLINE_KIT_ROOT + "OnlineCore/"  # 프로토콜 표의 기반(OnlineProtocolService)이 사는 곳 — 기반은 인터페이스를 잇는다
ONLINE_INTERFACE_PATTERN = re.compile(r"public\s+(IOnlineServerService|OnlineClientService)\b")


# ------------------------------------------------------------------------------
# 1) 검사
# ------------------------------------------------------------------------------


def find_pending_property_ctor_problems(root: Path, found: Mapping[str, list[Finding]]) -> list[Problem]:
    """`.cpp` 생성자의 자리를 짝 헤더의 PROPERTY 칸과 견준다. 헤더는 내용 해시 색인으로 읽는다(커밋 훅이 스테이지 밖 파일을 inspect 에서 읽지 않는다)."""
    map_pending = {path: [finding for finding in list_finding if finding[2] == PROPERTY_CTOR_PENDING] for path, list_finding in found.items()}
    map_pending = {path: list_finding for path, list_finding in map_pending.items() if list_finding}
    if not map_pending:
        return []
    # 색인에는 짝 .cpp 가 있는 헤더를 모두 넘긴다. 묻는 헤더만 넘기면 색인이 나머지를 지운 파일로 보고 버려서, 파일 하나만 보는 실행 다음의 lint --all 이 헤더 약 640 개를 다시 뽑는다.
    # 짝 헤더가 없는 .cpp 의 헤더 이름은 넘기지 않는다 — 없는 파일은 키가 없어 실행마다 다시 읽으려고 git 을 두 번 띄웠다.
    set_repo = get_repo_file_set(root)
    list_paired = [path for folder in CODE_ROOTS for path in list_folder_files(root, folder) if path.endswith(".h") and path[:-len(".h")] + ".cpp" in set_repo]
    # 사실은 걸린 .cpp 의 짝 헤더 것만 읽는다 — 저장소의 헤더를 요약 하나로 접어 읽던 때는 생성자를 고친 커밋마다 토큰 약 1 천 개를 읽고 폈다.
    facts = open_facts(root, "cpp-style-property-defaults", [__file__], list_paired, extract_header_property_defaults,
                       want=[path[:-len(".cpp")] + ".h" for path in map_pending])
    list_problem: list[Problem] = []
    for path, list_finding in map_pending.items():
        classes = facts.map_fact.get(path[:-len(".cpp")] + ".h", {})
        list_constant = [(line, *key.split("|", 2)) for line, key, _, _ in list_finding]
        list_problem += [Problem(message, path, line) for line, message in find_property_ctor_problems(list_constant, classes)]
    return list_problem


FORWARD_PENDING = "_forwardDeclarationPending"   # 헤더의 `#include "…"` 자리. 판정은 `evaluate` 가 include 그래프와 색인으로
FORWARD_USES = "_forwardDeclarationUses"         # 헤더가 낱말을 쓰는 꼴(JSON). 스테이지된 글에서 뽑아 `evaluate` 에 넘긴다
FORWARD_SECTION = "_forwardDeclaration"
UNUSED_INCLUDE_SECTION = "_unusedInclude"       # 키는 `Source/<P>`(모든 include 자리) 또는 `Source/<H>|<P>`


def _find_header_includes(text: str, relative: str) -> list[Finding]:
    """Source 헤더(`.h`)의 따옴표 include 자리와 낱말 쓰임. 규칙 28 은 `evaluate` 가 판정한다(include 한 파일이 주는 이름이 필요하다)."""
    if not (relative.startswith(SOURCE_ROOT) and relative.endswith(".h")):
        return []
    list_finding = [(get_line_of(text, match.start()), match.group(1), FORWARD_PENDING, "") for match in QUOTED_INCLUDE.finditer(text)]
    if list_finding:
        list_finding.append((0, json.dumps(cpp_types.collect_header_uses(text)), FORWARD_USES, ""))
    return list_finding


def _contribute_provided_names(relative: str, provided: Mapping) -> list[str]:
    """요약 토큰 하나에 파일이 주는 이름 전부(경로 · 탭 · JSON). 커밋 훅이 include 한 파일의 사실 줄을 읽지 않게 판정은 요약만 읽는다."""
    return [f"{relative}\t{json.dumps(provided, separators=(',', ':'), sort_keys=True)}"]


def _find_pending_forward_declaration_problems(root: Path, found: Mapping[str, list[Finding]], table: ExceptionTable, read_edges: Callable[[], dict[str, list[str]]]) -> list[Problem]:
    """
    규칙 28: 헤더가 include 한 헤더의 클래스를 포인터 · 참조 · 선언에만 쓰면 앞 선언으로 바꾸고, 이름을 하나도 안 쓰면 include 를 지운다. 판정은 `lint/rules/cpp_types.py` 다.
    include 한 헤더와 그 닫힘이 주는 이름은 `repo_index` 요약으로 읽는다(스테이지 밖 파일을 열지 않는다). @p read_edges 는 Source 의 include 그래프다(`CppStyleRule._read_edges`).
    """
    map_line: dict[tuple[str, str], int] = {}
    map_uses: dict[str, dict] = {}
    map_source: dict[str, str] = {}   # Source 기준 경로 → 저장소 기준 경로(그래프의 노드)
    for path, list_finding in found.items():
        header = path[len(SOURCE_ROOT):]
        list_include = [finding for finding in list_finding if finding[2] == FORWARD_PENDING]
        if not list_include:
            continue
        map_source = map_source or {source[len(SOURCE_ROOT):]: source for source in list_sources(root)}
        map_uses[header] = next(json.loads(finding[1]) for finding in list_finding if finding[2] == FORWARD_USES)
        folder = header.rpartition("/")[0]
        for line, spec, _, _ in list_include:
            include = spec if spec in map_source else f"{folder}/{spec}"
            if include.endswith(".h") and include != header and include in map_source:
                map_line.setdefault((header, include), line)
    if not map_line:
        return []
    facts = open_facts(root, "cpp-style-forward-declarations", [__file__, cpp_types.__file__],
                       [source for source in map_source.values() if not source.endswith(".cpp")],
                       lambda _, text: cpp_types.collect_provided_names(text), errors="replace", contribute=_contribute_provided_names)
    map_token = {token[len(SOURCE_ROOT):token.index("\t")]: token for token in facts.summary}   # 글은 묻는 헤더 것만 자른다(덩어리가 4.7 MB)
    map_provided: dict[str, dict | None] = {}

    def provided_of(path: str) -> dict | None:
        if path not in map_provided:
            map_provided[path] = json.loads(map_token[path].partition("\t")[2]) if path in map_token else None
        return map_provided[path]

    map_line = {(header, include): line for (header, include), line in map_line.items() if cpp_types.needs_include_graph(map_uses[header], provided_of(include))}
    if not map_line:
        return []
    edges = read_edges()
    map_line = {(header, include): line for (header, include), line in map_line.items() if include in edges.get(header, ())}
    list_problem: list[Problem] = []
    for (header, include), used in sorted(cpp_types.find_candidates(edges, map_line, map_uses, provided_of).items()):
        if table.allows(FORWARD_SECTION, f"{SOURCE_ROOT}{header}|{include}"):
            continue
        names = " · ".join(f"`{name}`" for name in used)
        list_problem.append(Problem(f"`{include}` 의 {names} 를 포인터 · 참조 · 선언에만 쓴다. 앞 선언(`class X;`)으로 바꾸고"
                                    f" include 는 .cpp 로 옮긴다(CppStyle.md Includes and layers). 완전한 형식이 필요하면 {HINT.format(FORWARD_SECTION)} 적는다",
                                    f"{SOURCE_ROOT}{header}", map_line[(header, include)]))
    for header, include in sorted(cpp_types.find_unused_includes(edges, map_line, map_uses, provided_of, collect_pch_closure(edges))):
        if table.allows(UNUSED_INCLUDE_SECTION, f"{SOURCE_ROOT}{include}") or table.allows(UNUSED_INCLUDE_SECTION, f"{SOURCE_ROOT}{header}|{include}"):
            continue
        list_problem.append(Problem(f"`{include}` 의 이름을 하나도 안 쓴다. include 를 지우고 쓰는 .cpp · 헤더가 직접 include 한다"
                                    f"(CppStyle.md Includes and layers). 필요하면 {HINT.format(UNUSED_INCLUDE_SECTION)} 적는다",
                                    f"{SOURCE_ROOT}{header}", map_line[(header, include)]))
    return list_problem


def _find_anonymous_namespace_problems(code: str) -> list[tuple[int, str]]:
    return [(get_line_of(code, start), "빈 익명 네임스페이스 — 지운다") for start, open_index, close in find_anonymous_namespaces(code) if code[open_index + 1:close].strip() == ""]


INTERNAL_TYPE = re.compile(r"(?<!\benum )\b(?:struct|class)\s+(?:SW_\w+\s+)?(\w*Internal)\b\s*(?:final\s*)?(?::(?!:)[^;{()]*)?\{")


def _get_internal_name(path: str) -> str:
    """그 TU 의 도우미 구조체 이름입니다(`Foo.cpp` → `FooInternal`, `TestFoo.cpp` → `FooTestInternal`, `TestFooBench.cpp` → `FooBenchInternal`)."""
    stem = path.rsplit("/", 1)[-1].split(".")[0]
    if stem.endswith("Internal"):   # 파일 이름이 이미 `…Internal` 이면 주 형식 이름(folder-layout)과 같다
        return stem
    if not is_test_path(path) or path.startswith(TEST_FRAMEWORK_ROOT) or not stem.startswith("Test"):
        return stem + "Internal"
    subject = stem[len("Test"):]
    return (subject if subject.endswith("Bench") else subject + "Test") + "Internal"


def _find_internal_name_problems(code: str, path: str) -> list[tuple[int, str]]:
    """`Internal` 꼬리는 `.cpp` 의 TU 도우미 구조체 하나만 쓴다(규칙 34)."""
    if "Internal" not in code:
        return []
    expected = _get_internal_name(path) if path.endswith(".cpp") else ""
    return [(get_line_of(code, match.start(1)), f"`{match.group(1)}` — " + (f"이 TU 의 도우미 구조체 이름은 `{expected}` 다" if expected else "헤더 형식에는 `Internal` 꼬리를 쓰지 않는다")
             + "(NamingCpp.md C++ 표)") for match in INTERNAL_TYPE.finditer(code) if match.group(1) != expected]


INCLUDE_LINE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)


def _find_include_inside_brace_problems(raw: str, code: str) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    depth = 0
    position = 0
    for match in INCLUDE_LINE.finditer(raw):
        depth += code.count("{", position, match.start()) - code.count("}", position, match.start())
        position = match.start()
        if depth > 0 and not match.group(1).endswith((".xxx", ".inl")):
            problems.append((get_line_of(raw, match.start()), f"`{match.group(1)}` include 가 중괄호(이름공간 · 클래스 · 함수) 안에 있다 — 파일 맨 위 include 영역으로 옮긴다"))
    return problems


FILE_TAG = re.compile(r"@file[ \t]+(\S+)")


def _find_file_tag_problems(raw: str, relative: str) -> list[tuple[int, str]]:
    """머리 주석의 첫 `@file` 이 이 파일의 이름(또는 끝이 맞는 경로)인가(규칙 27)."""
    match = FILE_TAG.search(raw)
    if match is None or ("/" + relative).endswith("/" + match.group(1)):
        return []
    return [(get_line_of(raw, match.start()), f"`@file {match.group(1)}` 이 파일 이름 `{relative.rsplit('/', 1)[-1]}` 과 다르다 — 실제 이름으로 고친다(파일 옮기기는 move-source)")]


# 리플렉션 형식(`pType` · `StaticType()` · `getTypeInfo()`)의 것만 본다 — `Material::findProperty` 는 다른 함수다. 인자 안 괄호는 두 겹까지다.
UNCHECKED_PROPERTY_CHAIN = re.compile(r"(?:\bpType|(?:StaticType|getTypeInfo)\(\))->findProperty\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)\s*->")


def _find_unchecked_property_chain_problems(code: str) -> list[tuple[int, str]]:
    """`findProperty` 결과를 검사 없이 따라가면 칸 이름이 바뀐 날 null 접근으로 죽는다 — 이름을 알리고 지는 `requireCodeProperty` 를 쓴다."""
    message = "`findProperty(...)->` 는 이름이 틀리면 null 접근이다 — requireCodeProperty(테스트는 ReflectedFieldRead)를 쓴다"
    return [(get_line_of(code, match.start()), message) for match in UNCHECKED_PROPERTY_CHAIN.finditer(code)]


def _find_shared_test_temp_problems(code: str, relative: str) -> list[tuple[int, str]]:
    """테스트의 임시 파일은 케이스별 폴더에 둔다 — 공용 임시 폴더의 고정 이름은 백엔드별 자식 프로세스끼리 부딪힌다."""
    if not is_test_path(relative):
        return []
    index = code.find("getTempDirectory")
    if index < 0:
        return []
    return [(get_line_of(code, index), "테스트는 공용 임시 폴더 대신 test::TestRunner::makeScratchPath 를 쓴다")]


MANUAL_DEPLETION = re.compile(r"\b(_\w*(?:hp|health|durability|sanity)\w*)\s*(?:-=|=\s*MathUtil::max\(\s*0(?:\.0f)?\s*,\s*[\w.\->]*\1\s*-)", re.IGNORECASE)


INLINE_BROWSER_JS = re.compile(r"\b(EM_JS|EM_ASYNC_JS|EM_ASM\w*|MAIN_THREAD_(?:ASYNC_)?EM_ASM\w*)\s*\(")


# 초기식이 형식을 이미 말하는 auto 변수(규칙 14). 글은 strip_code 를 지나 문자열 속이 비어 있다(따옴표는 남는다).
VISIBLE_TYPE_AUTO = re.compile(r"(?<![\w:])auto\b\s*[*&]{0,2}\s*(?:const\s+)?\w+\s*=\s*(?P<init>this\s*;|(?:static|reinterpret|dynamic|const)_cast\s*<|new\b|"
                          r"(?:(?:sw|std)::)?make_(?:unique|shared)\s*<|(?:u8)?\"\s*\"\s*;|'\s*'\s*;|[-+]?\s*\d[\w.']*\s*;|(?:true|false|nullptr)\s*;)")


def _find_visible_type_auto_problems(code: str) -> list[tuple[int, str]]:
    """초기식이 this · 캐스트 · 리터럴 · new · make_unique/make_shared 인 `auto` 변수를 짚는다(규칙 14)."""
    return [(get_line_of(code, match.start()), f"`auto` 의 형식이 초기식(`{match.group('init').rstrip(' ;<')}`)에 보인다 — 형식 이름을 적는다. auto 는 반복자 · 구조적 바인딩 · 람다 · 긴 템플릿 형식에만(CppStyle.md Types)")
            for match in VISIBLE_TYPE_AUTO.finditer(code)]


NOT_OPERATOR = re.compile(r"(?<![!=<>\w'])!(?!=)")
VOID_DISCARD = re.compile(r"\(\s*void\s*\)\s*$")


_QUALIFIERS = r"(?:(?:static|const|constexpr|mutable|inline|volatile|thread_local|extern)\s+)*"
_DECLARATION_HEAD = r"(?:^|(?<=[;{}(,]))\s*" + _QUALIFIERS
POINTER_DECLARATION = re.compile(_DECLARATION_HEAD + r"[A-Za-z_][\w:]*(?:<[^;{}()]*?>)?(?:\s+const)?\*+\s+(?:const\s+)?(?P<name>[A-Za-z_]\w*)\s*(?=[;=,){])", re.MULTILINE)
BOOL_DECLARATION = re.compile(_DECLARATION_HEAD + r"bool(?:\s*&\s*|\s+)(?P<name>[A-Za-z_]\w*)\s*(?=[;=,){]|:(?!:))", re.MULTILINE)   # 배열(`bool arrSeen[8]`)은 naming-words 의 배열 접두어가 본다
STORAGE_PREFIX = re.compile(r"^(?:_s_|_t_|s_|t_|gv_|_)")
POINTER_NAME = re.compile(r"^(?:p{1,2}|pfn|pb|pOut|ppOut|pInOut)(?:[A-Z0-9]|$)|^k[A-Z]")
BOOL_NAME = re.compile(r"^b[A-Z0-9]|^(?:out|inout)b?(?:[A-Z]|$)|^kb?[A-Z0-9]|^T[A-Z]|_v$")   # `TX` 는 템플릿 값 인자, `_v` 는 std 꼴 형질 변수


def _find_prefix_problems(code: str) -> list[tuple[int, str]]:
    """원시 포인터 이름의 `p`, bool 이름의 `b` 접두어가 빠진 선언을 짚는다(규칙 36)."""
    problems: list[tuple[int, str]] = []
    for pattern, shape, hint in ((POINTER_DECLARATION, POINTER_NAME, "원시 포인터 이름은 `p` 로 시작한다"), (BOOL_DECLARATION, BOOL_NAME, "bool 이름은 `b` 로 시작한다")):
        for match in pattern.finditer(code):
            name = match.group("name")
            if shape.search(STORAGE_PREFIX.sub("", name)) is None and name not in ("operator", "this", "argv"):
                problems.append((get_line_of(code, match.start("name")), f"'{name}' — {hint}(docs/agents/NamingCpp.md)"))
    return problems


# 매개변수 목록 안의 `hashed_string 이름` — `&` · `*` 없이 값으로 받는 꼴이다. 반환 형식 · 지역 선언 · 범위 for 는 뒤가 `,` · `)` 가 아니라 걸리지 않는다.
HASHED_STRING_BY_VALUE = re.compile(r"(?<=[(,])\s*(?:const\s+)?(?:sw::)?(?P<type>hashed_string)\s+\w+(?=\s*(?:=[^,()]*(?:\([^()]*\))?[^,()]*)?[,)])")


def _find_name_by_value_problems(code: str) -> list[tuple[int, str]]:
    """이름(`hashed_string`)을 값으로 받는 매개변수를 짚는다(규칙 37, NamingCpp.md)."""
    if "hashed_string" not in code:
        return []
    return [(get_line_of(code, match.start("type")), "`hashed_string` 은 `const hashed_string&` 로 받는다(docs/agents/NamingCpp.md)") for match in HASHED_STRING_BY_VALUE.finditer(code)]


def _find_not_operator_problems(code: str) -> list[tuple[int, str]]:
    """`!` 부정을 짚는다(규칙 15). `operator!` · `!=` · `(void)!call()` 은 뺀다."""
    code = re.sub(r"\boperator\s*!", lambda match: " " * len(match.group()), code)
    return [(get_line_of(code, match.start()), "`!` 부정 대신 `== false` 로 쓴다(포인터는 `== nullptr`, CppStyle.md Booleans)")
            for match in NOT_OPERATOR.finditer(code) if VOID_DISCARD.search(code, max(0, match.start() - 16), match.start()) is None]


DURATION_FLOAT_SUFFIX = r"\w*(?:[sS]econds|[dD]elay|[tT]imeout|[dD]uration|[iI]nterval|[cC]ooldown)"
# 줄 머리에서 시작하는 선언은 이름 뒤가 `(` 면 반환형, `_` 이름 뒤가 `= ; { [` 면 멤버 칸이다. `_` 없는 줄 머리 선언은 지역 변수라 보지 않는다.
DURATION_FLOAT = re.compile(r"(?:(?P<field>\bPROPERTY\s*\((?:[^()]|\([^()]*\))*\)\s*(?:const\s+)?)|(?P<constant>\bconstexpr\s+(?:const\s+)?)|(?P<param>[(,]\s*(?:const\s+)?)"
                            r"|(?P<line>^[ \t]*(?:\[\[nodiscard\]\]\s*)?(?:(?:static|virtual|inline|mutable|friend)\s+)*(?:const\s+)?))"
                            r"(?:sw::)?(?:float32|float64|float|double)\s+(?:(?P<owner>\w+::)+)?(?P<name>" + DURATION_FLOAT_SUFFIX + r")\b"
                            r"(?=\s*(?P<next>[,)=;{\[(]))", re.MULTILINE)
DURATION_FLOAT_NAME = re.compile(r"\b(?:float32|float64|float|double)\s+(?:\w+::)*" + DURATION_FLOAT_SUFFIX + r"\b")   # 머리 갈래 없이 형식 · 이름만 — 없으면 `DURATION_FLOAT` 도 맞지 않는다
DURATION_FLOAT_TYPE = {"field": "PROPERTY 칸", "constant": "상수", "param": "인자"}


def _get_duration_float_type(match: re.Match[str]) -> str | None:
    """@p match 가 짚을 선언 종류. 줄 머리 지역 변수 · 함수 호출처럼 보이는 꼴이면 None."""
    if match.group("line") is None:
        if match.group("next") == "(":
            return "반환형" if match.group("constant") is not None else None   # constexpr 함수
        return None if match.group("owner") else next(text for category, text in DURATION_FLOAT_TYPE.items() if match.group(category))
    if match.group("next") == "(":
        return "반환형"
    return "멤버 칸" if match.group("owner") is None and match.group("name").startswith("_") and match.group("next") in "=;{[" else None


def _find_duration_float_problems(code: str, relative: str, allowed_names: re.Pattern[str]) -> list[Finding]:
    """시간 길이 이름의 실수 칸 · 상수 · 인자 · 반환형을 짚는다(규칙 16). 누적 · 남은 시간 · 시간 위치 낱말(@p allowed_names)은 뺀다."""
    list_finding: list[Finding] = []
    if DURATION_FLOAT_NAME.search(code) is None:
        return list_finding   # 머리 갈래가 자리마다 도는 정규식을 파일마다 돌리지 않는다(실수 길이 이름이 없는 파일이 거의 모두다, 파일당 1.5 ~ 4 ms)
    for match in DURATION_FLOAT.finditer(code):
        category = _get_duration_float_type(match)
        if category is None or allowed_names.search(match.group("name")):
            continue
        list_finding.append((get_line_of(code, match.start("name")), f"`{match.group('name')}` 는 시간 길이다. 실수 {category} 대신 `Duration` 으로 둔다"
                                                                     f"(deltaTime 누적과 견줄 때만 `toSecondsFloat32()`, CppStyle.md Constants)", "", ""))
    return list_finding


def _find_inline_browser_js_problems(code: str) -> list[tuple[int, str]]:
    """브라우저 JS 를 C++ 매크로 본문에 쓰지 않는다 — 포맷터가 JS 연산자를 띄운다. `Web/*.js` 라이브러리로 옮긴다(규칙 11)."""
    return [(get_line_of(code, match.start()), f"`{match.group(1)}` — 브라우저 JS 는 기능 옆 Web/*.js(addToLibrary)에 두고 C++ 는 extern \"C\" 로 선언한다") for match in INLINE_BROWSER_JS.finditer(code)]


def _find_manual_depletion_problems(code: str, relative: str) -> list[tuple[int, str]]:
    """게임 수치(체력 · 내구도 · 정신력)는 `DepletionUtil::take` 로 깎는다 — 0 고정과 소진 판정을 손으로 적으면 곳마다 갈린다(음수 체력이 저장 검사에 걸린다)."""
    is_game_code = relative.startswith(("Source/Game/Framework/", "Source/Game/Samples/")) and not is_test_path(relative)
    if not is_game_code:
        return []
    return [(get_line_of(code, match.start()), f"`{match.group(1)}` 를 손으로 깎는다 — DepletionUtil::take 를 쓴다") for match in MANUAL_DEPLETION.finditer(code)]


def _find_online_protocol_table_problems(code: str, relative: str) -> list[tuple[int, str]]:
    """온라인 키트의 서버 · 클라이언트는 프로토콜 표로 선다 — 손 switch 와 메서드마다 다른 지표 · 보존이 되돌아오지 않게 한다."""
    normalized = relative.replace("\\", "/")
    if normalized.startswith(ONLINE_KIT_ROOT) is False or normalized.startswith(ONLINE_CORE_FOLDER) or is_test_path(normalized):
        return []
    list_problem: list[tuple[int, str]] = []
    for match in ONLINE_INTERFACE_PATTERN.finditer(code):
        list_problem.append((get_line_of(code, match.start()), f"온라인 키트는 {match.group(1)} 를 직접 잇지 않고 OnlineProtocolService · OnlineProtocolClient 로 선다(예외 없음)"))
    return list_problem


NET_MESSAGE_FOLDERS = ("Source/Game/Framework/Kits/Feature/Network/", "Source/Engine/Network/Session/", "Source/Game/Samples/")
MANUAL_NET_MESSAGE_PATTERNS = (
    (re.compile(r"NetKitMessageRange::k\w+\s*\+\s*\d"), "손으로 적은 메시지 종류 — 표의 서술자(`NetMessageBodyDesc`)와 `Table::getTypeOf` 를 쓴다"),
    (re.compile(r"1u\s*<<\s*\(\s*\w*Message::k"), "손으로 쓴 종류 마스크 — `NetTableHandler` 나 `Table::makeMask` 를 쓴다"),
    (re.compile(r"context\._type\s*=="), "종류 손 디스패치 — `NetTableHandler` 의 `receive` 오버로드(표가 나눈다)를 쓴다"),
)


def _find_net_message_table_problems(code: str, relative: str) -> list[tuple[int, str]]:
    """게임 넷 메시지는 서술자 표로 선다 — 손 종류 상수 · 손 마스크 · 손 디스패치가 되돌아오지 않게 한다."""
    normalized = relative.replace("\\", "/")
    if normalized.startswith(NET_MESSAGE_FOLDERS) is False or is_test_path(normalized):
        return []
    list_problem: list[tuple[int, str]] = []
    for pattern, message in MANUAL_NET_MESSAGE_PATTERNS:
        for match in pattern.finditer(code):
            list_problem.append((get_line_of(code, match.start()), message))
    return list_problem


DELEGATE_FOLDER = "Source/Core/Delegate/"   # 맨 API 의 정의 · 구현 · 그 테스트
DELEGATE_CREATE = re.compile(r"(\w+)\s*(?:<[^;{}]*>)?\s*::\s*(?:template\s+)?create\s*[<(]")
# DELEGATE_CREATE 의 꼬리. 이것이 없는 파일은 위 식도 맞지 않는다. 위 식은 낱말 자리마다 `<…>` 를 `;` 까지 훑어 cpp-style 의 가장 느린 판정이었다
DELEGATE_CREATE_TAIL = re.compile(r"::\s*(?:template\s+)?create\s*[<(]")
# 한 줄 안에서만 맞춘다. 별칭 선언은 여러 파일의 것을 줄로 이어 읽는데, `;` 없는 줄(별칭 매크로 정의)의 `<` 가 다음 줄들을 삼켜 그 별칭을 놓쳤다
DELEGATE_ALIAS = re.compile(r"SW_DECLARE_DELEGATE[ \t]*\([ \t]*[^,\n]+,[ \t]*(\w+)|\busing[ \t]+(\w+)[ \t]*=[ \t]*(?:\w+[ \t]*::[ \t]*)*(\w+)[ \t]*(?:<[^;\n]*>)?[ \t]*;")


def collect_delegate_names(output: str) -> frozenset[str]:
    """별칭 선언들(줄마다 하나)에서 `Delegate` 를 가리키는 이름 — 별칭의 별칭까지 닫는다."""
    list_alias = [match.groups() for match in DELEGATE_ALIAS.finditer(output)]
    names = {"Delegate", *(declared for declared, _, _ in list_alias if declared)}
    while added := {alias for _, alias, target in list_alias if target in names and alias not in names}:
        names |= added
    return frozenset(names)


DELEGATE_ALIAS_SUFFIXES = (".h", ".cpp", ".inl")


def extract_delegate_aliases(_: str, text: str) -> list[str]:
    """파일 하나의 별칭 선언 글(`DELEGATE_ALIAS` 가 맞춘 자리 그대로, 한 줄 안이다) — `collect_delegate_names` 가 줄로 이어 다시 읽는다."""
    return [match.group(0) for match in DELEGATE_ALIAS.finditer(text)]


DELEGATE_CREATE_MESSAGE = "델리게이트는 SW_DELEGATE_FUNCTION · SW_DELEGATE_METHOD · SW_DELEGATE_LAMBDA 로 붙인다"
DELEGATE_PENDING = "_delegateCreatePending"   # 맨 create 자리(이름). 델리게이트 이름인지는 `evaluate` 가 저장소의 별칭 표로 가른다


def _find_delegate_create_candidates(code: str, relative: str) -> list[tuple[int, str]]:
    """맨 `X::create` 자리의 (줄, X) — X 가 델리게이트형인지는 저장소 전체의 별칭으로 정해져 파일 하나만 보는 inspect 는 묻지 않는다(결과를 내용 키로 캐시한다)."""
    if to_source_form(relative).startswith(DELEGATE_FOLDER):   # 델리게이트 자신과 그 단위 테스트(`Test/Unit/Core/Delegate/`)
        return []
    return [(get_line_of(code, match.start()), match.group(1)) for match in DELEGATE_CREATE.finditer(code)] if DELEGATE_CREATE_TAIL.search(code) else []


def _find_bare_delegate_create_problems(code: str, relative: str, names: frozenset[str]) -> list[tuple[int, str]]:
    """델리게이트형의 맨 create 를 막는다(규칙 12)."""
    return [(line, DELEGATE_CREATE_MESSAGE) for line, name in _find_delegate_create_candidates(code, relative) if name in names]


SPLIT_NAMESPACE = "_splitNamespace"


def _find_split_namespace_problems(text: str, code: str, path: str) -> list[Finding]:
    """규칙 32: 같은 이름의 `namespace sw…` 블록을 또 연 줄. 블록이 하나면(대부분) 틈을 찾지 않는다."""
    if len(NAMESPACE_OPEN.findall(code)) < 2:
        return []
    list_gap = find_gap_list(text)
    if list_gap is None:
        return [(1, "`#if` 갈래마다 중괄호 짝이 달라 `namespace` 블록을 셀 수 없다 — 갈래를 블록 안에서 짝이 맞게 나눈다", SPLIT_NAMESPACE, f"{path}|brace")]
    return [(get_line_of(text, gap.second.start),
             f"`namespace {gap.second.name}` 블록을 또 열었다 — " + (f"순서를 바꿔 앞 블록에 합친다(사이에 있는 것: {gap.reason})" if gap.reason
                                                          else "앞 블록에 합친다(`py -3 -m Scripts merge-namespaces <파일>`)"), SPLIT_NAMESPACE, f"{path}|{gap.second.name}")
            for gap in list_gap]


class CppStyleRule(LintRule):
    id = "cpp-style"
    group = "모양"
    blocks = "선언 순서 · 깃발 칸 · 익명 네임스페이스 · 주인 우선 · 기반 하나 · 델리게이트 매크로 · 패스키 바탕 · 형식이 보이는 auto · `!` 부정 · 실수 시간 길이 · 반복문 중괄호 · 범위 검사 차례 · 세 부분 이상인 조건 · if 초기식 · PROPERTY 기본값 자리 · if/else 중괄호 · case 중괄호 · 시설 대신 쓴 표준 함수 · 머리 @file 이름 · 앞 선언으로 충분한 헤더 include · 순수 인터페이스의 내보내기 매크로 · 나눠 연 namespace sw · 헤더의 자유 함수 · `ENUM()` 없는 열거"
    why_not_type = "합법 C++ 의 배치 규칙이다"
    tables = ("",)
    caches_inspect = True   # 델리게이트 별칭처럼 저장소 전체가 정하는 판정은 evaluate 가 내고, inspect 는 파일 글만 본다

    @functools.cached_property
    def state_mutator_minimum(self) -> int:
        """규칙 10 의 문턱."""
        return int(self.read_table()["_stateMutatorMinFunctions"])

    @functools.cached_property
    def duration_float_names(self) -> re.Pattern[str]:
        """규칙 16 에서 빼는 이름(누적 · 남은 시간 · 시간 위치)."""
        return re.compile("|".join(self.read_table()["_durationFloatNames"]), re.IGNORECASE)

    def selects(self, path: str) -> bool:
        return is_our_cpp(path)

    def inspect(self, file: SourceFile) -> list[Finding]:
        code = file.code
        list_plain: list[tuple[int, str]] = []
        list_finding: list[Finding] = []
        list_class = collect_classes(code)
        list_finding += find_paren_init_problems(code, [info.name for info in list_class], file.path)
        list_finding += find_unmarked_enum_problems(code, file.code_with_macros, file.path)
        for info in list_class:
            list_finding += find_multiple_base_problems(info, file.path)
            list_finding += find_pass_key_base_problems(info, file.path)
            list_plain += find_pure_interface_export_problems(info)
            list_plain += find_declaration_order_problems(info)
            list_plain += find_bool_flag_problems(info, file.lines)
            list_plain += find_bit_field_run_problems(info, file.lines, file.path)
        if file.path.endswith(".cpp"):
            list_plain += _find_anonymous_namespace_problems(code)
            list_finding += find_state_mutator_problems(code, file.path, self.state_mutator_minimum)
        list_finding += find_static_owner_problems(code, file.path)
        list_finding += find_std_member_problems(code, file.path)
        list_finding += find_free_function_problems(code, file.path)
        list_plain += _find_include_inside_brace_problems(file.text, code)
        list_plain += _find_file_tag_problems(file.text, file.path)
        list_plain += _find_shared_test_temp_problems(code, file.path)
        list_plain += _find_unchecked_property_chain_problems(code)
        list_plain += _find_manual_depletion_problems(code, file.path)
        list_plain += _find_inline_browser_js_problems(code)
        list_plain += _find_online_protocol_table_problems(code, file.path)
        list_plain += _find_net_message_table_problems(code, file.path)
        list_finding += [(line, name, DELEGATE_PENDING, "") for line, name in _find_delegate_create_candidates(code, file.path)]
        list_plain += _find_visible_type_auto_problems(code)
        list_plain += _find_not_operator_problems(code)
        list_plain += _find_prefix_problems(code)
        list_plain += _find_name_by_value_problems(code)
        if "PROPERTY" in file.text or file.path.endswith(".cpp"):
            list_local, list_pending = inspect_property_ctor_constants(file.path, code, file.text)
            list_plain += list_local
            list_finding += list_pending
        list_finding += _find_duration_float_problems(code, file.path, self.duration_float_names)
        list_plain += find_loop_brace_problems(code)
        list_plain += find_range_check_problems(code)
        list_plain += _find_long_condition_problems(code)
        list_plain += find_if_init_problems(code)
        list_plain += find_if_brace_problems(code, file.text)
        list_plain += find_case_brace_problems(code)
        list_plain += _find_internal_name_problems(code, file.path)
        list_finding += find_facility_ban_problems(code, file.path)
        list_finding += _find_header_includes(file.text, file.path)
        list_finding += _find_split_namespace_problems(file.text, code, file.path)
        return list_finding + [(line, message, "", "") for line, message in list_plain]

    def _load_delegate_names(self, scope: LintScope) -> frozenset[str]:
        """
        `Delegate` 와 그것을 가리키는 별칭(`SW_DECLARE_DELEGATE` · `using`). 별칭 선언은 색인 요약에 두고, 선언이 생기거나 없어진 커밋만 이름을 다시 닫는다.
        커밋마다 `git grep` 으로 Source 전체를 훑던 때는 맨 create 자리가 있는 커밋마다 150 ~ 190 ms 였다(2026-12-28, Source 6,921 파일).
        """
        list_source = [path for path in list_folder_files(self.root, SOURCE_ROOT) if path.endswith(DELEGATE_ALIAS_SUFFIXES)]
        facts = open_facts(self.root, "cpp-style-delegate-aliases", [__file__], list_source, extract_delegate_aliases, errors="replace",
                           contribute=lambda _, list_alias: list_alias)
        return frozenset(self.remember(scope, "delegate-names", (facts.digest,), lambda: sorted(collect_delegate_names("\n".join(facts.summary)))))

    def _read_edges(self, scope: LintScope) -> dict[str, list[str]]:
        """
        Source 의 include 그래프(`source_facts.resolve_edges`). include 줄과 파일 목록이 그대로인 커밋은 지난번에 푼 것을 꺼낸다 — 헤더를 스테이지한 커밋마다
        요약 7 만 토큰을 읽어 파일 7 천 개의 그래프로 다시 푸는 데 130 ~ 220 ms 였다(2026-12-28). 토큰은 (파일, include) 라 있는지만으로 그래프가 정해진다(`Facts.digest`).
        """
        facts = open_include_facts(self.root)
        return dict(self.remember(scope, "include-edges", (facts.digest, get_repo_digest(self.root)), lambda: sorted(resolve_edges(self.root, facts).items())))

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Finding]]) -> list[Problem]:
        table = self.load_exceptions("_stateMutator", "_multipleBase", "_staticOwner", "_passKey", "_facilityOwner", "_stdMember", SPLIT_NAMESPACE, FORWARD_SECTION, UNUSED_INCLUDE_SECTION, FREE_FUNCTION,
                                     cpp_types.PAREN_INIT_SECTION, cpp_types.ENUM_SECTION)
        has_delegate_create = any(section == DELEGATE_PENDING for list_finding in found.values() for _, _, section, _ in list_finding)
        delegate_names = self._load_delegate_names(scope) if has_delegate_create else frozenset()

        def list_file_problems(list_finding: list[Finding]) -> list[tuple[int, str]]:
            """파일 하나의 inspect 자리 가운데 이 파일만으로 난 위반(줄 순). 짝 헤더 · include 그래프가 필요한 자리는 아래에서 따로 낸다."""
            set_problem: set[tuple[int, str]] = set()
            for line, message, section, key in list_finding:
                if section == DELEGATE_PENDING:
                    if message in delegate_names:
                        set_problem.add((line, DELEGATE_CREATE_MESSAGE))
                elif section not in (PROPERTY_CTOR_PENDING, FORWARD_PENDING, FORWARD_USES) and not (section and table.allows(section, key)):
                    set_problem.add((line, message))
            return sorted(set_problem)

        list_problem = [Problem(message, path, line) for path, list_finding in found.items() for line, message in list_file_problems(list_finding)]
        list_problem += find_pending_property_ctor_problems(self.root, found)
        list_problem += _find_pending_forward_declaration_problems(self.root, found, table, lambda: self._read_edges(scope))
        return list_problem + table.list_problems(scope.whole_repo)

    def self_check(self) -> None:
        container = "class vector\n{\npublic:\n    void push_back( int32 v );\n    void resizeFast( int32 n );\n    int32& operator[]( int32 i );\nprivate:\n    void grow();\n};\n"
        assert [key for *_, key in find_std_member_problems(container, "Source/Core/Container/vector.h")] == ["Source/Core/Container/vector.h|resizeFast"], "only non-std public members"
        assert find_std_member_problems(container, "Source/Core/Container/span.h") == [], "types without a std twin pass"
        split = "namespace sw\n{\n    class A;\n} // namespace sw\n\nnamespace sw\n{\n    class B;\n} // namespace sw\n"
        def split_lines(text: str) -> list[int]:
            return [line for line, *_ in _find_split_namespace_problems(text, strip_code(text), "Source/X/A.h")]
        assert split_lines(split) == [6], "a reopened namespace sw is flagged"
        assert split_lines(split.replace("\n\nnamespace", "\n\nSW_REGISTER( A );\n\nnamespace")) == [8], "global code between the blocks does not excuse the second block"
        assert split_lines(f"#if A\n{split.replace(chr(10) * 2, chr(10) + '#else' + chr(10))}#endif\n") == [7], "one block per #if branch is flagged"
        nested = "namespace sw\n{\n    namespace internal\n    {\n    } // namespace internal\n    class A;\n    namespace internal\n    {\n    } // namespace internal\n} // namespace sw\n"
        assert split_lines(nested) == [7], "a reopened inner block is flagged"
        assert split_lines(split.replace("sw\n{\n    class B", "sw::editor\n{\n    class B")) == [], "another name passes"
        free = ("namespace sw\n{\n    enum class Mode : uint8\n    {\n        A,\n    };\n    struct Foo\n    {\n        static void run();\n    };\n"
                "    void reset( Foo& foo );\n    const utf8* toString( Mode mode );\n    bool isLit( Mode mode );\n} // namespace sw\n")
        assert [key for *_, key in find_free_function_problems(free, "Source/X/A.h")] == ["Source/X/A.h|reset", "Source/X/A.h|toString", "Source/X/A.h|isLit"], "every free function is flagged, an enum's own ones too"
        assert find_free_function_problems(free, "Source/X/A.cpp") == [], ".cpp free functions are not this rule's job"
        exported = strip_code('extern "C"\n{\n    bool exportApi( Api* pOutApi );\n}\nvoid loose();\n')
        assert [key for *_, key in find_free_function_problems(exported, "Source/X/A.h")] == ["Source/X/A.h|loose"], "an extern \"C\" block holds ABI entry points"
        long_conditions = ("void f()\n{\n    if ( a && b && c ) {}\n    while ( a || g( b && c ) ) {}\n    if constexpr ( a || b || c ) {}\n    if ( a ) {}\n    else if ( a && ( b || c ) ) {}\n}\n")
        assert [line for line, _ in _find_long_condition_problems(long_conditions)] == [3, 4, 5, 7], "three or more parts in if · while are flagged"
        short_conditions = ("void f()\n{\n    if ( a && b ) {}\n    if ( kMin <= value && value <= kMax ) {}\n    return a && b && c;\n"
                            "    if ( a && any( list, []( int32 x ) { return x > 0 && x < 9 && x != 5; } ) ) {}\n}\n")
        assert _find_long_condition_problems(short_conditions) == [], "two parts · range checks · return expressions · lambda bodies pass"
        ctor = "struct A\n{\n    A( int32 n ) : _x( n ), _y{ n }, _list( other.begin(), other.end() ) {}\n};\n"
        assert [key for *_, key in find_paren_init_problems(strip_code(ctor), ["A"], "Source/X/A.h")] == ["Source/X/A.h|_x"], "a parenthesised member is flagged, braces and an iterator pair pass"
        discarded = "if ( _map.find( key ) != _map.end() ) {} bool b = p->_sets[0].find( f( a ) ) == p->_sets[0].end(); auto it = _map.find( key ); if ( it != _map.end() ) {}"
        assert [key for *_, key in find_facility_ban_problems(discarded, "Source/X/A.cpp")] == ["Source/X/A.cpp|contains"] * 2, "a discarded find is a contains, a kept iterator passes"
        local_epsilons = "constexpr float32 kMoveTolerance = 0.001f; constexpr float64 kTimeSlack = 1.0e-4; constexpr float32 kWideTolerance = 0.01f; constexpr float32 kMinLength = 0.001f;"
        assert [key for *_, key in find_facility_ban_problems(local_epsilons, "Source/X/A.cpp")] == ["Source/X/A.cpp|epsilon"] * 2, "only a tolerance with a MathUtil value"
        enums = ("namespace sw\n{\n    ENUM()\n    enum class A : uint8\n    {\n    };\n    enum class B\n    {\n    };\n    class SW_API C final : public D\n    {\n        enum E\n        {\n        };\n    };\n"
                 "    template <typename T>\n    struct F\n    {\n        enum class G\n        {\n        };\n    };\n    void h()\n    {\n        enum class I\n        {\n        };\n    }\n#if X\n    enum class J\n    {\n    };\n#endif\n} // namespace sw\n")
        def unmarked(path: str) -> list[str]:
            return [key.split("|")[1] for *_, key in find_unmarked_enum_problems(strip_code(enums), strip_comments_and_strings(enums), path)]
        assert unmarked("Source/Engine/A.h") == ["B", "E"], "templates, function bodies and #if are not reflectable"
        assert unmarked("Source/Core/A.h") == [], "no reflection step reaches these"
        assert unmarked("Source/Foundation/A.cpp") == ["B", "E"], "Foundation_objects reflects its own sources"
        by_value = "void f( hashed_string a, const hashed_string b = {} ); void g( const hashed_string& c ); hashed_string make(); void h() { hashed_string d; for ( hashed_string e : list ) {} }"
        assert len(_find_name_by_value_problems(by_value)) == 2, "only by-value parameters"
        prefixed = "void f( const utf8* str, int32** ppOut, void* pData, bool value, bool& outbDone, const bool bX );\ntemplate <bool TFlag> struct A { float32* _values; bool _bOn; x = a && &boolValue; };\n"
        assert [message.split("'")[1] for _, message in _find_prefix_problems(prefixed)] == ["str", "_values", "value"], "pointers need p and bools need b"
        internal = "namespace\n{\n    struct FooInternal\n    {\n    };\n}\n"
        assert _find_internal_name_problems(internal, "Source/X/Foo.cpp") == [], "the TU helper passes"
        assert _find_internal_name_problems(internal.replace("Foo", "FooTest"), "Test/Unit/TestFoo.cpp") == [], "a test TU helper passes"
        assert [line for line, _ in _find_internal_name_problems(internal, "Source/X/Bar.cpp")] == [3], "another name is flagged"
        assert _find_internal_name_problems(internal, "Source/X/Foo.h") != [], "a header type with Internal is flagged"
        assert _find_file_tag_problems("/**\n * @file A.h\n */", "Source/X/A.h") == []
        assert _find_file_tag_problems("# @file Source/X/A.h", "Source/X/A.h") == []   # 끝이 맞는 경로
        assert _find_file_tag_problems("/**\n * @file Old.h\n */", "Source/X/A.h")[0][0] == 2   # 양성: 옮기기 전 이름
        assert _find_file_tag_problems("/**\n * @file BA.h\n */", "Source/X/A.h") != []   # 양성: 끝 글자만 같은 이름
        helper = ("struct CapState\n{\n    vector<int32> _listGroup;\n    int32 _count = 0;\n};\n"
                  "struct FooInternal\n{\n    static void group( CapState& inoutState ) { inoutState._listGroup.push_back( 1 ); }\n"
                  "    static void count( CapState* pState ) { pState->_count += 1; }\n"
                  "    static int32 read( const CapState& state ) { return state._count; }\n};\n")
        assert len(find_state_mutator_problems(helper, "Source/Engine/Foo.cpp", 2)) == 1, "two Internal statics mutating a .cpp state's public fields are flagged"
        assert find_state_mutator_problems(helper, "Source/Engine/Foo.h", 2) == [], "headers are rule 4's job"
        assert find_state_mutator_problems(helper, "Source/Engine/Foo.cpp", 3) == [], "the threshold is data"
        readers = helper.replace("CapState& inoutState ) { inoutState._listGroup.push_back( 1 ); }", "const CapState& state ) { use( state._listGroup ); }")
        assert find_state_mutator_problems(readers, "Source/Engine/Foo.cpp", 2) == [], "const readers are not counted"
        factory = helper.replace("CapState& inoutState ) { inoutState.", "CapState& outState ) { outState.")
        assert find_state_mutator_problems(factory, "Source/Engine/Foo.cpp", 2) == [], "an outX fill (parser · factory record) is not counted"
        owned = ("class CapState\n{\npublic:\n    void group();\nprivate:\n    vector<int32> _listGroup;\n};\n"
                 "struct FooInternal\n{\n    static void a( CapState& s ) { s._listGroup.clear(); }\n    static void b( CapState& s ) { s._listGroup.clear(); }\n};\n")
        assert find_state_mutator_problems(owned, "Source/Engine/Foo.cpp", 2) == [], "private fields are not counted"
        def pass_key_problems(source: str) -> list[Finding]:
            return [finding for info in collect_classes(strip_code(source)) for finding in find_pass_key_base_problems(info, "Source/Engine/Foo.h")]
        bare_key = "class FooKey\n{\n    friend class Foo;\n    FooKey() {}\n};\n"
        assert len(pass_key_problems(bare_key)) == 1, "a passkey without the PassKey base is flagged"
        assert pass_key_problems(bare_key.replace("class FooKey\n", "class FooKey : public PassKey\n")) == [], "a passkey on PassKey passes"
        assert pass_key_problems(bare_key.replace("class FooKey\n", "class FooKey final : public sw::PassKey\n")) == [], "a qualified base passes"
        assert len(pass_key_problems("struct Owner\n{\n    struct CreateKey\n    {\n    private:\n        CreateKey() = default;\n        friend class Owner;\n    };\n};\n")) == 1, "a nested key is flagged"
        assert len(pass_key_problems("class GateToken\n{\n    GateToken() {}\n};\n")) == 1, "a friendless key named …Token is flagged"
        proof = "class CheckedWrite\n{\npublic:\n    uint32 getSize() const { return _size; }\nprivate:\n    CheckedWrite() = default;\n    friend class Factory;\n    uint32 _size{ 0 };\n};\n"
        assert pass_key_problems(proof) == [], "a proof value with fields (copy is its contract) is not a passkey"
        assert pass_key_problems("struct PathKey\n{\n    PathKey() = default;\n    uint64 _hash{ 0 };\n};\n") == [], "a public data key is not a passkey"
        assert pass_key_problems("class PassKey\n{\nprotected:\n    PassKey() = default;\n};\n") == [], "the base itself is not flagged"
        def pure_interface_problems(source: str) -> list[tuple[int, str]]:
            return [problem for info in collect_classes(strip_code(source)) for problem in find_pure_interface_export_problems(info)]
        pure = "class SW_API IFoo\n{\npublic:\n    IFoo() = default;\n    virtual ~IFoo() = default;\n    IFoo( const IFoo& ) = delete;\n    virtual void f() = 0;\n};\n"
        assert len(pure_interface_problems(pure)) == 1, "an exported pure interface is flagged"
        for needs in ("REFLECT_BODY();", "static IFoo* find();", "void g();", "void g() {}"):
            assert pure_interface_problems(pure.replace("    virtual void f() = 0;\n", f"    virtual void f() = 0;\n    {needs}\n")) == [], f"`{needs}` keeps the macro"
        names = frozenset({"Delegate", "DoneDelegate"})
        bare = "void f()\n{\n    auto d = DoneDelegate::create<&Foo::bar>( this );\n    auto e = sw::Delegate<void( int32 )>::template create( []( int32 ) {} );\n}\n"
        assert len(_find_bare_delegate_create_problems(strip_code(bare), "Source/Engine/Foo.cpp", names)) == 2, "a bare delegate create is flagged"
        wrapped = "void f()\n{\n    auto d = SW_DELEGATE_METHOD( DoneDelegate, &Foo::bar, this );\n    auto m = Mesh::create( desc );\n}\n"
        assert _find_bare_delegate_create_problems(strip_code(wrapped), "Source/Engine/Foo.cpp", names) == [], "the macro form and a non-delegate factory pass"
        flagged = ("void f()\n{\n    auto pSelf = this;\n    const auto* pBytes = reinterpret_cast<const uint8*>( p );\n    auto pOwned = sw::make_unique<Foo>();\n"
                   "    auto pShared = make_shared<Foo>( 1 );\n    static constexpr auto kName = \"gv_\";\n    const auto count = 4u;\n    auto* pRaw = new Foo();\n}\n")
        assert [line for line, _ in _find_visible_type_auto_problems(strip_code(flagged))] == [3, 4, 5, 6, 7, 8, 9], "this · cast · make_unique/make_shared · literal · new are flagged"
        kept = ("void f()\n{\n    const auto it = std::find( list.begin(), list.end(), v );\n    for ( auto it = list.begin(); it != list.end(); ++it ) {}\n"
                "    const auto [key, value] = pair;\n    auto onDone = [this]() { return 1; };\n    decltype( auto ) ref = get();\n    const auto offset = static_cast<int32>( a ) - b == 0 ? 1 : 2;\n"
                "    // auto p = this;\n    log( \"auto x = 1;\" );\n    auto pFound = VectorUtil::findIf( list, pred );\n}\n")
        assert [line for line, _ in _find_visible_type_auto_problems(strip_code(kept))] == [8], "iterators · bindings · lambdas · comments · strings pass; a cast at the start still flags"
        negative = "void f()\n{\n    if ( !_bValid ) {}\n    SW_ASSERT( !list.empty() );\n    return !( a == b );\n}\n"
        assert [line for line, _ in _find_not_operator_problems(strip_code(negative))] == [3, 4, 5], "`!` negation is flagged"
        plain = ("bool operator!() const;\nvoid f()\n{\n    if ( _bValid == false && a != b ) {}\n    (void)!write( fd, &one, 1 );\n"
                 "    // if ( !x )\n    log( \"!\" );\n    wstr.push_back( L'!' );\n}\n")
        assert _find_not_operator_problems(strip_code(plain)) == [], "operator! · != · (void)! · comments · strings · char literals pass"
        allowed = re.compile("delta|elapsed|remaining|^_?seconds$", re.IGNORECASE)
        durations = ("class A\n{\n    PROPERTY( Category = \"x\" ) float32 _cooldown;\n    static constexpr float32 kRetryDelay = 0.5f;\n"
                     "    void play( float32 fadeSeconds, const float64 timeout = 1.0 );\n    float32 _tickInterval = 0.0f;\n"
                     "    [[nodiscard]] float32 getDuration() const;\n    virtual float64 getFadeSeconds() const = 0;\n};\nfloat32 A::getDuration() const { return 1.0f; }\n")
        assert [line for line, *_ in _find_duration_float_problems(strip_code(durations), "Source/A.h", allowed)] == [3, 4, 5, 5, 6, 7, 8, 10], \
            "float duration fields (PROPERTY or not) · constants · parameters · return types are flagged"
        kept_floats = ("class A\n{\n    void tick( float32 deltaSeconds, float32 seconds );\n    float32 getDeltaSeconds() const;\n    PROPERTY() Duration _cooldown;\n"
                       "    float32 _remainingSeconds;\n    static constexpr float32 kElapsedSeconds = 1.0f;\n    void wait( Duration timeout );\n};\n"
                       "void f()\n{\n    float32 fadeSeconds = clip.getDuration().toSecondsFloat32();\n    use( float32( fadeSeconds ) );\n}\n")
        assert _find_duration_float_problems(strip_code(kept_floats), "Source/A.h", allowed) == [], "deltaTime · locals · Duration · allowed names pass"
