# SW Engine Project Instructions

아래 공통 규칙과 빌드 명령을 지키고, 세부 규칙은 표에서 일에 맞는 `docs/agents/` 파일만 읽는다(30KB 넘는 `.md` 는 제목 `## …` 을 검색해 그 절만 연다). 경로로 정해지는 줄(C++ · 에디터 · 렌더 · 플랫폼 · 테스트 · 새 파일, 이름은 Scripts · cmake · HLSL 편집 때만. C++ 이름은 린트 `naming-words` 가 본다)은 그 경로를 고치기 전에 Read 한다. 그 경로를 처음 편집하면 훅이 문서 이름을 알린다(`.claude/hooks/HookRules.json` 의 `_advise`). 린트 · 훅 · 컴파일이 강제하는 규칙은 "강제" 로 표시돼 있다. 사용자가 따로 요청하지 않으면 기존 프로젝트 관례를 지킨다.

## 규칙 파일 — 일에 맞는 하나만 읽는다

| 이럴 때 | 파일 |
| --- | --- |
| C++ 를 쓴다: 스타일 · 상수 · 실패 값 · 도우미 · include 와 층 · 서비스 · 잠금 · 빌드 구성 스위치 · DLL 내보내기 매크로 · 기존 기능 · 리플렉션 · 병렬 코드 · 스레드 / GPU 소유 | [CppStyle](docs/agents/CppStyle.md) |
| 무엇이든 이름을 짓거나 바꾼다(C++ · CMake · Python · HLSL) | [NamingCpp](docs/agents/NamingCpp.md) |
| 파일 · 폴더를 두거나 옮기거나 합친다, 콘텐츠 에셋을 더한다 | [FolderLayout](docs/agents/FolderLayout.md) |
| `onTick` · 프레임마다 하는 일 · 트리거 · 스트리밍 · 게임플레이 규칙을 쓴다 | [Gameplay](docs/agents/Gameplay.md) |
| 데이터 파일 · `_base` 상속 · 조건(`_when`) · 입력 맵 묶음 · 새 데이터 형식을 쓴다 | [DataInheritance](docs/agents/DataInheritance.md) |
| 경로 · 리소스 id · 에셋 종류 등록 · `AssetRef` · 리소스 읽기 · 데이터 파일 칸 읽기를 다룬다 | [AssetLoading](docs/agents/AssetLoading.md) |
| 에디터 패널 · 공용 위젯 · 테마 토큰 · 에디터 입력을 바꾼다 | [EditorUI](docs/agents/EditorUI.md) |
| 렌더 파이프라인 / 패스 XML · 머티리얼 · 머티리얼 그래프 노드 · 셰이더 · RHI 코드를 쓴다 | [Rendering](docs/agents/Rendering.md) |
| Android · 웹(WebGPU) · 능력 깃발 · 형식 대체를 건드린다 | [Platform](docs/agents/Platform.md) |
| 단위 테스트 · 벤치 · 시나리오를 쓴다 | [Testing](docs/agents/Testing.md) |
| 작업자를 띄우거나 갈래를 합치거나 검증 · push 한다 | [Integration](docs/agents/Integration.md) |
| 새 형식 · 결과 형식 · 도움 함수를 만들기 전 | [CommonStructures](docs/agents/CommonStructures.md) |

## 구조 규칙

- **Dev** 빌드는 에디터 도구와 `HotReload`(동적 DLL)를 담고, **Shipping** 은 에디터 코드를 빼고 실행 파일 하나에 정적으로 링크한다.
- Engine · GameFramework 의 `Runtime/` 폴더는 층으로 나뉜다(`Config/Build/Layers/*.toml`). 위층 include 는 린트 `layers` 가 막는다. 기능 폴더가 자기 컴포넌트를 갖는다(`Physics/Component`).
- 모듈 C-ABI 계약(`Engine/Base/Module` 의 `GameAPI` · `EditorAPI` · `WindowHandle`)은 헤더만 둔다. 아래 층(DevTools · Editor · 게임 모듈)이 보는 호스트 창구는 Engine 에 두고 `Source/Host` 에 두지 않는다.
- **에디터 기능은 모두 `Source/Editor` 나 키트의 `Editor/` 에 둔다.** Engine · Core 는 에디터만 부르는 함수를 두지 않는다(`WITH_EDITOR` 없음). 에디터는 데이터 사본을 고쳐 엔진 직렬화기로 쓰고, 런타임이 다시 읽는다. 모듈을 다시 읽어도 살아야 하는 상태는 바이트로 `IModuleStateTable` 을 지나고, 되돌리기 단계는 데이터다(`SW_UNDO_STEP`).
- 게임은 Hub 하나다: `Scripts/common/project_constants.py` 의 `GAME_NAME`(CMake 는 `SW_GAME_NAME` 으로 읽는다). 게임을 고르는 명령 · 캐시 옵션은 없다.

- 플랫폼은 Windows · Linux · Android, 웹은 WebGPU 하나다. 에셋 라이선스는 [FolderLayout](docs/agents/FolderLayout.md) "5 콘텐츠" 를 따른다(CC0 우선, MIT 류 · OFL-1.1 · Apache-2.0 은 고지. 출처는 `Content/common/resource/credits.md`). 새 게임 폴더를 만들지 않고 허브 월드의 미니게임(Experience)으로 키트를 테스트한다.
- 모바일 · Vulkan 하한은 [Platform](docs/agents/Platform.md).
- 네이버 액세스 토큰 로그인은 설정에서 거절한 채 둔다. 실제 서비스 테스트 때 공식 문서로 검증 방식을 확인하고 푼다.

## 빌드

```powershell
py -3 -m Scripts setup --install
cmake --preset Ninja-Debug
cmake --build --preset Ninja-Debug
```

- 단언 · Debug 전용 진단은 [CppStyle](docs/agents/CppStyle.md) "Build configuration switches".

## 쓰기

새로 쓰는 로그 · 단언 문자열은 한국어로 쓰고, 이미 영어로 적힌 것은 고치지 않는다. 커밋 메시지는 누가 · 언제 · 어디서가 머리에 있는 보고서 꼴이다(사용자 결정 2027-01-02, 정본 예시는 `Scripts/environment_setup/commit_message.py` 의 `SAMPLE_MESSAGE`, 강제: commit-msg 훅). `docs/NEXT.md` 한 줄을 끝내는 커밋은 꼬리말 `NEXT: <그 줄 첫 낱말> 끝` 으로 맺는다(줄마다 하나). 그 줄이 남아 있으면 `py -3 -m Scripts next-doc check-done` 이 preflight 를 멈춘다. NEXT 줄은 `next-doc add` 로 넣거나 덧붙인다(린트 · 커밋 · 병합 대기열까지 한 번에). 구현 작업자는 `docs/NEXT.md` 를 고치지 않는다. 띄운 쪽은 사용자 지시를 받은 턴에 해당 절에 적고, 끝난 줄은 병합 담당이 그 갈래를 합친 묶음에서 지워 갈래와 함께 main 에 들어가게 한다(사용자 지적 2026-12-26 · 2027-01-01, 에이전트 `integrator`). 감사 줄은 커밋 메시지에 `감사 <ID>` 를 적고, 주석의 `감사 <ID>` 는 `git log --grep` 으로 찾는다.

도구 · 테스트가 내는 오류 줄은 `<경로>:<줄>[:<칸>]: <error · warning · note>: <글> [<코드>]` 한 꼴로, 줄 처음에서 시작한다.
