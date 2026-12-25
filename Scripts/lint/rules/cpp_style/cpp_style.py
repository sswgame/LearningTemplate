"""
Scripts/lint/rules/cpp_style/cpp_style.py

C++ 모양 규칙 중 컴파일러가 보지 않는 열을 본다. 규칙 문서만 있고 검사가 없어 어긋남이 퍼졌던 자리다(2026-11-05 — 선언 순서 위반 1240 곳 · bool 깃발 1228 칸).
왜 형식이 아니라 린트인가. 여섯 다 C++ 문법으로 막을 수 없다(멤버 순서 · 칸 형식의 선택 · 익명 네임스페이스 수 · 함수가 놓인 타입 · include 자리).

1. 선언 순서(`docs/agents/CppStyle.md` "Constructors and fields"): public 멤버 변수 → 생성자 · 소멸자 → … → private 함수(따로 된 접근 구역) → private 멤버 변수(마지막).
   - public 멤버 변수가 함수 뒤에 온다 · private/protected 멤버 변수 뒤에 함수가 온다 · private/protected 함수와 변수가 한 구역에 섞였다.
2. 깃발 칸(`docs/agents/CppStyle.md` "bit packing"): 생성자가 있는 형식의 `bool _b<이름>` 멤버 대신 `uint8 _b<이름> : 1`. 주소를 쓰는 칸(ImGui `&b` · 출력 인자) · 여러 스레드가 따로 쓰는
   이웃 칸(같은 바이트 경합)은 `bool` 로 두고 그 줄에 `NOLINT(sw-bool-flag): <이유>` 를 적는다. 생성자가 없는 형식(집합체 — 중괄호 · 지정 초기화로 만든다)은 보지 않는다:
   C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않으므로 `bool _bX{ false }` 가 맞다(같은 까닭을 줄마다 적던 예외 주석 550 여 곳을 규칙이 대신 안다).
3. 익명 네임스페이스(`docs/agents/CppStyle.md Helpers`): `.cpp` 에 하나(전처리 갈래가 갈리는 경우는 갈래마다), 빈 블록 없음.
4. 주인 우선(`docs/agents/CppStyle.md Helpers`): 헤더의 static 함수만 든 타입(이름은 보지 않는다 — Util · Scanner · Rules …)이 같은 헤더의 타입 하나(열거 · 템플릿 · I 인터페이스 제외)를
   함수 서명 절반 이상에서 받으면, 그 함수는 그 타입의 (static) 멤버다. 주인이 정말 없는 것은 `Scripts/lint/rules/cpp_style/CppStyle.json` 의 `_staticOwner` 에 까닭을 적는다.
5. 중괄호 안 헤더 include: X-매크로 표(`.xxx`) · 인라인 본문(`.inl`) 말고는 `#include` 가 이름공간 · 클래스 · 함수 몸통 안에 있으면 안 된다.
   2026-11-05 — 파일을 합치는 일회용 스크립트가 "마지막 include 뒤" 에 헤더를 붙여 클래스 몸통 · 배열 초기값 안에 들어갔고, 다른 헤더가 먼저 끌어와
   `#pragma once` 로 비어 있어 컴파일러가 알리지 않았다.
6. 끊긴 비트필드 묶음: 같은 접근 구역의 비트필드 사이에 다른 칸이 있으면 묶음마다 바이트를 따로 먹는다(전처리 갈래로 끊긴 것은 보지 않는다).
7. 온라인 키트의 프로토콜 표: 키트 서버는 `OnlineProtocolService`, 키트 클라이언트는 `OnlineProtocolClient` 로 선다. 인터페이스 · 기반(`IOnlineServerService` · `OnlineClientService`)을 직접 잇는 것은 C++ 로 막을 수 없다 — 테스트의 가짜가 같은 인터페이스를 이어야 한다.
   예외는 없다. 계정 클라이언트의 재접속 게이트도 기반(`OnlineServiceClient::holdSessionRequests`)으로 옮겼다(2026-11-07).
8. 게임 넷 메시지 표: 넷 키트 · 엔진 세션 · 게임의 메시지는 서술자 표(`NetMessageTable` · `NetTableHandler`, `Foundation/Network/Message/NetMessageTable.h`)로 선다.
   손 종류 상수(`NetKitMessageRange::kX + n`), 손 마스크(`1u << ( NetXMessage::kY - … )`), 종류 손 디스패치(`context._kind ==`)는 마스크에서 종류를 빠뜨리거나
   메시지를 더하고 와이어 버전을 올리지 않는 결함을 다시 낸다(2026-11-07 — 16 곳). 표가 마스크 · 디스패치 · 와이어 해시를 낸다.

9. 기반 클래스는 하나(사용자 2026-11-08 — 다중 상속은 최소로): 서브시스템이 창구 인터페이스를 함께 상속하지 않고 구현을 멤버로 들어 건다
   (`SubsystemCollection::exposeMember` · 모듈 창구 `SW_MODULE_PROVIDER` · `getPublishedProvider`). `enable_shared_from_this` 도 센다(자기 참조는 `weak_ptr` 멤버로 둔다).
   예외는 `Scripts/lint/rules/cpp_style/CppStyle.json` 의 `_multipleBase` 에 `경로|클래스` → 까닭으로 적는다(플랫폼 COM · 빈 기반 최적화 · 역할 인터페이스 묶음).
   전체 실행(`--all`)은 더는 없는 예외 자리도 위반으로 센다.
10. 상태와 그것을 바꾸는 논리는 한 타입(`docs/agents/CppStyle.md Helpers` — 규칙 4 의 `.cpp` 짝): `.cpp` 에 정의한 상태 타입(공개 칸, 이름이 `…Internal` 아님)의 공개 칸을
   같은 파일 `…Internal` 의 static 함수가 `const` 아닌 참조 · 포인터(`outX` 이름 말고 — 한 번 채우는 기록은 제외)로 받아 바꾸는 수가 문턱 이상이면 위반이다.
   문턱 `_stateMutatorMinFunctions` 과 예외 `_stateMutator`(`경로|타입` → 까닭)는 `Scripts/lint/rules/cpp_style/CppStyle.json`, 전체 실행은 낡은 예외도 센다.
11. 브라우저 JS 는 C++ 안에 쓰지 않는다(`EM_JS` · `EM_ASYNC_JS` · `EM_ASM…`): 매크로 본문을 C++ 포맷터가 C++ 로 다뤄 `=>` · `!==` 를 띄우고, 브라우저 JS 가 링크 뒤
   문법 오류로 멈췄다(2026-11-09 — IDBFS 마운트 · URL 열기). 기능 옆 `Web/*.js` Emscripten 라이브러리(addToLibrary)에 두고 C++ 는 `extern "C"` 로 선언한다
   (Platform/Web.cmake 가 모두 링크에 넘긴다). 예외는 없다.
12. 델리게이트는 `SW_DELEGATE_FUNCTION` · `SW_DELEGATE_METHOD` · `SW_DELEGATE_LAMBDA` 로 붙인다(사용자 2026-11-20): 맨 `X::create<&f>()` · `X::create( 람다 )` 는
   종류마다 함수를 템플릿 인자로 주는지 생성자 인자로 주는지 달라 모양을 외워야 한다. 매크로가 그 공개 함수로 펼쳐지므로 접근 제어로 막지 못한다.
   `Core/Delegate/` (맨 API 의 정의 · 구현 · 그 테스트)만 뺀다.
13. 패스키는 `PassKey` 를 물려받는다(2026-11-29): 칸 · 함수 없이 인자 없는 생성자를 숨기고 friend 가 있거나 이름이 …Key · …Token · …Fence 인 형식이 바탕을 빠뜨리면
   값으로 복사돼 멤버에 들고 나갈 수 있다. 어느 빈 형식이 열쇠인지 C++ 이 모르므로 형식으로 못 막는다. 칸이 있는 증표(`RHIChecked*` — 복사가 계약)는 꼴에서 빠진다.
   열쇠가 아닌 같은 꼴은 `Scripts/lint/rules/cpp_style/CppStyle.json` 의 `_passKey` 에 `경로|클래스` → 까닭으로 적는다.
14. 형식이 보이는 `auto`(`docs/agents/CppStyle.md` Types): 초기식이 `this` · 캐스트 · 리터럴 · `new` · `make_unique` · `make_shared` 인 `auto` 변수는 그 형식 이름으로 적는다.
   `auto` 는 반복자 · 구조적 바인딩 · 람다 · 긴 템플릿 형식에만 둔다. 2026-11-29 clang-tidy readability-qualified-auto 를 기계 적용해 반복자를 `auto*` 로 바꿨다 —
   SW_ENABLE_STL_CONTAINER 구성의 std 반복자는 포인터가 아니라 깨진다. 같은 문법이 두 쓰임을 다 받으니 형식으로 못 막고, 초기식 꼴로 가린다. 예외는 없다.
15. `!` 부정 금지(`docs/agents/CppStyle.md` Booleans): `!x` 대신 `x == false`, 포인터는 `p == nullptr`. readability-implicit-bool-conversion 은 `uint8 _b<이름> : 1`
   깃발과 부딪혀 껐다. `(void)!call()`(glibc warn_unused_result 를 끄는 관용구)만 뺀다. 포인터를 bool 로 쓰는 `if ( p )` 는 형식 정보가 있어야 가릴 수 있어
   이 린트가 잡지 못한다(저장소 린트에 libclang AST 길이 없다).
16. 시간 길이는 `Duration`(`docs/agents/CppStyle.md` Constants 의 시각 · `Duration` 줄): 이름이 …Seconds · …Delay · …Timeout · …Duration · …Interval · …Cooldown 인
   실수(float32 · float · float64 · double) 멤버 칸(PROPERTY 이든 아니든) · constexpr 상수 · 함수 인자 · 반환형. 매 프레임 deltaTime 과 그 누적 · 남은 시간 · 시간 위치는
   실수가 맞아 이름 낱말 표 `_durationFloatNames`(정규식) 로 뺀다. 줄 머리의 `_` 없는 선언은 지역 변수라 보지 않는다.
17. 반복문은 늘 중괄호(`docs/agents/CppStyle.md` Braces): `for` · `while` 몸통이 `{` 로 열리지 않으면 짚는다. clang-format InsertBraces 는 `if` 까지 감싸
   "한 줄 if 는 중괄호 없음" 과 부딪히고, clang-tidy readability-braces-around-statements 도 같은 까닭으로 껐다. `do { } while ( … );` 꼬리는 몸통이 `;` 라 빠진다.
18. 범위 검사 차례(`docs/agents/CppStyle.md` Layout and branches): `v >= lo && v <= hi` 를 짚는다. 수직선 차례 `lo <= v && v <= hi` 로 읽게 한다.
   왼쪽 값 앞이 연산자(`a + v >= lo`)면 묶음이 달라 보지 않는다.
19. `if` 초기식 금지(`docs/agents/CppStyle.md` Layout and branches): `if ( init; cond )` 의 머리 괄호 깊이 0 에 `;` 가 있으면 짚는다. 초기식은 앞 줄 지역 변수로 두고,
   `else if` 는 else 를 중괄호로 감싼다. 합법 C++17 이라 컴파일러가 막지 않는다.
20. PROPERTY 칸의 상수 기본값은 선언 자리(`docs/agents/CppStyle.md` Constants "조절 값은 데이터다"): 생성자 초기화 목록이 PROPERTY 칸에 상수를 넣으면 짚는다.
   생성자는 비트필드와 인자로 계산한 값만 넣는다. 선언 기본값이 있는 칸은 초기화된 것으로 보고, 그와 다른 상수는 생성자마다 다른 값으로 둔다.
   `.cpp` 는 같은 이름 헤더의 클래스까지 본다(헤더는 `evaluate` 가 `index_cache` 색인으로 읽는다). 어느 칸이 PROPERTY 인지는 리플렉션 매크로라 C++ 형식으로 못 막는다.
21. if/else 중괄호(`docs/agents/CppStyle.md` Braces): 몸통이 한 줄 문장 하나면 중괄호 없이 쓰고, 사슬의 한 갈래라도 중괄호가 있어야 하면(문장 여럿 · 여러 줄 · 주석 ·
   전처리 줄 · 안쪽 제어문 · 빈 블록) 모든 갈래가 받는다. clang-format InsertBraces 는 한 줄 if 까지 감싸 규칙 17 과 같은 까닭으로 쓰지 않는다.
22. case 중괄호(`docs/agents/CppStyle.md` Layout and branches): 문장 둘 이상인 case(끝 `break;` 는 세지 않는다)는 중괄호를 받고, 그러면 같은 switch 의 본문 있는 case 가 모두 받는다.
23. 엔진 시설이 있는 표준 · C 함수(`docs/agents/CppStyle.md` Existing facilities · Locks): `std::function` · `std::chrono` 시계와 OS 시계(`QueryPerformanceCounter` ·
   `clock_gettime` 류) · 환경 변수 읽기 · 쓰기 · 지우기(`getenv` · `setenv` · `unsetenv` · `putenv` · `Get/SetEnvironmentVariable` 류) · `atoi` · `strtol` 류 · libm 삼각함수
   (`std::sin` · `::atan2` · `sinf` 류) · `std::abort` · `std::` 잠금.
   std 헤더 include 를 막을 수 없어 형식으로 못 막는다. 시설 자신의 구현 파일(잠금 원시 · 시계 · 환경 읽기 · 치명 보고 · 일부러 죽는 개발 기능)은
   `Scripts/lint/rules/cpp_style/CppStyle.json` 의 `_facilityOwner`(경로 → 까닭)에 둔다.
24. Existing facilities 표의 "쓰지 않는 것" 열(`docs/agents/CppStyle.md`): `printf` · `assert` · `rand` · `system` 과 프로세스 띄우기(`popen` · `CreateProcess` · `fork` · `exec*`) ·
   `dlopen` 류(`dlsym` · `dlclose` · `LoadLibrary` · `FreeLibrary` · `GetProcAddress`) · `sscanf` · `std::async` · `malloc` 류(정렬 할당 포함) · raw `new`.
   규칙 23 과 같은 정규식 · 같은 `_facilityOwner` 를 쓴다(로거 · 공유 라이브러리 · CRT 메모리 백엔드가 시설 자신이다). 주석 · 문자열 · 멤버 호출(`x.rand()`)은 보지 않는다.
25. `std::` 컨테이너 금지(`docs/agents/CppStyle.md` Existing facilities 의 컨테이너 줄): `Core/Container/` 의 sw 형식을 쓴다. std 구성(`SW_ENABLE_STL_CONTAINER`)에서
   sw 이름이 std 형식 별칭이라 std 이름을 직접 써도 컴파일러가 막지 않는다. 여러 스레드가 동시에 만지는 고정 버퍼는 레이스 탐지기를 피해 C 배열로 둔다.
   sw 컨테이너 헤더 자신과 STL · 서드파티 상호 운용 자리는 `_facilityOwner` 에 둔다.
26. `std::optional` 과 손으로 쓴 split 반복(`docs/agents/CppStyle.md` Errors 의 `std::optional` 금지, CommonStructures.md "글" 의 나누기 줄): `sw::optional`,
   `StringUtil::split` · `forEachToken` · `forEachLine` 을 쓴다. split 판정은 좁은 꼴 하나다 — 반복문 안에서 글자 구분자를 find 로 찾고
   `substr( start, end - start )` 로 자른 뒤 `start = end + 1` 로 넘어간다. 시작 변수가 몸통 안에서 새로 서는 한 번짜리 토큰 읽기는 뺀다.
27. 머리 주석의 `@file` 은 실제 파일 이름이다(끝이 맞는 경로도 받는다). 파일을 옮기거나 나눌 때 머리를 그대로 두어 194 곳이 옛 이름을 적고 있었다.
   이름을 지우면 어긋날 수 없지만 3400 여 파일을 고쳐야 해 다른 갈래와 부딪힌다. `move-source` 는 옮긴 파일의 `@file` 을 새 이름으로 바꾼다.
28. 앞 선언으로 충분한 헤더 include(`docs/agents/CppStyle.md` "Includes and layers"): Source 헤더가 include 한 헤더의 클래스를 포인터 · 참조 · 함수 선언의
   인자 · 반환으로만 쓰면 `class X;` 로 바꾸고 include 는 .cpp 로 옮긴다. 규칙 문서에만 있어 2026-12-12 에 439 헤더 525 곳이 남아 있었다.
   판정(`lint/rules/cpp_style/forward_declarations.py`)은 거짓 후보가 커밋을 막지 않게 보수적이고, include 한 헤더의 글이 필요해 `evaluate` 가 색인으로 낸다.
   완전한 형식이 필요한데 판정이 못 보는 자리는 `Scripts/lint/rules/cpp_style/CppStyle.json` 의 `_forwardDeclaration` 에 `헤더|include` → 까닭으로 적는다.
29. 세 부분 이상인 조건(`docs/agents/CppStyle.md` "C++ style"): `if` · `while` 조건에 `&&` · `||` 가 둘 이상이면 짚는다. 부분에 지역 변수로 이름을 붙여 둘 이하로 줄인다.
   람다 몸통(`{ … }`) 안의 연산자는 그 조건의 부분이 아니라 세지 않는다. 문서에만 있어 08b3585ef6 이 네 부분짜리 조건을 넣고도 통과했다. 예외는 없다.
30. 순수 인터페이스에 내보내기 매크로를 붙이지 않는다(CppStyle.md "DLL 내보내기 매크로"): 함수가 모두 순수 가상 · `= default` · `= delete` 이고 순수 가상이 있는 클래스에
   `SW_…API` 가 붙으면 짚는다. 가져오는 쪽은 inline 소멸자 · vtable 을 가져오기 심볼로 찾는데, 내보내는 DLL 의 어느 TU 도 그 헤더를 include 하지 않으면 심볼이 없다.
   합법 C++ 이고 Release 는 인라인으로 가려 Debug 링크에서야 진다(6dc328a348 — IServerService · IAutomationStepContext). 클래스 안 본문 · 본문 없는 선언 · static 멤버 ·
   선언을 모르는 매크로 줄(`REFLECT_BODY()` · `SW_SUBSYSTEM_SLOT`)이 있으면 매크로가 필요할 수 있어 보지 않는다. 예외는 없다.
31. std 로 바꿔 끼우는 컨테이너에는 std 에 없는 공개 멤버 함수를 두지 않는다(`_find_std_member_problems`).
32. 파일마다 `namespace sw` 블록 하나(`docs/agents/CppStyle.md` Helpers, 사용자 결정 2026-12-25): 같은 이름 블록 둘 사이에 코드 · include · 짝 없는 `#if` 가 없으면
   `merge-namespaces` 가 합칠 수 있으므로 짚는다(판정은 `common/namespace_blocks.py` 하나 — 합칠 수 없는 틈은 세지 않는다). 다시 여는 것은 합법 C++ 이라 형식으로 못 막는다.
   세울 때 있던 곳은 기준선 `CppStyleBaseline.json`(파일 → 틈 수)에 두고, 늘면 실패 · 줄면 `--ratchet` 이다.

`py -3 -m Scripts lint cpp-style` 로 돌리고, 커밋 훅이 staged 파일에 돌린다.
"""

from __future__ import annotations

import functools
import json
import re
from pathlib import Path
from typing import Iterable, Iterator, Mapping

from common.git import search_tracked_files
from common.project_constants import ONLINE_KIT_ROOT
from common.project_paths import SOURCE_ROOT, is_test_path, to_source_form
from common.cpp_text import BODY_OPEN, STATE_ONLY_PROPERTY, find_param_list_end, get_line_of, is_our_cpp, match_brace, strip_code
from common.namespace_blocks import NAMESPACE_OPEN, find_gap_list
from lint.rules.cpp_style import forward_declarations
from lint.class_members import ClassInfo, collect_classes, is_constructor_head
from lint.index_cache import open_facts
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_staged_renames
from lint.rule_tables import Baseline, ExceptionTable, get_table_path
from lint.rules.header_include_limits.header_include_limits import read_edges


BOOL_FLAG_EXEMPT = "NOLINT(sw-bool-flag)"
ONLINE_CORE_FOLDER = ONLINE_KIT_ROOT + "OnlineCore/"  # 프로토콜 표의 기반(OnlineProtocolService)이 사는 곳 — 기반은 인터페이스를 잇는다
ONLINE_INTERFACE_PATTERN = re.compile(r"public\s+(IOnlineServerService|OnlineClientService)\b")
RULE_ID = "cpp-style"
HINT = get_table_path(RULE_ID) + " 의 {} 에 까닭과 함께"   # 예외를 어디에 적는가
Finding = tuple[int, str, str, str]   # 줄 · 글 · 예외 칸 · 예외 열쇠(칸이 빈 것은 예외가 없는 판정)


# ------------------------------------------------------------------------------
# 1) 검사
# ------------------------------------------------------------------------------
def find_declaration_order_problems(info: ClassInfo) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    first_function = None
    for kind, access, line, _ in info.items:
        if kind in ("ctor", "func") and first_function is None:
            first_function = line
        if kind == "var" and access == "public" and first_function is not None:
            problems.append((line, f"`{info.name}` 의 public 멤버 변수가 함수 뒤에 있다(public 변수는 맨 앞 — {first_function} 줄의 함수보다 먼저)"))
    first_hidden_variable = None
    for kind, access, line, _ in info.items:
        if kind == "var" and access != "public" and first_hidden_variable is None:
            first_hidden_variable = line
        elif kind in ("ctor", "func") and first_hidden_variable is not None:
            problems.append((line, f"`{info.name}` 의 함수가 private/protected 멤버 변수({first_hidden_variable} 줄) 뒤에 있다(멤버 변수는 맨 끝)"))
            break
    section = None
    kinds: set[str] = set()
    section_line = info.line
    for kind, access, line, _ in info.items + [("access", "", 0, "")]:
        if kind == "access":
            if section in ("private", "protected") and {"func", "var"} <= kinds:
                problems.append((section_line, f"`{info.name}` 의 {section} 구역에 함수와 멤버 변수가 섞였다(함수 구역 · 변수 구역을 따로 연다)"))
            section, kinds, section_line = access, set(), line
            continue
        if section is None:
            section = access
        kinds.add("func" if kind == "ctor" else kind)
    return problems


BOOL_MEMBER = re.compile(r"^\s*(?:mutable\s+)?(?:std::)?bool\s+(_b\w+)\s*(?:\{[^{};]*\}|=\s*[^;]+)?\s*;")
MEMBER_PREFIX = re.compile(r"^(?:(?:\[\[[^\]]*\]\]|[A-Z][A-Z0-9_]+\b(?:\s*\((?:[^()]|\([^()]*\))*\))?)\s*)*")


def _strip_member_prefix(statement: str) -> str:
    """칸 선언 앞의 속성 · 매크로(`PROPERTY( … )` · `SW_API` · `[[maybe_unused]]`)를 벗긴 한 줄 꼴. 매크로 인자의 `=` 가 선언의 초기식으로 읽히지 않게 한다."""
    return MEMBER_PREFIX.sub("", re.sub(r"\s+", " ", statement).strip())


def _has_constructor(info: ClassInfo) -> bool:
    """형식이 생성자를 선언했는가(소멸자는 세지 않는다). 없으면 칸의 기본값은 선언 자리의 초기화뿐이다."""
    return any(kind == "ctor" and "~" not in statement.split("(", 1)[0] for kind, _, _, statement in info.items)


def _find_bool_flag_problems(info: ClassInfo, raw_lines: list[str]) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    if not _has_constructor(info):
        return problems   # 생성자가 없으면 비트필드에 기본값을 줄 자리가 없다(C++17) — `bool _bX{ false }` 가 맞다
    for kind, _, line, statement in info.items:
        if kind != "var":
            continue
        match = BOOL_MEMBER.match(" " + _strip_member_prefix(statement) + ";")
        if match is None:
            continue
        source_line = raw_lines[line - 1] if 0 < line <= len(raw_lines) else ""
        if BOOL_FLAG_EXEMPT in source_line:
            continue
        problems.append((line, f"`{info.name}::{match.group(1)}` 는 깃발 칸이다 — `uint8 {match.group(1)} : 1`(값은 SW_TRUE / SW_FALSE, 생성자에서). 주소를 써야 하면 그 줄에 `{BOOL_FLAG_EXEMPT}: <이유>`"))
    return problems


def find_bit_field_run_problems(info: ClassInfo, raw_lines: list[str], relative: str) -> list[tuple[int, str]]:
    """
    같은 접근 구역의 비트필드가 다른 칸으로 끊기면 묶음마다 바이트(와 다음 칸의 정렬)를 따로 먹는다. 사이에 전처리 갈래가 있으면 구성마다 칸이 달라 보지 않는다.
    테스트는 보지 않는다. 직렬화 · 리플렉션 표본이 끊긴 묶음을 일부러 만든다(`StateIOReflectedTestFlags` · `WideBitfieldTestSubject`).
    """
    problems: list[tuple[int, str]] = []
    if is_test_path(relative):
        return problems
    last_bit_line: dict[str, int] = {}
    broken_after: dict[str, int] = {}
    for kind, access, line, statement in info.items:
        if kind != "var" or re.search(r"\bstatic\b|\bconstexpr\b", statement):
            continue
        declaration = re.sub(r"\{.*|=.*", "", _strip_member_prefix(statement)).strip()
        is_bit = re.search(r":\s*\d+\s*$", declaration) is not None
        if is_bit:
            previous = last_bit_line.get(access)
            if previous is not None and access in broken_after:
                between = raw_lines[previous:line - 1]
                if not any(text.lstrip().startswith("#") for text in between):
                    problems.append((line, f"`{info.name}` 의 비트필드 묶음이 {broken_after[access]} 줄의 칸으로 끊겼다 — 같은 접근 구역의 비트필드는 붙여 둔다(생성자 초기화 목록도 같은 순서로)"))
            last_bit_line[access] = line
            broken_after.pop(access, None)
        elif access in last_bit_line:
            broken_after.setdefault(access, line)
    return problems


def _find_after_word(text: str, word: str, tail: re.Pattern[str], excluded_before: str = "") -> Iterator[re.Match[str]]:
    """
    @p text 에서 낱말 머리의 @p word(앞 글자가 낱말 글자도 @p excluded_before 도 아니다) 바로 뒤에 @p tail 이 맞는 자리마다 tail 의 매치를 앞에서부터 겹치지 않게 낸다.
    `re.finditer(r"\b" + re.escape(word) + 꼬리)` 와 같은 자리다. 이름마다 정규식을 지으면 파일당 6 번쯤 컴파일한다.
    """
    start = text.find(word)
    while start >= 0:
        before = text[start - 1] if start > 0 else ""
        match = None if before and (before.isalnum() or before == "_" or before in excluded_before) else tail.match(text, start + len(word))
        if match is not None:
            yield match
        start = text.find(word, match.end() if match is not None else start + 1)


BIT_WIDTH_TAIL = re.compile(r"\s*:\s*\d")
DEFAULT_VALUE_TAIL = re.compile(r"\s*(?:\{(.*)\}|=(.*))\s*$")
CALL_TAIL = re.compile(r"\s*\(")
CONSTANT_PART = re.compile(r"\b\d[\w.']*|\"[^\"\n]*\"|\b(?:\w+::)+\w+\b|\b(?:static_cast|reinterpret_cast)\s*<[^<>]*>|\b(?:true|false|nullptr|SW_TRUE|SW_FALSE)\b")
INIT_ENTRY = re.compile(r"\s*([\w:]+(?:<[^<>;{}]*>)?)\s*([{(])")


def _is_constant_expression(expression: str) -> bool:
    """초기식이 상수인가(숫자 · 문자열 · `A::kB` 같은 한정 이름 · true/false/nullptr, 빈 `{}` 도). 인자 · 칸 · 호출이 들면 아니다."""
    rest = CONSTANT_PART.sub(" ", expression)
    return re.search(r"[A-Za-z_(]", rest) is None


def _find_property_defaults(info: ClassInfo) -> dict[str, str | None]:
    """PROPERTY 칸 이름 → 선언 자리 기본값(괄호 속 글, 없으면 None). 비트필드는 C++17 에서 선언에 기본값을 둘 수 없어 뺀다.
    칸 없는 상태 선언(`STATE_ONLY_PROPERTY`)은 데이터가 아니라 생성자가 값을 준다."""
    fields: dict[str, str | None] = {}
    for kind, _, _, statement in info.items:
        if kind != "var" or re.match(r"\s*PROPERTY\b", statement) is None or STATE_ONLY_PROPERTY.match(statement):
            continue
        declaration = _strip_member_prefix(statement)
        name = _public_field_name(declaration)
        if name is None or next(_find_after_word(declaration, name, BIT_WIDTH_TAIL), None):
            continue
        default = next(_find_after_word(declaration, name, DEFAULT_VALUE_TAIL), None)
        fields[name] = None if default is None else (default.group(1) if default.group(1) is not None else default.group(2))
    return fields


def _parse_init_list(code: str, colon: int) -> list[tuple[str, str, int]]:
    """생성자 초기화 목록(@p colon 의 `:` 뒤)의 (칸 이름, 초기식, 자리) 목록. 모양이 낯설면 거기서 멈춘다."""
    entries: list[tuple[str, str, int]] = []
    index = colon + 1
    while True:
        match = INIT_ENTRY.match(code, index)
        if match is None:
            return entries
        open_index = match.end() - 1
        close = match_brace(code, open_index) if match.group(2) == "{" else find_param_list_end(code, open_index + 1)
        entries.append((match.group(1), code[open_index + 1:close].strip(), match.start(1)))
        after = re.compile(r"\s*,").match(code, close + 1)
        if after is None:
            return entries
        index = after.end()


CtorConstant = tuple[int, str, str, str]   # 줄 · 클래스 · 칸 · 공백을 뺀 초기식
CTOR_COLON = re.compile(r"\s*(?:noexcept\s*)?:(?!:)")
QUALIFIED_CTOR = re.compile(r"\b(\w+)\s*::\s*\1\s*\(")
PROPERTY_CTOR_PENDING = "_propertyCtorPending"   # `.cpp` 의 생성자가 짝 헤더의 클래스를 채운다 — 판정은 `evaluate` 가 헤더 색인으로


def _find_ctor_constants(code: str, class_names: Iterable[str]) -> list[CtorConstant]:
    """생성자 초기화 목록이 칸에 상수를 넣는 자리. `.cpp` 의 `X::X(` 와 @p class_names(이 파일의 클래스)의 `X(` 를 본다."""
    list_open = [(match.group(1), match.end()) for match in QUALIFIED_CTOR.finditer(code)]
    for name in class_names:
        list_open += [(name, match.end()) for match in _find_after_word(code, name, CALL_TAIL, "~.>:")]
    result: list[CtorConstant] = []
    for name, open_end in list_open:
        colon = CTOR_COLON.match(code, find_param_list_end(code, open_end) + 1)
        if colon is None:
            continue
        for field, expression, position in _parse_init_list(code, colon.end() - 1):
            if field.startswith("_") and _is_constant_expression(expression):
                result.append((get_line_of(code, position), name, field, re.sub(r"\s+", "", expression)))
    return result


def find_property_ctor_problems(list_constant: Iterable[CtorConstant], classes: Mapping[str, Mapping[str, str | None]]) -> list[tuple[int, str]]:
    """
    PROPERTY 칸의 상수 기본값은 선언 자리에 둔다(CppStyle.md Constants "조절 값은 데이터다"). 생성자 초기화 목록이 PROPERTY 칸에 상수를 넣으면 짚는다.
    선언 기본값이 없는 칸과 선언 기본값을 되풀이하는 칸만 본다. 선언 기본값과 다른 상수는 생성자가 여럿일 때 그 생성자만의 값이다.
    @p classes 는 클래스 이름 → `_find_property_defaults` 결과.
    """
    problems: list[tuple[int, str]] = []
    for line, name, field, expression in list_constant:
        fields = classes.get(name, {})
        if field not in fields:
            continue
        declared = fields[field]
        if declared is not None and re.sub(r"\s+", "", declared) != expression:
            continue
        problems.append((line, f"`{name}::{field}` 는 PROPERTY 칸이다. 상수 기본값은 생성자 초기화 목록 대신 선언(`{field}{{ … }}`)에 둔다"
                               "(생성자는 비트필드와 인자로 계산한 값만, CppStyle.md Constants)"))
    return problems


def _find_property_defaults_by_class(code: str) -> dict[str, dict[str, str | None]]:
    """이 파일의 클래스 → PROPERTY 칸의 선언 기본값."""
    return {info.name: _find_property_defaults(info) for info in collect_classes(code) if info.name}


def inspect_property_ctor_constants(relative: str, code: str) -> tuple[list[tuple[int, str]], list[Finding]]:
    """(이 파일만으로 난 판정, 짝 헤더를 봐야 하는 `.cpp` 의 자리 — `evaluate` 가 판정한다)."""
    classes = _find_property_defaults_by_class(code)
    list_constant = _find_ctor_constants(code, classes)
    list_pending = [(line, f"{name}|{field}|{expression}", PROPERTY_CTOR_PENDING, "") for line, name, field, expression in list_constant
                    if name not in classes and relative.endswith(".cpp")]
    return find_property_ctor_problems(list_constant, classes), list_pending


def extract_header_property_defaults(relative: str, text: str) -> dict[str, dict[str, str | None]]:
    """헤더 색인(`index_cache`)의 사실 — 클래스 → PROPERTY 칸의 선언 기본값(칸이 있는 클래스만)."""
    return {name: fields for name, fields in _find_property_defaults_by_class(strip_code(text)).items() if fields}


def find_pending_property_ctor_problems(root: Path, found: Mapping[str, list[Finding]]) -> list[str]:
    """`.cpp` 생성자의 자리를 짝 헤더의 PROPERTY 칸과 견준다. 헤더는 내용 해시 색인으로 읽는다(커밋 훅이 스테이지 밖 파일을 inspect 에서 읽지 않는다)."""
    map_pending = {path: [finding for finding in list_finding if finding[2] == PROPERTY_CTOR_PENDING] for path, list_finding in found.items()}
    map_pending = {path: list_finding for path, list_finding in map_pending.items() if list_finding}
    if not map_pending:
        return []
    list_header = sorted({path[:-len(".cpp")] + ".h" for path in map_pending})
    # 색인에는 짝 .cpp 가 있는 헤더를 모두 넘긴다. 묻는 헤더만 넘기면 색인이 나머지를 지운 파일로 보고 버려서, 파일 하나만 보는 실행 다음의 lint --all 이 헤더 약 640 개를 다시 뽑는다
    set_repo = set(list_repo_files(root))
    set_paired = {path[:-len(".cpp")] + ".h" for path in set_repo if path.endswith(".cpp")} & set_repo
    facts = open_facts(root, "cpp-style-property-defaults", [__file__], sorted(set_paired | set(list_header)), extract_header_property_defaults, want=list_header)
    list_problem: list[str] = []
    for path, list_finding in map_pending.items():
        classes = facts.map_fact.get(path[:-len(".cpp")] + ".h", {})
        list_constant = [(line, *key.split("|", 2)) for line, key, _, _ in list_finding]
        list_problem += [f"{path}:{line}: {message}" for line, message in find_property_ctor_problems(list_constant, classes)]
    return list_problem


FORWARD_PENDING = "_forwardDeclarationPending"   # 헤더의 `#include "…"` 자리. 판정은 `evaluate` 가 include 그래프와 색인으로
FORWARD_USES = "_forwardDeclarationUses"         # 헤더가 낱말을 쓰는 꼴(JSON). 스테이지된 글에서 뽑아 `evaluate` 에 넘긴다
FORWARD_SECTION = "_forwardDeclaration"
QUOTED_INCLUDE_LINE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.M)


def _find_header_includes(text: str, relative: str) -> list[Finding]:
    """Source 헤더(`.h`)의 따옴표 include 자리와 낱말 쓰임. 규칙 28 은 `evaluate` 가 판정한다(include 한 파일이 주는 이름이 필요하다)."""
    if not (relative.startswith(SOURCE_ROOT) and relative.endswith(".h")):
        return []
    list_finding = [(get_line_of(text, match.start()), match.group(1), FORWARD_PENDING, "") for match in QUOTED_INCLUDE_LINE.finditer(text)]
    if list_finding:
        list_finding.append((0, json.dumps(forward_declarations.collect_header_uses(text)), FORWARD_USES, ""))
    return list_finding


def _contribute_provided_names(relative: str, provided: Mapping) -> list[str]:
    """요약 토큰 하나에 파일이 주는 이름 전부(경로 · 탭 · JSON). 커밋 훅이 헤더 하나에 조각 여럿을 열지 않게 판정은 요약만 읽는다."""
    return [f"{relative}\t{json.dumps(provided, separators=(',', ':'), sort_keys=True)}"]


def _find_pending_forward_declaration_problems(root: Path, found: Mapping[str, list[Finding]], table: ExceptionTable) -> list[str]:
    """
    규칙 28: 헤더가 include 한 헤더의 클래스를 포인터 · 참조 · 선언에만 쓰면 앞 선언으로 바꾼다. 판정은 `lint/rules/cpp_style/forward_declarations.py` 다.
    include 한 헤더와 그 닫힘이 주는 이름은 `index_cache` 요약으로 읽는다(스테이지 밖 파일을 열지 않는다).
    """
    map_line: dict[tuple[str, str], int] = {}
    map_uses: dict[str, dict] = {}
    edges: dict[str, list[str]] | None = None
    for path, list_finding in found.items():
        header = path[len(SOURCE_ROOT):]
        list_include = [finding for finding in list_finding if finding[2] == FORWARD_PENDING]
        if not list_include:
            continue
        edges = edges if edges is not None else read_edges(root)
        map_uses[header] = next(json.loads(finding[1]) for finding in list_finding if finding[2] == FORWARD_USES)
        folder = header.rpartition("/")[0]
        for line, spec, _, _ in list_include:
            include = spec if spec in edges else f"{folder}/{spec}"
            if include.endswith(".h") and include != header and include in edges.get(header, ()):
                map_line.setdefault((header, include), line)
    if edges is None or not map_line:
        return []
    facts = open_facts(root, "cpp-style-forward-declarations", [__file__, forward_declarations.__file__],
                       [SOURCE_ROOT + path for path in edges if not path.endswith(".cpp")],
                       lambda _, text: forward_declarations.collect_provided_names(text), errors="replace", contribute=_contribute_provided_names)
    map_token = {token.partition("\t")[0][len(SOURCE_ROOT):]: token.partition("\t")[2] for token in facts.summary}
    map_provided: dict[str, dict | None] = {}

    def provided_of(path: str) -> dict | None:
        if path not in map_provided:
            map_provided[path] = json.loads(map_token[path]) if path in map_token else None
        return map_provided[path]

    list_problem: list[str] = []
    for (header, include), used in sorted(forward_declarations.find_candidates(edges, map_line, map_uses, provided_of).items()):
        if table.allows(FORWARD_SECTION, f"{SOURCE_ROOT}{header}|{include}"):
            continue
        names = " · ".join(f"`{name}`" for name in used)
        list_problem.append(f"{SOURCE_ROOT}{header}:{map_line[(header, include)]}: `{include}` 의 {names} 를 포인터 · 참조 · 선언에만 쓴다. 앞 선언(`class X;`)으로 바꾸고"
                            f" include 는 .cpp 로 옮긴다(CppStyle.md Includes and layers). 완전한 형식이 필요하면 {HINT.format(FORWARD_SECTION)} 적는다")
    return list_problem


def _find_anonymous_namespace_problems(code: str) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    blocks = list(re.finditer(r"\bnamespace\s*\{", code))
    for match in blocks:
        open_index = code.index("{", match.start())
        close = match_brace(code, open_index)
        if code[open_index + 1:close].strip() == "":
            problems.append((get_line_of(code, match.start()), "빈 익명 네임스페이스 — 지운다"))
    return problems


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


def _find_static_owner_problems(code: str, relative: str) -> list[Finding]:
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
    return [(get_line_of(code, index), "테스트는 공용 임시 폴더 대신 test::makeScratchPath 를 쓴다")]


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
DURATION_FLOAT_KIND = {"field": "PROPERTY 칸", "constant": "상수", "param": "인자"}


def _get_duration_float_kind(match: re.Match[str]) -> str | None:
    """@p match 가 짚을 선언 종류. 줄 머리 지역 변수 · 함수 호출처럼 보이는 꼴이면 None."""
    if match.group("line") is None:
        if match.group("next") == "(":
            return "반환형" if match.group("constant") is not None else None   # constexpr 함수
        return None if match.group("owner") else next(text for kind, text in DURATION_FLOAT_KIND.items() if match.group(kind))
    if match.group("next") == "(":
        return "반환형"
    return "멤버 칸" if match.group("owner") is None and match.group("name").startswith("_") and match.group("next") in "=;{[" else None


def _find_duration_float_problems(code: str, relative: str, allowed_names: re.Pattern[str]) -> list[Finding]:
    """시간 길이 이름의 실수 칸 · 상수 · 인자 · 반환형을 짚는다(규칙 16). 누적 · 남은 시간 · 시간 위치 낱말(@p allowed_names)은 뺀다."""
    list_finding: list[Finding] = []
    if "float" not in code and "double" not in code:
        return list_finding   # 실수 형 글자가 없으면 맞을 수 없다. 머리 갈래가 자리마다 도는 정규식을 파일마다 돌리지 않는다(--all 에서 파일당 약 1.5 ms)
    for match in DURATION_FLOAT.finditer(code):
        kind = _get_duration_float_kind(match)
        if kind is None or allowed_names.search(match.group("name")):
            continue
        list_finding.append((get_line_of(code, match.start("name")), f"`{match.group('name')}` 는 시간 길이다. 실수 {kind} 대신 `Duration` 으로 둔다"
                                                                     f"(deltaTime 누적과 견줄 때만 `toSecondsFloat32()`, CppStyle.md Constants)", "", ""))
    return list_finding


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
BANNED_CALL = re.compile(r"(?=[:acdefgtuCFGLmnpQrsSvw_])(?:std::(?<!\wstd::)(?:(?P<function>function\b)|(?P<clock>chrono::(?:steady_clock|system_clock|high_resolution_clock)\b)|(?P<abort>abort\s*\()"
                         r"|(?P<lock>(?:mutex|shared_mutex|recursive_mutex|timed_mutex|lock_guard|unique_lock|scoped_lock|shared_lock)\b)"
                         r"|(?P<async>async\b)|(?P<optional>optional\b)|(?P<trig>(?:a?(?:sin|cos|tan)|atan2)f?\s*\()"
                         r"|(?P<container>(?:vector|array|deque|list|forward_list|(?:unordered_)?(?:multi)?(?:map|set)|queue|priority_queue|stack|basic_string|w?string|u(?:8|16|32)string)\b))"
                         r"|(?<![\w.>])(?:(?P<getenv>(?:(?:secure_|_w?)?getenv(?:_s)?|_w?dupenv_s|GetEnvironmentVariable\w*)\s*\()"
                         r"|(?P<setenv>(?:(?:un)?setenv|_?w?putenv(?:_s)?|SetEnvironmentVariable\w*)\s*\()|(?P<atoi>(?:ato(?:i|l|ll|f)|(?:str|wcs)to(?:u?ll?|[fd]|ld|u?imax))\s*\()"
                         r"|(?P<printf>(?:f|v|vf|w|fw)?printf\s*\()|(?P<assert>assert\s*\()|(?P<rand>s?rand\s*\()"
                         r"|(?P<system>(?:_?w?system|_?w?popen|CreateProcess\w*|posix_spawnp?|fork|exec[lv]p?e?)\s*\()"
                         r"|(?P<osclock>(?:QueryPerformance(?:Counter|Frequency)|clock_gettime|gettimeofday|GetTickCount(?:64)?|timeGetTime)\s*\()"
                         r"|(?P<dlopen>(?:dlopen|dlsym|dlclose|dlerror|LoadLibrary\w*|FreeLibrary|GetProcAddress|GetModuleHandleEx\w*)\s*\()|(?P<sscanf>(?:sw|s)scanf(?:_s)?\s*\()"
                         r"|(?P<malloc>(?:malloc|calloc|realloc|_aligned_(?:malloc|realloc|free)|aligned_alloc|posix_memalign)\s*\()"
                         r"|(?P<new>new\s+(?!\()[A-Za-z_:]))"
                         r"|(?P<libm>(?<![\w>)\]])::(?:a?(?:sin|cos|tan)|atan2)f?\s*\(|(?<![\w.>:])(?:a?(?:sin|cos|tan)|atan2)f\s*\())")
BANNED_FACILITY = {
    "function": ("std::function", "Delegate · MulticastDelegate"),
    "clock": ("std::chrono 시계", "MonotonicClock · Stopwatch · Deadline · WallClock"),
    "osclock": ("OS 시계(QueryPerformanceCounter · clock_gettime 류)", "MonotonicClock · WallClock"),
    "abort": ("std::abort", "reportFatalError · SW_LOW_LEVEL_FATAL"),
    "lock": ("std:: 잠금", "sw::mutex · sw::shared_mutex · SpinLock 과 ScopedLock.h 가드"),
    "getenv": ("getenv 류", "Process::tryReadEnvironment"),
    "setenv": ("setenv · unsetenv · putenv 류", "Process::trySetEnvironment · Process::tryUnsetEnvironment"),
    "atoi": ("atoi · strtol 류", "StringUtil 의 수 읽기(parseInt · parseUint64 · parseDecimalPrefix)"),
    "trig": ("libm 삼각함수", "MathUtil 삼각함수(float32 판이 결정적 구현)"),
    "libm": ("libm 삼각함수", "MathUtil 삼각함수(float32 판이 결정적 구현)"),
    # 아래는 규칙 24(Never 목록)
    "printf": ("printf", "SW_LOG_*_ID · Process::writeStandardOutput"),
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
    """엔진 시설이 있는 표준 · C 함수와 손으로 쓴 split 반복을 짚는다(규칙 23~26). 시설 자신의 구현 파일은 `_facilityOwner` 에 경로 → 까닭으로 둔다."""
    hint = f"(CppStyle.md Existing facilities). 그 시설의 구현이면 {HINT.format('_facilityOwner')} 적는다"
    list_finding: list[Finding] = []
    for match in BANNED_CALL.finditer(code):
        name, facility = BANNED_FACILITY[match.lastgroup]
        list_finding.append((get_line_of(code, match.start()), f"{name} 대신 {facility} 를 쓴다{hint}", "_facilityOwner", relative))
    list_finding += [(get_line_of(code, start), f"손으로 쓴 split 반복 대신 StringUtil::split · forEachToken · forEachLine 을 쓴다{hint}", "_facilityOwner", relative)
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


NET_MESSAGE_FOLDERS = ("Source/Game/Framework/Kits/Feature/Network/", "Source/Engine/Net/Network/", "Source/Game/Samples/")
MANUAL_NET_MESSAGE_PATTERNS = (
    (re.compile(r"NetKitMessageRange::k\w+\s*\+\s*\d"), "손으로 적은 메시지 종류 — 표의 서술자(`NetMessageDesc`)와 `Table::getKindOf` 를 쓴다"),
    (re.compile(r"1u\s*<<\s*\(\s*\w*Message::k"), "손으로 쓴 종류 마스크 — `NetTableHandler` 나 `Table::makeMask` 를 쓴다"),
    (re.compile(r"context\._kind\s*=="), "종류 손 디스패치 — `NetTableHandler` 의 `receive` 오버로드(표가 나눈다)를 쓴다"),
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
# 한 줄 안에서만 맞춘다. git grep 출력은 여러 파일의 줄을 잇는데, `;` 없는 줄(별칭 매크로 정의)의 `<` 가 다음 줄들을 삼켜 그 별칭을 놓쳤다
DELEGATE_ALIAS = re.compile(r"SW_DECLARE_DELEGATE[ \t]*\([ \t]*[^,\n]+,[ \t]*(\w+)|\busing[ \t]+(\w+)[ \t]*=[ \t]*(?:\w+[ \t]*::[ \t]*)*(\w+)[ \t]*(?:<[^;\n]*>)?[ \t]*;")


def collect_delegate_names(output: str) -> frozenset[str]:
    """별칭 줄들(`git grep -h` 출력)에서 `Delegate` 를 가리키는 이름 — 별칭의 별칭까지 닫는다."""
    list_alias = [match.groups() for match in DELEGATE_ALIAS.finditer(output)]
    names = {"Delegate", *(declared for declared, _, _ in list_alias if declared)}
    while added := {alias for _, alias, target in list_alias if target in names and alias not in names}:
        names |= added
    return frozenset(names)


@functools.lru_cache(maxsize=1)
def load_delegate_names(project_root: str) -> frozenset[str]:
    """`Delegate` 와 그것을 가리키는 별칭(`SW_DECLARE_DELEGATE` · `using`)(프로세스마다 git grep 한 번)."""
    return collect_delegate_names(search_tracked_files(Path(project_root), "-h", "-E", r"SW_DECLARE_DELEGATE|using\s+\w+\s*=", "--", "Source/*.h", "Source/*.cpp", "Source/*.inl"))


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




def _find_multiple_base_problems(info: ClassInfo, relative: str) -> list[Finding]:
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


def _find_pass_key_base_problems(info: ClassInfo, relative: str) -> list[Finding]:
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


def _public_field_name(statement: str) -> str | None:
    """칸 문장(`vector<int32> _listX{};` · `uint8 _b<이름> : 1;` · `float32 _arr[4];`)의 이름입니다."""
    text = re.split(r"[={]", re.sub(r"\s+", " ", statement).strip(), maxsplit=1)[0]
    text = re.sub(r"\[[^\]]*\]", "", re.sub(r":\s*\d+\s*$", "", text)).strip()
    match = re.search(r"(\w+)$", text)
    return match.group(1) if match else None


def _find_state_mutators(code: str) -> dict[str, tuple[int, str, int]]:
    """
    `.cpp` 의 상태 타입(공개 칸이 있고 이름이 `…Internal` 이 아닌 것) → (줄, 그 공개 칸을 바꾸는 `…Internal` 타입, 바꾸는 static 함수 수).
    `const` 로 받거나 `outX` 로 받는 함수(한 번 채워 돌려주는 기록 — 파서 · 팩토리)는 세지 않는다.
    """
    states: dict[str, tuple[int, set[str]]] = {}
    for info in collect_classes(code):
        fields = {_public_field_name(statement) for kind, access, _, statement in info.items if kind == "var" and access == "public"} - {None}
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


def _find_state_mutator_problems(code: str, relative: str, minimum: int) -> list[Finding]:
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


def _find_std_member_problems(code: str, relative: str) -> list[Finding]:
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


NAMESPACE_GAP = "_namespaceGap"   # 합칠 수 있는 `namespace sw` 틈 — 판정은 `evaluate` 가 기준선과 견준다(규칙 32)
NAMESPACE_GAP_KIND = "namespaceGap"


def _find_split_namespace_problems(text: str, code: str) -> list[Finding]:
    """규칙 32: `merge-namespaces` 가 합칠 수 있는 틈마다 뒤 블록의 줄. 블록이 하나면(대부분) 틈을 찾지 않는다."""
    if len(NAMESPACE_OPEN.findall(code)) < 2:
        return []
    return [(get_line_of(text, gap.second.start), f"`namespace {gap.second.name}` 블록을 또 열었다 — 앞 블록에 합친다(`py -3 -m Scripts merge-namespaces <파일>`)", NAMESPACE_GAP, "")
            for gap in find_gap_list(text) or [] if not gap.reason]


class CppStyleRule(LintRule):
    id = "cpp-style"
    group = "모양"
    blocks = "선언 순서 · 깃발 칸 · 익명 네임스페이스 · 주인 우선 · 기반 하나 · 델리게이트 매크로 · 패스키 바탕 · 형식이 보이는 auto · `!` 부정 · 실수 시간 길이 · 반복문 중괄호 · 범위 검사 차례 · 세 부분 이상인 조건 · if 초기식 · PROPERTY 기본값 자리 · if/else 중괄호 · case 중괄호 · 시설 대신 쓴 표준 함수 · 머리 @file 이름 · 앞 선언으로 충분한 헤더 include · 순수 인터페이스의 내보내기 매크로 · 나눠 연 namespace sw"
    why_not_type = "합법 C++ 의 배치 규칙이다"
    tables = ("", "Baseline")
    baseline_comment = ("cpp-style 규칙 32 의 기준선. 파일 → 합칠 수 있는 `namespace sw` 틈 수. 규칙을 세울 때 있던 곳만 둔다. 갈래를 모두 합친 뒤 "
                        "`merge-namespaces` 를 돌리고 `py -3 -m Scripts lint cpp-style --ratchet` 으로 비운다(손으로 고치지 않는다).")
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
        for info in collect_classes(code):
            list_finding += _find_multiple_base_problems(info, file.path)
            list_finding += _find_pass_key_base_problems(info, file.path)
            list_plain += find_pure_interface_export_problems(info)
            list_plain += find_declaration_order_problems(info)
            list_plain += _find_bool_flag_problems(info, file.lines)
            list_plain += find_bit_field_run_problems(info, file.lines, file.path)
        if file.path.endswith(".cpp"):
            list_plain += _find_anonymous_namespace_problems(code)
            list_finding += _find_state_mutator_problems(code, file.path, self.state_mutator_minimum)
        list_finding += _find_static_owner_problems(code, file.path)
        list_finding += _find_std_member_problems(code, file.path)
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
        if "PROPERTY" in code or file.path.endswith(".cpp"):
            list_local, list_pending = inspect_property_ctor_constants(file.path, code)
            list_plain += list_local
            list_finding += list_pending
        list_finding += _find_duration_float_problems(code, file.path, self.duration_float_names)
        list_plain += find_loop_brace_problems(code)
        list_plain += find_range_check_problems(code)
        list_plain += _find_long_condition_problems(code)
        list_plain += find_if_init_problems(code)
        list_plain += find_if_brace_problems(code, file.text)
        list_plain += find_case_brace_problems(code)
        list_finding += find_facility_ban_problems(code, file.path)
        list_finding += _find_header_includes(file.text, file.path)
        list_finding += _find_split_namespace_problems(file.text, code)
        return list_finding + [(line, message, "", "") for line, message in list_plain]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Finding]]) -> list[str]:
        table = self.load_exceptions("_stateMutator", "_multipleBase", "_staticOwner", "_passKey", "_facilityOwner", "_stdMember", FORWARD_SECTION)
        has_delegate_create = any(section == DELEGATE_PENDING for list_finding in found.values() for _, _, section, _ in list_finding)
        delegate_names = load_delegate_names(str(self.root)) if has_delegate_create else frozenset()

        def list_file_problems(list_finding: list[Finding]) -> list[tuple[int, str]]:
            """파일 하나의 inspect 자리 가운데 이 파일만으로 난 위반(줄 순). 짝 헤더 · include 그래프가 필요한 자리는 아래에서 따로 낸다."""
            set_problem: set[tuple[int, str]] = set()
            for line, message, section, key in list_finding:
                if section == DELEGATE_PENDING:
                    if message in delegate_names:
                        set_problem.add((line, DELEGATE_CREATE_MESSAGE))
                elif section not in (PROPERTY_CTOR_PENDING, FORWARD_PENDING, FORWARD_USES, NAMESPACE_GAP) and not (section and table.allows(section, key)):
                    set_problem.add((line, message))
            return sorted(set_problem)

        list_problem = [f"{path}:{line}: {message}" for path, list_finding in found.items() for line, message in list_file_problems(list_finding)]
        list_problem += find_pending_property_ctor_problems(self.root, found)
        list_problem += _find_pending_forward_declaration_problems(self.root, found, table)
        list_problem += self.find_split_namespace_growth(scope, found)
        return list_problem + table.list_problems(scope.whole_repo)

    def count_baseline(self, scope: LintScope, found: Mapping[str, list[Finding]]) -> dict[str, dict[str, int]]:
        """기준선은 규칙 32 만 센다."""
        map_count = {path: sum(section == NAMESPACE_GAP for _, _, section, _ in list_finding) for path, list_finding in found.items()}
        return {path: {NAMESPACE_GAP_KIND: count} for path, count in map_count.items() if count}

    def find_split_namespace_growth(self, scope: LintScope, found: Mapping[str, list[Finding]]) -> list[str]:
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_problem: list[str] = []
        for path, _, limit, count in baseline.find_changes(self.count_baseline(scope, found), list_path, map_old):
            if count > limit:
                list_problem += [f"{path}:{line}: {message} ({limit} -> {count})" for line, message, section, _ in found[path] if section == NAMESPACE_GAP]
            else:
                list_problem.append(baseline.describe_lowered(path, NAMESPACE_GAP_KIND, limit, count, self.id))
        return list_problem + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])

    def self_check(self) -> None:
        container = "class vector\n{\npublic:\n    void push_back( int32 v );\n    void resizeFast( int32 n );\n    int32& operator[]( int32 i );\nprivate:\n    void grow();\n};\n"
        assert [key for *_, key in _find_std_member_problems(container, "Source/Core/Container/vector.h")] == ["Source/Core/Container/vector.h|resizeFast"], "only non-std public members"
        assert _find_std_member_problems(container, "Source/Core/Container/span.h") == [], "types without a std twin pass"
        split = "namespace sw\n{\n    class A;\n} // namespace sw\n\nnamespace sw\n{\n    class B;\n} // namespace sw\n"
        assert [line for line, *_ in _find_split_namespace_problems(split, strip_code(split))] == [6], "a reopened namespace sw is flagged"
        for kept in (split.replace("\n\nnamespace", "\n\nSW_REGISTER( A );\n\nnamespace"), split.replace("sw\n{\n    class B", "sw::editor\n{\n    class B")):
            assert _find_split_namespace_problems(kept, strip_code(kept)) == [], "global code between blocks · another name pass"
        long_conditions = ("void f()\n{\n    if ( a && b && c ) {}\n    while ( a || g( b && c ) ) {}\n    if constexpr ( a || b || c ) {}\n    if ( a ) {}\n    else if ( a && ( b || c ) ) {}\n}\n")
        assert [line for line, _ in _find_long_condition_problems(long_conditions)] == [3, 4, 5, 7], "three or more parts in if · while are flagged"
        short_conditions = ("void f()\n{\n    if ( a && b ) {}\n    if ( kMin <= value && value <= kMax ) {}\n    return a && b && c;\n"
                            "    if ( a && any( list, []( int32 x ) { return x > 0 && x < 9 && x != 5; } ) ) {}\n}\n")
        assert _find_long_condition_problems(short_conditions) == [], "two parts · range checks · return expressions · lambda bodies pass"
        assert _find_file_tag_problems("/**\n * @file A.h\n */", "Source/X/A.h") == []
        assert _find_file_tag_problems("# @file Source/X/A.h", "Source/X/A.h") == []   # 끝이 맞는 경로
        assert _find_file_tag_problems("/**\n * @file Old.h\n */", "Source/X/A.h")[0][0] == 2   # 양성: 옮기기 전 이름
        assert _find_file_tag_problems("/**\n * @file BA.h\n */", "Source/X/A.h") != []   # 양성: 끝 글자만 같은 이름
        helper =("struct CapState\n{\n    vector<int32> _listGroup;\n    int32 _count = 0;\n};\n"
                  "struct FooInternal\n{\n    static void group( CapState& inoutState ) { inoutState._listGroup.push_back( 1 ); }\n"
                  "    static void count( CapState* pState ) { pState->_count += 1; }\n"
                  "    static int32 read( const CapState& state ) { return state._count; }\n};\n")
        assert len(_find_state_mutator_problems(helper, "Source/Engine/Foo.cpp", 2)) == 1, "two Internal statics mutating a .cpp state's public fields are flagged"
        assert _find_state_mutator_problems(helper, "Source/Engine/Foo.h", 2) == [], "headers are rule 4's job"
        assert _find_state_mutator_problems(helper, "Source/Engine/Foo.cpp", 3) == [], "the threshold is data"
        readers = helper.replace("CapState& inoutState ) { inoutState._listGroup.push_back( 1 ); }", "const CapState& state ) { use( state._listGroup ); }")
        assert _find_state_mutator_problems(readers, "Source/Engine/Foo.cpp", 2) == [], "const readers are not counted"
        factory = helper.replace("CapState& inoutState ) { inoutState.", "CapState& outState ) { outState.")
        assert _find_state_mutator_problems(factory, "Source/Engine/Foo.cpp", 2) == [], "an outX fill (parser · factory record) is not counted"
        owned = ("class CapState\n{\npublic:\n    void group();\nprivate:\n    vector<int32> _listGroup;\n};\n"
                 "struct FooInternal\n{\n    static void a( CapState& s ) { s._listGroup.clear(); }\n    static void b( CapState& s ) { s._listGroup.clear(); }\n};\n")
        assert _find_state_mutator_problems(owned, "Source/Engine/Foo.cpp", 2) == [], "private fields are not counted"
        def pass_key_problems(source: str) -> list[Finding]:
            return [finding for info in collect_classes(strip_code(source)) for finding in _find_pass_key_base_problems(info, "Source/Engine/Foo.h")]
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
