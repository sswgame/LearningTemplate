# Shader Assist

이 저장소의 HLSL 작성을 돕는 VS Code 확장입니다. 색칠 · 치는 동안의 진단 · 자동 완성 · 꺼진 `#if` 구역 흐리게 하기는 HLSL 언어 서버 확장 `antaalt.shader-validator`(MIT, DXC)가 맡고, 이 확장은 그 서버에 쿠커의 include 폴더 · define · 변형을 넘깁니다.

## 쓰는 법

| 무엇 | 언제 | 하는 일 |
| --- | --- | --- |
| 진단 | `.hlsl` · `.hlsli` 를 저장할 때 | 쿠커와 같은 인자로 컴파일해 오류 · 경고를 그 파일 · 줄에 표시합니다. `.hlsli` 는 그것을 include 하는 셰이더를 컴파일합니다 |
| 정의로 이동 · 호버 | `#include` 경로, 매크로 · 함수 이름에서 `F12` · `Ctrl+클릭` | 그 파일이나 정의로 갑니다. 호버는 선언과 바로 위 주석을 보입니다 |
| 매크로를 켜는 머티리얼 | `#if` 에 쓰거나 머티리얼이 켜는 매크로 위의 호버 | 켠 머티리얼 수(직접 · 물려받음)와 목록을 여는 `Show list` 링크를 보입니다. 머티리얼이 정하지 않으면 정하는 곳(파일:줄)을 보입니다 |
| `Shader Assist: Find Materials by Macro or Switch` | 명령 팔레트 | 매크로 · 정적 스위치 · 멀티 컴파일 이름을 고르면 켜는 머티리얼을 도메인 · 상대 경로 · 값과 함께 보이고, 고른 머티리얼을 엽니다. 직접 켠 것은 그 줄로 갑니다 |
| 자동 완성 | `SW_GPU` 를 칠 때 | 메시지 매크로의 조각을 넣습니다. 헤더의 "쓰는 법" 에 적힌 매크로가 대상이고, `SW_GPU_CHECKS_BEGIN` 은 `END` 까지 넣습니다 |
| `Shader Assist: Update Shader Server Config` | 명령 팔레트. 설정 파일이 아직 없으면 셰이더를 처음 열 때 한 번 저절로 | 쿠커의 컴파일 계획에서 언어 서버의 설정 둘을 쓰고, 서버 확장이 있으면 변형 목록을 올리고 서버를 다시 띄웁니다 |

머티리얼 목록은 이렇게 나뉩니다.

| 묶음 | 뜻 |
| --- | --- |
| `Direct` | 그 `.material` 이 값을 적었습니다 |
| `Inherited` | 부모(`_base`)가 적은 값입니다. 줄 아래에 부모의 파일:줄이 있습니다 |
| `Engine default` | 부모까지 아무도 적지 않아 엔진 기본값이 갑니다 |
| `Declared but off` | 스위치나 멀티 컴파일 선택지로 선언했지만 꺼져 있습니다. 켠 수에 넣지 않습니다. `runtime switch` 면 켬 · 끔을 모두 쿠킹해 인스턴스가 켤 수 있습니다 |
| `Set outside materials` | 켠 머티리얼이 없는 이름을 정하는 곳입니다: 렌더 파이프라인 XML 의 `_listPermutation`, C++ 의 define, 셰이더의 `#define` |

상태 표시줄 왼쪽의 `Shader` 가 마지막 검사의 결과입니다. 누르면 출력 창 `Shader Assist` 가 열립니다.

| 표시 | 뜻 |
| --- | --- |
| `✓ Shader` | 저장한 셰이더가 컴파일됩니다 |
| `Shader: 3` | 지금까지 검사한 셰이더에 문제가 3 개 있습니다 |
| `Shader: not cooked` | 어느 쿠킹 요청도 이 파일을 쓰지 않아 컴파일하지 않았습니다 |
| `Shader: not checked` | 검사하지 못했습니다. 까닭은 알림과 풍선 도움말에 있습니다 |

## 언어 서버(shader-validator)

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

## 준비

- 본 작업 폴더에 지은 Release App(`build/Ninja-Release/bin/App.exe`)과 vcpkg 의 dxc 가 있어야 합니다. 없으면 까닭을 보이고 멈춥니다. 확장은 빌드하지 않습니다. 워크트리를 열어도 본 작업 폴더의 것을 씁니다.
- `#include "gpu/gpu_message.hlsli"` 는 직접 적습니다. 조각은 include 를 넣지 않습니다.

## 설치

저장소 루트에서 돌린 뒤 VS Code 창을 다시 읽습니다(`Developer: Reload Window`). Node.js · npm 은 필요 없습니다.

```bash
py -3 -m Scripts vscode-extension install Tools/shader-assist
```

`package` 는 설치하지 않고 `Tools/shader-assist/dist/shader-assist-<판>.vsix` 만 씁니다.

## 동작

- 검사는 `py -3 -m Scripts shader-syntax-check --files <저장한 파일> --report <임시 파일>` 입니다. 인자 · 변형 고르기 · 결과 캐시는 그 명령의 것입니다.
- 도는 중에 또 저장하면 그 실행을 끊고, 끊은 실행의 파일과 새 파일을 함께 다시 검사합니다.
- include 는 포함하는 파일의 폴더, 그다음 공용 팩의 `shaders` 폴더 차례로 찾습니다. 팩 목록은 `Source/Engine/Base/EngineConstants.h` 의 `kArrSharedPack`, 콘텐츠 폴더는 `Config/Build/ContentFolders.json` 에서 읽습니다.
- 이름은 include 로 닿는 파일에서 먼저 찾고, 거기 없으면 모든 셰이더에서 찾습니다. `#if` 갈래마다 정의가 있으면 모두 보입니다.
- 머티리얼이 켜는 define 의 규칙은 C++ `Material::computeShaderDefines` 와 `MaterialXML::makeInheritanceSchema` 를 따릅니다. 여기 옮긴 표가 C++ 과 어긋나면 단위 테스트가 집니다.
- 머티리얼이 정하지 않는 매크로는 `Source/Engine/Rendering` · `Source/Dev/Tools/Material` 의 글자열에서 찾습니다. 번호나 이름을 붙여 만드는 define 은 앞부분을 적은 줄을 보입니다.
- `_base` 의 GUID 는 확장 `asset-guid` 와 함께 쓰는 색인(`Tools/vscode-shared`)으로 풉니다. 머티리얼 색인은 처음 물을 때 읽고, 머티리얼 · `.meta` · XML · 위 C++ 이 바뀌면 다시 읽습니다.
- 자동 완성 조각은 `gpu_message.hlsli` 의 매크로와 쓰는 법 주석에서 만듭니다.
- 언어 서버 설정 쓰기는 한 번에 하나만 돕니다. 도는 중에 명령을 또 부르면 끝난 뒤 한 번 더 돕니다(겹치면 서버 확장의 다시 띄우기가 겹쳐 같은 진단이 두 번씩 더 나옵니다).
- 언어 서버 설정의 계획은 `py -3 -m Scripts shader-syntax-check --write-plan <임시 파일>` 로 얻습니다. 변형 목록은 서버 확장이 작업 폴더에서 저절로 읽지 않아 그 확장의 명령 `shader-validator.loadVariantDatabaseFromUri` 로 올립니다. 올린 파일은 그 확장이 지켜보다 바뀌면 다시 읽습니다. 다음 창에서도 읽는 것은 변형을 하나라도 체크했거나 그 창에서 목록을 고친 뒤입니다(그 확장은 그때에만 올린 파일을 적어 둡니다). 목록이 비어 있으면 그 확장의 명령 `Load variant database` 로 `build/ShaderServer/variants.json` 을 고르거나 설정 쓰기 명령을 다시 돌립니다.

## 테스트

```bash
py -3 -m Scripts vscode-extension test Tools/shader-assist                 # 단위 테스트(이 저장소의 셰이더 include · 머티리얼 전부, 진짜 dxc 로 오류 있는 셰이더 컴파일 포함)
py -3 -m Scripts vscode-extension test --integration Tools/shader-assist   # + 격리된 VS Code 에서 정의 · 호버 · 자동 완성 · 저장할 때 진단 · 머티리얼 목록 · 언어 서버 설정 쓰기
```

통합 테스트는 진짜 서버 확장을 함께 띄우므로 `antaalt.shader-validator` 가 `~/.vscode/extensions` 에 있어야 돕니다(`Tests/Integration/RequiredExtensions.json`). 서버가 계획의 define 을 읽었는지는 탐침 셰이더의 서버 진단으로 봅니다. 올린 변형 목록은 서버 확장이 밖에 내주지 않아, 올리는 명령이 받아들여지는 데까지만 봅니다.

## 알려진 한계

- 저장할 때마다 App 이 컴파일 계획을 새로 씁니다(기록된 실행에서 8 ~ 19 초). 그동안 App 이 떠 있어, 같은 때 본 작업 폴더의 Release 를 링크하면 실행 파일이 잠겨 빌드가 실패할 수 있습니다. 빌드하는 동안에는 셰이더를 저장하지 않거나 확장을 끕니다.
- 공용 헤더는 그것을 include 하는 셰이더를 모든 형식으로 컴파일해 오래 걸립니다. 통과한 변형은 다음부터 건너뜁니다.
- 받아 주기로 한 경고(`Config/Dev/DevConfig.json` 의 `_shaderWarning`)는 표시하지 않습니다.
- 매크로가 만드는 이름(`##`)은 정의를 찾지 못합니다. 패스 종류 표 · C++ 이 넘기는 define(`SW_PASS_*` 등)은 정의로 이동이 안 되고, 호버의 링크로 정하는 곳에 갑니다.
- 머티리얼 목록은 에셋이 적은 값입니다. `MATERIAL_QUALITY` · `SHADER_LOD` 는 플랫폼 상한이 더 낮으면 그 값이 가고, 실행 중에 인스턴스가 바꾼 스위치는 보이지 않습니다.
- C++ 의 자리는 글자열을 찾은 것이라 같은 이름을 읽기만 하는 줄이 섞일 수 있습니다.
- 저장하지 않은 `.material` 은 디스크의 글로 셉니다. 폴더째 지우거나 옮긴 머티리얼은 다른 머티리얼이 바뀌거나 창을 다시 읽을 때 반영됩니다.
- `a.load()` 처럼 점으로 부르는 멤버 함수는 변수의 형식을 몰라 이름이 같은 멤버를 모두 보입니다.
- 서버 확장도 정의로 이동 · 호버를 냅니다. 둘 다 켜면 같은 자리가 두 번 보일 수 있습니다. 서버의 것이 이 저장소의 셰이더(`Struct::함수` 정의 · 매크로가 만드는 이름)를 얼마나 푸는지는 서버를 띄워 재지 못해 이 확장의 것을 그대로 둡니다.
- 서버는 `-Zpr` 같은 쿠커의 나머지 인자와 경고 허용 목록을 받지 않습니다. 서버의 경고는 쿠커의 판정이 아닙니다.
