"""
Scripts/lint/rules/cpp_style/type_shapes.py

cpp-style 의 타입 하나를 보는 판정 — 주인 우선(규칙 4) · 기반 하나(9) · 상태와 논리는 한 타입(10) · 패스키 바탕(13) · 순수 인터페이스의 내보내기 매크로(30) · std 에 없는 컨테이너 멤버(31). 규칙 설명은 `cpp_style.py` 머리에 있다.
"""

from __future__ import annotations

import re

from common.cpp_text import BODY_OPEN, find_param_list_end, get_line_of, match_brace
from lint.class_members import ClassInfo, collect_classes, collect_functions, FunctionDeclaration, is_constructor_head
from lint.rules.cpp_style.finding import Finding, HINT
from lint.rules.cpp_style.member_shapes import public_field_name


STATIC_TYPE_CTOR_PREFIX = re.compile(r"(?:explicit\s+|constexpr\s+)*~?")
TYPE_OPEN = re.compile(r"(?<![\w<,])(class|struct)\s+(?:SW_\w+\s+)?(\w+)\s*(?:final\s*)?(?::(?!:)[^{;]*)?\{")


def _flatten_body(body: str) -> str:
    """중첩 중괄호 안(함수 본문 · 중첩 타입)을 지운 몸통 — 깊이 0 문장만 남는다."""
    out = []
    depth = 0
    for char in body:
        if char == "{":
            depth += 1
            if depth == 1:
                out.append("{")
            continue
        if char == "}":
            depth -= 1
            if depth == 0:
                out.append("};")
            continue
        if depth == 0:
            out.append(char)
    return "".join(out)


def _collect_static_only_types(code: str) -> tuple[dict[str, tuple[int, list[str]]], set[str]]:
    """헤더의 타입 중 static 함수만 든 것(칸 · 인스턴스 함수 없음) → (줄, static 서명 목록)과, 주인이 될 수 있는 같은 헤더의 타입 이름(열거 · 템플릿 · I 인터페이스 제외)."""
    enums = set(re.findall(r"\benum\s+(?:class|struct)?\s*(?:SW_\w+\s+)?(\w+)", code))
    owners: set[str] = set()
    static_only: dict[str, tuple[int, list[str]]] = {}
    for match in TYPE_OPEN.finditer(code):
        name = match.group(2)
        is_template = re.search(r"template\s*<[^;{}]*>\s*$", code[max(0, match.start() - 200):match.start()]) is not None
        if not is_template and name not in enums and re.match(r"I[A-Z]", name) is None:
            owners.add(name)
        open_index = match.end() - 1
        statements = [re.sub(r"\s+", " ", text).strip() for text in _flatten_body(code[open_index + 1:match_brace(code, open_index)]).split(";")]
        statics: list[str] = []
        is_static_only = True
        for statement in statements:
            text = re.sub(r"^(?:(?:public|private|protected)\s*:\s*)+", "", statement)
            text = re.sub(r"^(?:\[\[[^\]]*\]\]\s*|[A-Z][A-Z0-9_]+(?:\s*\([^()]*\))?\s+)*", "", text)
            if not text or text.startswith(("{", "}", "using ", "typedef ", "friend ", "static_assert", "enum ", "template<", "template <")) and "(" not in text:
                continue
            if re.match(r"(?:template\s*<[^>]*>\s*)?(?:\[\[[^\]]*\]\]\s*)?(?:inline\s+|constexpr\s+)*static\b", text):
                if "(" in text and re.search(r"=\s*[^=]", text.split("(")[0]) is None:
                    statics.append(text)
                continue
            if text.startswith(("constexpr", "inline constexpr", "struct ", "class ", "union ")):
                continue
            if is_constructor_head(text, name, STATIC_TYPE_CTOR_PREFIX) or "= delete" in text or re.match(r"[A-Z][A-Z0-9_]+\s*\(", text):
                continue
            is_static_only = False
            break
        if is_static_only and statics:
            static_only[name] = (get_line_of(code, match.start()), statics)
    return static_only, owners


def find_static_owner_problems(code: str, relative: str) -> list[Finding]:
    """
    주인 우선(`docs/agents/CppStyle.md Helpers`): 헤더의 static 함수만 든 타입이 같은 헤더의 타입 하나를 함수 서명 절반 이상에서 받으면 그 함수들은 그 타입의 (static) 멤버다.
    이름(`XUtil` · `XScanner` · `XRules` …)은 보지 않는다 — 2026-11-08 `MarkupTagScanner`(데이터 `MarkupToken` 옆)처럼 Util 이 아닌 이름으로 같은 모양이 남았다.
    형식으로는 막을 수 없다(어느 함수가 어느 타입의 일인지는 C++ 이 모른다). 여러 타입에 걸친 알고리즘 · 등록 목록처럼 주인이 정말 없는 것은
    `Scripts/lint/rules/cpp_style/CppStyle.json` 의 _staticOwner 에 까닭과 함께 적는다.
    """
    if not relative.endswith(".h"):
        return []
    static_only, owners = _collect_static_only_types(code)
    problems = []
    for name, (line, statics) in static_only.items():
        counts: dict[str, int] = {}
        for signature in statics:
            for owner in sorted(set(re.findall(r"\b([A-Z]\w*)\b", signature)) & owners - {name}):
                counts[owner] = counts.get(owner, 0) + 1
        if not counts:
            continue
        owner, count = max(sorted(counts.items()), key=lambda item: item[1])   # 같은 수면 이름 순 첫 것 — 집합 순서(해시)로 메시지가 실행마다 바뀌었다
        if count * 2 >= len(statics):
            problems.append((line, f"`{name}` 는 static 함수만 들고 그 함수 대부분({count}/{len(statics)})이 같은 헤더의 `{owner}` 를 다룬다 — `{owner}` 의 (static) 멤버로 합친다"
                                   f"(CppStyle.md Helpers 주인 우선). 주인이 정말 없으면 {HINT.format('_staticOwner')} 적는다", "_staticOwner", f"{relative}|{name}"))
    return problems


def find_multiple_base_problems(info: ClassInfo, relative: str) -> list[Finding]:
    """기반이 둘 이상인 클래스를 찾는다 — 서브시스템 · 구현은 창구를 멤버로 들어 건다(`exposeMember` · `SW_MODULE_PROVIDER`)."""
    counted = info.bases
    if len(counted) < 2:
        return []
    return [(info.line, f"`{info.name}` 의 기반이 {len(counted)} 개다({', '.join(counted)}) — 기반은 하나다. 창구 인터페이스는 구현을 멤버로 들어 건다"
                        f"(`SubsystemCollection::exposeMember` · `SW_MODULE_PROVIDER`). 불가피하면 {HINT.format('_multipleBase')} 적는다", "_multipleBase", f"{relative}|{info.name}")]


PASS_KEY_BASE = "PassKey"
PASS_KEY_NAME = re.compile(r"(?:Key|Token|Fence)$")


def _is_pass_key_shape(info: ClassInfo) -> bool:
    """
    빈 열쇠 꼴인가: 칸이 없고, 삭제한 연산 말고 함수가 없고, 인자 없는 생성자가 비공개 · protected 이며, friend 가 있거나 이름이 …Key · …Token · …Fence 다.
    값을 담은 증표(`RHICheckedBufferWrite` · `AutomationWatchQuery` — 복사가 계약이다)는 칸이 있어 여기서 빠진다.
    """
    if info.name == PASS_KEY_BASE or any(kind == "var" for kind, _, _, _ in info.items):
        return False
    if any(kind == "func" and "= delete" not in re.sub(r"\s+", " ", statement) for kind, _, _, statement in info.items):
        return False
    hidden_ctor = any(kind == "ctor" and access != "public" and re.search(re.escape(info.name) + r"\s*\(\s*\)", statement)
                      for kind, access, _, statement in info.items)
    return hidden_ctor and (info.has_friend or PASS_KEY_NAME.search(info.name) is not None)


def find_pass_key_base_problems(info: ClassInfo, relative: str) -> list[Finding]:
    """
    패스키는 `PassKey`(`Core/Base/PassKey.h`)를 물려받는다 — 바탕이 복사 · 이동 · 대입을 막아 받은 쪽이 열쇠를 멤버 · 람다 캡처에 들고 나가지 못한다.
    새 열쇠가 바탕을 빠뜨리는 것은 형식으로 막을 수 없다(어느 빈 형식이 열쇠인지 C++ 이 모른다).
    """
    if not _is_pass_key_shape(info) or any(re.sub(r"^(?:sw::)+", "", base) == PASS_KEY_BASE for base in info.bases):
        return []
    return [(info.line, f"`{info.name}` 는 패스키 꼴(비공개 인자 없는 생성자 · 빈 형식)인데 `PassKey` 를 물려받지 않는다 — `: public PassKey` 로 복사 · 보관을 막고"
                        f" 함수는 `const {info.name}&` 로 받는다. 열쇠가 아니면 {HINT.format('_passKey')} 적는다", "_passKey", f"{relative}|{info.name}")]


PURE_DECLARATION = re.compile(r"=\s*(?:0|default|delete)\s*$")
PURE_VIRTUAL = re.compile(r"=\s*0\s*$")
STATIC_MEMBER = re.compile(r"(?:\[\[[^\]]*\]\]\s*)*(?:template\s*<.*>\s*)?(?:(?:inline|constexpr)\s+)*static\b(?!_assert)", re.S)
BARE_MACRO = re.compile(r"[A-Z][A-Z0-9_]+\s*\(.*\)$", re.S)


def _is_pure_interface(info: ClassInfo) -> bool:
    """
    @p info 의 함수가 모두 순수 가상 · `= default` · `= delete` 이고 순수 가상이 하나 이상인가. 클래스 안 본문 · 본문 없는 선언 · inline · constexpr 아닌 static 멤버 ·
    무엇을 선언하는지 모르는 매크로 한 줄(`REFLECT_BODY()` · `SW_SUBSYSTEM_SLOT`)이 있으면 아니다.
    클래스 안 본문은 다른 DLL 에서 inline 으로 지으면 그 본문이 부르는 것도 내보내져 있어야 해, 빌드 없이는 매크로를 떼도 되는지 모른다.
    """
    list_function = [(line, statement.strip()) for kind, _, line, statement in info.items if kind in ("ctor", "func")]
    if any(line in info.body_lines or PURE_DECLARATION.search(statement) is None for line, statement in list_function):
        return False
    for line, statement in info.static_statements:
        text = re.sub(r"\s+", " ", statement).strip()
        if line in info.body_lines or BARE_MACRO.match(text) or (STATIC_MEMBER.match(text) and re.search(r"\bconstexpr\b", text) is None):
            return False
    return any(PURE_VIRTUAL.search(statement) for _, statement in list_function)


def find_pure_interface_export_problems(info: ClassInfo) -> list[tuple[int, str]]:
    """
    규칙 30: 순수 인터페이스에 내보내기 매크로를 붙이지 않는다. dllimport 쪽은 inline 소멸자 · vtable 을 가져오기 심볼로 찾는데, 내보내는 DLL 의 어느 TU 도
    그 헤더를 include 하지 않으면 그 심볼이 없어 Debug(인라인 없음)에서 링크가 진다(6dc328a348 의 IServerService · IAutomationStepContext).
    """
    if info.export_macro == "" or not _is_pure_interface(info):
        return []
    return [(info.line, f"`{info.name}` 은 순수 인터페이스다(순수 가상 · `= default` · `= delete` 만) — `{info.export_macro}` 를 뗀다. 내보내면 그 헤더를 include 하지 않는 "
                        f"DLL 에서 inline 소멸자 · vtable 의 가져오기 심볼이 비어 Debug 링크가 진다(CppStyle.md DLL 내보내기 매크로)")]


FIELD_MUTATION = (r"\s*(?:\.|->)\s*(?:{fields})\b\s*(?:\[[^\]]*\]\s*)*(?:[-+*/%|&^]?=(?!=)|\+\+|--|"
                  r"\.\s*(?:push_back|emplace_back|pop_back|clear|erase|insert|emplace|resize|reserve|append|assign|reset|swap)\s*\()")


def _find_state_mutators(code: str) -> dict[str, tuple[int, str, int]]:
    """
    `.cpp` 의 상태 타입(공개 칸이 있고 이름이 `…Internal` 이 아닌 것) → (줄, 그 공개 칸을 바꾸는 `…Internal` 타입, 바꾸는 static 함수 수).
    `const` 로 받거나 `outX` 로 받는 함수(한 번 채워 돌려주는 기록 — 파서 · 팩토리)는 세지 않는다.
    """
    states: dict[str, tuple[int, set[str]]] = {}
    for info in collect_classes(code):
        fields = {public_field_name(statement) for kind, access, _, statement in info.items if kind == "var" and access == "public"} - {None}
        if info.name and not info.name.endswith("Internal") and fields:
            states[info.name] = (info.line, fields)
    if not states:
        return {}
    state_pattern = re.compile(r"(?<![\w:])(" + "|".join(map(re.escape, states)) + r")\s*[&*]\s*(\w+)\s*(?=[,)=])")
    functions_by_pair: dict[tuple[str, str], set[int]] = {}
    for match in TYPE_OPEN.finditer(code):
        helper = match.group(2)
        if not helper.endswith("Internal"):
            continue
        open_index = match.end() - 1
        body = code[open_index:match_brace(code, open_index)]
        for param in state_pattern.finditer(body):
            state, name = param.group(1), param.group(2)
            if re.search(r"\bconst\s*$", body[:param.start()]) or re.match(r"out[A-Z]", name):
                continue
            opening = BODY_OPEN.match(body, find_param_list_end(body, param.end()) + 1)
            if opening is None:
                continue
            function_body = body[opening.end() - 1:match_brace(body, opening.end() - 1)]
            if re.search(r"(?<![\w.>])" + re.escape(name) + FIELD_MUTATION.format(fields="|".join(map(re.escape, states[state][1]))), function_body):
                functions_by_pair.setdefault((state, helper), set()).add(open_index + opening.end())
    result: dict[str, tuple[int, str, int]] = {}
    for (state, helper), functions in functions_by_pair.items():
        if state not in result or len(functions) > result[state][2]:
            result[state] = (states[state][0], helper, len(functions))
    return result


def find_state_mutator_problems(code: str, relative: str, minimum: int) -> list[Finding]:
    """
    상태와 그것을 바꾸는 논리는 한 타입(`docs/agents/CppStyle.md Helpers` 주인 우선): `.cpp` 의 상태 구조체 공개 칸을 따로 선 `…Internal` 의 static 함수 여럿이
    차례로 바꾸면, 상태를 비공개 칸 + 그 함수들을 멤버로 든 클래스로 합친다(`TerrainBrushToolState`). 규칙 4 는 헤더만 보아 이 모양이 `.cpp` 에 남았다(2026-11-09).
    형식으로는 막을 수 없다(어느 함수가 어느 상태의 일인지 C++ 이 모른다). 문턱(`_stateMutatorMinFunctions` → @p minimum)과 예외(`_stateMutator`, `경로|타입` → 까닭)는 데이터다.
    """
    if not relative.endswith(".cpp"):
        return []
    problems = []
    for state, (line, helper, count) in _find_state_mutators(code).items():
        if count >= minimum:
            problems.append((line, f"`{state}` 의 공개 칸을 `{helper}` 의 static 함수 {count} 개가 바꾼다 — 상태와 그것을 바꾸는 논리는 한 타입이다: 칸을 비공개로, 그 함수들을 `{state}` 의 멤버로"
                                   f"(CppStyle.md Helpers). 불가피하면 {HINT.format('_stateMutator')} 적는다", "_stateMutator", f"{relative}|{state}"))
    return problems


#: std 로 바꿔 끼우는 컨테이너의 자체 구현 클래스(파일 이름 → 클래스). 기반 몸통의 공개 멤버도 그대로 컨테이너의 API 다.
STD_CONTAINER_CLASSES = {"array.h": {"array"}, "deque.h": {"deque"}, "string.h": {"basic_string"}, "vector.h": {"vector"}, "map.h": {"map"}, "set.h": {"set"},
                         "unordered_map.h": {"unordered_map"}, "unordered_set.h": {"unordered_set"}, "SortedContainerBase.h": {"SortedContainerBase"},
                         "DenseHashTable.h": {"DenseHashTable"}}
#: C++17 std 컨테이너 · basic_string 의 멤버 함수 이름.
STD_MEMBER_NAMES = frozenset("""
    append assign at back begin bucket bucket_count bucket_size c_str capacity cbegin cend clear compare copy count crbegin crend data emplace emplace_back emplace_front
    emplace_hint empty end equal_range erase extract fill find find_first_not_of find_first_of find_last_not_of find_last_of front get_allocator hash_function insert
    insert_or_assign key_comp key_eq length load_factor lower_bound max_bucket_count max_load_factor max_size merge pop_back pop_front push_back push_front rbegin rehash
    rend replace reserve resize rfind shrink_to_fit size substr swap try_emplace upper_bound value_comp
    """.split())


#: 다른 std 컨테이너에는 있어도 그 컨테이너의 std 짝에는 없는 이름(클래스 → 이름).
STD_ABSENT_MEMBERS = {"SortedContainerBase": {"capacity", "reserve", "shrink_to_fit"}, "map": {"capacity", "reserve", "shrink_to_fit"},
                      "set": {"capacity", "reserve", "shrink_to_fit"}, "DenseHashTable": {"capacity", "shrink_to_fit"},
                      "unordered_map": {"capacity", "shrink_to_fit"}, "unordered_set": {"capacity", "shrink_to_fit"}}


def find_std_member_problems(code: str, relative: str) -> list[Finding]:
    """
    규칙 31: std 로 바꿔 끼우는 컨테이너는 std 에 없는 공개 멤버 함수를 두지 않는다(`ContainerUtil` · `VectorUtil` 에 둔다). 두면 그것을 부른 코드는
    `SW_ENABLE_STL_CONTAINER` 구성에서만 컴파일되지 않는데 그 구성은 검증에서 짓지 않는다.
    """
    folder, _, name = relative.rpartition("/")
    class_names = STD_CONTAINER_CLASSES.get(name) if folder == "Source/Core/Container" else None
    if class_names is None:
        return []
    problems = []
    for info in collect_classes(code):
        if info.name not in class_names:
            continue
        for kind, access, line, statement in info.items:
            match = re.search(r"(\w+)\s*\(", statement) if kind == "func" and access == "public" else None
            member = match.group(1) if match else ""
            # 연산자 · 매크로 · static_assert 류는 이름 대조 대상이 아니다
            if not member or "operator" in statement or member.isupper() or member.startswith(("SW_", "static_", "noexcept", "decltype")):
                continue
            if member not in STD_MEMBER_NAMES or member in STD_ABSENT_MEMBERS.get(info.name, ()):
                problems.append((line, f"`{info.name}::{member}` 는 std 에 없는 공개 멤버다 — `ContainerUtil` · `VectorUtil` 로 옮긴다(CppStyle.md Core/Container). "
                                       f"불가피하면 {HINT.format('_stdMember')} 적는다", "_stdMember", f"{relative}|{member}"))
    return problems


FREE_FUNCTION = "_freeFunction"
ARGUMENT_LOOKUP_NAMES = frozenset({"toString", "to_string", "swap", "begin", "end"})   # 부르는 쪽이 한정 없이 불러 인자의 이름공간에서 찾는 이름
ENUM_NAME = re.compile(r"\benum\s+(?:class\s+|struct\s+)?(?:SW_\w+\s+)?(\w+)")
PLAIN_VALUE_TYPES = frozenset("void bool int8 int16 int32 int64 uint8 uint16 uint32 uint64 float32 float64 size_t utf8 string_view".split())
TYPE_QUALIFIER = re.compile(r"\b(?:const|constexpr|inline|noexcept|static)\b|[*&]")


def _get_value_type(text: str, has_name: bool) -> str:
    """인자(@p has_name — 끝 낱말이 이름) · 반환 글의 형식 이름(이름공간 접두 · const · 포인터 · 참조를 지운 것)."""
    words = TYPE_QUALIFIER.sub(" ", text).split()
    if has_name and len(words) > 1:
        words = words[:-1]
    return words[0].rpartition("::")[2] if len(words) == 1 else ""


def _is_enum_only_function(function: FunctionDeclaration, code: str, enums: set[str]) -> bool:
    """예외 (1): 이 헤더의 열거와 기본 값만 받고 주는 함수이고, 그 열거에 딸린 형식(`XxxInfo` · `XxxDesc` · `XxxTable` · `XxxUtil`)이 이 헤더에 없는가."""
    types = {_get_value_type(function.result, False), *(_get_value_type(parameter, True) for parameter in function.parameters)}
    used = types & enums
    return bool(used) and types <= enums | PLAIN_VALUE_TYPES and not any(re.search(rf"\b(?:struct|class)\s+(?:SW_\w+\s+)?{name}(?:Info|Desc|Table|Util)\b", code) for name in used)


def find_free_function_problems(code: str, relative: str) -> list[Finding]:
    """규칙 33: 헤더의 이름공간 범위에 놓인 자유 함수. 연산자 · 바깥 정의는 `collect_functions` 가 내지 않는다."""
    if not relative.endswith((".h", ".inl")):
        return []
    enums = set(ENUM_NAME.findall(code))
    return [(function.line, f"헤더의 자유 함수 `{function.name}` — 다루는 형식의 멤버로, 주인이 없으면 `XxxUtil` 정적 구조체로 옮긴다(CppStyle.md Helpers). "
                            f"그 절의 예외에 드는 자리면 {HINT.format(FREE_FUNCTION)} 적는다", FREE_FUNCTION, f"{relative}|{function.name}")
            for function in collect_functions(code)
            if function.owner == "" and function.name not in ARGUMENT_LOOKUP_NAMES and not _is_enum_only_function(function, code, enums)]
