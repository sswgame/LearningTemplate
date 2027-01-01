# SW Engine Tools

이 저장소에서 코드 · 셰이더 · 에셋을 다룰 때 쓰는 VS Code 확장입니다. 기능은 다섯이고 서로 따로 켜고 끕니다.

| 기능 | 하는 일 | 끄는 설정 |
| --- | --- | --- |
| [Asset GUID](#asset-guid) | `guid:` 참조가 어느 에셋인지 그 자리에서 보입니다 | `assetGuid.enabled` |
| [clangd Assist](#clangd-assist) | clangd 에 없는 C++ 이동 · 리팩터링 · 코드 생성 | `clangdAssist.enabled` |
| [Comment Fold](#comment-fold) | 주석을 종류마다 접고 폅니다 | `commentFold.enabled` |
| [Launch Args](#launch-args) | 실행 인자를 목록에서 골라 디버그 · 실행에 넘깁니다 | `launchArgs.enabled` |
| [Shader Assist](#shader-assist) | HLSL 진단 · 이동 · 호버와 머티리얼 찾기 | `shaderAssist.enabled` |

기능의 코드는 처음 쓸 때 읽습니다. 설정의 이름 · 기본값 · 설명은 VS Code 설정 화면에서 `@ext:sw-engine.engine-tools` 로 봅니다.

## 설치

Node.js(npm)가 있어야 합니다. 저장소 루트에서 돌린 뒤 VS Code 창을 다시 읽습니다(`Developer: Reload Window`).

```bash
py -3 -m Scripts vscode-extension install
```

합치기 전의 확장 다섯(`sw-engine.asset-guid` 등)이 깔려 있으면 먼저 지웁니다. `package` 는 설치하지 않고 `Tools/vscode-extension/dist/engine-tools-<판>.vsix` 만 씁니다.

## 개발

```bash
py -3 -m Scripts vscode-extension test                 # 컴파일 + 단위 테스트
py -3 -m Scripts vscode-extension test --clangd        # + 실제 clangd 를 띄우는 테스트(clangd 가 없으면 진다, CLANGD_PATH 로 지정)
py -3 -m Scripts vscode-extension test --integration   # + 격리된 VS Code 창에서 기능마다 확인
```

- **기능 하나**는 `Tools/vscode-extension/Source/Features.ts` 의 한 줄과 그 폴더(`Source/<기능>/`)입니다. 활성화 조건과 `<앞말>.enabled` 설정은 그 줄에서 나옵니다.
- **명령 하나**는 `Source/<기능>/Commands.ts` 의 한 줄입니다(이름 · 제목 · 단축키 · 메뉴 · 실행 · 이 문서의 표 한 줄). 스니펫은 `Snippets/Cpp.json` 한 곳입니다.
- `npm run compile` 이 그 표에서 `package.json` 의 `activationEvents` · `contributes` 와 이 문서의 표를 다시 만듭니다(`Tools/vscode-extension/Source/Manifest.ts`). 만든 곳은 손으로 고치지 않습니다.
- **설정 하나**는 `package.json` 의 `contributes.configuration` 에 더합니다(`enabled` 는 만들어 넣습니다). 기본값은 코드에 다시 적지 않습니다.
- 둘 이상의 기능이 쓰는 것은 `Tools/vscode-extension/Source/Common/` 에 둡니다. VS Code 를 모르는 코드(명령 표 · 글 처리 · 색인)는 `vscode` 를 형식으로만 가져와 Node 에서 바로 테스트합니다.
- 통합 테스트는 기능마다 창 하나입니다(`Tests/Integration/<기능>Cases.ts`). 함께 띄울 확장은 `Tests/Integration/RequiredExtensions.json` 에 적고 `~/.vscode/extensions` 에 있어야 합니다.

## Asset GUID

리소스 참조 `guid:<32자>` 가 어느 에셋인지 그 자리에서 보여 주는 VS Code 확장입니다.

### 쓰는 법

| 무엇 | 어디 | 하는 일 |
| --- | --- | --- |
| 호버 | `guid:…` 위 | 도메인과 상대 경로를 보입니다. 경로를 누르면 파일이 열립니다. 임포트 산출물은 원본 경로도 보입니다 |
| 정의로 이동 | `guid:…` 에서 `F12` · `Ctrl+클릭` | 그 파일을 엽니다 |
| 줄 끝 글 | `guid:…` 가 있는 줄 | `engine/ui/a.ui.xml` 처럼 도메인부터 적은 경로를 흐린 글로 보입니다. 참조가 여럿이면 `\|` 로 나눕니다 |

- 어느 `.meta` 에도 없는 GUID 는 `모르는 GUID`입니다. 비슷한 것을 추측하지 않습니다.
- 여러 에셋이 같은 GUID 를 쓰면 모두 보입니다(줄 끝 글은 `=` 로 잇습니다).
- 산출물 표에는 있는데 파일이 아직 없으면 `디스크에 없음` 로 적고 링크를 걸지 않습니다.

<!-- Asset GUID 명령 표: Source/AssetGuid/Commands.ts 에서 만든다(npm run compile) -->
| 명령 | 하는 일 |
| --- | --- |
| GUID · 경로로 에셋 찾기 | 고르면 에셋을 열고, 줄의 단추는 `guid:` 참조를 복사합니다 |
<!-- Asset GUID 명령 표 끝 -->

줄 끝 글(`assetGuid.showPaths`)은 언어별로 끌 수 있습니다(`"[json]": { "assetGuid.showPaths": false }`).

### 색인

- 읽는 것은 에셋 곁의 `<파일>.meta` 와, 임포트 원본 `.meta` 의 `_listOutput` 줄(산출물의 결정적 id)입니다. 도메인과 콘텐츠 뿌리는 `Config/Build/ContentFolders.json`, 산출물 자리는 `Config/Dev/AssetIdentity.json` 에서 읽습니다. 색인은 작업 폴더마다 하나이고 Shader Assist 와 함께 씁니다. 규칙의 정본은 `Scripts/common/content_layout.py` 와 `Scripts/assets/asset_guid.py` 입니다.
- 작업 폴더에 `ContentFolders.json` 이 있을 때만 켜지고, `guid:` 가 있는 파일이나 검색 명령을 처음 열 때 읽습니다. 그 뒤에는 바뀐 `.meta` 만 다시 읽습니다.
- 색인한 GUID 수 · 중복 수 · 읽지 못한 `.meta` 는 출력 창 `Asset GUID` 에 나옵니다.

### 알려진 한계

- 작업 폴더 밖의 파일과 diff 의 옛 쪽(`git:` 문서)에서는 동작하지 않습니다.
- `redirects.xml` 의 정체성 대체 줄(`asset-ids --redirect`)은 따라가지 않아 합쳐서 지운 GUID 는 `모르는 GUID` 로 보입니다. 지금 저장소에는 이 표가 없습니다.
- 표에 줄이 없는 산출물은 모르는 GUID 입니다. 임포트가 표를 쓰면 풀립니다.
- VS Code 창이 막 떠 파일 감시가 시작되기 전에 바뀐 `.meta` 는 놓칠 수 있습니다. 창을 다시 읽으면 됩니다.

## clangd Assist

ReSharper C++ · Visual Assist 가 주는 편의 기능 가운데 clangd 와 VS Code 에 없는 것(이동 · 사용처 강조 · 리팩터링 · 코드 생성)을 더합니다. C++ 를 직접 분석하지 않고 [vscode-clangd](https://github.com/clangd/vscode-clangd) 가 띄운 clangd 에 물어(`documentSymbol` · `references` · `implementation` · `definition` · `declaration` · `typeDefinition` · `typeHierarchy` · `documentHighlight` · `documentLink` · `completion` · `textDocument/ast` · `textDocument/symbolInfo` · `textDocument/switchSourceHeader`) 이동할 곳과 편집을 만듭니다.

### 쓰는 법

전구(코드 액션), 명령 팔레트의 `clangd Assist:` 명령, 단축키입니다. 단축키는 C · C++ 편집기에서만 걸리고 VS Code 기본 키와 겹치지 않습니다(사용자 키 설정이 앞섭니다).

<!-- clangd Assist 명령 표: Source/ClangdAssist/Commands.ts 에서 만든다(npm run compile) -->
#### 이동

| 명령 | 단축키 | 커서 자리 | 하는 일 |
| --- | --- | --- | --- |
| 짝 선언 · 정의로 이동 | `alt+g` | 함수 안 어디든 · 그 밖 | 그 함수의 선언 ↔ 정의로 갑니다(이름 위가 아니어도). 짝이 없거나 함수 밖이면 짝 파일(헤더 ↔ 소스)을 엽니다 |
| 관련 위치로 이동… | `shift+alt+g` | 심볼 · 함수 · 클래스 안 | 선언 · 정의 · 형식 정의 · 기반 함수 · 재정의 · 기반 형식 · 파생 형식 · 짝 파일 · include 한 파일을 한 목록에서 고릅니다 |
| 다음 함수 · 형식으로 이동 / 이전 함수 · 형식으로 이동 | `ctrl+alt+pagedown` · `ctrl+alt+pageup` | 어디든 | 파일의 다음 · 이전 함수 · 형식 이름으로 갑니다(필드 · 변수는 건너뜁니다). 함수 안에서 이전은 그 함수의 이름입니다 |
| 감싸는 선언으로 이동 | `ctrl+alt+home` | 함수 · 클래스 · namespace 안 | 커서를 감싸는 가장 안쪽 함수 · 형식 · namespace 의 이름으로 갑니다. 이미 이름 위면 한 겹 바깥으로 |

#### 보기

| 명령 | 단축키 | 커서 자리 | 하는 일 |
| --- | --- | --- | --- |
| 사용처 강조 고정 · 해제 | `ctrl+shift+f7` | 심볼 | 커서의 심볼을 이 파일에서 쓰는 곳을 색으로 고정합니다(값을 쓰는 곳은 테두리). 커서를 옮겨도 남고, 색을 달리해 여섯 개까지 함께 둡니다. 고정한 심볼 위에서 다시 부르면 풉니다. 글을 고치면 따라 옮기고 다시 맞춥니다 |
| 고정한 강조 모두 지우기 |  | 어디든 | 이 파일에 고정한 강조를 모두 지웁니다 |

#### 고치기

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

#### 만들기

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
| 문서 주석 생성 | 함수 | 블록 문서 주석 뼈대(`@brief` · `@param` · `@return`). 인자 · 반환이 없으면 한 줄 |
| 사용에서 선언 생성 | 선언 없는 호출 · 멤버 | 자유 함수 선언, 객체의 클래스에 멤버 함수 · 멤버 변수 선언 |
<!-- clangd Assist 명령 표 끝 -->

### 스니펫

이 저장소 서식(Allman 중괄호 · 괄호 안 공백 · 제어문 뒤 공백)으로 쓴 스니펫입니다. 앞말을 치고 고르거나, 글을 선택한 뒤 명령 팔레트의 `Snippets: Surround with Snippet...` 에서 감싸는 것을 고릅니다. 들여쓰기는 편집기 설정을 따릅니다.

<!-- 스니펫 표: Snippets/Cpp.json 에서 만든다(npm run compile) -->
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

### 고치지 않는 곳

자동으로 못 고치는 곳(함수 포인터, 델리게이트, 매크로, 암시 변환, 묶을 값이 없는 참조 멤버)은 목록으로 보여 주고 출력 창 `clangd Assist` 에 남깁니다. 뜻이 바뀔 수 있으면 아무것도 바꾸지 않고 까닭을 알립니다.

- 변수 인라인: 초기값에 호출 · 대입이 있음, 값을 바꾸거나 주소 · 참조로 넘김, 람다 캡처, 초기값이 읽는 것이 사이에서 바뀔 수 있음, `static`. 산술 · 포인터 형식이 달라지면 `static_cast` 를 넣고 그 밖의 형식은 거절합니다.
- 함수 인라인: 본문이 `return 식;` 이나 식 하나가 아닌 것, 가상 · 템플릿 · 재귀. 두 번 평가되거나 순서가 바뀔 수 있는 인자가 있는 호출은 남깁니다.
- 별칭 인라인: 함수 · 배열 · 템플릿 별칭, `const` 를 붙인 포인터 별칭, 한 문장에 여러 변수를 선언한 곳.
- `= default`: 특수 멤버이고 본문 · 초기화 목록이 빈 것만. 순수 가상 소멸자는 클래스 밖 정의가 있어야 합니다.
- 인라인한 글이 쓰는 곳의 같은 이름(지역 · 인자)을 가리키게 되면, 선언이 `if` · `for` 문 안에 있으면, 호출 · 사용이 하나도 없으면 인라인하지 않습니다.
- 멤버 만들기: 중괄호 없는 `if` 가지 · `case` · 반복 안의 식은 옮기지 않습니다.
- 안전 삭제: 초기값이 실행되면 효과가 있을 수 있는 변수(잠금 · 호출)는 지우지 않습니다.

### 알아 둘 것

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
- 들여쓰기는 편집기의 `editor.tabSize` · `editor.insertSpaces` 를 따릅니다.

### ReSharper C++ · Visual Assist 와의 차이

기준은 ReSharper C++ 도움말의 [이동과 검색](https://www.jetbrains.com/help/resharper/Navigation_in_CPP.html) · [코딩 보조](https://www.jetbrains.com/help/resharper/Coding_Assistance_in_CPP.html) · [리팩터링](https://www.jetbrains.com/help/resharper/Refactorings_for_CPP.html) · [컨텍스트 액션](https://www.jetbrains.com/help/resharper/Reference__Options__Languages__CPP__Context_Actions.html) · [코드 생성](https://www.jetbrains.com/help/resharper/Code_Generation_in_CPP.html), Visual Assist 의 [기능 목록](https://www.wholetomato.com/features), clangd 의 [기능](https://clangd.llvm.org/features) · [확장 요청](https://clangd.llvm.org/extensions) · [22.1.6 tweak 소스](https://github.com/llvm/llvm-project/tree/llvmorg-22.1.6/clang-tools-extra/clangd/refactor/tweaks) 입니다.

#### clangd · VS Code 가 제공(만들지 않음)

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

#### 이 확장이 하는 것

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
| Create derived class, 문서 주석 생성 · Document Method | 구현 |

#### 만들지 않은 것

| ReSharper C++ · Visual Assist | 까닭 |
| --- | --- |
| Google Mock 메서드 | 이 저장소는 Google Mock 을 쓰지 않는다 |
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

## Comment Fold

C · C++ · HLSL 파일(`.h` · `.hpp` · `.inl` · `.cpp` · `.c` · `.cc` · `.hlsl` · `.hlsli`)의 주석을 토글 한 번으로 접고 펼칩니다. 전부를 한 번에, 또는 종류(파일 머리 · 문서 주석 · 그 밖의 주석)마다 따로 접습니다.

내장 `Fold All Block Comments` 와 견주어 더하는 것은 종류별 접기, 접기와 펴기를 오가는 한 단축키, 파일마다의 상태 기억, HLSL 입니다. JetBrains IDE 의 "처음 열 때 접을 것"(파일 머리 · 문서 주석)처럼 접을 종류를 고릅니다.

### 쓰는 법

<!-- Comment Fold 명령 표: Source/CommentFold/Commands.ts 에서 만든다(npm run compile) -->
| 명령 | 단축키 | 하는 일 |
| --- | --- | --- |
| 주석 접기 · 펴기 | `ctrl+k ctrl+shift+/` | 설정 `commentFold.types` 의 종류를 접거나 폅니다 |
| 파일 머리 주석 접기 · 펴기 |  | 첫 코드 줄 앞의 주석과 `@file` 이 든 주석만 |
| 문서 주석 접기 · 펴기 |  | `///` · `//!` 줄 묶음과 `/** */` · `/*! */` 만 |
| 그 밖의 주석 접기 · 펴기 |  | `//` 줄 묶음과 `/* */` 만 |
<!-- Comment Fold 명령 표 끝 -->

편집기 제목 막대의 접기 아이콘과 상태 표시줄의 `주석` 도 `주석 접기 · 펴기` 를 부릅니다(macOS 단축키는 `cmd+k cmd+shift+/`).

토글은 대상 종류 가운데 하나라도 접혀 있으면 모두 펴고, 모두 펴져 있을 때만 접습니다(섞여 있으면 편다). 채팅 · 디버그 콘솔에 포커스가 있어도 활성 편집기에 하고, 포커스를 그 편집기로 옮깁니다.
상태 표시줄 단추는 지금 상태를 보입니다: 펴짐 `$(unfold) 주석`, 토글 대상이 모두 접힘 `$(fold) 주석`, 일부만 접힘 `$(fold) 주석: 문서 · 그 밖`.
코드 블록의 접힘 상태는 건드리지 않습니다 — 주석 범위의 시작 줄에만 VS Code 의 `editor.fold` / `editor.unfold` 를 겁니다.

C/C++(`ms-vscode.cpptools`, `C_Cpp.codeFolding` 켜짐) · clangd 확장이 없는 편집기와 HLSL 파일에서는 VS Code 와 같은 규칙의 들여쓰기 코드 범위(`#pragma region` 포함)도 함께 냅니다(접기 범위 제공자를 등록하면 VS Code 가 들여쓰기 접기를 끄기 때문입니다).

### 접는 단위

범위 하나는 다음 가운데 하나입니다.

- `/* … */` · `/** … */` 블록 주석 하나.
- 이어진 `//` 줄 묶음. 빈 줄 · 코드 · 블록 주석에서 끊기고, 문서 주석(`///` · `//!`)과 보통 주석(`//`)이 바뀌는 곳에서도 끊깁니다.
- 줄 끝 주석(앞에 코드가 있는 주석)은 접지 않습니다.
- 끝 줄에 코드가 이어지면(`*/ int x;`) 그 줄은 숨기지 않습니다.

범위마다 종류가 하나 붙습니다.

| 종류 | 설정 값 | 무엇 |
| --- | --- | --- |
| 파일 머리 | `header` | 첫 코드 줄 앞의 주석(`#pragma once` 는 코드로 치지 않음)과 `@file` · `\file` 태그가 든 주석. 문서 주석 꼴이어도 파일 머리입니다 |
| 문서 주석 | `doc` | `///` · `//!` 줄 묶음과 `/** */` · `/*! */` 블록(`////` · `/**/` 는 아님 — Doxygen 규칙) |
| 그 밖의 주석 | `plain` | `//` 줄 묶음과 `/* */` 블록 |

문자열 · 문자 리터럴 · 원시 문자열(`R"(...)"`) 안의 `//` · `/*` 는 주석이 아닙니다. 자릿수 구분자(`1'000`)와 줄 잇기(`\`)도 가립니다.

### 상태 기억

- 파일마다 어느 종류를 접었는지 기억해, 다시 열면 그대로 접습니다. 작업 영역 저장소에 두므로 창을 다시 열어도 남습니다(설정 `commentFold.rememberState`. 가장 최근에 토글한 파일부터 `FoldState.ts` 의 `kMaxRememberedFileCount` 개까지).
- "모두 폈다" 도 기억입니다. `foldOnOpen` 으로 접혀 열린 파일을 편 뒤에는 그 파일이 펴진 채로 열립니다.
- 기억이 없는 파일은 `foldOnOpen` 을 따릅니다. 그렇게 저절로 접힌 것은 기억하지 않으므로 `types` · `foldOnOpen` 을 바꾸면 다음에 열 때 바로 듣습니다. 제목 없는 문서는 기억하지 않습니다.
- VS Code 는 "이 범위가 접혀 있는가" 를 알려 주지 않습니다. 그래서 확장이 접고 편 것을 기억하되, 편집기에 보이는 줄로 그 기억을 바로잡습니다 — 한 종류에서 화면에 있는 주석이 모두 펴져 있으면 "펴짐", 모두 접혀 있으면 "접힘" 입니다. `Unfold All` 로 밖에서 편 뒤의 토글이 헛돌지 않고 바로 접습니다.

설정은 모두 언어별로 덮어쓸 수 있습니다(`"[hlsl]": { "commentFold.foldOnOpen": true }`).

### 알려진 한계

- `editor.foldingStrategy` 가 `indentation` 이면 VS Code 가 접기 제공자를 쓰지 않아 접히지 않습니다(기본 `auto`).
- 다른 확장(C/C++ · clangd)의 접기 범위가 이 확장의 주석 범위와 엇갈리면 VS Code 가 한쪽을 버립니다. 같은 줄에서 시작하는 남의 주석 범위가 이기면 그 범위가 접힙니다.
- 파일 하나의 접기 범위가 `editor.foldingMaximumRegions`(기본 5000)를 넘으면 넘친 범위는 접히지 않습니다.
- 밖에서(`Unfold All` · 손으로) 접고 편 것은 화면에 보이는 주석으로만 알아챕니다. 화면 밖에서만 바뀌었거나 한 종류가 화면에서 반쯤 접혀 있으면 기억한 상태를 그대로 씁니다.
- `#include <a//b>` 같은 헤더 이름 안의 `//` 는 주석으로 봅니다.
- clangd 확장이 깔려 있으면 코드 범위는 clangd 에 맡깁니다. clangd 가 범위를 내지 못하는 문서(제목 없는 문서, 서버가 뜨지 않은 때)는 주석만 접힙니다.
- HLSL 의 다른 확장이 코드 범위를 내면 이 확장의 들여쓰기 범위와 겹칠 수 있습니다(같은 줄에서 시작하면 VS Code 가 하나만 남깁니다).

## Launch Args

실행 인자를 손으로 적는 대신 고릅니다. 소스에 정의된 전역 변수(`-gv_*`)와 명령줄 인자를 목록으로 보이고, 고른 것을 CMake Tools 디버그 · 실행과 `launch.json` 구성(F5)에 넘깁니다. 디버그와 실행은 CMake Tools 와 디버거가 하고, 이 기능은 "어떤 인자로 띄울지" 를 `cmake.debugConfig` 에 씁니다.

코드는 특정 프로젝트를 모릅니다. 소스에서 무엇을 읽을지는 프로필(JSON) 하나가 정합니다(이 저장소: `"launchArgs.catalog": "Tools/vscode-extension/Profiles/SwEngine.json"`). 프로필이 없어도 사용자 인자 · 환경 변수 · 프리셋 · 실행 · 디버그는 됩니다.

### 쓰는 법

활동 막대의 **Launch Args** 에서 체크하고 값을 고칩니다. **체크된 항목만 명령줄에 넘어갑니다** — 값을 고치면 자동으로 체크되고, 체크를 풀면 값은 기억한 채 빠집니다. 상태 표시줄의 `인자 3` 은 지금 넘기는 수이고 누르면 패널이 열립니다.

명령은 모두 명령 팔레트(`Launch Args: …`)와 뷰 제목 줄 · 메뉴에 있습니다.

<!-- Launch Args 명령 표: Source/LaunchArgs/Commands.ts 에서 만든다(npm run compile) -->
| 명령 | 하는 일 |
| --- | --- |
| 소스 다시 읽기 | 프로필과 소스를 캐시 없이 처음부터 다시 읽습니다 |
| 명령줄 복사 | 지금 명령줄을 셸에 붙여 넣을 수 있는 한 줄로 복사합니다 |
| 셸 없이 실행 | CMake Tools 의 실행 대상을 고른 인자로 띄웁니다 |
| CMake Tools 로 디버그 | 설정 쓰기를 끝낸 뒤 CMake Tools 디버그를 시작합니다 |
| 인자 더하기 · 바꾸기… | 이름 · 설명으로 찾아 켜거나 값을 바꿉니다 |
| 값을 작업 폴더의 파일에서 고르기… | 프로필 `value_sources` 의 항목 값을 파일 목록에서 고릅니다 |
| 프리셋 불러오기… | 내 프리셋이나 공유 프리셋(프로필 `presets`)으로 바꿉니다 |
| 지금 인자를 프리셋으로 저장… | 같은 이름은 덮어씁니다 |
| 프리셋 지우기… | 내 프리셋을 확인을 받고 지웁니다 |
| 모든 인자 끄기 | 값은 기억합니다 |
| 저장한 상태 지우기(값 · 프리셋 · 최근 값) | 상태 파일을 지웁니다. 지금 켜진 것은 그대로입니다 |
<!-- Launch Args 명령 표 끝 -->

`인자 더하기 · 바꾸기…` 는 배타 묶음 · 인자 · 전역 변수 전체를 한 목록에서 찾습니다. 켜진 것이 먼저 뜨고, 플래그는 고르면 켜지고 다시 고르면 꺼지며, 값 항목은 값 고르기로 이어집니다. Esc 까지 되풀이합니다.

#### 값 고르기

값 고르기 목록은 지금 값, 최근 값, 후보, 기본값 순이고 켜진 항목은 끝에 "명령줄에서 빼기" 가 붙습니다. 후보는 열거자(enum) · `true`/`false` · 값 출처의 파일입니다. 목록에 없는 값은 그 자리에서 쳐서 넣습니다(값 종류로 검사). 파일과 열거자는 친 글로 거른 후보가 먼저이고 친 값은 끝 줄("입력한 값 쓰기")이며, 숫자 · 글은 친 값이 첫 줄입니다.

- **값 출처**: 프로필 `value_sources` 가 "이 인자 · 전역 변수의 값은 이 glob 의 파일" 과 경로를 값으로 바꾸는 규칙(`strip_prefix` · `prefix`)을 적습니다. `separator` 가 있으면 여럿을 골라 그 글로 이어 넘깁니다. 이 저장소는 `-scenario`(`Content/game/hub/dev/automation/**/*.scenario.xml` → `dev/game/automation/…`, 엔진 · 에디터도 한 줄씩, 쉼표로 여럿)와 씬 변수(`-gv_firstScene` · `-gv_editorStartupScene` · `-gv_stressTestSceneLoadPath`)를 적어 두었습니다.
- **최근 값**: 실행 · 디버그를 시작할 때 넘어간 값을 항목마다 기억합니다(치는 도중의 값과 true/false · 열거자는 적지 않음). 글 칸의 제안 목록과 값 고르기의 "최근" 줄로 나옵니다. 이 확장의 인자를 받지 않은 디버그 세션은 적지 않고, CMake Tools 의 ▷(디버그 없이 실행)은 확장을 거치지 않아 적히지 않습니다.

#### 프리셋

- **내 프리셋**: 지금 고른 것 전체(체크 · 값 · 사용자 인자 · 환경 변수)를 이름 붙여 둡니다. PC 마다 따로입니다.
- **공유 프리셋**: 프로필 `presets` 에 이름 · 설명 · 명령줄 글(`arguments`) · 환경 변수를 적으면 저장소와 함께 갑니다. 목록에 "공유" 로 뜨고 뷰에서는 불러오기만 됩니다. 불러오면 지금 체크를 모두 풀고(값 · 사용자 인자 · 환경 변수는 남음) 그 명령줄을 읽어 들입니다. 카탈로그가 모르는 글은 사용자 인자가 됩니다.

#### `launch.json` 구성에서 쓰기

구성에 `"launchArgs": "replace"`(구성의 `args` 대신 패널의 인자) 나 `"append"`(구성의 `args` 뒤에)를 적으면 F5 순간 패널의 인자와 환경 변수가 들어갑니다. 그 칸이 없는 구성은 건드리지 않습니다. CodeLLDB(`lldb`) · MS C++ 디버거(`cppdbg` · `cppvsdbg`)에서 같습니다. CMake Tools 디버그를 CodeLLDB 로 띄울 때(`"cmake.debugConfig": { "type": "lldb" }`)는 환경 변수를 CodeLLDB 모양(`env`)으로 옮깁니다.

### 저장되는 곳

| 무엇 | 어디 |
| --- | --- |
| 체크된 인자 · 환경 변수 | `.vscode/settings.json` 의 `cmake.debugConfig`(주석 · 다른 키는 그대로, 넘길 것이 없으면 칸을 지움). 밖에서 고치면 화면이 따라갑니다 |
| 꺼 둔 값 · 사용자 인자 · 내 프리셋 · 최근 값 | `.vscode/launchArgs.json`(PC 마다 따로) |
| 소스 스캔 결과 캐시 | VS Code 의 작업 영역 저장 폴더(저장소 밖). 고친 시각 · 크기가 그대로인 파일은 다시 읽지 않습니다. 프로필의 스캔 칸이나 확장 판이 바뀌면 버리고, 확장을 소스에서 돌리며 스캔 논리를 고친 때는 `소스 다시 읽기` 로 버립니다 |

### 프로필

설정 `launchArgs.catalog` 에 프로필 객체나 작업 폴더 기준 JSON 경로를 적습니다. 칸의 정의는 [`Profiles/ProfileSchema.json`](Profiles/ProfileSchema.json) 이고(프로필 첫 줄에 `"$schema"` 로 걸면 편집기가 검사하고, 확장도 같은 스키마로 검사해 틀린 칸을 패널의 알림 띠에 보인다), 예는 [`Profiles/SwEngine.json`](Profiles/SwEngine.json)(이 저장소)과 [`Tests/Integration/Fixture/profile.json`](Tests/Integration/Fixture/profile.json)(매크로 이름 · 인자 순서 · `--` 접두사가 다른 작은 프로젝트)입니다.

- `global_variable` — 변수를 정의하는 매크로(`macros`, `tag` 로 분류)와 소스 glob, 타입 → 값 종류(`type_map`). 표에 없는 타입은 같은 이름의 `enum class` 를 찾습니다. 이름공간 안에서 앞머리를 떼고 적은 타입(`GlobalString` = `sw::GlobalString`)도 맞습니다.
- `argument` — 인자를 등록하는 매크로와 파일, 견본 값이 글 인자인 형식(`string_types`), 하나만 고르는 묶음(`exclusive_groups`).
- `command_line` — 접두사와 구분자. `value_sources` · `presets` 는 위 "값 고르기" · "프리셋".
- `module` · `status` · `rules` — 모듈 묶음 이름, 머리글에 보일 CMake 캐시 값, 지금 빌드에서 쓸 수 없는 변수의 알림.

프로필에 칸을 더할 때는 `Profiles/ProfileSchema.json` 에 올리고 `Tools/vscode-extension/Source/LaunchArgs/CatalogProfile.ts` 의 `normalizeProfile` 에서 읽습니다. 스키마에 없는 키를 쓴 프로필은 "모르는 키" 로 알립니다.

매크로 · 인자 표 · 캐시 규칙을 바꾸면 프로필도 고칩니다. 단위 테스트가 이 저장소의 소스를 `SwEngine.json` 으로 읽어 매크로 호출 수 · 값 출처 · 공유 프리셋을 대조합니다.

### 주의

- 체크된 인자는 git 이 추적하는 `.vscode/settings.json` 에 쓰입니다. 커밋 전에 **모두 빼기** 를 누르거나 그 줄을 빼고 커밋합니다.
- 점(`.`)이 든 인자는 CMake Tools 상태 표시줄의 ▷ 로 띄우지 않습니다 — Windows PowerShell 이 `-gv_screenshot=out.ppm` 을 둘로 쪼갭니다. 패널의 **실행 (셸 없이)** 과 **CMake Tools 로 디버그** 는 셸을 거치지 않습니다.
- 목록이 비면 `launchArgs.catalog` 가 프로필을 가리키는지 보고, 출력 창의 **Launch Args** 채널에서 읽지 못한 항목과 이유를 봅니다.

## Shader Assist

이 저장소의 HLSL 작성을 돕습니다. 색칠 · 치는 동안의 진단 · 자동 완성 · 꺼진 `#if` 구역 흐리게 하기는 HLSL 언어 서버 확장 `antaalt.shader-validator`(MIT, DXC)가 맡고, 이 기능은 그 서버에 쿠커의 include 폴더 · define · 변형을 넘깁니다.

### 쓰는 법

| 무엇 | 언제 | 하는 일 |
| --- | --- | --- |
| 진단 | `.hlsl` · `.hlsli` 를 저장할 때 | 쿠커와 같은 인자로 컴파일해 오류 · 경고를 그 파일 · 줄에 표시합니다. `.hlsli` 는 그것을 include 하는 셰이더를 컴파일합니다 |
| 정의로 이동 · 호버 | `#include` 경로, 매크로 · 함수 이름에서 `F12` · `Ctrl+클릭` | 그 파일이나 정의로 갑니다. 호버는 선언과 바로 위 주석을 보입니다 |
| 매크로를 켜는 머티리얼 | `#if` 에 쓰거나 머티리얼이 켜는 매크로 위의 호버 | 켠 머티리얼 수(직접 · 물려받음)와 목록을 여는 `목록 보기` 링크를 보입니다. 머티리얼이 정하지 않으면 정하는 곳(파일:줄)을 보입니다 |
| 자동 완성 | `SW_GPU` 를 칠 때 | 메시지 매크로의 조각을 넣습니다. 헤더의 "쓰는 법" 에 적힌 매크로가 대상이고, `SW_GPU_CHECKS_BEGIN` 은 `END` 까지 넣습니다 |

<!-- Shader Assist 명령 표: Source/ShaderAssist/Commands.ts 에서 만든다(npm run compile) -->
| 명령 | 하는 일 |
| --- | --- |
| 매크로나 스위치를 켜는 머티리얼 찾기 | 고른 이름을 켜는 머티리얼과, 머티리얼 밖에서 정하는 곳을 보입니다 |
| 셰이더 서버 설정 쓰기 | 쿠커의 컴파일 계획에서 shader-validator 의 덮어쓰기 설정과 변형 목록을 쓰고 서버를 다시 띄웁니다 |
| 출력 보기 | 마지막 검사의 출력을 보입니다 |
<!-- Shader Assist 명령 표 끝 -->

설정 파일이 아직 없으면 `셰이더 서버 설정 쓰기` 는 셰이더를 처음 열 때 한 번 저절로 돕니다.

머티리얼 목록은 이렇게 나뉩니다.

| 묶음 | 뜻 |
| --- | --- |
| `직접 켬` | 그 `.material` 이 값을 적었습니다 |
| `상속으로 켬` | 부모(`_base`)가 적은 값입니다. 줄 아래에 부모의 파일:줄이 있습니다 |
| `엔진 기본값` | 부모까지 아무도 적지 않아 엔진 기본값이 갑니다 |
| `선언했지만 꺼짐` | 스위치나 멀티 컴파일 선택지로 선언했지만 꺼져 있습니다. 켠 수에 넣지 않습니다. `런타임 스위치` 면 켬 · 끔을 모두 쿠킹해 인스턴스가 켤 수 있습니다 |
| `머티리얼 밖에서 정하는 곳` | 켠 머티리얼이 없는 이름을 정하는 곳입니다: 렌더 파이프라인 XML 의 `_listPermutation`, C++ 의 define, 셰이더의 `#define` |

상태 표시줄 왼쪽의 `셰이더` 가 마지막 검사의 결과입니다. 누르면 출력 창 `Shader Assist` 가 열립니다.

| 표시 | 뜻 |
| --- | --- |
| `✓ 셰이더` | 저장한 셰이더가 컴파일됩니다 |
| `셰이더: 3` | 지금까지 검사한 셰이더에 문제가 3 개 있습니다 |
| `셰이더: 쿠킹 안 함` | 어느 쿠킹 요청도 이 파일을 쓰지 않아 컴파일하지 않았습니다 |
| `셰이더: 검사 못 함` | 검사하지 못했습니다. 까닭은 알림과 풍선 도움말에 있습니다 |

### 언어 서버(shader-validator)

서버 확장은 직접 설치합니다(작업 폴더의 권장 확장 목록에 있습니다). 없어도 이 확장의 나머지는 그대로 돕니다.

| 파일 | 내용 |
| --- | --- |
| `build/ShaderServer/config.json` | 모든 파일에 드는 것: include 뿌리, 엔진 define, 형식 define, 스테이지마다의 매크로, 셰이더 모델. 자리는 `.vscode/settings.json` 의 `shader-validator.configOverride` 가 정합니다 |
| `build/ShaderServer/variants.json` | 진입점 셰이더마다의 변형(진입점 · 스테이지 · 쿠킹 요청의 define). 서버 확장 옆막대의 `variants` 창에 뜨고, 하나를 체크하면 그 진입점과 define 으로 봅니다 |

- 서버는 DXC 하나로 보므로 계획의 첫 DXC 형식(지금 `dx12`)의 인자를 씁니다. `DX11` · `OPENGL` · `WEBGPU` 갈래는 꺼진 구역으로 보이고 진단되지 않습니다. 그 갈래와 FXC · Tint 는 저장할 때 진단이 봅니다.
- 변형은 진입점마다 define 하나하나가 한 번은 들게 고른 것입니다(`shader-syntax-check` 의 기본 `cover` 와 같은 규칙. 2026-12-27 의 계획에서 셰이더 102 개의 변형 746 개).
- 변형 이름은 진입점 이름뿐이라(서버가 이름을 진입점으로 씁니다) 같은 이름이 여럿입니다. define 은 변형을 펼쳐 봅니다.
- 변형은 창 전체에서 하나만 켜집니다. 켠 변형이 없는 파일은 스테이지 없이 `lib` 프로파일로 봅니다. 편집기에서 서버(v2.1.1)를 띄워 변형 없이 셰이더 194 개를 열면, 쿠킹에서는 컴파일되는 21 개(패스 define 이 필요한 `.hlsl` 5, 진입점이 먼저 정의해 줘야 하는 `.hlsli` 16)가 오류 299 개를 냅니다. 그 파일은 그것을 쓰는 진입점의 변형을 켜고 봅니다. 변형을 켠 상태는 서버가 넘기는 인자로 이 저장소의 dxc 를 돌린 대용 측정뿐이고(모든 진입점 통과), 편집기에서는 변형을 자동으로 켤 길이 없어 확인하지 못했습니다.
- 서버 확장은 같은 진단을 두 번씩 올립니다(문제 창에 같은 줄이 둘).
- 머티리얼 · 패스 표 · C++ 의 define 표가 바뀌면 명령을 다시 돌립니다. 다시 올린 목록에서는 켜 둔 변형이 꺼지니 다시 체크합니다. App 이 계획을 새로 쓰는 동안(기록된 실행에서 18 초) 본 작업 폴더의 Release 링크와 겹치지 않게 합니다.

### 준비

- 본 작업 폴더에 지은 Release App(`build/Ninja-Release/bin/App.exe`)과 vcpkg 의 dxc 가 있어야 합니다. 없으면 까닭을 보이고 멈춥니다. 확장은 빌드하지 않습니다. 워크트리를 열어도 본 작업 폴더의 것을 씁니다.
- `#include "gpu/gpu_message.hlsli"` 는 직접 적습니다. 조각은 include 를 넣지 않습니다.

### 동작

- 검사는 `py -3 -m Scripts shader-syntax-check --files <저장한 파일> --report <임시 파일>` 입니다. 인자 · 변형 고르기 · 결과 캐시는 그 명령의 것입니다.
- 도는 중에 또 저장하면 그 실행을 끊고, 끊은 실행의 파일과 새 파일을 함께 다시 검사합니다.
- include 는 포함하는 파일의 폴더, 그다음 공용 팩의 `shaders` 폴더 차례로 찾습니다. 팩 목록은 `Source/Engine/Base/EngineConstants.h` 의 `kArrSharedPack`, 콘텐츠 폴더는 `Config/Build/ContentFolders.json` 에서 읽습니다.
- 이름은 include 로 닿는 파일에서 먼저 찾고, 거기 없으면 모든 셰이더에서 찾습니다. `#if` 갈래마다 정의가 있으면 모두 보입니다.
- 머티리얼이 켜는 define 의 규칙은 C++ `Material::computeShaderDefines` 와 `MaterialXML::makeInheritanceSchema` 를 따릅니다. 여기 옮긴 표가 C++ 과 어긋나면 단위 테스트가 집니다.
- 머티리얼이 정하지 않는 매크로는 `Source/Engine/Rendering` · `Source/Dev/Tools/Material` 의 글자열에서 찾습니다. 번호나 이름을 붙여 만드는 define 은 앞부분을 적은 줄을 보입니다.
- `_base` 의 GUID 는 Asset GUID 와 함께 쓰는 색인으로 풉니다. 머티리얼 색인은 처음 물을 때 읽고, 머티리얼 · `.meta` · XML · 위 C++ 이 바뀌면 다시 읽습니다.
- 자동 완성 조각은 `gpu_message.hlsli` 의 매크로와 쓰는 법 주석에서 만듭니다.
- 언어 서버 설정 쓰기는 한 번에 하나만 돕니다. 도는 중에 명령을 또 부르면 끝난 뒤 한 번 더 돕니다(겹치면 서버 확장의 다시 띄우기가 겹쳐 같은 진단이 두 번씩 더 나옵니다).
- 언어 서버 설정의 계획은 `py -3 -m Scripts shader-syntax-check --write-plan <임시 파일>` 로 얻습니다. 변형 목록은 서버 확장이 작업 폴더에서 저절로 읽지 않아 그 확장의 명령 `shader-validator.loadVariantDatabaseFromUri` 로 올립니다. 올린 파일은 그 확장이 지켜보다 바뀌면 다시 읽습니다. 다음 창에서도 읽는 것은 변형을 하나라도 체크했거나 그 창에서 목록을 고친 뒤입니다(그 확장은 그때에만 올린 파일을 적어 둡니다). 목록이 비어 있으면 그 확장의 명령 `Load variant database` 로 `build/ShaderServer/variants.json` 을 고르거나 설정 쓰기 명령을 다시 돌립니다.

### 테스트

통합 테스트는 진짜 서버 확장을 함께 띄웁니다. 서버가 계획의 define 을 읽었는지는 탐침 셰이더의 서버 진단으로 봅니다. 올린 변형 목록은 서버 확장이 밖에 내주지 않아, 올리는 명령이 받아들여지는 데까지만 봅니다.

### 알려진 한계

- 저장할 때마다 App 이 컴파일 계획을 새로 씁니다(기록된 실행에서 8 ~ 19 초). 그동안 App 이 떠 있어, 같은 때 본 작업 폴더의 Release 를 링크하면 실행 파일이 잠겨 빌드가 실패할 수 있습니다. 빌드하는 동안에는 셰이더를 저장하지 않거나 `shaderAssist.enabled` 를 끕니다.
- 공용 헤더는 그것을 include 하는 셰이더를 모든 형식으로 컴파일해 오래 걸립니다. 통과한 변형은 다음부터 건너뜁니다.
- 받아 주기로 한 경고(`Config/Dev/DevConfig.json` 의 `_shaderWarning`)는 표시하지 않습니다.
- 매크로가 만드는 이름(`##`)은 정의를 찾지 못합니다. 패스 종류 표 · C++ 이 넘기는 define(`SW_PASS_*` 등)은 정의로 이동이 안 되고, 호버의 링크로 정하는 곳에 갑니다.
- 머티리얼 목록은 에셋이 적은 값입니다. `MATERIAL_QUALITY` · `SHADER_LOD` 는 플랫폼 상한이 더 낮으면 그 값이 가고, 실행 중에 인스턴스가 바꾼 스위치는 보이지 않습니다.
- C++ 의 자리는 글자열을 찾은 것이라 같은 이름을 읽기만 하는 줄이 섞일 수 있습니다.
- 저장하지 않은 `.material` 은 디스크의 글로 셉니다. 폴더째 지우거나 옮긴 머티리얼은 다른 머티리얼이 바뀌거나 창을 다시 읽을 때 반영됩니다.
- `a.load()` 처럼 점으로 부르는 멤버 함수는 변수의 형식을 몰라 이름이 같은 멤버를 모두 보입니다.
- 서버 확장도 정의로 이동 · 호버를 냅니다. 같은 자리가 두 번 보이면 설정 `shaderAssist.symbolProviders` 를 끕니다. 서버의 것이 이 저장소의 셰이더(`Struct::함수` 정의 · 매크로가 만드는 이름)를 얼마나 푸는지는 서버를 띄워 재지 못해 기본은 켬입니다.
- 서버는 `-Zpr` 같은 쿠커의 나머지 인자와 경고 허용 목록을 받지 않습니다. 서버의 경고는 쿠커의 판정이 아닙니다.
