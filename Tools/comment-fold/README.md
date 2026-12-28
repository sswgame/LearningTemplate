# Comment Fold

C · C++ · HLSL 파일(`.h` · `.hpp` · `.inl` · `.cpp` · `.c` · `.cc` · `.hlsl` · `.hlsli`)의 주석을 토글 한 번으로 접고 펼치는 VS Code 확장입니다. 전부를 한 번에, 또는 종류(파일 머리 · 문서 주석 · 그 밖의 주석)마다 따로 접습니다.

내장 `Fold All Block Comments` 와 달리 이어진 `//` · `///` 줄 묶음도 접고, Visual Studio "Toggle All Outlining" 처럼 한 단추로 오갑니다. JetBrains IDE 의 "처음 열 때 접을 것"(파일 머리 · 문서 주석)처럼 접을 종류를 고릅니다.

## 쓰는 법

| 명령 | 어디 | 하는 일 |
| --- | --- | --- |
| `Comment Fold: Toggle Comments` | 명령 팔레트 · 편집기 제목 막대(접기 아이콘) · `Ctrl+K Ctrl+Shift+/`(macOS `Cmd+K Cmd+Shift+/`) · 상태 표시줄 `Comments` | 설정 `commentFold.types` 의 종류를 접거나 폅니다 |
| `Comment Fold: Toggle File Header Comments` | 명령 팔레트 | 파일 머리만 |
| `Comment Fold: Toggle Documentation Comments` | 명령 팔레트 | 문서 주석만 |
| `Comment Fold: Toggle Plain Comments` | 명령 팔레트 | 그 밖의 주석만 |

토글은 대상 종류 가운데 하나라도 접혀 있으면 모두 펴고, 모두 펴져 있을 때만 접습니다(섞여 있으면 편다). 채팅 · 디버그 콘솔에 포커스가 있어도 활성 편집기에 하고, 포커스를 그 편집기로 옮깁니다.
상태 표시줄 단추는 지금 상태를 보입니다: 펴짐 `$(unfold) Comments`, 토글 대상이 모두 접힘 `$(fold) Comments`, 일부만 접힘 `$(fold) Comments: doc · plain`.
코드 블록의 접힘 상태는 건드리지 않습니다 — 주석 범위의 시작 줄에만 VS Code 의 `editor.fold` / `editor.unfold` 를 겁니다.

C/C++(`ms-vscode.cpptools`, `C_Cpp.codeFolding` 켜짐) · clangd 확장이 없는 편집기와 HLSL 파일에서는 VS Code 와 같은 규칙의 들여쓰기 코드 범위(`#pragma region` 포함)도 함께 냅니다(접기 범위 제공자를 등록하면 VS Code 가 들여쓰기 접기를 끄기 때문입니다).

## 접는 단위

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

## 상태 기억

- 파일마다 어느 종류를 접었는지 기억해, 다시 열면 그대로 접습니다. 작업 영역 저장소에 두므로 창을 다시 열어도 남습니다(설정 `commentFold.rememberState`. 가장 최근에 토글한 파일부터 `FoldState.js` 의 `kMaxRememberedFileCount` 개까지).
- "모두 폈다" 도 기억입니다. `foldOnOpen` 으로 접혀 열린 파일을 편 뒤에는 그 파일이 펴진 채로 열립니다.
- 기억이 없는 파일은 `foldOnOpen` 을 따릅니다. 그렇게 저절로 접힌 것은 기억하지 않으므로 `types` · `foldOnOpen` 을 바꾸면 다음에 열 때 바로 듣습니다. 제목 없는 문서는 기억하지 않습니다.
- VS Code 는 "이 범위가 접혀 있는가" 를 알려 주지 않습니다. 그래서 확장이 접고 편 것을 기억하되, 편집기에 보이는 줄로 그 기억을 바로잡습니다 — 한 종류에서 화면에 있는 주석이 모두 펴져 있으면 "펴짐", 모두 접혀 있으면 "접힘" 입니다. `Unfold All` 로 밖에서 편 뒤의 토글이 헛돌지 않고 바로 접습니다.

## 설정

설정 이름 · 기본값 · 설명의 정본은 `package.json` 입니다(VS Code 설정 화면에서 `@ext:sw-engine.comment-fold`). 모두 언어별로 덮어쓸 수 있습니다(`"[hlsl]": { "commentFold.foldOnOpen": true }`).

- `commentFold.types` — `Toggle Comments` 와 `foldOnOpen` 이 접는 종류입니다. 기본은 셋 다이고, 파일 머리를 열어 두려면 `["doc", "plain"]` 으로 둡니다.
- `commentFold.foldOnOpen` — 이 창에서 처음 여는 파일의 주석을 접은 채로 엽니다. 기억이 있는 파일은 기억대로 열립니다.
- `commentFold.rememberState` — 파일마다 접은 종류를 기억합니다(기본 켜짐).
- `commentFold.minimumLineCount` — 이 줄 수 이상인 주석만 접습니다(최소 2).

## 설치

저장소 루트에서:

```bash
py -3 -m Scripts vscode-extension package Tools/comment-fold   # 단위 테스트 뒤 Tools/comment-fold/dist/comment-fold-<판>.vsix
code --install-extension Tools/comment-fold/dist/comment-fold-<판>.vsix
```

`py -3 -m Scripts vscode-extension install Tools/comment-fold` 는 위 둘을 한 번에 합니다(늘 새로 패키징합니다). Node.js · npm 은 필요 없습니다(VS Code 안의 Node 로 테스트를 돌리고, VSIX 는 파이썬이 씁니다). 런타임 의존은 없습니다.

## 테스트

```bash
py -3 -m Scripts vscode-extension test Tools/comment-fold                 # 토크나이저 · 범위와 종류 · 토글 방향 · 기억 바로잡기 · 파일별 기억 단위 테스트
py -3 -m Scripts vscode-extension test --integration Tools/comment-fold   # + 격리된 VS Code 에서 토글 · 종류별 토글 · types · foldOnOpen · 상태 기억 · 단축키 충돌
```

## 고치는 곳

명령 · 설정 · 다루는 언어를 적는 곳은 `package.json` 하나입니다.

- 명령: `contributes.commands` 에 `commentFold.<이름>` 을 더하고 `CommentFoldController` 에 같은 이름 메서드를 둡니다(없으면 켜질 때 오류). 팔레트 노출은 명령의 `enablement` 가 맡습니다.
- 설정: `contributes.configuration.properties` 에 `commentFold.<이름>` 을 더하면 `controller.getSettings(document).<이름>` 으로 읽힙니다. 기본값은 코드에 다시 적지 않습니다.
- 언어: `activationEvents` 에 `onLanguage:<id>` 를 더합니다.

## 알려진 한계

- `editor.foldingStrategy` 가 `indentation` 이면 VS Code 가 접기 제공자를 쓰지 않아 접히지 않습니다(기본 `auto`).
- 다른 확장(C/C++ · clangd)의 접기 범위가 이 확장의 주석 범위와 엇갈리면 VS Code 가 한쪽을 버립니다. 같은 줄에서 시작하는 남의 주석 범위가 이기면 그 범위가 접힙니다.
- 파일 하나의 접기 범위가 `editor.foldingMaximumRegions`(기본 5000)를 넘으면 넘친 범위는 접히지 않습니다.
- 밖에서(`Unfold All` · 손으로) 접고 편 것은 화면에 보이는 주석으로만 알아챕니다. 화면 밖에서만 바뀌었거나 한 종류가 화면에서 반쯤 접혀 있으면 기억한 상태를 그대로 씁니다.
- `#include <a//b>` 같은 헤더 이름 안의 `//` 는 주석으로 봅니다.
- clangd 확장이 깔려 있으면 코드 범위는 clangd 에 맡깁니다. clangd 가 범위를 내지 못하는 문서(제목 없는 문서, 서버가 뜨지 않은 때)는 주석만 접힙니다.
- HLSL 의 다른 확장이 코드 범위를 내면 이 확장의 들여쓰기 범위와 겹칠 수 있습니다(같은 줄에서 시작하면 VS Code 가 하나만 남깁니다).
