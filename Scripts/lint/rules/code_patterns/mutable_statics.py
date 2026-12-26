"""
Scripts/lint/rules/code_patterns/mutable_statics.py

가변 정적 저장소(함수 정적 변수, 이름공간 범위(익명 이름공간 · `static` · 이름 있는 이름공간)의 변수, 클래스의 `static` 데이터 멤버)를 두지 않는다.
정적 등록 공통 틀(`SW_DEFINE_REGISTRATION_LIST` · `SW_DEFINE_LOCKED_REGISTRATION_LIST` · `SW_DEFINE_LOCKED_REGISTRATION_LIST_WITH_REJECTED` · `SW_DEFINE_REGISTRATION_SLOT` · `SW_DEFINE_REGISTRATION_CHAIN`)과 예외 표 `Scripts/lint/rules/code_patterns/CodePatterns.json` 의 자리만 허용한다.

왜 린트인가. 가변 정적은 합법 C++ 이라 형식으로 막지 못한다. 그런데 함수 정적이든 파일 범위든 가변 정적은 싱글턴이다(사용자 지적 2026-11-08 —
함수 정적을 익명 이름공간 · atomic 전역으로 옮기는 것은 자리만 바꾼 같은 싱글턴이다): 런타임 상태 · 정책 · 신호 · 번호 발급기가 엔진 · 에디터 범위 밖에
숨어 엔진을 다시 세워도 남고, 테스트가 서로 섞이고, 누가 쓰는지 보이지 않는다. 그런 값은 주인 객체(서비스 · 매니저 · 디바이스 · 레지스트리)의 멤버다.
한 번 알리는 깃발은 `SW_LOG_*_ONCE_ID`. 다른 TU · DLL 의 정적 등록자가 범위보다 먼저 쓰는 정적 등록 목록 · 칸만 공통 틀로 쓴다(언리얼 compiled-in 등록과
같은 자리). 그 매크로들은 함수 정적을 `#define` 안에 두므로 이 검사에 잡히지 않는다 — 다른 매크로가 같은 일을 하지 않게 매크로 본문은 `MACRO_ALLOWED_FILES` 만 허용한다.

const 라도 호출로 짓는 값은 본다. 함수 안 `static const T s = f()`(처음 부르는 스레드가 짓는다)와 이름공간 범위 `const T g = f()`(main 전 동적 초기화, TU 사이 차례가 없다)다.
클래스 정적 멤버도 같다. 클래스 안 `inline static const T x = f()` 와 바깥 정의 `const T C::x = f()` 는 이름공간 범위 상수와 같은 때 짓는다.
설정 파일 읽기가 이 꼴로 숨으면 렌더 스레드 · 워커가 디스크를 읽고 엔진을 다시 세워도 옛 값이 남는다. 상수만으로 짓는 표는 예외 표에 까닭을 적는다.

허용(가변이 아니다):`const` · `constexpr` 값(포인터면 포인터 자체가 const), 참조, `thread_local`(스레드 자기 칸 — 공유 상태가 아니다), 함수 선언, `extern` 선언(정의 쪽을 본다).
예외 표(`_statics`: `경로|이름` → 까닭)는 까닭이 필수다. 할당 · 엔진보다 먼저 도는 침입형 등록 머리도 틀(`SW_DEFINE_REGISTRATION_CHAIN`)로 두므로, 정말 프로세스 수명인 바닥(크래시 처리기 버퍼 ·
퓨텍스 버킷 · 플랫폼 진입점의 앱 자리)만 적는다. 항목은 `파일` + `이름`(변수 이름)이고, 이름이 소스에서 사라진 항목도 오류다(표가 썩지 않게).

정적 접근자(단일체 창구)도 본다. 값을 서비스 범위 · 저장소에 두면 위 검사는 비켜 가지만, 문맥 없이 어디서나 닿는 창구는 싱글턴과 같다 — 누가 쓰는지, 언제 사라지는지
서명에 보이지 않는다(에디터에 `static X& get()` 여섯과 `getEditorState<T>()` 형식 서른여섯이 그렇게 쌓였다). 이름이 아니라 모양을 본다. 인자가 없는 것만이다.
- 자기 형식의 가변 참조를 돌려주는 정적 멤버: 이름과 무관하다(`static T& get()` · `instance()` · `anything()`).
- 자기 형식의 const 참조를 돌려주는 정적 멤버(헤더만): 상수 값(`getDefault` · `getEmpty` · `none`, `CONSTANT_NAME`)이 아니면 이름과 무관하다. const 라도 지금 걸린 값을 어디서나 읽는 창구다.
- 자기 형식의 포인터 · 스마트 포인터를 돌려주는 정적 멤버: 공장(`create`)이 같은 모양이라 `SINGLETON_NAME` 이름만 본다.
  `…Subsystem` 의 포인터는 이름과 무관하게 본다. 서브시스템은 `findSubsystem<T>()` · `findInEditorScope<T>()` 하나로 찾는다.
- 남의 형식의 참조 · 포인터를 돌려주는 정적 멤버(헤더만): `SINGLETON_NAME` 이름만 본다(`ASettings::get()` 이 `const BSettings&` 를 준다 — 자기 형식만 보던 검사를 비켜 갔다). constexpr 표와 글 포인터는 상수 값이다.
- 형식 인자가 든 형식의 참조 · 포인터를 돌려주는 정적 · 자유 함수 템플릿 `template <typename T> T& f()` · `const Wrapper<T>& f()`: 아무 형식이나 대면 전역 값이 생기는 저장소의 창구다.
접근 구역은 가리지 않는다(자기 형식을 숨은 구역에서 내주어도 저장소는 문맥 없이 닿는다). 남의 형식을 돌려주는 모양만 public 구역에서 본다 — 닫힌 구역의 그 모양은 에디터 ViewModel 의 찾기 도우미(EditorUI.md)다.
정적 등록 칸의 확장점 `static I* find()` 는 자기 층 아래의 서비스 범위가 없는 자리라 이름 `find` 의 포인터는 보지 않는다.
소유 범위의 찾기 창구(`getSubsystem<T>()` 따위)는 위 모양을 대신하는 정식 길이라 예외가 아니다. 정의 자리 `SERVICE_LOOKUP_DEFINITIONS` 의 자유 함수 템플릿 하나씩만 지나가고,
같은 이름이라도 다른 파일 · 형식의 멤버 · 같은 파일의 둘째 정의는 걸린다. 자리에서 정의가 사라져도 오류다.
프로세스 바닥과 문맥 인자가 없는 자리만 예외 표 `_staticAccessors`(`경로|형식::함수`, 자유 함수는 `경로|함수`)에 까닭과 함께 둔다.

`py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import re
from typing import Mapping
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT, get_project_root

from common.cpp_text import get_line_of, strip_code
from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope
from lint.rule_tables import ExceptionTable

# 함수 정적을 매크로 본문에 둘 수 있는 곳(세 틀의 정의 매크로)
MACRO_ALLOWED_FILES = ("Source/Core/Registry/RegistrationList.h", "Source/Core/Registry/RegistrationSlot.h", "Source/Core/Registry/RegistrationChain.h")
# 소유 범위의 찾기 창구를 정의하는 곳(헤더 → 자유 함수 템플릿). 엔진 · 에디터 · 게임 범위마다 하나이고, View 는 에디터 범위만 보는 창구를 쓴다(CppStyle.md)
SERVICE_LOOKUP_DEFINITIONS: dict[str, tuple[str, ...]] = {
    "Source/Engine/Base/EngineSubsystems.h": ("findSubsystem", "getSubsystem"),
    "Source/Editor/Common/EditorSubsystem.h": ("findInEditorScope", "getInEditorScope"),
    "Source/Editor/Common/Workspace/EditorSubsystems.h": ("findSubsystem", "getSubsystem"),
    "Source/Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h": ("findSubsystem", "getSubsystem"),
}
NAMESPACE_HEAD = re.compile(r"(?:\bnamespace\b[^;{}()]*|extern\s+\"C\"\s*)$")
CLASS_HEAD = re.compile(r"\b(?:class|struct|union)\b[^;{}()]*$")
ENUM_HEAD = re.compile(r"\benum\b[^;{}()]*$")
FUNCTION_HEAD = re.compile(r"(\)|\bconst|\bnoexcept|\boverride|\bfinal|\bmutable|->\s*[\w:<>*&, ]+|\btry)\s*$")
INIT_LIST_HEAD = re.compile(r"\)\s*:\s*[\w:]+\s*[({]")
LEADING_MACRO = re.compile(r"^(?:[A-Z][A-Z0-9_]+\s*\((?:[^()]|\([^()]*\))*\)\s*)+")
LEADING_ATTRIBUTE = re.compile(r"^(?:\[\[[^\[\]]*\]\]\s*)+")  # `[[maybe_unused]] static …` 도 같은 선언이다. 떼지 않으면 `static` · `const` 로 시작하는 꼴만 보는 검사를 비켜 간다
SKIP_HEAD = re.compile(r"^(using|typedef|template|friend|extern|namespace|class|struct|union|enum|return|operator)\b")
CLASS_NAME = re.compile(r"\b(class|struct|union)\s+(?:alignas\s*\([^()]*\)\s*)?((?:\w+\s+)*?)(\w+)\s*(?:final\b)?\s*(?::(?!:)|$)")
ACCESSOR_HEAD = re.compile(r"^(?P<returned>.*[\w>&*\s])\b(?P<name>\w+)\s*\(\s*\)\s*(?:noexcept\b)?\s*$")
ACCESSOR_TEMPLATE = re.compile(r"^template\s*<(?P<parameters>[^<>]*)>\s*(?P<rest>.*)$")
# 단일체 창구의 이름. 상수 값과 공장이 같은 모양인 자리(const 참조 · 포인터)에서만 쓴다
SINGLETON_NAME = re.compile(r"^(?:get|find|instance|shared|global|singleton)$|(?:Instance|Shared|Global|Singleton|Active|Current|Bound|Running|Listening)$")
POINTER_FIND_NAME = re.compile(r"^find$")  # `static T* find()` 는 정적 등록 칸(I…Hook)의 찾기와 같은 모양이라 서브시스템만 본다
FACTORY_NAME = re.compile(r"^(?:create|make|acquire|load)")
CONSTANT_NAME = re.compile(r"^(?:none|null|identity|(?:get)?(?:Default|Empty|Builtin|BuiltIn|None|Null|Invalid|Identity)\w*|of)$")  # 자기 형식의 const 참조로 돌려주는 상수 값의 이름
ACCESS_LABEL = re.compile(r"\b(public|private|protected)\s*:(?!:)")
HEADER_SUFFIXES = (".h", ".inl")
WHERE_TEXT = {"function": "함수 정적", "namespace": "이름공간 범위", "class": "클래스 static 데이터 멤버", "deferred": "함수 정적 지연 초기화", "dynamic": "이름공간 범위 · 클래스 정적 멤버 동적 초기화"}


def _flatten_declaration(rest: str) -> str:
    """배열 크기 · 템플릿 인자를 접습니다(그 안의 * · ( 는 이 변수의 것이 아니다)."""
    flat = re.sub(r"\[[^\]]*\]", "[]", " ".join(rest.split()))
    while re.search(r"<[^<>]*>", flat):
        flat = re.sub(r"<[^<>]*>", "T", flat)
    return flat


def _declarator_of(statement: str) -> str:
    """첫 = · { · ( 앞의 선언자 부분입니다."""
    return re.split(r"[=({]", _flatten_declaration(statement), maxsplit=1)[0]


def _declared_name(statement: str) -> str:
    """선언 문장의 변수 이름입니다(선언자의 마지막 식별자)."""
    m = re.search(r"(\w+)(\s*\[\])*\s*$", _declarator_of(statement))
    return m.group(1) if m else ""


def _is_mutable_static(statement: str) -> bool:
    """`static ...` 문장 하나가 가변 정적 변수 선언이면 true 입니다."""
    m = re.match(r"static\s+(.*)", statement, re.S)
    if m is None or statement.startswith(("static_assert", "static_cast")):
        return False
    rest = re.sub(r"^inline\s+", "", " ".join(m.group(1).split()))
    if re.match(r"(constexpr|thread_local|consteval|constinit\s+const)\b", rest):
        return False
    flat = _flatten_declaration(rest)
    first = re.search(r"[=({]", flat)
    if first is not None and first.group(0) == "(":   # 함수 선언(괄호 생성자 변수는 쓰지 않는다 — 중괄호 초기화가 저장소 관례)
        return False
    declarator = flat[:first.start()] if first else flat
    if not re.search(r"[\w>*&]\s+[*&]*\s*\w+(\s*\[\])*\s*$|[*&]\s*\w+(\s*\[\])*\s*$", declarator):  # 형식 + 이름 꼴이 아니다
        return False
    if re.search(r"&\s*\w+\s*$", declarator):          # 참조는 다시 묶을 수 없다
        return False
    if re.search(r"\*\s*const\s+\w+(\s*\[\])*\s*$", declarator):  # T* const x
        return False
    if "*" not in declarator and re.search(r"(^|\s)const(\s|$)", declarator):  # const T x
        return False
    return True


def _brace_body(code: str, start: int) -> str:
    """@p start 의 `{` 부터 짝이 맞는 `}` 까지의 글입니다."""
    depth = 0
    for index in range(start, len(code)):
        depth += {"{": 1, "}": -1}.get(code[index], 0)
        if depth == 0:
            return code[start:index + 1]
    return code[start:]


def _is_deferred_static(statement: str) -> bool:
    """`static const` 값이 호출로 초기화되면 true 입니다(함수 안이면 처음 부르는 스레드가, 이름공간 범위면 동적 초기화가 값을 짓는다). 가변 정적은 `_is_mutable_static` 이 본다."""
    if not re.match(r"static\s+(?:inline\s+)?const\b", statement) or _is_mutable_static(statement):
        return False
    flat = _flatten_declaration(re.sub(r"^static\s+", "", statement))
    first = re.search(r"[=({]", flat)
    if first is None or first.group(0) == "(":
        return False
    initializer = flat[first.end():].lstrip()
    if initializer.startswith("["):  # 람다는 바로 불러야(`}(`) 값을 짓는다. 함수 객체만 두면 상수다
        return re.search(r"\}\s*\(", initializer) is not None
    return "(" in initializer


def _is_dynamic_namespace_constant(statement: str) -> bool:
    """이름공간 범위의 `const T g = f()` 꼴이면 true 입니다. 동적 초기화라 정적 초기화 차례에 다른 TU 의 값이나 설정 파일을 읽는다."""
    s = LEADING_ATTRIBUTE.sub("", LEADING_MACRO.sub("", " ".join(statement.split())))
    if s == "" or SKIP_HEAD.match(s):
        return False
    s = re.sub(r"^(?:(?:static|inline)\s+)+", "", s)
    return _is_deferred_static("static " + s)  # 클래스 정적 멤버의 바깥 정의 `const T C::x = f()` 도 동적 초기화다. 클래스 안 선언은 const 라 거기서는 못 잡는다


def _is_mutable_namespace_variable(statement: str) -> bool:
    """이름공간 범위의 문장 하나가 가변 변수 정의면 true 입니다(`static` 이 없어도 — 익명 이름공간 · 이름 있는 이름공간의 전역)."""
    s = LEADING_ATTRIBUTE.sub("", LEADING_MACRO.sub("", " ".join(statement.split())))
    if s == "" or SKIP_HEAD.match(s) or s.startswith(("static_assert", "static_cast")):
        return False
    s = re.sub(r"^(?:(?:static|inline)\s+)+", "", s)
    if re.search(r"::\s*~?\w+(\s*\[\])*\s*$", _declarator_of(s)):
        return False  # 클래스 정적 멤버의 바깥 정의 — 클래스 안 선언 쪽을 본다
    return _is_mutable_static("static " + s)


def _find_mutable_statics(code: str) -> list[tuple[int, str, str, str]]:
    """가변 정적 저장소 선언을 (줄, 자리, 이름, 문장) 으로 돌려줍니다. 자리는 function · namespace · class 입니다 — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글입니다."""
    stack: list[tuple[str, str]] = []   # (블록 종류, 블록 앞 머리)
    starts: list[int] = []              # 블록 `{` 자리(stack 과 짝)
    head = ""                           # 지금 깊이에서 마지막 ; · 블록 이후 쌓인 글
    found: list[tuple[int, str, str, str]] = []
    last = 0

    def report(where: str, statement: str, offset: int) -> None:
        flat = " ".join(statement.split())
        body = LEADING_MACRO.sub("", flat)
        body = re.sub(r"^(?:(?:static|inline)\s+)+", "", body)
        found.append((get_line_of(code, offset),where, _declared_name(body), flat[:160]))

    for m in re.finditer(r"[{};]", code):
        ch = m.group(0)
        segment = code[last:m.start()]
        head += segment
        in_function = any(kind == "function" for kind, _ in stack)
        at_scope = not in_function and all(kind in ("namespace", "class") for kind, _ in stack)
        if in_function:
            statement = LEADING_ATTRIBUTE.sub("", (head if ch == "{" else segment).strip())
            where = ""
            if statement.startswith("static"):
                deferred_text = statement
                if ch == "{":  # `static const T s{ f() }` · 람다 `= []() { … }()` 는 { 뒤를 문장 끝까지 함께 본다
                    body = _brace_body(code, m.start())
                    deferred_text += body + code[m.start() + len(body):].split(";", 1)[0]
                where = "function" if _is_mutable_static(statement) else "deferred" if _is_deferred_static(deferred_text) else ""
            if where:
                offset = m.start() - len(segment) + (len(segment) - len(segment.lstrip()))
                if ch == "{":
                    offset = m.start() - len(head) + (len(head) - len(head.lstrip()))
                report(where, statement, offset)
        elif at_scope and ch == ";":
            body = re.sub(r"^\s*(?:(?:public|private|protected)\s*:\s*)+", "", head)
            statement = body.strip()
            offset = m.start() - len(body) + (len(body) - len(body.lstrip()))
            innermost = stack[-1][0] if stack else "namespace"
            if innermost == "class":
                mm = re.search(r"(?:^|[\s:)])((?:inline\s+)?static\s+.*)$", statement, re.S)
                if mm and _is_mutable_static(re.sub(r"^inline\s+", "", mm.group(1))):
                    report("class", mm.group(1), offset)
                elif mm and _is_deferred_static(re.sub(r"^inline\s+", "", mm.group(1))):  # `inline static const T x = f()`
                    report("dynamic", mm.group(1), offset)
            elif _is_mutable_namespace_variable(statement):
                report("namespace", statement, offset)
            elif innermost == "namespace" and _is_dynamic_namespace_constant(statement):
                report("dynamic", statement, offset)
        if ch == "{":
            pre = head.rstrip()
            tail = pre.split(";")[-1].strip()
            if in_function:
                kind = "init" if re.search(r"(=|\breturn|[\w>\]])\s*$", pre) and not FUNCTION_HEAD.search(pre) else "function"
                if re.search(r"\b(if|for|while|switch|do|else|try|catch)\b[^;]*$", pre) or pre.endswith(")") or pre == "":
                    kind = "function"
            elif NAMESPACE_HEAD.search(tail):
                kind = "namespace"
            elif ENUM_HEAD.search(tail):
                kind = "enum"
            elif CLASS_HEAD.search(tail):
                kind = "class"
            elif FUNCTION_HEAD.search(pre) or (INIT_LIST_HEAD.search(pre) and pre.endswith(("}", ")"))):
                kind = "function"
            else:
                kind = "init"
            stack.append((kind, head))
            starts.append(m.start())
            head = ""
        elif ch == "}":
            if stack:
                kind, before = stack.pop()
                start = starts.pop()
                at_outer = all(outer in ("namespace", "class") for outer, _ in stack)
                if kind == "init":
                    head = before + (code[start:m.end()] if at_outer else "{...}")  # 이름공간 범위 `const T g{ f() }` 는 중괄호 안의 호출을 본다
                elif at_outer and re.search(r"=\s*\[[^\]]*\][^=;{}]*$", before):
                    head = before + "{...}"  # 이름공간 범위 람다 초기화 `= []() { … }()` 는 문장을 잇는다
                else:
                    head = ""
            else:
                head = ""
        else:  # ;
            head = ""
        last = m.end()
    return found


def _class_name_of(head: str) -> str:
    """클래스 블록 앞 머리의 형식 이름입니다(템플릿 머리 · 내보내기 매크로 · `final` · 기반은 뺀다)."""
    flat = " ".join(head.split())
    while re.search(r"<[^<>]*>", flat):
        flat = re.sub(r"<[^<>]*>", "", flat)
    m = CLASS_NAME.search(flat.split(";")[-1])
    return m.group(3) if m else ""


def _has_private_default(head: str) -> bool:
    """클래스 블록의 기본 접근 구역이 private 이면(`class`) true 입니다."""
    flat = " ".join(head.split())
    while re.search(r"<[^<>]*>", flat):
        flat = re.sub(r"<[^<>]*>", "", flat)
    m = CLASS_NAME.search(flat.split(";")[-1])
    return m is not None and m.group(1) == "class"


def _classify_accessor(statement: str, owner: str) -> tuple[str, str]:
    """인자 없는 선언 · 정의 머리 @p statement 가 단일체 창구면 (모양, 함수 이름), 아니면 빈 글 둘입니다. 모양은 own · own-const · keyed · foreign 입니다. @p owner 는 감싼 형식의 이름(이름공간이면 빈 글)."""
    none = ("", "")
    m = ACCESSOR_HEAD.match(re.sub(r"\[\[[^\[\]]*\]\]", " ", " ".join(statement.split())))
    if m is None:
        return none
    name, returned = m.group("name"), " ".join(m.group("returned").split())
    list_parameter: list[str] = []
    template = ACCESSOR_TEMPLATE.match(returned)
    if template is not None:
        list_parameter = re.findall(r"\b(?:typename|class)\s+(\w+)", template.group("parameters"))
        returned = template.group("rest")
    if "=" in returned:
        return none
    is_static = re.search(r"\bstatic\b", returned) is not None
    is_constexpr = re.search(r"\bconstexpr\b", returned) is not None
    returned = re.sub(r"\b(?:static|inline|constexpr|[A-Z][A-Z0-9_]*_(?:API|INLINE))\b", " ", returned)
    returned = re.sub(r"\s*([&*<>])\s*", r"\1", " ".join(returned.split()))
    if owner != "" and not is_static:
        return none
    if FACTORY_NAME.search(name) is None and any(re.search(rf"\b{parameter}\b.*[&*]$", returned) for parameter in list_parameter):
        return "keyed", name
    if owner == "":
        return none
    own = rf"(?:\w+::)*{owner}(?:<[^&*]*>)?"
    if re.fullmatch(rf"{own}&", returned):
        return "own", name
    if re.fullmatch(rf"const {own}&", returned):
        return ("own-const", name) if CONSTANT_NAME.search(name) is None else none
    if re.fullmatch(rf"(?:const )?{own}\*|(?:\w+::)*(?:unique|shared|weak)_ptr<(?:const )?{own}>", returned) and FACTORY_NAME.search(name) is None:
        if owner.endswith("Subsystem") or (SINGLETON_NAME.search(name) and POINTER_FIND_NAME.search(name) is None):
            return "own", name
        return none
    # 남의 형식을 돌려주는 창구. 글 · 바이트 포인터는 상수 값이다
    if not is_constexpr and SINGLETON_NAME.search(name) and POINTER_FIND_NAME.search(name) is None and re.search(r"(?:[&*]|_ptr<.*>)$", returned) and re.search(r"\b(?:utf8|char|void|byte)\*$", returned) is None:
        return "foreign", name
    return none


def _find_static_accessors(code: str) -> list[tuple[int, str, str, str]]:
    """단일체 창구인 정적 접근자를 (줄, 모양, `형식::함수`, 문장) 으로 돌려줍니다. 함수 몸 안은 보지 않습니다 — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글입니다."""
    stack: list[tuple[str, str, bool]] = []   # (블록 종류, 형식 이름, 지금 접근 구역이 public 인가)
    found: list[tuple[int, str, str, str]] = []
    last = 0
    for m in re.finditer(r"[{};]", code):
        ch = m.group(0)
        segment = code[last:m.start()]
        last = m.end()
        list_label = ACCESS_LABEL.findall(segment) if stack and stack[-1][0] == "class" else []
        if list_label:
            stack[-1] = (*stack[-1][:2], list_label[-1] == "public")
        if ch == "}":
            if stack:
                stack.pop()
            continue
        if any(kind == "other" for kind, _, _ in stack):
            if ch == "{":
                stack.append(("other", "", True))
            continue
        statement = re.sub(r"^\s*(?:(?:public|private|protected)\s*:\s*)+", "", segment).strip()
        owner = stack[-1][1] if stack else ""
        shape, name = _classify_accessor(statement, owner)
        if shape != "" and (shape != "foreign" or all(is_public for _, _, is_public in stack)):
            offset = m.start() - len(segment) + segment.rfind(name)
            found.append((get_line_of(code, offset), shape, f"{owner}::{name}" if owner else name, " ".join(statement.split())[:160]))
        if ch == "{":
            if NAMESPACE_HEAD.search(statement):
                stack.append(("namespace", "", True))
            elif CLASS_HEAD.search(statement) and not ENUM_HEAD.search(statement) and _class_name_of(statement):
                stack.append(("class", _class_name_of(statement), not _has_private_default(statement)))
            else:
                stack.append(("other", "", True))
    return found


def _drop_lookup_definitions(path: str, list_accessor: list[tuple[int, str, str, str]]) -> list[tuple[int, str, str, str]]:
    """찾기 창구의 정의(`SERVICE_LOOKUP_DEFINITIONS`)를 이름마다 처음 하나만 뺍니다. 정의가 없는 이름은 `lookup` 으로 돌려줍니다."""
    list_missing = list(SERVICE_LOOKUP_DEFINITIONS.get(path, ()))
    list_kept: list[tuple[int, str, str, str]] = []
    for accessor in list_accessor:
        _, shape, name, _ = accessor
        if shape == "keyed" and name in list_missing:
            list_missing.remove(name)
        else:
            list_kept.append(accessor)
    return list_kept + [(1, "lookup", name, "") for name in list_missing]


def _find_macro_statics(text: str) -> list[int]:
    """매크로 본문이 함수 정적 가변 변수를 두는 줄."""
    return [get_line_of(text, m.start()) for m in re.finditer(r"(?m)^[ \t]*#\s*define\b(?:.*\\\n)*.*", text)
            if re.search(r"\bstatic\b(?!_assert|_cast)\s+(?!constexpr|const\b|inline\b)[\w:<>]+[^;\\]*\bs_\w+", m.group(0)) and "{" in m.group(0) and re.search(r"\)\s*\\?\s*\{", m.group(0))]


def _find_problems(found: Mapping[str, list[tuple[int, str, str, str]]], table: ExceptionTable, whole_repo: bool) -> list[str]:
    """찾은 정적 저장소 · 접근자 가운데 예외 표에 없는 것과 낡은 예외 줄입니다."""
    list_problem: list[str] = []
    for path, list_static in found.items():
        for line, where, name, statement in list_static:
            if where == "macro":
                list_problem.append(f"{path}:{line}: 매크로 본문의 함수 정적 가변 변수 — 정적 등록은 공통 틀 매크로(SW_DEFINE_REGISTRATION_LIST · SLOT · CHAIN)를 감싼다")
            elif where == "lookup":
                list_problem.append(f"{path}:{line}: 찾기 창구 `{name}` 의 정의가 없다 — 옮기거나 지웠으면 mutable_statics.py 의 SERVICE_LOOKUP_DEFINITIONS 를 함께 고친다")
            elif where == "accessor":
                if not table.allows("_staticAccessors", f"{path}|{name}"):
                    list_problem.append(f"{path}:{line}: 단일체 창구 `{statement}` — 값은 주인(패널 · 도구 · 서브시스템 · 컨텍스트)의 멤버로 두고 참조로 넘긴다. 범위가 소유한 서비스는 getSubsystem<T>() · "
                                        f"findSubsystem<T>()(에디터 View 는 findInEditorScope<T>())로 찾는다. 정말 프로세스 바닥이면 {table.hint('_staticAccessors')}")
            elif where in ("deferred", "dynamic") and not table.allows("_statics", f"{path}|{name}"):
                when = "처음 부르는 스레드가" if where == "deferred" else "정적 초기화 차례(main 전, TU 순서 없음)에"
                list_problem.append(f"{path}:{line}: {WHERE_TEXT[where]} `{statement}` — {when} 값을 읽는다(설정 파일이면 렌더 스레드 · 워커가 디스크를 읽고, 엔진을 다시 세워도 옛 값이 남는다). "
                                    f"엔진 기본값은 EngineDefaultSettings, 기동 전 · 도구 값은 호스트의 초기화 단계가 읽어 주인(서비스 · 서브시스템)이 쥔다. 상수 표 · OS 함수 찾기면 {table.hint('_statics')}")
            elif where not in ("deferred", "dynamic") and not table.allows("_statics", f"{path}|{name}"):
                list_problem.append(f"{path}:{line}: {WHERE_TEXT[where]} 가변 변수 `{statement}` — 주인 객체(서비스 · 매니저 · 디바이스 · 레지스트리)의 멤버로, 정적 등록이면 SW_DEFINE_REGISTRATION_LIST · SLOT · CHAIN 으로, 정말 프로세스 바닥이면 {table.hint('_statics')}")
    return list_problem + table.list_problems(whole_repo)


class MutableStaticsPart(RulePart):
    key = "mutableStatics"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[tuple[int, str, str, str]]:
        list_macro = [] if file.path in MACRO_ALLOWED_FILES else _find_macro_statics(file.text)
        list_accessor = [(line, "lookup" if shape == "lookup" else "accessor", name, statement)
                         for line, shape, name, statement in _drop_lookup_definitions(file.path, _find_static_accessors(file.code))
                         if shape not in ("own-const", "foreign") or file.path.endswith(HEADER_SUFFIXES)]  # `.cpp` 안의 const 표(이름 해시 묶음)는 그 파일 밖에서 보이지 않는다
        return _find_mutable_statics(file.code) + list_accessor + [(line, "macro", "", "") for line in list_macro]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str, str, str]]]) -> list[str]:
        table = self.load_exceptions("_statics", "_staticAccessors")
        list_gone = [path for path in SERVICE_LOOKUP_DEFINITIONS if not (get_project_root() / path).is_file()] if scope.whole_repo else []
        return _find_problems(found, table, scope.whole_repo) + [f"{path}:1: 찾기 창구 헤더가 없다 — mutable_statics.py 의 SERVICE_LOOKUP_DEFINITIONS 를 함께 고친다" for path in list_gone]

    def self_check(self) -> None:
        def statics(code: str) -> list[str]:
            return [s for _, where, _, s in _find_mutable_statics(strip_code(code)) if where == "function"]

        def scoped(code: str) -> list[tuple[str, str]]:
            return [(where, name) for _, where, name, _ in _find_mutable_statics(strip_code(code)) if where != "function"]

        assert statics("int f() { static int s_x = 0; return ++s_x; }") == ["static int s_x = 0"]
        assert statics("int f() { static const int s_x = 3; return s_x; }") == []
        assert statics("int f() { static constexpr int kX = 3; return kX; }") == []
        assert statics("int f() { static const char* s_p = \"a\"; return 0; }") == ["static const char* s_p = \" \""]
        assert statics("int f() { static const char* const s_p = nullptr; return 0; }") == []
        assert statics("T& f() { static T& s_r = g(); return s_r; }") == []
        assert statics("void f() { static thread_local int t_x; }") == []
        assert statics("A::A() : _a{ 0 }, _b{} { static uint64 s_next = 1; _a = s_next++; }") == ["static uint64 s_next = 1"]
        assert statics("void f() { if ( x ) { static Registry s_registry{ 1 }; } }") == ["static Registry s_registry"]
        assert statics("void f() { struct L { static void g() { } }; }") == []
        assert statics("void f() { auto l = []() { static int s_y; }; }") == ["static int s_y"]
        assert statics("void f() { static const T* const s_arr[static_cast<uint32>( E::Count )] = { a }; }") == []
        assert statics("void f() { static const vector<T*> s_empty; }") == []
        assert statics("void f() { static_assert( true ); int x = static_cast<int>( 1.0 ); }") == []
        assert statics("#define M() static int s_hidden;\nvoid f() {}") == []
        assert statics("void f() { [[maybe_unused]] static int s_x = 0; }") == ["static int s_x = 0"]
        # 함수 정적 지연 초기화(const 지만 처음 부르는 스레드가 호출로 짓는다)
        def deferred(code: str) -> list[str]:
            return [name for _, where, name, _ in _find_mutable_statics(strip_code(code)) if where == "deferred"]

        assert deferred("const T& f() { static const T s_rules = load(); return s_rules; }") == ["s_rules"]
        assert deferred("const T& f() { static const T s_table = []() { T t; return t; }(); return s_table; }") == ["s_table"]
        assert deferred("void f() { static const T s_x{ make( 1 ) }; }") == ["s_x"]
        assert deferred("void f() { static const auto& s_r = get(); }") == ["s_r"]
        assert deferred("void f() { static const int s_x = 3; static const T s_y{ 1, 2 }; static constexpr int kZ = g(); }") == []
        assert deferred("struct A { static const T& get( int x ); };") == []
        assert deferred("void f() { static const auto s_f = []( int x ) { return g( x ); }; }") == []
        assert deferred("void f() { [[maybe_unused]] static const bool s_b = []() { return true; }(); }") == ["s_b"]
        # 이름공간 범위 동적 초기화(`const T g = f()` — 정적 초기화 차례에 값을 짓는다)
        def dynamic(code: str) -> list[str]:
            return [name for _, where, name, _ in _find_mutable_statics(strip_code(code)) if where == "dynamic"]

        assert dynamic("namespace n { const T g_rules = load(); }") == ["g_rules"]
        assert dynamic("namespace { const T kTable{ make( 1 ) }; static const auto& s_r = get(); }") == ["kTable", "s_r"]
        assert dynamic("namespace n { const T g_t = []() { T t; t.f(); return t; }(); int h(); }") == ["g_t"]
        assert dynamic("namespace n { const int kA = 1; const T kB{ 1, 2 }; constexpr T kC = make(); const auto kF = []() { return g(); }; }") == []
        assert dynamic("extern const T g_x; namespace n { struct S { static const T& get(); }; }") == []
        # 클래스 정적 멤버의 바깥 정의 · 클래스 안 inline static const
        assert dynamic("const T A::s_member = load(); namespace n { const T B::kTable{ make( 1 ) }; }") == ["s_member", "kTable"]
        assert dynamic("struct A { inline static const T s_rules = load(); static inline const T s_t = []() { return T{}; }(); };") == ["s_rules", "s_t"]
        assert dynamic("const int A::kX = 3; constexpr T A::kY = make(); const T A::kZ{ 1, 2 }; int A::s_n = f();") == []
        assert dynamic("struct A { inline static const int kX = 3; static const int kY; static constexpr T kZ = make(); inline static const T kW{ 1 }; };") == []
        assert dynamic("void f() { const T x = load(); }") == []
        assert dynamic("namespace n { [[maybe_unused]] const bool g_b = []() { return true; }(); }") == ["g_b"]
        # 이름공간 범위 · 클래스 정적 데이터 멤버
        assert scoped("namespace n { static int s_file = 0; }") == [("namespace", "s_file")]
        assert scoped("namespace { atomic<uint64> s_next{ 1 }; }") == [("namespace", "s_next")]
        assert scoped("namespace n { int g_count; vector<int> g_list; }") == [("namespace", "g_count"), ("namespace", "g_list")]
        assert scoped("namespace n { const int kA = 1; constexpr int kB = 2; extern int g_x; inline constexpr int kC = 3; const char* const kP = nullptr; }") == []
        assert scoped("namespace n { void f( int a ); int g(); using X = int; template<typename T> T h(); }") == []
        assert scoped("namespace n { class A; enum class E { A, B }; struct S { int _x; }; }") == []
        assert scoped("struct A { static int s_member; static const int kX; static constexpr int kY = 1; static void f() noexcept; static T* g( int x ); int _n; };") == [("class", "s_member")]
        assert scoped("class A { public: inline static atomic<int*> s_p{ nullptr }; };") == [("class", "s_p")]
        assert scoped("int A::s_member = 0;") == []
        assert scoped("namespace n { SW_DECLARE_THING( X ); thread_local int t_x; int& r = g(); }") == []
        assert scoped("namespace n { const char* s_name = nullptr; }") == [("namespace", "s_name")]
        assert scoped("namespace n { T s_table[] = { 1, 2 }; }") == [("namespace", "s_table")]
        # 단일체 창구(정적 접근자)
        def accessors(code: str) -> list[tuple[str, str]]:
            return [(shape, name) for _, shape, name, _ in _find_static_accessors(strip_code(code))]

        assert accessors("namespace n { class SW_API A final : public B { public: static A& get(); }; }") == [("own", "A::get")]
        assert accessors("struct A { [[nodiscard]] static A& anything() { return g(); } };") == [("own", "A::anything")]
        assert accessors("template <typename T> class A { static A& instance(); static A<T>& shared() noexcept; };") == [("own", "A::instance"), ("own", "A::shared")]
        assert accessors("struct A { static const A& get(); static const A& gather(); static const A& getDefault(); static const A& none(); };") == [("own-const", "A::get"), ("own-const", "A::gather")]
        assert accessors("struct A { static A* getInstance(); static unique_ptr<A> create(); static shared_ptr<A> shared(); static A* find(); static A* parse(); };") == [("own", "A::getInstance"), ("own", "A::shared")]
        assert accessors("struct ASubsystem { static ASubsystem* find(); static unique_ptr<ASubsystem> createNull(); };") == [("own", "ASubsystem::find")]
        assert accessors("struct A { A& get(); static A& at( int i ); static B& getB(); static List<const A>& getEntries(); A& operator=( const A& ) = delete; static A f(); };") == []
        assert accessors("namespace n { template <typename TState> TState& getEditorState() { return g<TState>(); } }") == [("keyed", "getEditorState")]
        assert accessors("struct W { template <typename T, bool bOpen = true> static const T* findPanel(); };") == [("keyed", "W::findPanel")]
        assert accessors("struct L { template <class T> static T* find(); template <class T> T& get() const; template <class T> static T* create(); };") == [("keyed", "L::find")]
        assert accessors("template <typename T> const W<T>& getScope(); struct L { template <typename T> static W<T>* findScope(); };") == [("keyed", "getScope"), ("keyed", "L::findScope")]
        # 남의 형식을 돌려주는 창구 · 접근 구역
        assert accessors("struct A { static const B& get(); static B* findActive(); static shared_ptr<const B> getShared(); };") == [("foreign", "A::get"), ("foreign", "A::findActive"), ("foreign", "A::getShared")]
        assert accessors("struct A { static B* find(); static B getCurrent(); static const utf8* getActive(); static constexpr const B& get(); static const vector<B>& getEntries(); };") == []
        assert accessors("class A { static A& get(); public: static A& shared(); protected: static const B& getCurrent(); };") == [("own", "A::get"), ("own", "A::shared")]
        assert accessors("class A { struct B { static X& get(); }; public: struct C { static X& get(); }; };") == [("foreign", "C::get")]
        assert accessors("template <typename T, bool bOpen = true> T parse(); template <typename T> vector<T>& f( int a ); void g() { struct A { static A& get(); }; }") == []
        table = ExceptionTable.make("code-patterns", _statics={}, _staticAccessors={"Source/A.h|A::get": "까닭"})
        problems = _find_problems({"Source/A.h": [(1, "accessor", "A::get", "static A& get()")], "Source/B.h": [(2, "accessor", "B::get", "static B& get()")]}, table, whole_repo=True)
        assert len(problems) == 1 and problems[0].startswith("Source/B.h:2: 단일체 창구")

        # 찾기 창구의 정의 자리: 그 헤더의 자유 함수 템플릿 하나씩만 지나간다
        def filtered(path: str, code: str) -> list[tuple[str, str]]:
            return [(shape, name) for _, shape, name, _ in _drop_lookup_definitions(path, _find_static_accessors(strip_code(code)))]

        engine_header = "Source/Engine/Base/EngineSubsystems.h"
        lookup_pair = "template <class T> T* findSubsystem() { return g<T>(); } template <class T> T& getSubsystem() { return *g<T>(); }"
        assert filtered(engine_header, f"namespace n {{ {lookup_pair} }}") == []
        assert filtered("Source/Engine/Base/Other.h", f"namespace n {{ {lookup_pair} }}") == [("keyed", "findSubsystem"), ("keyed", "getSubsystem")]
        assert filtered(engine_header, f"namespace n {{ {lookup_pair} }} namespace m {{ {lookup_pair} }}") == [("keyed", "findSubsystem"), ("keyed", "getSubsystem")]
        assert filtered(engine_header, f"{lookup_pair} struct A {{ template <class T> static T* findSubsystem(); static A& get(); }}; template <class T> T& getService();") == [
            ("keyed", "A::findSubsystem"), ("own", "A::get"), ("keyed", "getService")]
        assert filtered(engine_header, "template <class T> T* findSubsystem();") == [("lookup", "getSubsystem")]
        problems = _find_problems({engine_header: [(1, "lookup", "getSubsystem", "")]}, ExceptionTable.make("code-patterns", _statics={}, _staticAccessors={}), whole_repo=False)
        assert len(problems) == 1 and "정의가 없다" in problems[0]
