# clangd Assist

ReSharper C++ · Visual Assist 가 주는 편의 기능 가운데 clangd 와 VS Code 에 없는 것(이동 · 사용처 강조 · 리팩터링 · 코드 생성)을 더하는 VS Code 확장입니다. C++ 를 직접 분석하지 않고 [vscode-clangd](https://github.com/clangd/vscode-clangd) 가 띄운 clangd 에 물어(`documentSymbol` · `references` · `implementation` · `definition` · `declaration` · `typeDefinition` · `typeHierarchy` · `documentHighlight` · `documentLink` · `completion` · `textDocument/ast` · `textDocument/symbolInfo` · `textDocument/switchSourceHeader`) 이동할 곳과 편집을 만듭니다.

## 쓰는 법

전구(코드 액션), 명령 팔레트의 `clangd Assist:` 명령, 단축키입니다. 단축키는 C · C++ 편집기에서만 걸리고 VS Code 기본 키와 겹치지 않습니다(사용자 키 설정이 앞섭니다).

<!-- 명령 표: src/commands.ts 에서 만든다(npm run compile) -->
### 이동

| 명령 | 단축키 | 커서 자리 | 하는 일 |
| --- | --- | --- | --- |
| 짝 선언 · 정의로 이동 | `alt+g` | 함수 안 어디든 · 그 밖 | 그 함수의 선언 ↔ 정의로 갑니다(이름 위가 아니어도). 짝이 없거나 함수 밖이면 짝 파일(헤더 ↔ 소스)을 엽니다 |
| 관련 위치로 이동… | `shift+alt+g` | 심볼 · 함수 · 클래스 안 | 선언 · 정의 · 형식 정의 · 기반 함수 · 재정의 · 기반 형식 · 파생 형식 · 짝 파일 · include 한 파일을 한 목록에서 고릅니다 |
| 다음 함수 · 형식으로 이동 / 이전 함수 · 형식으로 이동 | `ctrl+alt+pagedown` · `ctrl+alt+pageup` | 어디든 | 파일의 다음 · 이전 함수 · 형식 이름으로 갑니다(필드 · 변수는 건너뜁니다). 함수 안에서 이전은 그 함수의 이름입니다 |
| 감싸는 선언으로 이동 | `ctrl+alt+home` | 함수 · 클래스 · namespace 안 | 커서를 감싸는 가장 안쪽 함수 · 형식 · namespace 의 이름으로 갑니다. 이미 이름 위면 한 겹 바깥으로 |

### 보기

| 명령 | 단축키 | 커서 자리 | 하는 일 |
| --- | --- | --- | --- |
| 사용처 강조 고정 · 해제 | `ctrl+shift+f7` | 심볼 | 커서의 심볼을 이 파일에서 쓰는 곳을 색으로 고정합니다(값을 쓰는 곳은 테두리). 커서를 옮겨도 남고, 색을 달리해 여섯 개까지 함께 둡니다. 고정한 심볼 위에서 다시 부르면 풉니다. 글을 고치면 따라 옮기고 다시 맞춥니다 |
| 고정한 강조 모두 지우기 |  | 어디든 | 이 파일에 고정한 강조를 모두 지웁니다 |

### 고치기

| 명령 | 커서 자리 | 하는 일 |
| --- | --- | --- |
| 빠진 멤버 초기화 추가 | 클래스 이름 · 생성자 | 모든 생성자의 초기화 목록에 빠진 멤버를 선언 순서 자리에 넣습니다. 위임 생성자, `= default`, 헤더 기본값이 있는 멤버는 뺍니다. 이름 · 형식이 같은 생성자 인자가 있으면 그 값을, 복사 · 이동 생성자는 원본의 멤버를 넣습니다 |
| 초기화 목록을 선언 순서로 정렬 | 클래스 이름 · 생성자 | 기반 클래스, 멤버 선언 순서로 정렬합니다 |
| 함수 시그니처 변경… | 선언 · 정의 · 호출 | 반환 형식, 인자 형식 · 이름, 인자 추가 · 삭제 · 순서를 바꾸고 선언 · 정의 · 오버라이드 · 호출부를 함께 고칩니다 |
| 선언 · 정의를 이 시그니처에 맞추기 | 손으로 고친 쪽 | 반대쪽의 반환 형식 · 인자 · cv/ref/noexcept 와 본문의 인자 이름을 맞춥니다. 짝이 끊긴 경우는 같은 이름의 후보가 하나일 때만 |
| 인라인(변수 · 함수 · 형식 별칭) | 변수 · 함수 · 형식 별칭 | 사용처를 값 · 본문 · 형식으로 바꿉니다. 모두 바꾼 때만 선언을 지웁니다 |
| 멤버 만들기… | 멤버 함수 안의 선택한 식 · 지역 변수 | 멤버를 선언하고 대입합니다 |
| 형식 별칭 만들기… | 선택한 형식 | `using` 을 만들고 파일의 같은 형식을 바꿉니다 |
| namespace 별칭 만들기… | `a::b::` 한정자 | `.cpp` 는 파일 범위, 헤더는 함수 안에만 만듭니다 |
| 안전 삭제 | 함수 · 멤버 · 형식 · 전역 | 선언 · 정의 밖에서 쓰거나 재정의하는 곳이 없을 때만 지웁니다 |
| 정의를 선언 순서로 정렬 | 클래스 · `.cpp` | 정의를 주석과 함께 옮깁니다. 사이에 도우미 · 매크로 · `#if` 가 있으면 그 앞뒤를 따로 정렬하고 알립니다 |
| = default 로 바꾸기 / = delete 로 바꾸기 / 순수 가상(= 0)으로 바꾸기 | 함수 선언 · 정의 | 클래스 밖 정의도 함께 고칩니다. `= delete` 는 쓰는 곳을 알립니다 |
| ?: 를 if 로 / if 를 ?: 로 / 중첩 if 합치기 / 조건을 부정하고 가지 바꾸기 / De Morgan 적용 / 선언과 대입 나누기 / 선언과 대입 합치기 | 그 문장 · 식 | 뜻이 바뀌는 모양(부동소수 순서 비교, else 가 있는 중첩, 형식이 다른 가지)은 바꾸지 않거나 `!( )` 로 감쌉니다 |
| 파일을 다른 폴더로 옮기기(#include 갱신)… | `#include` · `#pragma once` 줄 | 파일을 옮기고 그 파일을 가리키는 include 와 그 파일의 상대 include 를 고칩니다 |

### 만들기

| 명령 | 커서 자리 | 하는 일 |
| --- | --- | --- |
| 정의 생성 | 선언 · 클래스 이름 | 정의가 없는 선언의 몸통을 짝 소스 파일에 만듭니다(없으면 헤더에 `inline`) |
| 선언 생성 | 클래스 밖 정의 · 소스 파일의 함수 정의 | 클래스 밖 멤버 정의는 그 클래스의 public 구역에, 자유 함수는 짝 헤더의 같은 namespace 에 선언을 만듭니다. 인자의 기본값은 선언으로 옮깁니다. `static` · `virtual` 은 정의에 없어 넣지 않고, 템플릿 함수 · `#if` 가 낀 시그니처 · 소스 파일에만 선언한 형식이면 만들지 않습니다. 짝 헤더가 포함하지 않은 헤더의 형식이면 알립니다 |
| 전방 선언 추가 | 형식 이름 · 그 형식의 변수 | `class X;` 를 이 파일에 열린 그 namespace 의 전방 선언 묶음에 이름 순으로(없으면 include 뒤에 namespace 와 함께) 넣고, 그 헤더를 직접 include 한 줄을 알려 줍니다. 템플릿 · 클래스 안 형식 · 바탕 형식 없는 enum 은 만들지 않습니다 |
| #include 추가 | 선언한 헤더를 직접 포함하지 않은 이름 | 그 이름을 선언한 헤더를 include 합니다. 경로와 넣을 자리는 clangd 가 코드 완성에 붙여 주는 편집을 그대로 씁니다. 후보가 여럿이거나 커서의 심볼과 맞는지 알 수 없으면 고릅니다 |
| getter · setter 생성 | 멤버 · 클래스 이름 | public 구역에 만듭니다 |
| == · != 생성 / < · > · <= · >= 생성 / 스트림 출력 << 생성 / std::hash 생성 / swap 생성 | 클래스 이름 | 클래스 안 `friend` 함수와 필요한 `#include`. C++17 |
| 가상 함수 재정의… | 클래스 이름 | 아직 재정의하지 않은 가상 함수(순수 포함)를 골라 선언합니다 |
| 파생 클래스 만들기… | 클래스 이름 | 생성자를 상속하는 뼈대. 순수 가상은 clangd 의 Override pure virtual methods 로 채웁니다 |
| Google Mock 클래스 생성 | 클래스 이름 | 이 클래스가 선언한 가상 함수의 `MOCK_METHOD` |
| 문서 주석 생성 | 함수 | 블록 문서 주석 뼈대(`@brief` · `@param` · `@return`). 인자 · 반환이 없으면 한 줄 |
| 사용에서 선언 생성 | 선언 없는 호출 · 멤버 | 자유 함수 선언, 객체의 클래스에 멤버 함수 · 멤버 변수 선언 |
<!-- 명령 표 끝 -->

### 스니펫

이 저장소 서식(Allman 중괄호 · 괄호 안 공백 · 제어문 뒤 공백)으로 쓴 스니펫입니다. 앞말을 치고 고르거나, 글을 선택한 뒤 명령 팔레트의 `Snippets: Surround with Snippet...` 에서 감싸는 것을 고릅니다. 들여쓰기는 편집기 설정을 따릅니다.

<!-- 스니펫 표: snippets/cpp.json 에서 만든다(npm run compile) -->
| 앞말 | 이름 | 넣는 것 |
| --- | --- | --- |
| `once` | 헤더 뼈대 | #pragma once 와 namespace |
| `cls` | 클래스 | 생성자가 있는 클래스(public 함수, private 필드 순서) |
| `stc` | 구조체 | 구조체 |
| `enumc` | enum class | 바탕 형식을 적은 enum class(전방 선언할 수 있다) |
| `ns` | namespace 로 감싸기 | 선택한 글을 namespace 로 감싼다 |
| `ifb` | if 로 감싸기 | 선택한 글을 중괄호 if 로 감싼다 |
| `ife` | if else | if · else(한 갈래가 중괄호를 쓰면 모두 쓴다) |
| `forr` | 범위 for 로 감싸기 | 선택한 글을 범위 for 로 감싼다 |
| `fori` | 색인 for 로 감싸기 | 선택한 글을 색인 for 로 감싼다 |
| `whl` | while 로 감싸기 | 선택한 글을 while 로 감싼다 |
| `swc` | switch | 열거 switch(열거자를 모두 처리하면 default 를 두지 않는다) |
| `#if` | #if 로 감싸기 | 선택한 글을 #if · #endif 로 감싼다 |
| `blk` | 블록으로 감싸기 | 선택한 글을 중괄호 블록으로 감싼다 |
| `doc` | 문서 주석 | 한 줄 문서 주석 |
<!-- 스니펫 표 끝 -->

## 고치지 않는 곳

자동으로 못 고치는 곳(함수 포인터, 델리게이트, 매크로, 암시 변환, 묶을 값이 없는 참조 멤버)은 목록으로 보여 주고 출력 창 `clangd Assist` 에 남깁니다. 뜻이 바뀔 수 있으면 아무것도 바꾸지 않고 까닭을 알립니다.

- 변수 인라인: 초기값에 호출 · 대입이 있음, 값을 바꾸거나 주소 · 참조로 넘김, 람다 캡처, 초기값이 읽는 것이 사이에서 바뀔 수 있음, `static`. 산술 · 포인터 형식이 달라지면 `static_cast` 를 넣고 그 밖의 형식은 거절합니다.
- 함수 인라인: 본문이 `return 식;` 이나 식 하나가 아닌 것, 가상 · 템플릿 · 재귀. 두 번 평가되거나 순서가 바뀔 수 있는 인자가 있는 호출은 남깁니다.
- 별칭 인라인: 함수 · 배열 · 템플릿 별칭, `const` 를 붙인 포인터 별칭, 한 문장에 여러 변수를 선언한 곳.
- `= default`: 특수 멤버이고 본문 · 초기화 목록이 빈 것만. 순수 가상 소멸자는 클래스 밖 정의가 있어야 합니다.
- 인라인한 글이 쓰는 곳의 같은 이름(지역 · 인자)을 가리키게 되면, 선언이 `if` · `for` 문 안에 있으면, 호출 · 사용이 하나도 없으면 인라인하지 않습니다.
- 멤버 만들기: 중괄호 없는 `if` 가지 · `case` · 반복 안의 식은 옮기지 않습니다.
- 안전 삭제: 초기값이 실행되면 효과가 있을 수 있는 변수(잠금 · 호출)는 지우지 않습니다.

## 알아 둘 것

- 다른 파일의 사용처에 기대는 기능은 색인 파일(`.cache/clangd/index`)이 없는 소스가 있으면 적용 전에 묻습니다. 이미 색인한 파일을 고친 뒤의 재색인은 알아채지 못합니다.
- clangd 가 참조를 잘라 주는 상한(기본 1000)에 닿으면 아무것도 바꾸지 않습니다. `clangd.arguments` 에 `--limit-references=0` 을 넣고 clangd 를 다시 시작하세요.
- 파일 옮기기는 `-I` 경로를 읽지 않습니다. 끝이 맞는 파일이 둘인 include 는 알려 줍니다. CMake 의 파일 목록은 고치지 않습니다.
- 인라인 · 별칭으로 다른 파일에 펼친 코드는 `#include` 를 확인하세요.
- 익명 union 이 있는 클래스는 초기화 · 연산자 생성에서 건너뜁니다.
- 인자 목록에 주석이 있으면 지우지 않으려고 멈춥니다.
- `std::make_unique` · `emplace` 처럼 전달만 하는 호출은 clangd 의 참조에 나오지 않습니다. 컴파일해서 확인하세요.
- 편집은 한 번에 적용하며 실행 취소 한 번으로 되돌립니다.
- 전처리 지시문이 섞인 초기화 목록, function-try-block, 템플릿 클래스의 정의 · 연산자 생성은 하지 않습니다.
- 인자를 `a<b, c>d` 처럼 공백 없이 쓴 비교 둘로 넘기는 호출은 템플릿 인자로 읽습니다.
- 만드는 글은 괄호 안 공백(`f( a )`) · Allman 중괄호로 쓰고, `if` 표기는 그 파일의 첫 `if` 를 따릅니다(없으면 `if ( x )`). 줄 맞춤은 저장할 때 clang-format 이 합니다.
- `#include 추가` 는 clangd 가 코드 완성에 붙여 주는 편집을 씁니다. clangd 를 `--header-insertion=never` 로 띄웠거나 그 헤더를 이미 직접 포함했으면 넣을 것이 없습니다.
- `관련 위치로 이동` 의 기반 함수는 `override` · `final` 을 적은 선언에서만 찾습니다.
- 고정한 강조는 그 파일 안의 사용처만 칠합니다(다른 파일은 참조 찾기). 파일을 닫으면 풀립니다.

## 설정

| 설정 | 기본값 | 뜻 |
| --- | --- | --- |
| `clangdAssist.initializerList.style` | `leadingComma` | `trailingComma` 는 뒤 쉼표 |
| `clangdAssist.initializerList.bracket` | `brace` | `paren` 은 `_x( 0 )` |
| `clangdAssist.initializerList.padInside` | `true` | 괄호 안 공백 |
| `clangdAssist.accessor.getterPrefix` · `setterPrefix` | `get` · `set` | 비우면 멤버 이름 그대로, `get_` 처럼 `_` 로 끝나면 snake_case |

들여쓰기는 편집기의 `editor.tabSize` · `editor.insertSpaces` 를 따릅니다.

## ReSharper C++ · Visual Assist 와의 차이

기준은 ReSharper C++ 도움말의 [이동과 검색](https://www.jetbrains.com/help/resharper/Navigation_in_CPP.html) · [코딩 보조](https://www.jetbrains.com/help/resharper/Coding_Assistance_in_CPP.html) · [리팩터링](https://www.jetbrains.com/help/resharper/Refactorings_for_CPP.html) · [컨텍스트 액션](https://www.jetbrains.com/help/resharper/Reference__Options__Languages__CPP__Context_Actions.html) · [코드 생성](https://www.jetbrains.com/help/resharper/Code_Generation_in_CPP.html), Visual Assist 의 [기능 목록](https://www.wholetomato.com/features), clangd 의 [기능](https://clangd.llvm.org/features) · [확장 요청](https://clangd.llvm.org/extensions) · [22.1.6 tweak 소스](https://github.com/llvm/llvm-project/tree/llvmorg-22.1.6/clang-tools-extra/clangd/refactor/tweaks) 입니다.

### clangd · VS Code 가 제공(만들지 않음)

| ReSharper C++ · Visual Assist | clangd · VS Code |
| --- | --- |
| Go to File · Open File in Solution | VS Code 의 파일로 이동(`Ctrl+P`) |
| Go to Symbol · Find Symbol in Solution | 작업 영역 심볼(`Ctrl+T`, clangd 색인) |
| Go to File Member · List Methods in File · File Structure · VA Outline | 파일 심볼(`Ctrl+Shift+O`) · 개요 보기 · 이동 경로(breadcrumbs) |
| Go to Declaration · GoTo Implementation(이름 위에서) | 정의 · 선언으로 이동(이름 위에서 서로 건너간다) |
| Find Usages · Find References | 참조 찾기 |
| Go to Derived Symbols · Type hierarchy | 구현으로 이동 · 형식 계층 보기 |
| Open Corresponding File · Switch header/source(파일) | `clangd.switchheadersource` |
| Highlight References to Symbol Under Cursor · 짝 괄호 강조 | 문서 강조(커서가 있는 동안) · VS Code 의 괄호 짝 |
| Enhanced Syntax Coloring · Parameter Info · Quick Info · Smart Select | 의미 토큰 · 서명 도움말 · hover · 선택 넓히기 |
| Rename | rename |
| Extract method / Introduce variable | ExtractFunction / ExtractVariable |
| Move function definition(클래스 안 ↔ 밖 · 소스 파일) · Move Implementation to Source/Header File | DefineInline / DefineOutline |
| Generate case-stubs · Add Missing Case Statements | PopulateSwitch |
| Generate constructor | MemberwiseConstructor |
| Copy and move operations | SpecialMembers |
| Generate missing members(순수 가상) · Implement Interface | OverridePureVirtuals |
| Convert to scoped enum | ScopifyEnum |
| Introduce using directive / 제거 · Add Using Directive | AddUsing / RemoveUsingNamespace |
| Replace `auto` / `decltype` | ExpandDeducedType |
| Substitute macro call | ExpandMacro |
| Convert to raw string literal | RawStringLiteral |
| `if` 가지 바꾸기(조건은 그대로) / Flip operator arguments | SwapIfBranches / SwapBinaryOperands |
| 안 쓰는 `#include` 지우기 · 고르면서 넣는 `#include` | Include Cleaner · 코드 완성의 include 삽입 |
| 형식 정리 · Sort `#include` · Arrange cv-qualifiers · Format After Paste | clang-format · `editor.formatOnPaste` |
| 선언 여럿을 하나씩 나누기 | clang-tidy `readability-isolate-declaration` 수정 |
| 중괄호 추가, `override` 정리, const 멤버 함수, 기본 멤버 초기값, 중첩 namespace, typedef → using, 지정 초기화, 후행 반환 형식 | clang-tidy 수정(`.clang-tidy` 에서 해당 검사를 켠 경우) |
| Visualize class layout | hover 의 크기 · 오프셋(일부) |
| Sort Selected Lines · Multiple Clipboards · Navigate Back and Forward | VS Code 의 줄 정렬 · 클립보드 이력 · 뒤로 · 앞으로 |

### 이 확장이 하는 것

| ReSharper C++ · Visual Assist | 상태 |
| --- | --- |
| Navigate To · Go to Related Files · GoTo Related | 관련 위치로 이동(선언 · 정의 · 형식 정의 · 기반 함수 · 재정의 · 기반 · 파생 형식 · 짝 파일 · include) |
| Switch header/source(함수 안에서 선언 ↔ 정의) | 짝 선언 · 정의로 이동 |
| Go to Next / Previous Member · Move Scope · Go to Containing Declaration | 구현(함수 · 형식만 선다) |
| Highlight Usages in File | 사용처 강조 고정(읽기 · 쓰기 구분, 여섯 개까지) |
| Create Declaration | 선언 생성 |
| Add Forward Declaration | 전방 선언 추가 |
| Add Include | #include 추가(경로는 clangd 가 정한다) |
| VA Snippets · Surround With | 스니펫(선택한 글 감싸기 포함) |
| 빠진 멤버 초기화 · Initialize field from constructor parameter | 구현 |
| Sort member initializers by the order of initialization | 구현 |
| Change Signature | 구현. 템플릿 특수화와 연산자 호출 꼴(`a + b`)의 호출부는 목록으로만 보여 줍니다 |
| Generate definition(s) by declaration · Create Implementation | 구현(템플릿 제외) |
| Generate getters and setters · Encapsulate Field(접근자 만들기까지) | 구현 |
| 선언 · 정의 동기화 | 구현 |
| Generate overriding members · Implement Virtual Methods | 구현(clangd 코드 완성이 주는 목록을 여럿 골라 넣습니다) |
| Generate equality / relational / stream / hash / swap | 구현(템플릿 제외, 배열 멤버의 순서 비교 제외) |
| Generate code from usage · Create from Usage | 일부. 함수 · 멤버 함수 · 멤버 변수. 새 형식 · 변수는 인자 형식처럼 근거가 될 것이 없어 만들지 않습니다 |
| Safe Delete | 구현. 인자는 시그니처 변경으로 지웁니다 |
| Move to Folder | 구현(파일 하나, `-I` 를 읽지 않음) |
| Inline variable / function / typedef | 구현 |
| Introduce field / namespace alias / typedef | 구현 |
| Sort definitions by the order of declaration | 구현 |
| `= default` · `= delete` · pure 붙이기 | 구현 |
| `?:` ↔ `if`, 중첩 `if` 합치기, DeMorgan, 조건 부정, 선언 나누기 · 합치기 | 구현 |
| Create derived class, Google Mock 메서드, 문서 주석 생성 · Document Method | 구현 |

### 만들지 않은 것

| ReSharper C++ · Visual Assist | 까닭 |
| --- | --- |
| Encapsulate Field 의 사용처 바꾸기 | 필드를 처음부터 private 로 두는 코드에서는 바꿀 사용처가 클래스 안뿐이다. 접근자 생성으로 끝난다 |
| Convert Between Pointer and Instance · Simplify Instance Declaration | `.` ↔ `->` 와 함께 수명 · 소유가 바뀐다. 사용처를 고쳐도 뜻이 같은지 clangd 의 답으로 판정할 수 없다 |
| Rename Files · Move Selection to New File · Create File | 파일 자리와 빌드 목록은 프로젝트 규칙이 정한다(이 저장소는 `py -3 -m Scripts move-source`). 뼈대는 스니펫 `once` · `cls` |
| Convert an enum to a string | 열거자 이름은 리플렉션(`ENUM`)이 준다 |
| Introduce Using Enum · concept 관련 액션 · Convert to structured bindings | C++20 이거나 `auto` 를 좁게 쓰는 규칙과 어긋난다 |
| Inline Macro(모든 사용) | clangd 의 ExpandMacro 가 한 곳씩 펼친다. 매크로 본문 · 인자 안의 사용은 사람이 봐야 한다 |
| Replace explicit type with `auto` · Remove braces | 규칙이 `auto` 를 반복자 · 구조적 바인딩으로 제한하고 중괄호는 린트가 정한다 |
| VA Hashtags · To-do Explorer · 책갈피 · Source Links · 맞춤법 | C++ 분석이 필요 없고 전용 확장이 있다 |
| Postfix templates · Complete Statement · Rearrange Code · Acronyms · Shorthand | 입력 보조. 스니펫과 VS Code 의 줄 옮기기 · 다중 커서로 한다 |
| Address Resolver · PDB Explorer · VA Memory View · VA Step Filter | 디버거의 일이다 |

## 개발

```
npm ci
npm test            # 컴파일 + 단위 테스트 + 실제 clangd 테스트(clangd 가 없으면 건너뜀, CLANGD_PATH 로 지정)
npm run test:vscode # 설치된 VS Code 를 임시 프로필로 띄워 명령 · 편집 적용 확인(VSCODE_EXE)
npm run package     # clangd-assist-<판>.vsix
code --install-extension clangd-assist-0.3.0.vsix
```

`src/core/` 는 VS Code · clangd 를 모르는 함수, `src/features/` 는 `Host`(LSP 요청 + 문서 열기)만 아는 기능, `src/extension.ts` 는 VS Code 배선입니다.

명령은 `src/commands.ts` 의 표 한 곳에서 더하고 뺍니다(이름 · 제목 · 전구 조건 · 단축키 · 실행 · 이 문서의 표 한 줄). 스니펫은 `snippets/cpp.json` 한 곳입니다. `npm run compile` 이 그 둘에서 `package.json` 의 `contributes.commands` · `keybindings` · `snippets` 와 위 "쓰는 법" 의 표를 다시 만듭니다(`src/manifest.ts`). 만든 곳은 손으로 고치지 않습니다. 사용자에게 묻는 창은 `src/ui.ts` 의 `Ui` 를 거치므로 명령 흐름을 VS Code 없이 테스트합니다(`Tests/fakeUi.ts`).
