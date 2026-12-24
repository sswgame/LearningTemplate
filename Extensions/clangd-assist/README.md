# clangd Assist

clangd 에 없는 ReSharper C++ 의 편의 기능을 더하는 VS Code 확장입니다. C++ 를 직접 분석하지 않고 [vscode-clangd](https://github.com/clangd/vscode-clangd) 가 띄운 clangd 에 물어(`documentSymbol` · `references` · `implementation` · `definition` · `textDocument/ast` · `textDocument/symbolInfo`) 편집을 만듭니다.

## 쓰는 법

전구(코드 액션) 또는 명령 팔레트의 `clangd Assist:` 명령입니다.

| 명령 | 커서 자리 | 하는 일 |
| --- | --- | --- |
| 빠진 멤버 초기화 추가 | 클래스 이름 · 생성자 | 모든 생성자의 초기화 목록에 빠진 멤버를 선언 순서 자리에 넣습니다. 위임 생성자, `= default`, 헤더 기본값이 있는 멤버는 뺍니다. 이름 · 형식이 같은 생성자 인자가 있으면 그 값을, 복사 · 이동 생성자는 원본의 멤버를 넣습니다. 있던 항목의 순서는 바꾸지 않습니다 |
| 초기화 목록을 선언 순서로 정렬 | 클래스 이름 · 생성자 | 기반 클래스, 멤버 선언 순서로 정렬합니다 |
| 함수 시그니처 변경… | 선언 · 정의 · 호출 | 반환 형식, 인자 형식 · 이름, 인자 추가 · 삭제 · 순서를 바꾸고 선언 · 정의 · 오버라이드 · 호출부를 함께 고칩니다 |
| 정의 생성 | 선언 · 클래스 이름 | 정의가 없는 선언의 몸통을 짝 소스 파일에 만듭니다(없으면 헤더에 `inline`) |
| getter · setter 생성 | 멤버 · 클래스 이름 | public 구역에 만듭니다 |

자동으로 못 고치는 곳(함수 포인터, 델리게이트, 매크로, 암시 변환, 묶을 값이 없는 참조 멤버)은 목록으로 보여 주고 출력 창 `clangd Assist` 에 남깁니다.

## 알아 둘 것

- clangd 의 백그라운드 색인이 끝난 뒤에 쓰세요. 색인 중에는 다른 번역 단위의 호출부가 목록에서 빠집니다.
- clangd 가 참조를 잘라 주는 상한(기본 1000)에 닿으면 아무것도 바꾸지 않습니다. `clangd.arguments` 에 `--limit-references=0` 을 넣고 clangd 를 다시 시작하세요.
- 색인 중인지 이 확장은 알아채지 못합니다. 호출부가 빠져도 경고가 없습니다.
- 익명 union 의 멤버는 초기화를 넣지 않고 알려 줍니다.
- 인자 목록에 주석이 있으면 지우지 않으려고 멈춥니다(선언이면 전체, 호출이면 그 호출만).
- `std::make_unique` · `emplace` 처럼 전달만 하는 호출은 clangd 의 참조에 나오지 않습니다. 컴파일해서 확인하세요.
- 편집은 한 번에 적용하며 실행 취소 한 번으로 되돌립니다.
- 전처리 지시문이 섞인 초기화 목록, function-try-block, 템플릿 클래스의 정의 생성은 하지 않습니다.
- 인자를 `a<b, c>d` 처럼 공백 없이 쓴 비교 둘로 넘기는 호출은 템플릿 인자로 읽습니다.

## 설정

| 설정 | 기본값 | 뜻 |
| --- | --- | --- |
| `clangdAssist.initializerList.style` | `leadingComma` | `trailingComma` 는 뒤 쉼표 |
| `clangdAssist.initializerList.bracket` | `brace` | `paren` 은 `_x( 0 )` |
| `clangdAssist.initializerList.padInside` | `true` | 괄호 안 공백 |
| `clangdAssist.accessor.getterPrefix` · `setterPrefix` | `get` · `set` | 비우면 멤버 이름 그대로, `get_` 처럼 `_` 로 끝나면 snake_case |

들여쓰기는 편집기의 `editor.tabSize` · `editor.insertSpaces` 를 따릅니다.

## ReSharper C++ 와의 차이

기준은 ReSharper C++ 도움말의 [리팩터링](https://www.jetbrains.com/help/resharper/Refactorings_for_CPP.html) · [컨텍스트 액션](https://www.jetbrains.com/help/resharper/Reference__Options__Languages__CPP__Context_Actions.html) · [코드 생성](https://www.jetbrains.com/help/resharper/Code_Generation_in_CPP.html) 목록과 clangd 의 [기능](https://clangd.llvm.org/features) · [22.1.6 tweak 소스](https://github.com/llvm/llvm-project/tree/llvmorg-22.1.6/clang-tools-extra/clangd/refactor/tweaks) 입니다.

### clangd 가 이미 하는 것(만들지 않음)

| ReSharper | clangd |
| --- | --- |
| Rename | rename |
| Extract method / Introduce variable | ExtractFunction / ExtractVariable |
| Move function definition(클래스 안 ↔ 밖 · 소스 파일) | DefineInline / DefineOutline |
| Generate case-stubs | PopulateSwitch |
| Generate constructor | MemberwiseConstructor |
| Copy and move operations | SpecialMembers |
| Generate missing members(순수 가상) | OverridePureVirtuals |
| Convert to scoped enum | ScopifyEnum |
| Introduce using directive / 제거 | AddUsing / RemoveUsingNamespace |
| Replace `auto` / `decltype` | ExpandDeducedType |
| Substitute macro call | ExpandMacro |
| Convert to raw string literal | RawStringLiteral |
| Invert `if` / Flip operator arguments | SwapIfBranches / SwapBinaryOperands |
| `#include` 추가 · 안 쓰는 것 지우기 | include 삽입 · Include Cleaner |
| 형식 정리 | clang-format |
| 중괄호 추가, `override` 정리, const 멤버 함수, 기본 멤버 초기값, 중첩 namespace, typedef → using, 지정 초기화, 후행 반환 형식 | clang-tidy 수정(`.clang-tidy` 에서 해당 검사를 켠 경우) |
| Visualize class layout | hover 의 크기 · 오프셋(일부) |

### clangd 에 없는 것(이 확장의 대상)

| ReSharper | 상태 |
| --- | --- |
| 빠진 멤버 초기화 · Initialize field from constructor parameter | 구현 |
| Sort member initializers by the order of initialization | 구현 |
| Change Signature | 구현. 템플릿 특수화와 연산자 호출 꼴(`a + b`)의 호출부는 목록으로만 보여 줍니다 |
| Generate definition(s) by declaration | 구현(템플릿 제외) |
| Generate getters and setters | 구현 |
| 선언 · 정의 동기화 | 일부. 시그니처 변경으로 함께 고칩니다. 손으로 한쪽만 고친 뒤 맞추기는 미구현 |
| Generate overriding members(순수 아닌 가상) | 미구현 |
| Generate equality / relational / stream / hash / swap | 미구현 |
| Generate code from usage | 미구현 |
| Safe Delete, Move to Folder | 미구현 |
| Inline variable / function / typedef | 미구현 |
| Introduce field / namespace alias / typedef | 미구현 |
| Sort definitions by the order of declaration | 미구현 |
| `= default` · `= delete` · `pure` 붙이기 | 미구현 |
| `?:` ↔ `if`, 중첩 `if` 합치기, DeMorgan, 조건 부정, 선언 나누기 · 합치기 | 미구현 |
| Create derived class, Google Mock 메서드, 문서 주석 생성 | 미구현 |

## 개발

```
npm ci
npm test            # 컴파일 + 단위 테스트 + 실제 clangd 테스트(clangd 가 없으면 건너뜀, CLANGD_PATH 로 지정)
npm run package     # clangd-assist-<판>.vsix
code --install-extension clangd-assist-0.1.0.vsix
```

`src/core/` 는 글을 바꾸는 순수 함수, `src/features/` 는 `Host`(LSP 요청 + 문서 열기)만 아는 기능, `src/extension.ts` 는 VS Code 배선입니다.
