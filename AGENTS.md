# SW Engine Project Instructions

아래 공통 규칙과 빌드 명령을 지키고, 세부 규칙은 표에서 일에 맞는 `docs/agents/` 파일만 읽는다(30KB 넘는 `.md` 는 제목 `## …` 을 검색해 그 절만 연다). 경로로 정해지는 줄(C++ · 이름 · 에디터 · 렌더 · 플랫폼 · 테스트 · 새 파일)은 그 경로를 고치기 전에 문서를 Read 했는지 도구 정책 훅이 본다(`.claude/hooks/HookRules.json` 의 `doc-*` 규칙). 린트 · 훅 · 컴파일이 강제하는 규칙은 "강제" 로 표시돼 있다. 사용자가 따로 요청하지 않으면 기존 프로젝트 관례를 지킨다.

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
- 모듈 C-ABI 계약(`Engine/Base/Module` 의 `GameAPI` · `EditorAPI` · `ModuleABIMacros`)은 헤더만 둔다. 아래 층(DevTools · Editor · 게임 모듈)이 보는 호스트 창구는 Engine 에 두고 `Source/Host` 에 두지 않는다.
- **에디터 기능은 모두 `Source/Editor` 나 키트의 `Editor/` 에 둔다.** Engine · Core 는 에디터만 부르는 함수를 두지 않는다(`WITH_EDITOR` 없음). 에디터는 데이터 사본을 고쳐 엔진 직렬화기로 쓰고, 런타임이 다시 읽는다. 모듈을 다시 읽어도 살아야 하는 상태는 바이트로 `IModuleStateTable` 을 지나고, 되돌리기 단계는 데이터다(`SW_UNDO_STEP`).
- 게임은 Hub 하나다: `Scripts/common/project_constants.py` 의 `GAME_NAME`(CMake 는 `SW_GAME_NAME` 으로 읽는다). 게임을 고르는 명령 · 캐시 옵션은 없다.

- 플랫폼은 Windows · Linux · Android, 웹은 WebGPU 하나다. 에셋 라이선스는 [FolderLayout](docs/agents/FolderLayout.md) "5 콘텐츠" 를 따른다(CC0 우선, MIT 류는 고지. 출처는 `Content/common/credits.md`). 새 게임 폴더를 만들지 않고 허브 월드의 미니게임(Experience)으로 키트를 테스트한다.
- 에셋 정체성은 GUID 다(글 칸은 `guid:`). 에셋은 `move-asset` 으로 옮긴다. 판 번호는 모두 0 이다(배포 전).
- 모바일 · Vulkan 하한은 [Platform](docs/agents/Platform.md).
- 네이버 액세스 토큰 로그인은 설정에서 거절한 채 둔다. 실제 서비스 테스트 때 공식 문서로 검증 방식을 확인하고 푼다.

### DLL 내보내기 매크로

| 매크로 | 내보내는 것 | 값을 정하는 곳 |
| --- | --- | --- |
| `SW_API` | `Engine.dll` | `Core/Base/Macros.h` 가 `SW_EXPORTS` · `SW_IMPORTS` 로 고른다 |
| `SW_MODULE_API` | 동적으로 읽는 모든 모듈의 C-ABI 진입점 | `Core/Base/Macros.h` 가 `SW_MODULE_EXPORTS` 로 고른다 |
| `SW_GAME_API` | `GameFramework.dll`(Base, 게임 서비스 연결 함수 `linkGameSubsystems` 포함) | CMake `sw_configure_dll_exports` GAME |
| `SW_KIT_API` | 키트 DLL 클래스(`Game/Framework/Kits`) | CMake `sw_configure_kit_module_compile` |
| `SW_KIT_SERVER_API` / `SW_KIT_CLIENT_API` | `Game_Server_<X>` / `Game_Client_<X>` | 같음 |
| `SW_ONLINE_CORE_SERVER_API` | `Game_Server_OnlineCore`(다른 서버 키트가 링크) | 같음 |
| `SW_EDITOR_API` | `EditorModule.dll` | CMake `sw_configure_dll_exports` EDITOR |
| `SW_MODULEMANAGER_API` | `ModuleManager.dll`(배포는 정적) | CMake `sw_configure_dll_exports` MODULEMANAGER |
| `SW_DEV_TOOLS_API` | `DevTools.dll`(Shipping 에는 짓지 않는다) | CMake `sw_configure_dll_exports` DEV_TOOLS |
| `SW_DEV_ENGINE_API` | `EngineDev.dll`(Shipping 에는 짓지 않는다) | CMake `sw_configure_dll_exports` DEV_ENGINE |
| `SW_DEV_GAME_API` | `GameFrameworkDev.dll`(Shipping 에는 짓지 않는다) | CMake `sw_configure_dll_exports` DEV_GAME |

- 라이브러리 매크로의 값은 CMake 만 준다(언리얼 UBT `<MODULE>_API`). 매크로만 담는 헤더는 두지 않는다. 링크하지 않은 타깃은 매크로가 없어 그것을 쓴 선언에서 컴파일이 멈추고, 런타임 타깃(엔진 · GameFramework · 키트)은 TargetLayers 가드가 `Dev/` include 부터 막는다. 매크로를 쓰는 헤더는 원시 값이 든 `Core/Base/Macros.h` 를 include 한다. 소스를 직접 컴파일해 기본값을 받는 타깃은 두지 않는다. 그 라이브러리를 링크하거나 그 DLL 의 OBJECT 부분(`sw_configure_dll_exports( … OBJECT … )`)으로 짓는다.
- 배포 호스트가 개발 DLL 함수를 부르는 자리(`makeHostDevLayer`)는 `if constexpr ( build::kShipping == false )` 갈래에서만 부른다. 그 DLL 을 링크하지 않는 타깃은 내보내기 속성 없는 선언을 보고(`#if defined( SW_DEV_TOOLS_API )` … `#else`), 버려지는 갈래의 사용이라 정의가 없어도 링크된다.
- 키트 헤더에서 `SW_GAME_API` 를 쓰지 않는다. 키트 TU 의 `SW_GAME_API` 는 가져오기라 클래스가 import 로 잡힌다.
- 같은 종류의 다른 키트가 include 하는 키트 헤더는 제 매크로가 필요하다: 공유 매크로는 include 하는 키트의 TU 에서도 dllexport 로 풀린다.
- 키트 TU 는 내보내기 매크로를 손으로 정의하지 않는다(키트마다 자기 몫 하나를 매니페스트 `_listTarget` 으로 CMake 가 고른다). 순수 인터페이스(순수 가상 · `= default` 만)에는 내보내기 매크로를 붙이지 않는다(`cpp-style` 규칙 30 강제).

## 빌드

```powershell
py -3 -m Scripts setup --install
cmake --preset Ninja-Debug
cmake --build --preset Ninja-Debug
```

- 단언 · Debug 전용 진단은 [CppStyle](docs/agents/CppStyle.md) "Build configuration switches".

## 쓰기

새로 쓰는 로그 · 단언 문자열은 한국어로 쓰고, 이미 영어로 적힌 것은 고치지 않는다. `docs/NEXT.md` 한 줄을 끝내는 커밋은 꼬리말 `NEXT: <그 줄 첫 낱말> 끝` 으로 맺는다(줄마다 하나). 그 줄이 남아 있으면 `py -3 -m Scripts check-next-done` 이 preflight 를 멈춘다. 작업자는 `docs/NEXT.md` 를 고치지 않고, 통합 커밋이 끝난 줄을 지운다(감사 줄은 커밋 메시지에 `감사 <ID>` 를 적고, 주석의 `감사 <ID>` 는 `git log --grep` 으로 찾는다).
