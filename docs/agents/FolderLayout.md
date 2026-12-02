# FolderLayout

이름 낱말(Util · Registry · Component)이나 처음 쓰는 쪽이 아니라 **하는 일**로 자리를 정한다. 두 자리가 다 맞으면 낮은 층에 둔다. 층 규칙은 빌드가 막고([CppStyle](CppStyle.md) "Includes and layers"), 표에 없는 폴더는 configure 가 멈추므로 새 폴더는 층을 정하고 들어온다(층 표 `Config/Rules/Layers/*.toml`). 옮기기는 `py -3 -m Scripts move-source --base . <옛>=<새>`(`git mv` 는 훅이 막는다 — `.claude/hooks/ToolPolicyRules.json`).

## 1 타깃

| 타깃 | 두는 것 | 두지 않는 것 |
| --- | --- | --- |
| `Core` | 엔진 · 게임을 모르는 기반(형식 · 컨테이너 · 글자 · 수학 · 스레드 · 파일 · 로그 · 네트워크 전송) | 씬 · 에셋 · 리플렉션 · 게임 낱말 |
| `Engine` | 런타임 제품 기능과 그 확장점 | 에디터만 부르는 함수(`WITH_EDITOR` 없음), 개발 도구 구현 |
| `DevTools` | 엔진 확장점에 스스로 붙는 개발 도구(배포 제외). 클라이언트 전용은 `DevTools/Client`, 머티리얼 그래프 컴파일러는 `DevTools/Material`, 쿠킹 명령 · 쿠커는 `DevTools/Cook`(셰이더는 `DevTools/Client/Cook`) | 게임 · GF · ModuleManager 내부를 아는 것 |
| `ModuleManager` | 모듈 로드 · 매니페스트 · 호스트 공용 기동. 개발 전용 핫 리로드는 `DevTools/ModuleReload/HotReload` | 엔진 기능 |
| `ModuleAPI` | 모듈 C-ABI 계약(헤더만) | 구현 |
| `App` · `Server` | 그 실행 파일에만 있는 호스트 배선 | 엔진 기능, 개발 도구 구현(붙이는 줄만) |
| `Editor` | 에디터 기능 전부(키트 하나의 에디터 확장은 그 키트 `Editor/`) | 런타임이 쓰는 것 |
| `GameFramework` | 장르 공통 틀(`Runtime`) · 키트(`Kits`) · 에디터 플러그인(`Plugin`). 클라이언트 전용은 `Client/` | 범용 수학 · 컨테이너 |
| `Programs` | 따로 빌드하는 도구 실행 파일 | |
| `Games` | 게임 하나(새 게임 폴더를 만들지 않는다 — Playground) | |

## 2 Core 폴더 (층 = `CoreLayers.toml`, 숫자 큰 쪽이 위)

| 폴더(층) | 두는 것 |
| --- | --- |
| `Foundation`(0) | 형식 별칭 · 매크로 · OS 헤더 · enum 깃발 · 글자 하나 수준 도구 |
| `Hash`(0) | 해시 · 씨앗 상수 · 비밀 비교 · PRF |
| `Predefined`(0) | `.xxx` 이름 표 |
| `Concurrency`(1) | 원시 동기화와 경합 검출 훅. 스레드 사이 자료 구조는 `Concurrency/Queue`(Container 위 층) |
| `Math`(1) | 벡터 · 행렬 · 쿼터니언 · 색 · 압축 수치 · 결정적 난수 · 노이즈 |
| `Memory` · `Algorithm`(2) | 할당기 · 메모리 태그 · 블록, 컨테이너에 묶이지 않은 알고리즘 |
| `Container`(3) | 컨테이너 · 핸들 표 · 슬롯 · 링 · 큐 · 그래프 자료 구조 |
| `String` · `Encoding` · `Serialization`(4) | 로그 없는 글자 도구, 바이트 ↔ 글자 인코딩, 바이트 · 비트 직렬화 |
| `Delegate` · `Path` · `GUID` · `Subsystem` · `Spatial`(4) | 이름 그대로 |
| `Log`(5) | 로그 매크로 · 창구 · 백엔드 포트(구현 `Log/Backend` · 출력 장치 `Log/Output` 은 맨 위) |
| `Name` · `Registry`(6) | intern 이름(`hashed_string` · `TagID`), `RegistrationList` · `NameRegistry` |
| `CommandLine` · `Compression` · `Process` · `Time`(6), `GlobalVariable` · `Task`(7), `File` · `Network`(8), `Module`(9), `Diagnostics` · `Event` · `Testing`(10) | 이름 그대로 |

## 3 Engine 폴더 (층 = `EngineLayers.toml`)

| 폴더(층) | 두는 것 |
| --- | --- |
| `Foundation` · `Compression`(0) | 아래 층이 앞으로 선언만 하는 핸들 · 엔진 상수 · 서비스 창구, 압축 코덱 |
| `Reflection` · `Serialization` · `Config` · `Content` · `Console` · `Observability` · `Curve` · `CoreSubsystems` · `Behavior`(1) | 이름 그대로(`Behavior` 는 조건식 · 동작 어휘) |
| `Profiling`(1) | 런타임 계측과 그 포트만 — 보고서를 쓰는 쪽은 DevTools |
| `Asset` · `Text` · `Localization` · `Presentation`(2) | 에셋 · 글 배치 · 번역, 게임 코드가 UI · 오디오 없이 아는 표현 창구(I*Sink · I*Driver · 뷰모델) |
| `Window` · `Input`(3), `Graphics`(4), `Object` · `Scene`(5) | |
| 기능 폴더(6~9) | 컴포넌트는 `<기능>/Component`, 씬 서브시스템 · 시스템은 `<기능>/Scene`, 데이터는 `<기능>/` 바로 아래. 층: 바닥(6) → 애니메이션(7) → 합성(8) → 알림 디스패치(9). 같은 층끼리 include 하면 린트 `layers` 가 멈춘다 |
| `Renderer`(10) | 렌더 스레드 · 프레임 그래프 · GPU 파이프라인 |
| `Module` · `Automation`(11) | 엔진 루프 조립 · 핫 리로드 바인딩 · 자동화 창구. 실행기 · 판정 · 녹화는 `DevTools/Client/Automation` |

GameFramework 런타임(`GameFrameworkLayers.toml`): `Foundation`(0) 게임 서비스 창구 · 게임 채널 이벤트(`Service`) · 게임 모드 바탕 · 프리팹 풀(`GameMode`) · 게임 인스턴스 흐름(`Flow`) · 저장(`Save`) · 게임 데이터 · 격자 · 난수 · 조건 어휘 · 트리거 바탕(`Trigger`) · 디버그 HUD 섹션(`Debug`) → `Online`(1) 세션 · HTTP · 보안 제공자 → `World`(2) 땅 · 환경 값 · 월드 질의 → `Character`(3) 조종 · 이동 · AI · 전투 · 카메라 · 길찾기 → `Gameplay`(4) 어빌리티 · 외형 · 인벤토리 · 퀘스트 · 판 상태 · 연출 · 존 · 게임 인스턴스 조립.

CMake(`cmake/` — 폴더 하나에 파일 종류 하나): `Modules/<Build·Environment·Config>/` 는 `include()` 만 하는 모듈, `Toolchain/` 플래그 · 툴체인, `Scripts/` 는 `cmake -P` 전용, `Templates/` 는 `configure_file` 입력, 빌드 정책 데이터는 `Config/Build/`, 테스트 전용 `cmake -P` 드라이버는 `Test/Integration/<영역>/Run*.cmake`.

C++ 테스트는 `Source/` 밖 맨 위 `Test/` 에 둔다. `Source/` 안에 테스트가 있으면 배포에 들 여지가 있고 든 것처럼 보이기 때문이다. 단위 테스트는 `Test/Unit/<Source 와 같은 경로>/`(개발 구성에서 그 경로의 모듈 타깃이 함께 짓는다), 테스트 틀은 `Test/Framework/`(include 는 `Framework/X.h`, 단위 테스트 도우미 헤더는 `Unit/<모듈 경로>/X.h`), 실행 파일을 띄워 보는 CTest 항목의 등록 · 드라이버 · 픽스처는 `Test/Integration/<영역>/` 이다. 배포 구성은 `Test/` 를 글롭하지도 include 경로에 두지도 않는다. 테스트 경로 판정은 셋뿐이고 서로 같은 자리를 본다: CMake `SW_TEST_SOURCE_REGEX`(SourceTree.cmake), C++ `isTestSourcePath`(Core/Foundation/DevSourcePath.h), 파이썬 `is_test_path`(Scripts/common/paths.py). `Source/` 안 `Tests/` 폴더는 테스트로 읽지 않는다 — 생기면 `py -3 -m Scripts move-source --base . Source/<경로>/Tests=Test/Unit/<경로>` 로 옮긴다. 시연 모드는 패키지와 같은 자리인 맨 위 `Mods/` 다. 어느 테스트를 돌리고 빼는지의 표는 `Config/Rules/TestSelection/`, VS Code 확장 JS 테스트는 확장 옆 `Tests/`, 파이썬은 관례대로 `Scripts/<묶음>/tests/`. `Testing/` 은 CTest 빌드 출력 이름이라 폴더로 만들지 않는다.

## 4 그 밖의 규칙

| 규칙 | 까닭 |
| --- | --- |
| `Util` · `Utility` · `Helpers` · `Misc` 폴더 금지, `Common` 도 새로 만들지 않는다(`Editor/Common` 만). 린트 `folder-layout` 강제(예외 `Config/Rules/Lint/FolderLayout.json`) | 잡동사니 폴더는 하는 일로 찾을 수 없다 |
| `<기능>/Component` 에는 `*Component` 만(린트 `folder-layout` 강제) | 씬 서브시스템 · 질의는 `<기능>/Scene` |
| 파일 이름 = 주 형식: `X.h` 는 형식 · 이름공간 `X` 를 선언하고(인터페이스는 `IX.h`), 짝 헤더 없는 `X.cpp` 는 `X` 를 정의하거나 `X` 의 앞머리 · 꼬리 형식 멤버를 정의하거나 진입점이다. 같은 헤더의 작은 형식(값 · 열거 · 등록 줄)은 주 형식 곁에 함께 둔다 — 형식마다 나누지 않는다. 어긋나면 파일 이름을 그 안의 주 형식(가장 큰 형식이나 다른 형식이 기대는 형식) 이름으로 바꾸고, 주 형식이 없는 모음(상수 · 열거 묶음)이면 그것을 쓰는 주인 형식의 헤더로 합친다. `*Fwd.h` · `*Macros.h` · 내보내기 매크로 헤더(`*API.h` · `*Exports.h`) · `pch.h` · 생성 파일 · 등록 파일(`_registrationFileSuffixes`)은 빼고, 일부러 모은 헤더는 `_multiTypeHeaders` 에 까닭과 함께. 끝 낱말 `Types` · `Support` · `Defines` · `Helpers` · `Misc` 인 파일 이름 금지(`_bannedFileStems`, 온라인 키트 `<Kit>Types.h` 만). 린트 `folder-layout` 강제, 지금 위반은 기준선 `FolderLayoutBaseline.json`, 새 헤더는 도구 정책 훅도 막는다 | 파일 이름으로 주 형식을 찾고, 작은 형식은 한 헤더에 모아 파일 수를 늘리지 않는다 |
| 키트 폴더는 평평하게: 장르 키트는 카탈로그 · 규칙 파일(엔진 시계 · 렌더를 모른다)을 키트 바로 아래, 하위 폴더는 `Component/`(디렉터 · 컴포넌트) · `Client/`(뷰 · 입력 · HUD — 따로 짓는 `GF_Client_<X>`, 디렉터의 명령 · 읽기 API 만 쓴다) · `Editor/` 와 하위 게임만(테스트는 `Test/Unit/<키트 경로>/`). 뼈대는 `new-kit`. 온라인 키트는 `Runtime/` · `Server/` 바로 아래(뼈대 `new-kit --group Feature/Online`) | 키트는 파일 10 ~ 20 개 |
| 개발 기능은 `Source/DevTools/`. `Dev/` 폴더는 `Config/Rules/Build/DevFolders.json` 에 까닭과 함께 적은 자리만(configure 강제) | DevTools 는 GF · 게임 · ModuleManager · App 을 못 본다 — 엔진이 확장점을 내고 DevTools 가 붙는다 |
| 개발 전용 소스(`GameFramework/Developer` · 키트 `Dev/`)는 등록하는 것으로 이름 짓는다: 개발 명령 `<X>DevCommands`, 자동화 감시 값 `<X>Watches`, HUD 섹션 `<X>DebugSections`, 시나리오 단계 `<X>AutomationSteps`, 캡처 · 끝내기 차단 `<X>CaptureBlock` · `<X>FinishBlock`. 짝 헤더 없이 등록만 하는 다른 .cpp 도 같다: 에디터 명령 `<X>Commands`, 게임 기능 `<Kit>GameFeature`, 데이터 종류 `<X>DataKinds`, 에디터 자체 테스트 `<X>SelfTests`, 시각화 `<X>Visualizer`, 맵 검사 `<X>MapCheck`, 게임 액션 `<X>GameActions`, 영역 모듈 `<X>ZoneModules`, 자동 플레이 `<X>Autoplay`, 화면 전환 `<X>ScreenSwitch`(표 `_registrationFileSuffixes`) | 파일 이름으로 그 기능의 명령 · 감시를 찾는다 |
| 실행 중 바꾸기 · 핫스왑은 개발, 기동 때 고르기는 제품 | 언리얼도 RHI · 모듈 교체는 재시작 |
| 에디터 작업 공간(`Editor/Common/Workspace`)은 일마다 하위 폴더(`Selection` · `Notification` · `Layout` · `View` · `Undo` · `Play` · `NetPlay` · `HotReload` · `Asset`)에 두고 뿌리에는 에디터 컨텍스트 · 작업 공간(`EditorWorkspaceSubsystem`) · 서브시스템 창구만 둔다. 뷰포트 Model 은 `Gizmo/` · `Visualizers/`, 설정 계열 창은 창마다 폴더(`Panels/Preferences` · `UserSettings` · `Modules` · `GlobalVariables`). 짝을 이루는 기능(시나리오 재생기 · 녹화기)은 한 폴더 | 층은 `Common/<하위 폴더>` 단위라 하위 폴더를 나눠도 층 표가 그대로다. 언리얼 UnrealEd 도 기능마다 폴더 |
| 층 경계는 실제 순환 · 독립 배포 요구가 확인된 층만 별도 링크 타깃으로 나눈다 | 타깃 수만 는다 |
| 옮기지 않는 것: `Core/Foundation/EnumUtil.h`(생성 헤더가 include 하는 잎, `<type_traits>` 만 include), `Engine/UI/Screen/UIScreenSwitch`(확장점 자체), `Core/Diagnostics/SubsystemTimingReport` · `Engine/Profiling/FrameProfileReport`(보고 값 형식), App 의 `Dev/` | |

## 5 콘텐츠

- Everything under `Content/` is lowercase (`[a-z0-9_.-]+`); the one exception is `README.md`.
- **Commit sources only.** Results and `import.stamp` are generated and git-ignored. Delete an unreferenced source instead of moving it.
  - Textures: runtime reads DDS only; sources under `textures_raw/` at the same relative path; `App --import-textures` writes, `App --check-textures` fails on drift. Import rules (`Config/Editor/TextureImportConfig.json`) must not overlap.
  - Models: glTF under `models_raw/`; `App --import-models` writes `models/<name>.mesh` (`--check-models`). PBR glTF materials become `models/<name>/materials/<material>.material` from `engine/materials/pbrmaterial.material`.
- **Never reference `_shared` import results** (`<domain>/models/_shared/…`, `<domain>/textures_raw/_shared/…`) from hand-written data — reference the material slot or a clip set.
- **Animation sets** (`*.animset.xml`): a hand-written set derives with `_base="<set>"` and borrows with `<clip name set [source]/>`, never a `path`. Look clips up by name.
- **Domains**: `engine` · `common` · `game/<pack>` · `dlc/<name>` each cook into their own pack; an import writes only into its own domain. A game references only `common/` and `engine/`; `common/` never references a game, nor one game another. A source two domains need moves to `common/` with `move-asset`, with its `credits.md` line. A resource pack that `common/` holds is credited once, in `common/credits.md`; a game row names the files and the pack and points there. A content type's module belongs to that domain (configure 강제, `Scripts/verify/content_modules.py`).
- **Move, rename or delete an asset** with `py -3 -m Scripts move-asset <old id> <new id>` (pre-commit lint `asset_reference_scan.py` lists dangling refs). A moved file with `SW_LOCKEY` needs `App --gather-text` and the `Content/**/localization/*.strings.xml` commit.
- **Scanned assets (Poly Haven, CC0)**: `models_raw/polyhaven/`, `textures_raw/polyhaven/<asset>/`, binaries in Git LFS, each in the pack's `credits.md`. Tiling surfaces use `pbr_lit` with `_worldTileSize`, not stretched UVs.
- **라이선스:** 무료 · 공개 라이선스만(CC0 우선, MIT 류는 고지). 금지: 새 Quaternius QAL(기존 여덟 묶음은 둔다) · CC-BY · NC · ND · 불명확 · 상표 · 초상 · 유명 IP · 직접 그리기 · 유료 생성 API · 자동 다운로드. credits 에 파일 · 원본 · 라이선스 URL · SHA-256 · 날짜 · 변환 경로를 적는다. 쓰는 것만 `common/*_raw/<출처>/<묶음>/`(LFS)에 넣는다.
- **받아 둔 에셋:** `/AssetLibrary/INDEX.md`(저장소 밖). 저장소에 넣을 때 폴더 LICENSE 와 파일 안 메타데이터(작가 · 라이선스 글)를 다시 대조한다. Blender Human Base Meshes(.blend 안에 CC-BY 글)와 Xelu 의 콘솔 로고 · Glitch 로고(상표)는 쓰지 않는다.
- **Localization key**: entry in `editor.strings.xml` / `engine.strings.xml` → `App -export-po` → fill `po/<culture>.po` → `App -import-po=<po>` → `App --gather-text` → `App --check-text` (0 errors). No English literal UI text, no key without translations.
