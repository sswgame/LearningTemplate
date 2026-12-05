# SW Engine Project Instructions

아래 공통 규칙과 빌드 명령을 지키고, 세부 규칙은 표에서 일에 맞는 `docs/agents/` 파일만 읽는다(큰 파일은 `## ` 절만). 린트 · 훅 · 컴파일이 강제하는 규칙은 "강제" 로 표시돼 있다. 할 일 · 계획은 `docs/NEXT.md` 하나. 사용자가 따로 요청하지 않으면 기존 프로젝트 관례를 지킨다.

## 규칙 파일 — 일에 맞는 하나만 읽는다

| 이럴 때 | 파일 |
| --- | --- |
| C++ 를 쓴다: 스타일 · 상수 · 실패 값 · 도우미 · include 와 층 · 서비스 · 잠금 · 빌드 구성 스위치 · 기존 기능 · 리플렉션 · 병렬 코드 · 스레드 / GPU 소유 | [CppStyle](docs/agents/CppStyle.md) |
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
- Engine · GameFramework 의 `Runtime/` 폴더는 층으로 나뉜다(`Config/Rules/Layers/*.toml`). 위층 include 는 컴파일되지 않는다. 기능 폴더가 자기 컴포넌트를 갖는다(`Physics/Component`).
- `Source/Host/ModuleAPI` 는 헤더만 있는 C-ABI 계약이다 — 구현을 두지 않는다.
- **에디터 기능은 모두 `Source/Editor` 나 키트의 `Editor/` 에 둔다.** Engine · Core 는 에디터만 부르는 함수를 두지 않는다(`WITH_EDITOR` 없음). 에디터는 데이터 사본을 고쳐 엔진 직렬화기로 쓰고, 런타임이 다시 읽는다. 모듈을 다시 읽어도 살아야 하는 상태는 바이트로 `IModuleStateTable` 을 지나고, 되돌리기 단계는 데이터다(`SW_UNDO_STEP`).
- 게임은 Playground 하나다: `Scripts/common/project_constants.py` 의 `GAME_NAME`(CMake 는 `SW_GAME_NAME` 으로 읽는다). 게임을 고르는 명령 · 캐시 옵션은 없다.

- 플랫폼은 Windows · Linux · Android, 웹은 WebGPU 하나다. 에셋은 CC0 만 쓴다(`Content/common/credits.md`). 새 게임 폴더를 만들지 않고 허브 월드의 미니게임(Experience)으로 키트를 테스트한다.
- 에셋 정체성은 GUID 다(글 칸은 `guid:`). 에셋은 `move-asset` 으로 옮긴다. 판 번호는 모두 0 이다(배포 전).
- 모바일 하한은 2020 년 이후 출시 스마트폰이다. bindless · GPU 주도 · 기능 하한은 이 기기군의 실제 지원으로 정한다.
- Vulkan 하한은 1.2 다. 1.3 코어 · 확장(sync2 · dynamic rendering)은 기기 질의로 있을 때만 쓰는 덧붙임이고, 1.2 경로(legacy `vkCmdPipelineBarrier`)가 정본이다.
- 네이버 액세스 토큰 로그인은 설정에서 거절한 채 둔다. 실제 서비스 테스트 때 공식 문서로 검증 방식을 확인하고 푼다.

### DLL 내보내기 매크로

| 매크로 | 내보내는 것 | 정의하는 쪽 |
| --- | --- | --- |
| `SW_API` | `Engine.dll` | `SW_EXPORTS` |
| `SW_MODULE_API` | 동적으로 읽는 모든 모듈의 C-ABI 진입점 | `SW_MODULE_EXPORTS` |
| `SW_GAME_API` | `GameFramework.dll`(Base, ModuleAPI 의 게임 서비스 연결 함수 포함) | `SW_GAME_EXPORTS` |
| `SW_KIT_API` | 키트 DLL 클래스(`Game/Framework/Kits`) | `SW_KIT_EXPORTS` / `SW_KIT_IMPORTS` |
| `SW_KIT_SERVER_API` / `SW_KIT_CLIENT_API` | `GF_Server_<X>` / `GF_Client_<X>` | `SW_KIT_SERVER_EXPORTS` / `SW_KIT_CLIENT_EXPORTS` |
| `SW_ONLINE_CORE_SERVER_API` | `GF_Server_OnlineCore`(다른 서버 키트가 링크) | `SW_ONLINE_CORE_SERVER_EXPORTS` |
| `SW_EDITOR_API` | `EditorModule.dll` | `SW_EDITOR_EXPORTS` |
| `SW_DEV_TOOLS_API` | `DevTools.dll`(Shipping 에는 짓지 않는다) | `SW_DEV_TOOLS_EXPORTS` |
| `SW_DEV_ENGINE_API` | `EngineDev.dll`(Shipping 에는 짓지 않는다) | `SW_DEV_ENGINE_EXPORTS` |

- 키트 헤더에서 `SW_GAME_API` 를 쓰지 않는다 — 키트 TU 는 `SW_GAME_EXPORTS` 를 정의하지 않아 클래스가 import 로 잡힌다.
- 같은 종류의 다른 키트가 include 하는 키트 헤더는 제 매크로가 필요하다: 공유 매크로는 include 하는 키트의 TU 에서도 dllexport 로 풀린다.
- 서버 TU 는 `SW_KIT_EXPORTS` 를 정의하지 않는다. 순수 인터페이스(순수 가상 · `= default` 만)에는 내보내기 매크로를 붙이지 않는다.

## 빌드

```powershell
py -3 -m Scripts setup --install
cmake --preset Ninja-Debug
cmake --build --preset Ninja-Debug
```

- 빌드는 메인 작업 폴더에서만 하고 작업자는 빌드하지 않는다(훅 강제). 묶음 검증은 `preflight` 스킬이다(Release · ASan · Server, Debug 없음).
- 단언은 Shipping 이 아닌 모든 빌드에서 켜진다(`SW_DO_CHECKS`). Debug 에서만 도는 진단은 `build::kDebug` 와 `if constexpr` 로 갈라 검증 빌드에서도 컴파일되게 한다.

## 쓰기

업계에서 굳은 외래어 · 영어 용어를 쓰고 지어낸 말을 쓰지 않는다. 새로 쓰는 로그 · 단언 문자열은 한국어로 쓰고, 이미 영어로 적힌 것은 고치지 않는다(사용자 결정 2026-12-03). 커밋 메시지는 요약 줄 다음에 `원인:` → `조치:` → `결과:`(commit-msg 훅 강제). `docs/NEXT.md` 한 줄을 끝내는 커밋은 꼬리말 `NEXT: <그 줄 첫 낱말> 끝` 으로 맺는다(줄마다 하나). 그 줄이 남아 있으면 `py -3 -m Scripts next-done` 이 preflight 를 멈춘다. 작업자는 `docs/NEXT.md` 를 고치지 않고, 통합 커밋이 끝난 줄을 지운다(감사 줄은 커밋 메시지에 `감사 <ID>` 를 적고, 주석의 `감사 <ID>` 는 `git log --grep` 으로 찾는다). NEXT 묶음은 시작 전에 코드와 다시 대조한다. NEXT 에는 할 일만 둔다: 규칙 · 결정은 `docs/agents/`, 진행은 git(린트 `docs-shape`).
