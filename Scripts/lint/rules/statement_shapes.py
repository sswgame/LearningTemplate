"""
Scripts/lint/rules/statement_shapes.py

cpp-style 의 문장 · 식 판정 — 반복문 중괄호(규칙 17) · 범위 검사 차례(18) · if 초기식(19) · if/else 중괄호(21) · case 중괄호(22) · 시설이 있는 표준 함수와 쓰지 않는 것(23 ~ 26) · 세 부분 이상인 조건(29). 규칙 설명은 `cpp_style.py` 머리에 있다.
"""

from __future__ import annotations

import re

from common.cpp_text import BODY_OPEN, find_param_list_end, get_line_of, match_brace
from lint.rules.finding import Finding, HINT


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
        opening = BODY_OPEN.match(code, find_param_list_end(code, match.end()) + 1)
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
                         r"|(?P<range>(?:any_of|all_of|none_of|count_if|reverse|remove(?:_if)?)\s*\(\s*(?P<list>[\w.:>()\[\]-]+?)(?:\.|->)begin\(\)\s*,\s*(?P=list)(?:\.|->)end\(\)))"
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
    "lock": ("std:: 잠금", "sw::mutex · sw::shared_mutex · SpinLock 과 ScopedLock.h 가드"),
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
    "thread": ("std::thread · std::this_thread", "sw::thread · thread::id · ThreadUtil(getCurrentThreadID · yield · sleep) · Process::getUsableProcessorCount"),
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
}
# 손으로 쓴 split 반복(규칙 26): 반복문 안에서 구분자를 find 로 찾고(`end = text.find( … )`) `substr( start, end - start )` 로 자른 뒤 `start = end + 1` 로 넘어간다.
HAND_SPLIT_SUBSTR = re.compile(r"\.substr\s*\(\s*(?P<start>\w+)\s*,\s*(?P<end>\w+)\s*-\s*(?P=start)\s*\)")


def _find_hand_split_loops(code: str) -> list[int]:
    """손으로 쓴 split 반복문의 머리 자리입니다(규칙 26). 같은 반복문 안에 find 로 받은 끝 · 그 끝으로 자른 substr · 끝 다음으로 옮긴 시작이 함께 있는 꼴 하나만 본다."""
    if ".substr" not in code:
        return []
    found = []
    for match in LOOP_HEAD.finditer(code):
        opening = BODY_OPEN.match(code, find_param_list_end(code, match.end()) + 1)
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
    for match in BANNED_CALL.finditer(code):
        name, facility = BANNED_FACILITY[match.lastgroup]
        list_finding.append((get_line_of(code, match.start()), f"{name} 대신 {facility} 를 쓴다{hint}", "_facilityOwner", f"{relative}|{match.lastgroup}"))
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


def find_long_condition_problems(code: str) -> list[tuple[int, str]]:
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
