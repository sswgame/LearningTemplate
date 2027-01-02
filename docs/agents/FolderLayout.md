# FolderLayout

이름 낱말(Util · Registry · Component)이나 처음 쓰는 쪽이 아니라 **하는 일**로 자리를 정한다. 두 자리가 다 맞으면 낮은 층에 둔다. 층 규칙은 린트 `layers` 가 막고([CppStyle](CppStyle.md) "Includes and layers"), 표에 없는 폴더는 configure 가 멈추므로 새 폴더는 층을 정하고 들어온다(층 표 `Config/Build/Layers/*.toml`). 옮기기는 `py -3 -m Scripts move-source --base . <옛>=<새>`, 형식 이름도 함께 바꾸면 `rename-symbol --pairs <표>` 에 경로 줄을 섞는다.

## 0 층 격자

최상위 폴더의 자리다. 칸은 높이와 종류 두 축으로 정하고, 한 칸은 높이 · 종류가 모두 같거나 낮은 칸만 include 한다. 배포에는 Runtime 종류만 든다.

| 축 | 낮음 → 높음 |
| --- | --- |
| 높이 | Core → Foundation → Engine → Game → Host |
| 종류 | Runtime → Dev → Editor |

| 최상위 폴더 | 담는 것 |
| --- | --- |
| `Core` | 반사 없는 기반(1 절) |
| `Foundation` | Core 위 공용 기반(1 절) |
| `Engine` | 런타임 엔진 기능 |
| `Game` | `Framework`(장르 공통 틀 · 키트) + `Samples`(게임 프로젝트 Hub, 언리얼 `Samples/Games` 자리) |
| `Editor` | 에디터 |
| `Dev` | 개발 모듈 셋이다(사용자 결정 2026-12-30): `Tools`(DevTools) · `Game`(GameFrameworkDev — GameFramework 의 개발 기능 DLL) · `Features`(영역 · 키트마다 따로 짓는 개발 기능 DLL, 키트의 개발 몫은 `Features/<키트>/`). `Game` 과 `Features` 는 `Tools` 의 `Interface/` 폴더만 보고, Game 을 include 하는 것은 둘뿐이다(TargetLayers 가드) |
| `Host` | App · Server · GameHost |
| `Programs` | 따로 빌드하는 도구 실행 파일 |

저장소의 편집기 확장은 `Tools/vscode-extension` 하나이고(TypeScript, 엔진 빌드 · 층 표 밖) `py -3 -m Scripts vscode-extension` 으로 테스트하고 묶는다. 새 기능은 그 안의 `Source/<기능>/` 폴더에 두고 `Tools/vscode-extension/Source/Features.ts` 에 한 줄 적는다. 둘 이상의 기능이 쓰는 코드는 `Tools/vscode-extension/Source/Common/` 이다. 명령 · 단축키 · README 의 표는 기능의 명령 표에서 컴파일할 때 만드니 `package.json` 에 손으로 적지 않는다.

층 바닥 폴더는 `Core/Base` · `Foundation/Base` · `Engine/Base` · `Game/Framework/Runtime/Base`, 엔진 pch 묶음은 `Engine/Base/EngineSharedPCH.h` 다(`Foundation` 이름은 최상위 층 `Source/Foundation` 만 쓴다. 언리얼의 HAL · Misc · Templates 나눔은 Misc 가 금지 폴더 이름이라 따르지 않는다).

## 1 타깃

| 타깃 | 두는 것 | 두지 않는 것 |
| --- | --- | --- |
| `Core` | 엔진 · 게임을 모르는 기반(형식 · 컨테이너 · 글자 · 수학 · 스레드 · 파일 · 로그), 반사 코드 생성기와 런타임이 함께 읽는 반사 스키마 값(`Core/ReflectionSchema` 에는 이것만 둔다) | 씬 · 에셋 · 리플렉션 레지스트리 · `REFLECT` · 게임 낱말, Foundation include |
| `Foundation` | Core 위 공용 기반(압축 · 네트워크 · 비동기 파일 읽기 · 반사 몸통). Engine.dll 에 드는 OBJECT 묶음이고 ReflectionParser 는 링크하지 않는다 | Engine 과 그 위 include |
| `Engine` | 런타임 제품 기능과 그 확장점 | 에디터만 부르는 함수(`WITH_EDITOR` 없음, 린트 `conventions` 강제), 개발 도구 구현 |
| `DevTools` | 엔진 확장점에 스스로 붙는 개발 도구와 개발 명령 · 감시 값 · 시나리오 단계의 등록부(배포 제외, 다시 로드하지 않는다). GameFrameworkDev · 개발 기능 DLL · 게임 `Dev/` 가 include 하는 헤더는 기능 폴더의 `Interface/`(`Dev/Tools/Console/Interface`)에 두고, 나머지는 도구 내부라 린트 `layers` 가 막는다. 엔진 확장점의 개발 구현도 엔진 경로를 비추지 않고 하는 일의 폴더에 둔다(검증 `Validation`, 월드 진단 `World`). 클라이언트 전용은 `Dev/Tools/Client`, 머티리얼 그래프 컴파일러는 `Dev/Tools/Material`, 쿠킹 명령 · 쿠커는 `Dev/Tools/Cook`(셰이더는 `Dev/Tools/Client/Cook`), 동적 모듈 라이브러리 · 매니페스트 읽기는 `Dev/Tools/Module` | 게임 · GF · GameHost 내부를 아는 것 |
| `GameHost` | 게임 호스트 루프(`GameHostLoop`) · 정적 적재기 · 호스트 공용 기동. 동적 적재기는 `Dev/Tools/Module/HotReload`, 에디터 호스트 모듈은 `Dev/Tools/Host/Client` | 엔진 기능, 개발 구성만 쓰는 것, 아래 층이 include 하는 창구 |
| `Engine/Base/Module` · `Engine/System/Module` | 모듈 C-ABI 계약(`GameAPI` · `EditorAPI` · `WindowHandle`, 헤더만)과 호스트 창구(`IDevToolsModule` · `IGameModuleLoader` · `IModuleStateTable` · `IServerKitLocator`, 호스트 모듈 창구 `IHostModule` · `IHostLoop`). 아래 층이 보도록 Engine 에 둔다(층 가드). RHI 를 보는 것은 `Engine/System/Module` | 호스트 · 게임 형식 |
| `App` · `Server` | 그 실행 파일에만 있는 호스트 배선 | 엔진 기능, 개발 도구 구현(붙이는 줄만) |
| `Editor` | 에디터 기능 전부(키트 하나의 에디터 확장은 그 키트 `Editor/`) | 런타임이 쓰는 것 |
| `Game/Framework` | 장르 공통 틀(`Runtime`) · 키트(`Kits`) · 에디터 플러그인(`Plugin`). 클라이언트 전용은 `Client/` | 범용 수학 · 컨테이너 |
| `Game/Samples` | 게임 하나(새 게임 폴더를 만들지 않는다 — Hub) | |

## 2 층 표

폴더별 층 번호와 하는 일의 정본은 `Config/Build/Layers/` 의 `CoreLayers.toml` · `FoundationLayers.toml` · `EngineLayers.toml` · `GameFrameworkLayers.toml` · `EditorLayers.toml`(키마다 주석)이다. 숫자가 큰 쪽이 위다. Core 의 번호는 include 를 막지 않고 층별 pch 만 가른다.

- 층 격자(`Scripts/common/LayerGrid.toml`, 0 절의 두 축)는 타깃 사이의 상한이다. 높이나 종류가 더 높은 칸을 include 하면 린트 `layers`(grid 갈래)가 멈추고, 지금 어긋남은 기준선 `LayersBaseline.json` 에 있다(고치면 `--ratchet`). 타깃 가드는 위 칸을 격자에서 읽으므로 `TargetLayers.toml` 에는 격자보다 엄한 줄만 적는다.
- 같은 층끼리 include 하면 린트 `layers` 가 멈춘다. 층 안 순환이 남은 층은 `EngineLayers.toml` `[sameLayerCycle]` 에 까닭과 끊을 곳이 있다.

`Engine` 최상위 폴더는 성격별 분류만 두고 기능 폴더는 그 아래에 둔다. `Test/Unit/Engine` 도 같은 모양이고, 그 최상위의 구성 폴더(`Client/`) 안도 분류 이름을 쓴다. 분류 밖 최상위 폴더와 `X/` 곁의 `XCore/` · `XNotify/` 는 린트 `folder-layout` 이 막는다. 분류와 분류마다 담는 것은 `Scripts/lint/tables/FolderLayout.json` 의 `_engineCategories`(분류 → 담는 것) 한 곳에 적는다(분류를 늘리면 그 표에 한 줄).

## 3 CMake · 테스트 경로

CMake(`cmake/` — 폴더 하나에 파일 종류 하나): `Modules/<Build·Environment·Config>/` 는 `include()` 만 하는 모듈, `Toolchain/` 플래그 · 툴체인(`Modules/` 처럼 하위 폴더 없이 파일 이름 앞말 `Platform*` · `Compiler*` · `Instrumentation*` · `Vcpkg*` 로 묶는다), `ScriptMode/` 는 `cmake -P` 전용, `Templates/` 는 `configure_file` 입력, 빌드 정책 데이터는 `Config/Build/`(`Config/` 에는 손으로 적거나 커밋하는 기준선만 두고 생성물은 `build/`), 테스트 전용 `cmake -P` 드라이버는 `Test/Integration/<영역>/Run*.cmake`(함께 쓰는 함수는 그 옆 파일), CTest 항목을 등록하는 함수도 `Test/Integration/` 이다(`TestRegistration.cmake`).

`Modules/` 의 세 폴더는 하위 폴더로 나누지 않는다. 하는 일의 묶음은 파일 이름 앞말(`Module*` · `Source*` · `Reflection*`)과 루트 `CMakeLists.txt` 의 include 묶음이 보여 준다 — CMake 는 include 차례가 의존이라 폴더로 막을 방향이 없고(`Scripts/` 는 폴더가 import 방향을 막는다), `Build` 를 일별로 나누면 폴더마다 파일이 둘 ~ 일곱이다(`Scripts/` 는 폴더마다 9 ~ 42, LLVM · Qt 의 cmake 모듈 폴더도 평평하다). 함수 하나짜리 모듈을 새로 두지 않고 같은 일을 하는 모듈에 더한다.

`Scripts/` 는 하는 일로 폴더를 나누고 폴더 하나는 파일을 바로 담는다(하위 폴더는 `lint/rules/` · `lint/tables/` 뿐이다). 테스트는 도구 폴더 안이 아니라 `Scripts/Test/<폴더>/` 한곳에 모은다(사용자 결정 2026-12-27). 도구 폴더의 차례: `common/` → `network_sessions/` → `generators/` → `environment_setup/` → `assets/` → `lint/` → `packaging/` → `source_edit/` → `verify/`. 화살표가 import 차례다: 제 폴더와 앞 폴더만 import 한다(린트 `python-style` 강제. `Test/` 는 차례에 들지 않는다 — 테스트는 모든 폴더를 import 하고, 도구는 `Test/` 를 import 하지 않는다). 뒤 폴더의 코드가 필요하면 그 코드를 앞 폴더로 옮긴다. 파이썬 도구만 읽는 표는 `Config/` 가 아니라 읽는 폴더에 둔다: 린트 표(낱말 · 예외 · 기준선)는 `lint/tables/`, 검증 정책 · 격리 · 부하 예산은 `verify/`, 층 격자는 `common/`, 저장 형식 스냅숏은 `packaging/`. 린트 표 폴더는 `Scripts/verify/Verify.json` 의 `_nonInputPaths` 가 통째로 덮는다(검증 없이 push).

빌드 폴더(`build/<프리셋>/`) 맨 위에는 `Bin/`(실행 파일 · DLL · PDB · 팩, 실행 산출물 `Logs` · `Automation` 등), `Intermediate/`(빌드가 다시 만드는 것), CMake · Ninja · CTest 가 스스로 쓰는 것만 둔다. 경로 변수와 허용 이름의 정본은 `cmake/Modules/Config/BuildFolders.cmake` 이고 CTest `Build.Layout` · shipping-check 가 본다. `Intermediate/` 안의 자리를 옮기면 `SW_INTERMEDIATE_LAYOUT_VERSION` 을 올린다.

`Config/` 의 하위 폴더는 누가 언제 읽는지로 정한다.

| 폴더 | 읽는 쪽 |
| --- | --- |
| `Engine/` · `Platform/<OS>/` · `Game/` | 런타임 · 쿡(Shipping 은 구성 때 굽는다) |
| `Editor/` | 에디터 · 베이크 |
| `Server/` (`Online/`) | 전용 서버 · 온라인 서비스 |
| `Build/` (`Layers/`) | 구성 · 빌드 입력(코드 생성 표 · 폴더 표 · 층 표) |
| `Environment/` | 환경 설치 · 패키징 · 리플렉션 파서 |
| `Dev/` | 개발 빌드의 도구 · 런타임 정책 |
| `Verify/` | 시나리오 테스트의 구성(체인 · 손으로 도는 시나리오) |

테스트 경로의 정본은 이 절 하나다(다른 문서는 여기를 가리킨다).

- C++ 테스트는 `Source/` 밖 맨 위 `Test/` 에 둔다(`Source/` 안에 있으면 배포에 든 것처럼 보인다). 단위 테스트는 `Test/Unit/<Source 와 같은 경로>/`(개발 구성에서 그 경로의 모듈 타깃이 함께 짓는다), 테스트 틀은 `Test/Framework/`(include 는 `Framework/X.h`, 도우미 헤더는 `Unit/<모듈 경로>/X.h`), 실행 파일을 띄워 보는 CTest 항목의 등록 · 드라이버 · 픽스처는 `Test/Integration/<영역>/`. 테스트 틀 자신의 테스트는 `Test/Unit/Core/TestFramework/` 다(틀을 개발 구성의 Core 가 지어 `Source/` 에 짝 폴더가 없다).
- 배포 구성은 `Test/` 를 글롭하지도 include 경로에 두지도 않는다.
- 테스트 경로는 `Test/` 아래 전부다. 판정은 셋이고 같은 자리를 본다: CMake `SW_TEST_SOURCE_REGEX`(SourceTree.cmake), C++ `SourcePathUtil::isTestSourcePath`(Core/Base/SourcePathUtil.h), 파이썬 `is_test_path`(Scripts/common/project_paths.py). 뿌리 · 폴더 이름(`Source` · `Test` 와 그 아래 폴더 · `Dev` · `Editor`)은 셋 다 `Config/Build/DevFolders.json` 의 `_folderNames` 에서 읽는다. `Test/` 바로 아래에 폴더를 더하면 그 표에 적는다(안 적으면 configure 가 멈춘다).
- `Source/` 안 `Tests/` 폴더는 테스트로 읽지 않는다. 생기면 `py -3 -m Scripts move-source --base . Source/<경로>/Tests=Test/Unit/<경로>` 로 옮긴다.
- 시나리오 골든(`.ppm` · `.golden.json`)과 시나리오가 읽는 테스트 입력 파일은 `Test/Integration/Scenario/Fixtures/` 에 둔다(골든은 `golden/<시나리오의 에셋 id 폴더>/`). `Content/` 에는 게임이 읽는 에셋만 둔다. 실행은 소스 트리에서만 이 폴더를 도메인 역할 `fixture` 로 붙이고 팩에 굽지 않는다.
- 시연 모드는 시나리오 · 테스트 자료라 `Test/Mods/` 에 두고 맨 위 `Mods/` 는 만들지 않는다. 패키지의 모드 설치 폴더는 실행 파일 옆 `Mods/`(`ModSession::getInstallFolder`, 테스트 `ModSessionTest.InstallFolder*`).
- 시나리오 체인 표는 `Config/Verify/`, 격리 표는 `Scripts/verify/Quarantine.json`, VS Code 확장 테스트는 `Tools/vscode-extension/Tests/`, 파이썬은 `Scripts/Test/<폴더>/`(`Scripts/` 와 같은 폴더 이름). `Testing/` 은 CTest 출력 이름이라 폴더로 만들지 않는다.

## 4 그 밖의 규칙

| 규칙 | 까닭 |
| --- | --- |
| `Util` · `Utility` · `Helpers` · `Misc` 폴더 금지, `Common` 도 만들지 않는다(에디터의 공용 층은 `Editor/Base` · `Editor/Shell` 이다). 린트 `folder-layout` 강제(예외 `Scripts/lint/tables/FolderLayout.json`) | 잡동사니 폴더는 하는 일로 찾을 수 없다 |
| 같은 일의 폴더 이름은 층이 달라도 하나다: 층 바닥 `Base`, 컴포넌트 `Component`, 씬 서브시스템 · 질의 `Scene`, 아래 층 · 서버가 보는 창구 `Interface`, ImGui 를 모르는 쪽 `Model`, 읽기 · 쓰기 `Serialization`, 관측 · 디버그 지원 `Diagnostics`, 망 `Network`. 같은 뜻의 다른 낱말(`Debug` · 줄인 `Net`)과 복수형(`Components` · `Interfaces` · `Subsystems`)으로 폴더를 만들지 않는다. `DebugDraw` · `DebugHUD` 처럼 기능 이름에 든 낱말은 된다. 린트 `folder-layout` 강제(`_folderSynonyms`) | 언리얼은 모듈마다 `Public` · `Private` · `Classes`, Godot 은 `core` · `scene` · `servers` 아래에서 같은 낱말을 되풀이한다. 이름이 층마다 다르면 같은 일을 폴더 이름으로 찾지 못한다 |
| 종류 폴더(끝말이 같은 형식만 모은 폴더)의 이름은 그 끝말과 같다: `Component/` 의 `*Component`, `Widget/` 의 `*Widget`, `Device/` 의 `*Device`, `Visualizer/` 의 `*Visualizer`, 등록 파일 폴더 `Commands/` 의 `*Commands` · `Watches/` 의 `*Watches` · `AssetTypeActions/`. 끝말이 단수면 폴더도 단수다. 복수 이름은 넷뿐이다: 끝말이 복수인 등록 파일 폴더, 서로 독립인 모듈 · 제품의 묶음 뿌리(`Kits` · `Samples` · `Programs` · `Features` · `Tools` · `Panels`), 데이터 파일을 낱개로 모은 폴더(`Scenarios` · `Fixtures` · `Seeds` · `Snapshots` — 5 절의 형식 폴더와 같다), 창 이름(`Preferences` · `UserSettings`) | 린트가 이미 `Component` 를 단수로 강제한다(51 곳). Godot 도 `scene/gui` · `core/object` 처럼 단수다. 한 폴더 안에 `Gizmo` 와 `Visualizers` 가 나란히 섰다 |
| 플랫폼 구현은 기능 폴더 바로 아래 `<OS>/` 에 둔다(이름은 `cmake/Modules/Config/TargetPlatform.cmake` 의 표 — `Windows` · `Linux` · `LinuxKernel` · `Posix` · `Android` · `Web` — 와 전용 서버의 `Headless`). 기능 폴더와 `<OS>/` 사이에 `Platform/` 을 두지 않는다. 플랫폼 폴더는 파일이 하나여도 되고, 그 플랫폼에서만 도는 테스트는 `Source/` 에 짝 폴더가 없어도 `Test/Unit/<기능>/<OS>/` 에 둔다. 린트 `folder-layout` 강제(플랫폼 폴더 이름은 그 표에서 읽는다) | 언리얼 `Private/Windows` · `Private/Linux` 와 같다. 구성이 폴더 이름으로 소스를 걸러 깊이가 달라도 지어지므로 세 곳만 `Platform/<OS>` 로 갈려 있었다 |
| 형식 하나(파일 둘 이하)짜리 폴더는 형제가 모두 기능 폴더인 자리에만 둔다(기능 목록의 한 칸: `Environment/Mask` · `Renderer/Water` · `Dev/Tools/Maintenance`). 파일들 곁에 홀로 선 하위 폴더와, 하위 폴더 하나만 든 빈 폴더는 만들지 않고 부모 폴더에 둔다. 예외는 다섯이다: 층 표의 키(`Animation/Core` · `Physics/Cloth`), 구성 · 플랫폼 폴더(`Client/` · `Server/` · `Editor/` · `<OS>/` 와 그것만 든 기능 폴더), 서드파티 경계(`Codec/ACL` · `Profiling/Tracy`), 거울 폴더(아래 줄), 종류 폴더(`Model/` · `Serialization/` · `Interface/`) | 폴더는 묶을 것이 둘 이상이거나 기능 목록의 한 칸일 때 만든다. 홀로 선 하위 폴더와 빈 중간 폴더는 린트 `folder-layout` 이 `Source/` 에서 막는다(그 밖의 예외는 `FolderLayout.json` 의 `_singleFolderExceptions`). 파일 하나를 찾으려고 빈 폴더 둘을 여는 자리가 네 곳 있었다 |
| 거울 폴더는 비추는 쪽의 경로를 그대로 쓴다: `Dev/Game/…` 은 `Game/Framework/Runtime` · `Client`, `Dev/Tools/Client/<기능>` 은 `Dev/Tools/<기능>` 이나 엔진 기능 이름, `Test/Unit/<경로>` 는 `Source/<경로>`(3 절). 거울에만 있는 폴더 이름을 만들지 않는다. 테스트 `Test<X>.cpp` 는 `X` 가 있는 폴더의 거울에 둔다(하위 폴더까지 같다). 다른 모듈 · 위 층의 픽스처가 있어야 도는 테스트만 그 픽스처가 있는 층의 폴더에 둔다(`Engine/Data/Reflection` 의 Foundation 리플렉션 테스트 — Foundation 은 리플렉션 파서를 링크하지 않는다). 린트 `folder-layout` 강제 — 그런 테스트는 `FolderLayout.json` 의 `_testPlacementExceptions` 에 까닭과 함께 적는다 | 언리얼 `Developer/<모듈>` 과 테스트 폴더가 런타임 모듈 이름을 따른다. 개발 몫 · 테스트를 런타임 경로에서 바로 찾는다 |
| `<기능>/Component` 에는 `*Component` 만(린트 `folder-layout` 강제) | 씬 서브시스템 · 질의는 `<기능>/Scene` |
| 파일 이름 = 주 형식: `X.h` 는 형식 · 이름공간 `X` 를 선언하고(인터페이스는 `IX.h`), 짝 헤더 없는 `X.cpp` 는 `X` 를 정의하거나 `X` 의 앞머리 · 꼬리 형식 멤버를 정의하거나 진입점이다. 같은 헤더의 작은 형식(값 · 열거 · 등록 줄)은 주 형식 곁에 두고 형식마다 나누지 않는다. 어긋나면 파일 이름을 주 형식(가장 큰 형식이나 다른 형식이 기대는 형식) 이름으로 바꾸고, 주 형식이 없는 모음(상수 · 열거 묶음)은 쓰는 주인 형식의 헤더로 합친다. `*Fwd.h` · `*Macros.h` · `*API.h` · `*Exports.h` · `pch.h` · 생성 파일 · 등록 파일(`_registrationFileSuffixes`)은 빼고, 일부러 모은 헤더는 `_multiTypeHeaders` 에 까닭과 함께 올린다. 끝 낱말 `Types` · `Support` · `Defines` · `Helpers` · `Misc` 파일 이름 금지(`_bannedFileStems`, 온라인 키트 `<Kit>Types.h` 만 예외). 린트 `folder-layout` 강제, 지금 위반은 기준선 `FolderLayoutBaseline.json` | 파일 이름으로 주 형식을 찾고, 작은 형식은 한 헤더에 모아 파일 수를 늘리지 않는다 |
| 키트 폴더는 평평하게: 장르 키트는 카탈로그 · 규칙 파일(엔진 시계 · 렌더를 모른다)을 키트 바로 아래, 하위 폴더는 `Component/`(디렉터 · 컴포넌트) · `Client/`(뷰 · 입력 · HUD — 따로 짓는 `Game_Client_<X>`, 디렉터의 명령 · 읽기 API 만 쓴다) · `Editor/` 와 하위 게임만(테스트는 `Test/Unit/<키트 경로>/`). 뼈대는 `create-kit`. 온라인 키트는 `Runtime/` · `Server/` 바로 아래(뼈대 `create-kit --group Feature/Online`) | 키트는 파일 10 ~ 20 개 |
| 공용 코드의 세 자리: 모든 게임 공통은 `Runtime`(규칙) · `Client`(뷰), 한 장르의 키트 둘 이상이 쓰는 코드는 그 장르의 바탕 키트 `Kits/Genre/<장르>/<장르>Base`(모듈 `Game_<장르>Base`, 뷰 몫은 그 `Client/`), 게임 하나의 것은 그 키트나 `Samples/Hub/<게임>`. 바탕 키트는 장르에만 있는 공통 코드가 실제로 서는 장르에만 만든다(Action · RPG · Strategy). 장르 키트의 `Game_*` 의존은 제 장르 바탕 키트 하나이고 `create-kit` 이 넣는다(강제: 어기면 configure 의 `resolve-modules` 가 멈춘다) | 언리얼 Lyra 의 `ShooterCore` 가 같은 자리다. `Runtime` 에 두면 `Runtime` 이 장르 낱말을 갖고 `Kits` 를 못 보는 가드(`TargetLayers.toml`)와 어긋난다 |
| `Runtime` · `Client` 의 형식은 게임 소비자(키트 · `Samples/Hub` 의 게임 폴더)가 하나이고 시연(`Samples/Hub/FeatureDemo`)이 쓰지 않으면 그 키트 · 게임 폴더로 내린다(테스트는 `Test/Unit/<같은 경로>`). 소비자가 0 이거나 시연이 쓰거나 `Runtime` 의 다른 파일이 include 하면 둔다 | 한 게임의 규칙을 고칠 때 여는 폴더가 하나다. 시연이 쓰는 부품을 게임 폴더로 내리면 시연이 다른 게임 폴더를 include 한다 |
| 모듈 매니페스트 `<모듈>.module.json` 은 그 모듈의 소스 폴더에 둔다(한곳에 모으지 않는다). 기본값과 같은 키(`_version` 1.0.0 · `_bEnabledByDefault` true, `module_manifest.py`)는 적지 않는다. 모듈 폴더의 `CMakeLists.txt` 는 매니페스트로 말할 수 없는 설정(서드파티 `find_package` · 더 붙일 정의)이 있을 때만 두고, 나머지는 `sw_add_modules_of_type` 가 매니페스트로 만든다. 키트를 더할 때 키트 폴더 밖에서 고치는 등록은 없다: 키트 공유 모듈(`Game_<키트>`)은 게임 매니페스트에 적지 않아도 게임 의존이고(적으면 configure 가 멈춘다. 게임이 쓰지 않는 키트는 제 매니페스트에 `_bGameDependency: false`, `module_manifest.add_game_kit_dependencies`). 키트 매니페스트는 `_description` 과 폴더가 정하지 않는 의존만 적는다: 이름 · 종류 · 구성 · 대상과 늘 있는 의존(`GameFramework`, `Editor/` 는 `EditorModule`, `Client/` · `Server/` · `Editor/` 는 제 공유 모듈)은 폴더에서 채우고, 적으면 configure 가 멈춘다(`module_manifest.KIT_FOLDER_TYPES`), `XMLCatalog` 의 이진 쿠킹 루트는 `kXMLRootName` 선언에서 구워지고(`generators/cmake_tables.py`), 데이터 파일은 접미사 줄 없이 `definitions/` 에 둔다(5 절) | 모듈을 옮기거나 지울 때 매니페스트가 함께 가고, 모듈을 더할 때 중앙 목록을 고치지 않는다 |
| 키트 · 게임의 모듈 폴더 이름이 모듈 이름과 대상을 정한다. 키트는 `Kits/<성격>/<묶음>/<키트>/` 와 그 아래 `Runtime/`(`Game_<키트>`) · `Client/`(`Game_Client_<키트>`) · `Server/`(`Game_Server_<키트>`) · `Editor/`(`Game_EditorPlugin_<키트>`, EditorExtension)만 매니페스트를 둔다. 키트 바로 아래 매니페스트는 `Game_<키트>` 다. 파일 이름은 폴더가 정하는 모듈 이름과 같다. `Plugin/Editor/<이름>/` 은 `Game_EditorPlugin_<이름>`, 게임 모듈은 `Game/Samples/<게임>/` 이다. 키트의 개발 몫은 `Source/Dev/Features/<영역>/` 의 개발 기능 DLL(`DevFeature_<X>`)이다. 어긋나면 configure(`resolve-modules`, `module_manifest.read_module_manifest`)가 멈춘다 | 이름과 폴더가 따로 놀면 대상이 다른 소스가 섞인다 |
| 개발 기능은 `Source/Dev/Tools/`, 영역 · 키트 하나의 개발 몫은 `Source/Dev/Features/<영역>/`. 게임 자체의 개발 코드는 게임 모듈 안 `Dev/` 에 두고 게임 모듈과 함께 컴파일 · 리로드한다. 따로 개발 기능 DLL 로 떼지 않는다(개발 기능 DLL 은 영역 · 키트 몫, 사용자 결정 2026-12-30). `Dev/` 폴더는 `Config/Build/DevFolders.json` 에 까닭과 함께 적은 자리만(린트 `folder-layout` 강제) | DevTools 는 GF · 게임 · GameHost · App 을 못 본다 — 엔진이 확장점을 내고 DevTools 가 붙는다 |
| 개발 전용 소스(`Dev/Game` · `Dev/Features`)는 등록하는 것으로 이름 짓는다: 개발 명령 `<X>DevCommands`, 자동화 감시 값 `<X>Watches`, 둘을 한 형식에 얹는 짝 클래스 `<X>DevEntries`, HUD 섹션 `<X>DebugSections`, 시나리오 단계 `<X>AutomationSteps`, 캡처 · 끝내기 차단 `<X>CaptureBlock` · `<X>FinishBlock`. 짝 헤더 없이 등록만 하는 다른 .cpp 도 같다: 에디터 명령 `<X>Commands`, 게임 기능 `<Kit>GameFeature`, 데이터 종류 `<X>DataRegistration`, 에디터 자체 테스트 `<X>SelfTests`, 시각화 `<X>Visualizer`, 맵 검사 `<X>MapCheck`, 게임 액션 `<X>GameActions`, 영역 모듈 `<X>ZoneBehaviors`, 자동 플레이 `<X>Autoplay`, 화면 전환 `<X>ScreenSwitch`, 렌더 패스 실행 원형 `<X>PassExecutor`, 노드 종류 묶음 `<X>Nodes`(표 `_registrationFileSuffixes`) | 파일 이름으로 그 기능의 명령 · 감시를 찾는다 |
| 실행 중 바꾸기 · 핫스왑은 개발, 기동 때 고르기는 제품 | 언리얼도 RHI · 모듈 교체는 재시작 |
| 에디터 작업 공간(`Editor/Base/Workspace`)은 일마다 하위 폴더에 두고 뿌리에는 서브시스템 창구(`EditorSubsystems.h` · `IEditorPanelSubsystem.h`)만 둔다. 뷰포트 Model 은 `Gizmo/` · `Visualizer/`, 패널은 `Panels/<묶음>/<창>` 에 두고 묶음은 `Asset` · `Diagnostics` · `Level` · `Session` · `Config` 다섯이다(설정 계열 창은 창마다 폴더 — `Panels/Config/Preferences` · `UserSettings` · `Modules` · `GlobalVariables`), 짝을 이루는 기능(시나리오 재생기 · 녹화기)은 한 폴더 | 층은 `Base/<하위 폴더>` · `Shell/<하위 폴더>` 단위라 그 안에서 나눠도 층 표가 그대로다 |
| 층 경계는 실제 순환 · 독립 배포 요구가 확인된 층만 별도 링크 타깃으로 나눈다 | 타깃 수만 는다 |
| 한 기능의 아래 층 · 위 층 몫은 그 기능 폴더의 하위 폴더에 두고 층 표에 그 경로를 적는다(`Animation/Core`). `XCore` · `XNotify` 를 `X` 옆에 평행하게 만들지 않는다. 서버가 보는 창구는 주인 폴더의 `Interface/` 이고, 여러 기능의 창구를 모은 폴더를 만들지 않는다(사용자 결정 2026-12-23) | 층 표는 가장 긴 접두어가 이기므로 최상위를 나눌 까닭이 없다 |
| 옮기지 않는 것: `Core/Base/EnumUtil.h`(생성 헤더가 include 하는 잎, `<type_traits>` 만 include), `Engine/UI/Screen/UIScreenSwitches`(확장점 자체), `Core/Diagnostics/SubsystemTimingReport` · `Engine/Diagnostics/Profiling/FrameProfileReport`(보고 값 형식), App 의 `Dev/` | |

## 5 콘텐츠

이 절의 강제는 명령 하나 `py -3 -m Scripts check-content`(`Scripts/verify/check_content.py`)가 한다. 커밋 훅은 스테이지된 파일을, 묶음 검증은 저장소 전체를 본다. 새 콘텐츠 규칙은 린트가 아니라 여기의 갈래로 더한다.

- **설정과 데이터**: `Config/` 는 프로그램 · 도구 · 빌드 · 서버 배포가 어떻게 도는지를 정한다. 콘텐츠를 올리기 전에 읽을 수 있고 에셋 id 로 참조하지 않는다. `Content/` 는 게임이 무엇인지를 정한다(작업자가 손보고, 쿠킹해 팩에 담고, 에셋 id 로 읽는다). 게임 팩마다 다른 값은 `Content/` 에 둔다. 한 사실(데이터가 어느 팩에 있는지 등)은 한 곳에만 적고, 파일 위치나 팩 매니페스트에서 알 수 있는 것을 설정 줄로 다시 적지 않는다.
- **`Content/` 아래는 도메인이 먼저다**(사용자 결정 2026-12-25): `Content/<도메인 폴더>/<종류 폴더>/<형식 폴더>/<상대 경로>`. 도메인 폴더는 `engine` · `common` · `editor` · `game/<게임>` · `game/<게임>/dlc/<이름>` 이고, 종류 폴더는 모든 도메인에서 같은 셋이다. 도메인 폴더 하나가 통째로 서브모듈이 될 수 있게 도메인의 파일을 그 폴더 밖에 두지 않는다. 표는 `Config/Build/ContentFolders.json` 의 `_typeFolders` · `_domains` 하나이고(C++ `AssetPaths` · 파이썬 `common/content_layout.py` · CMake `ContentLayout.cmake` 가 읽는다) `check-content` 가 자리를 막는다.
- **플랫폼 전용 에셋은 도메인 폴더 아래 `platform/<플랫폼>/` 에 둔다**(사용자 결정 2027-01-02): `Content/<도메인 폴더>/platform/<플랫폼>/<종류 폴더>/<형식 폴더>/<상대 경로>`. 플랫폼 이름은 `TargetPlatform.cmake` 의 표를 소문자로 적는다(`android`). DLC 도 자기 폴더 아래에 둔다(`game/<게임>/dlc/<이름>/platform/<플랫폼>/`). 덮는 파일은 같은 도메인에 기본 파일이 있어야 한다(없으면 쿠킹 오류 — 다른 플랫폼에서 id 가 풀리지 않는다). 에셋 id 는 같고, 그 플랫폼의 팩만 같은 상대 경로의 파일로 바꿔 담는다(언리얼 `Platforms/<플랫폼>/Content`). 압축 형식 · 해상도처럼 원본 하나에서 구울 수 있는 차이는 복사본을 두지 않고 설정 데이터로 정한다.

  | 종류 폴더 | 무엇 | 에셋 id | 배포 |
  | --- | --- | --- | --- |
  | `resource` | 게임이 읽는 콘텐츠 | `<도메인>/x` | 팩에 굽는다 |
  | `dev` | 시나리오 · 시험 자료 | `dev/<도메인>/x` | 자동화 구성만 굽는다 |
  | `raw` | 임포트 원본(개발 전용의 원본은 `raw/dev`) | `raw/<도메인>/x` | 굽지 않는다 |

- id 의 도메인은 `engine` · `common` · `editor` · `game` · `dlc/<이름>` 이다. 게임 폴더 이름은 id 에 나오지 않는다(고른 게임이 `game` 이다, 언리얼 `/Game/`). 게임을 더할 때는 `Content/game/<게임>/` 과 `Config/Game/<게임>.json` 을 짝으로 만든다(`check-content` 가 짝을 본다).
  - 게임 목록은 프리셋 폴더(`Config/Game/*.json`)에서 읽고(`common.content_layout.list_game_names`) 이름 목록을 따로 적지 않는다. 배치는 게임마다 하나이고(`get_content_layout( root, game )`) `game` · `dlc/<이름>` id 는 그 게임의 폴더로 풀린다. 게임을 주지 않으면 빌드가 고른 게임(`GAME_NAME`)이다.
  - `check-content` 의 자리 · 모양 갈래는 모든 게임을 본다. 에셋 id 로 색인하는 갈래(정체성 · 참조 · 층)와 옮기기 도구 · 빌드 · 쿠킹은 고른 게임만 본다. 게임이 둘이 되면 그 명령이 그 사실을 문제로 알리므로, 그때 그 갈래를 게임마다 돌게 고친다.
- **`Content/` 에 자체 형식을 새로 만들기 전에 사용자에게 보고하고 확인을 받는다**(사용자 지시 2027-01-02). 자체 확장자 · 이름 접미사(`a.astc.dds` 같은 겹확장자) · 우리만 읽는 파일 머리나 번호 · 새 폴더 규칙이 모두 해당한다. 보고에는 현업 표준 형식과 그것을 쓰지 않는 까닭을 적는다.
- `Content/` 아래는 전부 소문자(`[a-z0-9_.-]+`)다. 예외는 `README.md` 하나.
- 파일 · 폴더 이름의 낱말은 `_` 로 나눈다(snake_case, 사용자 결정 2026-12-23). `.` 은 형식 접미사 앞에만 쓴다. 붙여 쓴 이름은 `check-content` 가 막고(강제), 사전 · 업계에서 한 낱말이면 `ContentFolders.json` 의 `_singleWords` 에 올린다.
- **도메인 역할은 콘텐츠 레이어와 다른 종류다.** 레이어(`common` · `editor` · `engine` · `game` · `dlc/<이름>`)는 `Content/` 아래 폴더이고 팩 · 검색 순서에 든다. 역할 도메인(사본 `scratch` · 그 아래 가져오기 그릇 · 녹화 `saved` · 에디터 자동 저장 `autosave` · 시나리오 픽스처 `fixture`)은 콘텐츠 트리 밖 디스크 폴더를 id 첫 마디로 붙인 것이고 팩에 담지 않는다. 이름은 `Config/Build/ContentFolders.json` 의 `_typeFolders`(원본 · 개발 전용의 앞 마디) · `_domainRoles`(나머지) 표 하나가 정한다. 코드는 C++ `AssetPaths::getDomainName( AssetDomainRole::… )`, 파이썬 `common.content_layout.load_domain_roles` 로만 묻고, 이름 리터럴은 린트(`code-patterns` 의 `domainNames`)가 막는다. 시나리오 XML 의 `as="scratch/…"` 는 데이터라 글자로 적고, 표와 다르면 시나리오 읽기 검사가 거절한다. 새 역할은 표에 줄을 더하고 `AssetDomainRole` 열거자를 같은 철자 · 같은 순서로 더한다(어긋나면 `AssetPaths.cpp` 의 `static_assert` 가 컴파일을 멈춘다).
- **개발 전용 콘텐츠는 그 도메인의 `dev/` 에 둔다**. 시나리오와 그 자료는 `automation/<묶음 또는 주제>/`(엔진 · 에디터 기능은 `engine`), 편집기 · 기능 시험 에셋은 `resource/` 와 같은 형식 폴더다. 도메인마다 팩 하나(`dev/dev_<도메인>.pack`, 매니페스트 `<도메인>/dev/<도메인>.pack.xml` 의 `automationOnly`)로 굽고 배포 패키지에는 넣지 않는다. 배포 콘텐츠는 개발 전용을 가리키지 않는다(`check-content`).
- **임포트 원본은 그 도메인의 `raw/` 에 둔다.** 산출물 `<도메인>/resource/<형식>/<경로>` 의 원본은 `<도메인>/raw/<형식>/<경로>`, `<도메인>/dev/…` 의 원본은 `<도메인>/raw/dev/…` 다. 경로를 저장하지 않고 규칙으로 계산한다(C++ `AssetIdentityRules`, 파이썬 `ImportedFolder.make_source_path`). 원본의 형식 폴더는 `ContentFolders.json` 의 `_rawFolders` 이고, `<형식>_raw/` 폴더는 두지 않는다. 팩에 담는 음성 원본 `voice/` 만 `resource/` 에 남는다. 옮기기는 `move-asset raw/<옛> raw/<새>` 이고, 콘텐츠 쪽 폴더를 옮기면 같은 자리의 원본도 따라간다.
  - 원본은 이름을 그대로 둔 채 내용만 Zstd 로 압축해 둘 수 있다(`App --compress-sources`, 보기만 `--check-compressed-sources`). 대상 확장자는 `Config/Dev/DevConfig.json` 의 `_sourceStore._listCompressedExtension` 이고 이미 압축된 형식(png · jpg · ogg)은 적지 않는다. 대상 확장자의 새 원본은 압축해 커밋한다(강제 `check-content`, 있던 날 파일은 기준선). 임포터는 원본을 `AssetSourceLocator::readBytes`(원본 해시 · 임포트 스탬프는 `computeHash`), 스크립트는 `asset_guid.read_source_bytes` 로만 연다(둘이 풀어서 준다). 바깥 도구(Blender 등)로 열려면 `py -3 -m Scripts decompress-sources <파일 · 폴더>` 로 날 파일로 되돌리고, 커밋하기 전에 다시 압축한다. 엔진 형식 `.dds` 는 압축해 두지 않는다. 실행 중 파일의 구간을 바로 읽으므로 압축하면 로드가 느려진다.
- **임포트 산출물은 원본과 같은 상대 경로의 `resource/`(개발 전용은 `dev/`)에 두고 원본과 함께 커밋한다.** 따로 된 산출물 뿌리 · id 도메인은 두지 않는다(받은 클론이 다시 임포트하지 않는다). 바이너리 산출물(`.dds` · `.mesh` · `.animclip` · `.fracture` · `.meshcollision` · `.heightfield` · `.layerweights` · `.groom`)은 Git LFS(`.gitattributes`)이고, 글 산출물과 `import.stamp` 는 그대로 커밋한다. 산출물은 자기 정체성(곁 `.meta`)이 없고 GUID 는 원본 `.meta` 의 산출물 표 줄이다. 원본을 지우거나 옮겨 남은 산출물과 표 어긋남은 `py -3 -m Scripts import-outputs` 가 찾아 지울지 묻는다. 참조 없는 소스는 옮기지 말고 지운다.
  - 덮어쓰기 확인: 임포터는 자기 정체성을 든 파일(손 에셋)을 덮거나 지우지 않는다. 그런 파일을 덮게 되면 그 원본을 임포트하지 않고 묻는다. 명령줄은 `py -3 -m Scripts import-assets` 가 App 을 돌려 그 파일 목록(로그 id `AssetImportEntry.OverwriteTarget`)을 보이고 터미널에서 묻는다. 에디터 핫 리로드는 워커의 결과를 에디터 스레드로 넘겨 확인 창으로 묻는다. 허락하면 보인 파일과 `.meta` 만 지우고 다시 임포트한다. App 은 묻지 않는다(명령줄 임포트에는 대화가 없다): `App --import-*` 와 자동 실행(`-unattended` · 시나리오)은 덮지 않고 목록을 대며 실패한다. 표준 입력이 터미널이 아닌 실행(에이전트 · Git Bash mintty)도 묻지 않고 실패한다. 기다리지 않는다.
  - 텍스처: 런타임은 DDS 만 읽는다. `App --import-textures` 가 쓰고 `App --check-textures` 가 어긋남을 잡는다. 원본 `.meta` 가 쓰임(임포트 예외 `type`, `TextureType`)을 선언하고 `Config/Editor/TextureImportConfig.json` 이 쓰임마다 압축을 정한다. 선언이 없으면 임포트 오류다(파일 · 폴더 이름으로 고르지 않는다). 선언이 내용과 어긋나면(노멀 맵을 Color · ORM · Roughness 로, 노멀 맵이 아닌 것을 Normal 로) 임포트가 경고 `TextureImporter.TypeContentMismatch` 를 남기고 선언대로 굽는다 — `.meta` 의 `type` 을 고친다.
  - 모델: glTF 는 `<도메인>/raw/models/` 에 두고 `App --import-models` 가 `models/<name>.mesh` 를 쓴다(`--check-models`). PBR glTF 머티리얼은 `engine/materials/default/pbr_material.material` 에서 `materials/<name>/<material>.material` 이 된다(모델의 상대 경로를 그대로 따른다. 클립 `animation/` · 스켈레톤 `rigs/` 도 같다. 계산은 `AssetIdentity.json` 의 `_listFormatFolder` 줄).
- **임포트 결과도 손 에셋처럼 둔다**(사용자 결정 2026-12-26): 이름에 해시를 붙이지 않고 `imported` 같은 공유 저장소를 두지 않는다. 다른 것은 폴더로 나누고, 같은 폴더에 두면 사람이 읽는 이름으로 가른다.
  - 자리는 텍스처와 같은 규칙(`raw/<형식>/<경로>` ↔ `resource/<형식>/<경로>`) 하나다. 원본 하나가 결과 여럿이면 원본 이름 폴더 아래 원본 안의 이름으로 둔다: 클립 `animation/<모델>/<클립>.animclip` · 머티리얼 `materials/<모델>/<머티리얼>.material` · 스켈레톤 `rigs/<모델>/<이름>.skeleton.xml` · 모델이 꺼낸 이미지 `raw/<도메인>/textures/<모델>/<이미지>.png`(→ `textures/<모델>/<이미지>.dds`).
  - 내용이 같아도 원본이 다르면 각자 갖는다. 한 원본 안에서 결과 이름이 겹치거나 꺼낼 이미지가 손 텍스처와 겹치면 덮거나 번호를 붙이지 않고 임포트 오류다(원본의 이름을 고친다). 이름이 바뀌거나 사라진 결과는 그 원본을 다시 임포트할 때 지운다.
  - 임포트한 머티리얼 · 클립은 다시 임포트하면 새로 쓰인다. 값을 고치려면 Extract Materials 로 손 머티리얼을 만들고(원본 `.meta` 의 리맵), 손 애니메이션 셋은 클립 경로가 아니라 `set` 으로 빌려 온다.
- **Content 의 폴더 이름은 밑줄로 시작하지 않는다**. 리타깃해 구운 클립은 `common/animation/retargeted/<프로필>/<원본 클립 이름>.animclip` 이다(`EngineConfig._retargetedClipFolder`). 한 게임만 쓰는 에셋은 `common/` 에 두지 않고 `game/` 에 둔다(덮어쓰기 층 `game/layers/<게임>/…` 포함).
- **애니메이션 세트**(`*.animset.xml`): 손으로 쓴 세트는 `_base="<set>"` 로 상속하고 `<clip name set [source]/>` 로 빌려 온다(`path` 금지). 클립은 이름으로 찾는다.
- **도메인 안의 자리(사용자 결정 2026-12-23)**: 종류 폴더와 형식 폴더 사이에 팩 · 미니게임 층을 두지 않고, 미니게임 이름은 상대 경로에 들어간다(id `game/maps/nile_city/…`). 도메인마다 팩 하나로 굽고(`game` 은 게임 프리셋의 `_packRoot`. 이 칸은 없애지 않는다 — 지우면 팩 폴더 이름을 C++ 와 Python 두 곳에 적는다. 사용자 결정 2026-12-30) 임포트는 제 도메인에만 쓴다. DLC 는 최상위 도메인이 아니라 게임 폴더의 `dlc/<이름>/` 이고 종류 폴더는 다른 도메인과 같다.
  - 같은 상대 경로가 여러 도메인에 있을 때 이기는 차례는 `Config/Engine/EngineConfig.json` 의 `_assetSearch._listAssetSearchPriority` 하나다(고른 게임의 DLC → 게임 → common → engine → editor, 도메인마다 배포가 개발 전용보다 먼저). 낱개 파일은 그 차례로 찾고, 팩은 쿠커가 같은 차례로 우선순위를 적는다(`AssetSearchOrder`). 다른 게임의 폴더는 찾지 않고, 팩 매니페스트에 우선순위를 적지 않는다.
  - 매니페스트 `game/game.pack.xml`(id) 하나가 게임의 데이터 줄을 모두 든다. 미니게임 하나의 줄은 `owner` 로 가리고, `<Data>` 줄은 그 팩 안의 에셋만 가리킨다(밖이면 로드 · 쿠킹이 오류로 멈춘다, `ContentPackManifest::makeEntryID`).
  - 형식 폴더 이름은 접미사 → 폴더 표 `Config/Build/ContentFolders.json` 한 곳이 정하고 `check-content` 가 본다(이전 중인 옛 자리는 `CheckContentBaseline.json`). 표에 줄이 없는 이중 접미사(`.x.xml` · `.x.json`)의 자리는 `definitions/` 하나다(`_defaultFormatFolder`) — 데이터 종류를 더할 때 표를 고치지 않고, `definitions` 를 다시 적은 접미사 줄은 그 명령이 막는다. 형식 폴더 안에 다른 형식 폴더(`models/…/materials`)나 `shared_imports` 를 두지 않는다. 새 층 이름은 위 층과 같은 축을 되풀이하지 않는다(`game` 아래 `games/` 같은 층 금지).
  - **형식 폴더 안의 모양**(사용자 결정 2026-12-25). 이름은 `ContentFolders.json` 의 `_layout` 표가 들고 `check-content` 의 `structure` 갈래가 막는다(강제).
    - 폴더 하나에 파일과 하위 폴더를 섞지 않는다(예외 `automation` · `localization`). 하위 폴더 이름은 형식 폴더 이름과 겹치지 않는다. 낱개를 세는 형식 폴더는 복수형이다(`pipelines` · `definitions`).
    - `game` 의 하위 폴더는 미니게임 묶음 이름(`*.minigames.xml` 의 `map` 이 든 `maps/` 의 폴더 이름) 하나를 모든 형식 폴더가 같이 쓴다. 여러 묶음이 쓰는 폴더는 `_gameFolders` 에 까닭과 함께 적는다. 게임과 그 DLC 의 `resource` · `raw` 뿌리가 같은 묶음 이름을 쓰고(DLC 는 자기 이름의 폴더도 쓴다), 묶음은 게임마다 따로 모은다.
    - 개발 전용 맵은 `maps/<주제>/` 바로 아래, 시나리오는 `automation/<미니게임 묶음 또는 주제>/` 에 둔다. 주제는 `_topics` 다. 배포 도메인에 `test` · `sample` 폴더를 두지 않는다.
    - 바깥 원본 팩은 `<배포처>/<팩>/` 두 단이다(`kenney/city_kit`). 배포처 이름은 `_vendors` 에 더한다.
    - 셰이더는 기능 폴더(`common` · `lighting` · `sky` · `post` · `surface` · `sprite` …)에 두고 `#include` 는 셰이더 뿌리부터 적는다.
  - `definitions/` 는 코드의 `*Def` · 카탈로그가 읽는 정의 파일이다. 모호한 `data/` 는 쓰지 않는다(사용자 결정 2026-12-25). 모드의 층 폴더도 같은 이름이다(`layer/game/definitions/…`).
  - 매니페스트의 `<Data>` 줄은 owner(없으면 앞) · GUID 순이고, 종류는 적지 않는다 — 그 파일의 접미사다(`a.monsters.xml` → `monsters`, 코드의 `kDataType`. 폴더 줄만 `type` 을 적는다). 한 매니페스트에 같은 (종류, owner)는 한 줄이다. 줄을 더한 뒤 `py -3 -m Scripts sort-pack-manifest` 를 돌린다. `check-content` 의 `packManifest` 갈래가 막는다(강제).
  - 참조 방향은 낮은 층에서 높은 층으로 거슬러 가지 않는다: `engine` → `engine`, `common` → `engine` · `common`, `game` → `engine` · `common` · `game`, `dlc/<이름>` → 거기에 자기까지. `dev/<도메인>` 은 자기와 낮은 도메인의 배포 · 개발 전용을 연다(차례 engine < common < editor < game). 표는 `ContentFolders.json` 의 `_layerReferences` 이고 `check-content` 의 `layers` 갈래가 GUID · 경로 참조를 모두 본다. 게임 콘텐츠만 쓰는 에셋은 `game/` 에, 게임과 무관한 키트 · 도구도 쓰면 `common/` 에, `engine` 데이터가 쓰면 `engine/` 에 둔다. 옮기기는 `move-asset` 이고 `credits.md` 줄도 옮긴다. `common/` 의 리소스 묶음은 `common/credits.md` 에 한 번 적고 게임 줄은 파일 · 묶음 이름과 함께 그곳을 가리킨다. 콘텐츠 종류의 모듈은 그 도메인 것이다(configure 강제, `Scripts/assets/pack_files.py`).
- **DLC 팩**: 매니페스트 머리에 스토어의 `dlcAppID` 를 꼭 적고, 다른 팩은 적지 않는다. DLC 를 `<Depends>` 로 적는 팩은 없다. 본편은 DLC 의 에셋을 가리키지 않고, DLC 가 본편 도메인의 에셋을 쓰려면 본편이 이미 싣는 것이어야 한다(셋 다 쿠킹 오류). 본편 패키지와 패치에는 DLC 가 들지 않는다 — `-cook-packs -cook-dlc=<이름> -pack-dir=<폴더>` 로 그 DLC 만 굽는다.
  - DLC 뿌리는 게임 뿌리와 같은 상대 경로를 쓰고 같은 쿠킹 규칙을 따른다: `dlc/<이름>/maps/…` 는 `game/maps/**` 의 항상 담기와 씬 청크 패턴에 맞는다(`PackDependencySet::Graph::makeRuleMatchID`). DLC 용 패턴을 설정에 따로 적지 않는다.
  - DLC 의 씬 청크는 본편 계획 뒤에 DLC 팩의 청크로 더한다. DLC 가 기동 때 본편의 미룬 씬 청크에 든 에셋을 쓰면 쿠킹 오류다(DLC 의 씬이 쓰는 것은 된다).
  - 본편 셰이더의 변형을 DLC 만 쓰면 그 바이너리와 리플렉션은 DLC 팩이 싣는다. 본편 팩은 DLC 가 있든 없든 같다.
  - 출시한 본편이 있으면 DLC 는 `-dlc-base=<출시한 base.packbuild>` 와 함께 굽는다. DLC 가 쓰는 본편 에셋 · 본편 팩의 셰이더 변형이 그 내용 목록에 없으면 쿠킹 오류다.
  - 전용 서버는 팩 폴더에 설치된 DLC 팩을 모두 붙인다(`PackManager::makeStartupDLCValidator`).
- **에셋 옮기기 · 이름 바꾸기 · 지우기**는 `py -3 -m Scripts move-asset <옛 id> <새 id>` 로 한다(경로 칸과 `Source` · `Test` · `Scripts` 의 경로 문자열 리터럴을 함께 고친다. 커밋 전에 `check-content` 가 끊긴 참조를 알린다). 새 자리가 `.gitattributes` 의 LFS 패턴을 벗어나면 옮기기 전에 멈추므로 패턴을 먼저 고친다. `SW_LOCKEY` 가 있는 파일을 옮기면 `App --gather-text` 와 `Content/**/localization/*.strings.xml` 커밋이 필요하다.
- **스캔 에셋(Poly Haven, CC0)**: `<도메인>/raw/models/polyhaven/` · `raw/textures/polyhaven/<asset>/` 에 두고 바이너리는 Git LFS, 각각 팩의 `credits.md` 에 올린다. 타일링 표면은 늘린 UV 가 아니라 `pbr_lit` 의 `_worldTileSize` 를 쓴다.
- **라이선스:** 무료 · 공개 라이선스만(CC0 우선. MIT 류 · OFL-1.1 · Apache-2.0 은 라이선스 글을 동봉해 고지 — 전문을 그 도메인의 `resource/credits.md` 에 적으면 빌드가 `THIRD_PARTY_NOTICES.txt` 에 붙인다. 사용자 결정 2026-12-25. OFL 글꼴은 글꼴만 따로 팔지 않고, 고치면(글자 덜어내기 포함) OFL 을 유지하며 예약 이름을 쓰지 않는다. Apache 는 NOTICE 도 동봉하고 고친 파일을 표시한다). 금지: 새 Quaternius QAL(기존 여덟 묶음은 둔다) · CC-BY · NC · ND · 불명확 · 상표 · 초상 · 유명 IP · 직접 그리기 · 유료 생성 API · 빌드나 실행 중의 자동 다운로드. 구현에 필요한 에셋은 이 조건 안에서 묻지 않고 받는다(사용자 결정 2026-12-24). credits 에 파일 · 원본 · 라이선스 URL · SHA-256 · 날짜 · 변환 경로를 적는다(강제 `check-content`: 표의 첫 머리 칸은 `파일`, 라이선스 이름은 `Scripts/lint/tables/CheckContent.json` 의 허용 표, 여러 줄이 함께 쓰는 날짜 · 라이선스 URL 은 `##` 절 머리에 한 번). 쓰는 것만 `Content/common/raw/<종류>/<출처>/<묶음>/`(LFS)에 넣는다.
- **받을 수 있는 에셋:** 넣지 않은 묶음의 원본 URL · 라이선스 · SHA-256 은 `Content/common/resource/asset_sources.md` 에 적는다. 받은 압축은 보관하지 않는다(쓰는 원본의 정본은 도메인의 `raw/` 다). 저장소에 넣을 때 다시 받아 해시를 대조하고, 폴더 LICENSE 와 파일 안 메타데이터(작가 · 라이선스 글)를 다시 대조한다. Blender Human Base Meshes(.blend 안에 CC-BY 글)와 Xelu 의 콘솔 로고 · Glitch 로고(상표)는 쓰지 않는다.
- **현지화 키**: `editor.strings.xml` / `engine.strings.xml` 에 항목 추가 → `App -export-po` → `po/<culture>.po` 채우기 → `App -import-po=<po>` → `App --gather-text` → `App --check-text`(오류 0). 빌드 없는 워크트리 작업자는 원문 · 번역 표에 손으로 줄을 더한 뒤 `py -3 -m Scripts rewrite-localization` 으로 수집 꼴(키 순서 · sourceHash · 번역 메모리 · PO)을 맞추고, 출처 수집과 `--check-text` 는 통합의 빌드가 한다. PO 는 표에서 만든 파일이다. 수집 · 가져오기 · 에디터 저장 · `rewrite-localization` 이 있는 PO 를 함께 다시 쓰므로 번역가가 고친 PO 는 그 앞에 `-import-po` 로 들이고(들이지 않은 편집이 있으면 모두 쓰지 않고 멈춘다. 버릴 편집이면 `rewrite-localization --discard-po-edits`), 표와 PO 는 한 커밋에 담는다(`check-content` 가 본다). 영어 리터럴 UI 글과 번역 없는 키는 두지 않는다.
