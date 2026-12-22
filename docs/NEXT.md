# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결

- `Source` 전체를 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화 기준으로 리팩토링한다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다.
- 폴더별 `code-simplifier` 를 `Source` 전체에 다시 돌린다(폴더가 겹치지 않게, 하위 폴더 60 파일 안팎).
- 컴포넌트 공통화 후보를 조사해 합친다(`*Component.h` 256 개).
- Foundation 위 층의 열거형 `ENUM()` 규칙에서 빠진 Engine 열거 386 개를 처리한다(같은 이름 헤더가 리플렉션 입력으로 겹치는지 함께 본다).
- `LoadBudgets.json` 만 바뀐 묶음은 build · changed · cpu 를 건너뛰게 단계별로 가른다. `Scripts.LoadBudget`(gpu-release) 과 load 는 다시 돈다. `_nonInputPaths` 에는 올리지 않는다(push 게이트가 같은 목록을 본다).
- 코드와 어긋난 주석을 고친다(전부 다시 쓰지 않는다). 먼저 주석이 백틱으로 가리키는 이름 · 경로 가운데 저장소에 없는 것을 스크립트로 세어 고치고, 그 검사를 린트에 올려 다시 어긋나면 지게 한다. 동작 설명이 어긋난 것은 `Source` 리팩토링에서 그 파일을 고칠 때 함께 본다.
- `auto` 가 `CppStyle.md` 규칙을 벗어난 곳만 고친다(규칙대로 쓴 곳은 바꾸지 않는다).
- clang-tidy 진단(`0ac0f77891` 의 preflight 비동기 tidy 에서 1234 건, `615899a010` 때 362 건)을 고치고, `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 감사 020-9 `AssetImportDigestUtil.cpp`: 전체 임포트 시간을 잰다.
- codegraph 1.6.7(설치함)의 인덱스 반영 시간을 다시 잰다. MCP 서버를 다시 띄운 뒤 `%APPDATA%\npm\node_modules\@colbymchenry\.codegraph-*` 남은 폴더를 지운다.
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부.

## 00a. 빌드 산출물 구조 정리(사용자 지시 2026-12-23)

- 런타임 모듈 표 하나: 빌드(`resolve-modules`)가 한 번만 해석해 모듈마다 상대 경로 · 적재 순서 · 호스트 / 타깃 · 꺼진 이유를 담은 파일 하나를 쓴다. `Bin/Modules` 의 매니페스트 사본 · `ResolvedModules.txt` · `ActiveGame.txt` · C++ 해석(`ModuleCatalog`) · `BuildAndRuntimeAgree` 를 지운다. `SourceTree.txt` 의 소스 루트도 이 파일에 합친다. 모듈 창의 켜기 / 끄기 미리 보기가 C++ 해석에 기대는지 먼저 본다. 원본 `Source/**/*.module.json` 은 남긴다.
- `Bin/Modules` · `Bin/Symbols` · `Lib` 를 같은 하위 폴더 규칙(Engine · RHI · Editor · Dev · Game 성격별)으로 나눈다. CMake 함수 하나가 정하고, DLL 검색 폴더(`WindowsHostBootstrap.cpp.in` · Linux RPATH) · 낡은 산출물 지우기 · 핫 리로드 · 쿠커 · 패키징 · 크래시 심볼을 함께 옮긴다.
- `Bin/VulkanLayers` 를 `Bin/ThirdParty/VulkanLayers` 로 옮긴다(JSON 과 DLL 은 한 폴더).
- `ImportLibraryStage/` 를 최상위에서 없애고 타깃별 중간 폴더에 둔다(재링크를 막는 기능은 남긴다).
- `Bin/Packs` 를 하위 폴더(engine · common · game, 씬 청크)로 나눈다. 데스크톱 · Android(`assets/Packs`) · 웹의 팩 훑기 · 패키징 · 서명을 함께 옮긴다.
- `<빌드>/guards/`(파일 13,283 개)를 없애고 직접 include 를 보는 린트로 바꾼다. 같은 위반(층 · 타깃 · 모듈 의존 · 개발 전용)을 모두 잡는지 음성 테스트로 확인하고, 바꾸기 전후의 configure · 전체 빌드 시간을 잰다.
- `<빌드>/Saved/Culprit` 처럼 `Bin/Saved` 밖에 실행 산출물을 쓰는 도구를 `Bin/Saved` 로 옮긴다.
- `<빌드>/generated/` 최상위의 `.list` · `.stamp` 와 타깃 폴더 안의 `.stamp` · `.list` · `.rsp` 를 빌드 중간 폴더로 옮겨, `generated/` 에는 컴파일되는 `.h` · `.inl` · `.cpp` 만 남긴다. 타깃 폴더 120 여 개는 종류별(Engine · Game · Kits · EditorPlugin)로 묶는다.
- `<도메인>.packchunks`(+ `.sig`)를 도메인 기본 팩 안의 항목으로 넣어 파일을 없앤다. 팩 서명이 그 항목까지 덮는지와 받기 전에 목록을 읽을 수 있는지(데스크톱 · Android · 웹)를 먼저 확인한다. `.packbuild` · `.packpatch` 도 같은 기준으로 본다.
- 내용이 빈 `.gen.h`(1,387 개 중 1,257 개)를 만들지 않는다. 헤더가 `.gen.h` 를 include 하는 경우에만 출력으로 선언한다.
- Content 를 `<레이어>/<형식>/<상대 경로>` 로 옮긴다(FolderLayout 5 "목표 구조"). `game/<게임>/` 층, `models/…/materials`(148 개, 같은 `colormap.material` 은 하나로), `shared_imports`(478 개)를 없앤다. 임포터 출력 자리 · 팩 굽기 단위(매니페스트) · 참조 린트를 함께 바꾼다.
- `automation/`(709 개)을 `Content/` 밖 개발 전용 콘텐츠 뿌리로 옮긴다.
- `data/` 의 접미사 없는 카탈로그에 형식 접미사를 붙여 형식 폴더로 옮긴다.
- git 이 무시하는 Content 의 scratch 도메인 잔여물을 만든 쪽을 확인한다.
- 에셋 GUID 자리를 곁 `<파일>.meta` 하나로 통일한다(사용자 결정 2026-12-23: 확장자마다 자리가 다르면 안 된다). `.xml` · `.material` 머리의 `<?asset guid?>`(파일 약 2,200 개)를 `.meta` 로 옮기고 `_listHeaderSuffix` · 머리 읽기 / 쓰기 · 파이썬 거울(`asset_guid.py`)을 지운다. 임포트 산출물은 지금처럼 원본 `.meta` 의 산출물 표가 든다.
- Content 파일 · 폴더 이름의 낱말을 `_` 로 나눈다(`framecomputerenderfeature` → `frame_compute.renderfeature…`). 붙여 쓴 이름을 `move-asset` 으로 바꾸고 린트 `assets` 로 막는다.
- `render/`(1 개) · `renderfeature/`(4 개) · `renderstate/`(1 개)를 `render/` 하나로 합치고 파일에 형식 접미사를 붙인다. `ContentFolders.json` 과 읽는 쪽을 함께 바꾼다.
- 쿠커 · 도구의 규칙표(`datacatalogreferences` · `datacataloginheritance` · `packstorage`)를 `Content/engine/settings/` 에서 `Config/` 로 옮긴다. 쿠커 · 에디터 · `create_kit.py` 의 읽는 경로를 함께 바꾼다.
- `vfx/`(30 개)의 접두어 묶음(`footstep_` · `precipitation_` · `vfxsort_` · `gpu` · `sparks`)을 하위 폴더로 나눈다. 다른 형식 폴더의 같은 모양도 본다.
- `cmake/Templates/WindowsHostBootstrap.cpp.in` 의 `std::wstring` · `std::string` · `std::snprintf` · `std::fputs` 를 고정 버퍼와 Win32 API 로 바꾼다(DLL 검색 폴더 등록 전에 도는 진입점).
- `Config/` 정리: 파일 이름 표기를 `PascalCase` 하나로 맞추고(`android_package.json` · `parser_config*.json` · `search_paths*.json` · `toolchain_config.json` · `editortooldefaults.json`), `Config/Build/` 와 `Config/Rules/Build/` 를 한 곳으로 모은다. `Config/` 에는 손으로 적는 파일만 둔다.
- `AssetReferenceFields.generated.json` 은 커밋하지 않고 `build/` 에만 만든다(사용자 결정 2026-12-23). 린트 · `move-asset` 은 빌드 폴더의 표를 읽고 워크트리는 메인 폴더 빌드의 것을 읽는다. 표가 없으면 그 검사만 건너뛰었다고 알리고 preflight 는 빌드 뒤에 반드시 돌린다.
- 결정성 표 `Config/Build/DeterministicSources.json` 을 없앤다: `-ffp-contract=off` 를 프로젝트 전체에 걸고 표 · 적용 함수 · 유니티 제외 · 관련 주석을 지운다. Release 프레임 시간을 전후로 재고 차이가 잡음보다 크면 되돌린다.

## 00b. 폴더 · 이름 분류(사용자 지시 2026-12-23, 00a 갈래를 합친 바로 뒤)

- `Source/Engine` 최상위 49 폴더를 성격별 분류 아래로 옮긴다(`move-source`, 층 번호는 그대로 하위 키로 적는다). `Test/Unit/Engine` · `Dev/Engine` 거울, `EngineLayers.toml` · `EditorLayers.toml` · `TargetFolders.json` · `[folderGuard]` 를 함께 바꾸고 Release 와 Server 를 빌드한다.
  - `Base/`(그대로) · `System/`(CoreSubsystems→`System/Subsystem`, Config, Console, Module, Launch) · `Data/`(Serialization, Reflection, Content, Asset, Compression, Curve)
  - `Platform/`(Window, Input, InputCore→`Platform/Input/Core`) · `Rendering/`(Graphics, GraphicsCore→`Rendering/Graphics/Core`, Renderer, Visual, VFX)
  - `Animation/`(그대로, AnimationCore→`Animation/Core`, AnimationNotify→`Animation/Notify`) · `Audio/` · `UI/` · `Text/`(Text, Localization→`Text/Localization`)
  - `World/`(Object, Scene, TileMap, Environment, SurfaceReaction→`World/Environment/SurfaceReaction`, Destruction, Navigation, Replay, Physics, Cloth→`World/Physics/Cloth`, Character)
  - `Gameplay/`(Behavior, Dialogue, Sequencer, UserSettings) · `Diagnostics/`(Profiling, Observability, Telemetry, Automation) · `Net/`(Network, Server)
- `Presentation/` 을 없애고 주인 폴더의 `Interface/` 로 나눈다: 오디오 창구 · 에셋 종류 → `Audio/Interface`, `IEngineRenderer` · `Instance*` · `DeviceChangeSequence` → `Rendering/Renderer/Interface`, UI 창구 · 뷰모델 · 레이어 · 보임 → `UI/Interface`. 서버는 `Audio` · `Renderer` · `UI` 를 접두어로 빼므로 `_serverExcludedEngineFolders` 가 `Interface/` 를 남기게 먼저 고친다.
- 폴더 분류 린트: `Engine` 최상위에 분류 밖 폴더, 다른 폴더 이름에 `Core` · `Notify` 를 붙인 평행 폴더가 생기면 `folder-layout` 이 진다.
- `Game` · `Editor` · `Dev` 의 폴더 분류와 현업에 없는 파일 · 형식 이름을 조사해 바꿀 이름 표를 만들고 `rename-symbol` · `move-source` 로 바꾼다(옛 이름은 금지 표).
- 이름(2026-12-23 조사): `*Observer` 인터페이스 → `*Listener`/`*Hook`, `IAfterDeleteAccount` 계열 → `IAccountDeletionHook`, `*Part`/`*PartFactory` → `*Subsystem`/`*SubsystemFactory`, `FightingCPUHand` · `MechArenaBotHand` → `*AIState`, `DerivedSpawnLedger` → `DerivedObjectRegistry`, `EconomyMirror` → `EconomyClientState`, `*Sender` 값 출력 → `I…Sink`, `*ShutdownNotice` → `*ShutdownNotification`, `IContentFolderWatch` → `IDirectoryWatcher`, `IHostDevLayer` → `IDevToolsModule`, `IMeshMergeHooks` → `IMeshMergeHook`, `IBrZoneTerrain` → `IBattleRoyaleZoneQuery`, `IWorldQuery` → `IRaycastQuery`, `EngineView` 중첩 5 개 → 구현하는 창구 이름, 행 범위 `*Window` 3 개 → `*VisibleRange`. 피격 · 가속 · 명령 · 아이템 `*Receiver` 4 개는 Unity `IDamageable` 꼴(`IHittable` · `IBoostable` · `ICommandable` · `IItemCollector`)로 바꾼다.
- 업계가 window 라 부르는 구간(`TimingWindow` · `MotionWarpWindow` · `MoveCancelWindow` · `RhythmJudgeWindow`)은 두고 `NamingCpp.md` 에 예외를 적는다. 나머지 시간 구간 `*Window` 는 `*Interval`/`*Span` 으로 바꾼다.
- `*Port` 넘기기 객체 14 개를 없애고 컴포넌트가 `I<X>` 를 직접 상속하게 한다(언리얼 `UINTERFACE`). 리플렉션의 인터페이스 찾기와 `NamingCpp.md` 의 포트 규칙을 함께 바꾼다.
- 폴더(2026-12-23 조사): `Core/GUID` → `Core/Hash`, `Core/Predefined/*.xxx` → 주인 폴더, `Dev/Tools/ModuleReload` → `Dev/Tools/Module`, `Editor/Panels/{AudioEvents,AudioGraph,AudioMixer}` → `Panels/Audio`, `MaterialGraph` → `Material`, `TileSet` → `TileMap`, `GameFramework/Runtime/Base/Presentation` → 쓰는 기능 폴더, 파일 1 개짜리 폴더(`Base/Grid` · `Base/Event` · `Gimmick/Traversal` · `Gameplay/Tutorial` · `Client/Ability`) → 이웃 폴더, 온라인 키트의 `Provider`/`HTTP`/`Store`/`Driver` 단계를 편다. `ITelemetryUploader.h` → `IUploader.h`, `LedgerTypes` → `LedgerTransferRequest`.
- `IGameRestarter` 와 `GameHostLoop::GameRestarter` 를 없애고 `restartGame` 을 `IHostLoop` 에 둔다(메서드 하나짜리 넘기기 인터페이스). 같은 꼴도 함께 센다.

## 0. 1 ms 측정(큰 것부터, 전후 값을 적는다)

- `615899a010` 기준(Release · D3D12, load 시나리오):
  - `GT.Editor.step.panels` 146 ms(8000 선택. 혼합 값 판정 · 하이어라키)
  - `GT.GPUScene.build` 17.5 ms(인스턴스 20 만. `patchBatchMembership` 13.1 · `publishInstances` 4.3 을 바뀐 배치만)
  - `GT.Animation.evaluate` 14.6 ms(외형 교체 50 명)
  - `GT.Editor.commandEnabledState` 8.1 ms(캐시를 넣었다. 다시 잰다)
  - `CharacterAppearanceComponent` 틱 6.7 ms CPU 합(400 명, 리로드 폴링 제거)
  - `GT.Navigation.writeAgents` 3.0 ms · `GT.Physics.moveCharacters` 2.35 ms(개수 비례, 감시)
  - `RT.Packet.submitGraph` 1.3 ~ 2.2 ms(안쪽 스코프로 다시 잰다) · `RT.PrepareHook` 1.9 ms(스코프부터)
  - `RT.Deform.preparePool` 1.1 ms(고쳤다. 다시 잰다)
  - `GT.TextureStreaming.recordScreenSize` 1.1 ms(고쳤다. 다시 잰다)
- load 시나리오가 밟지 않는 게임플레이 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- 캐시 · 메모리 레이아웃 최적화를 측정과 함께 본다.
- 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. `engine/automation/editor/flowterrain` 의 카메라가 바뀌었는지 본다.
- 처음 확인할 것: `linux-verify` 의 TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`. `cmake --build --preset Android-Release` 의 Android 전용 TU. `passvisibility` · `vfxgpumeshslots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사. `load/locomotion2d` 가 8 명을 그리는지.
- 그림을 본다: `camerashake`, 메시 모디파이어 노이즈(`engine/automation/editor/meshmodifiers`), RigIK 방향 -q(`engine/automation/editor/rigdebugpanel` · `kaykitrig`), TAA(`taalinegrid`) · 구름 기록 칸(`skyclouds`), 픽셀 마을 `walk_Down`(`pixeltown_slice`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 웹 · Android 링크를 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다.
- 네 백엔드 체인을 `-scenario-backends=all -rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-package-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다. 그룹 0 을 명시 레이아웃 · 동적 오프셋으로 바꿨다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1`(되돌림 끔, mimalloc 3.5.3 기본 1000 ms)을 주고 다시 잰다. 그래서 빨라지면 해제 뒤 새 블록의 첫 쓰기 페이지 폴트가 원인이니 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳, 빌드하며).
- 쓰기 입구 비용을 잰다: `App -scenario=engine/automation/editor/saveroundtripcatalog.scenario.xml -EnableEditor -unattended` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`canReach` · `isUnder` 의 `resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다(쓰기 문 서명을 상태를 쥐는 델리게이트로).
- `py -3 -m Scripts server-image` 를 돌린다.
- `App -renderdoc` 로 뜬 dx12 · vk 캡처(`<DevCommand line="renderdoc.capture"/>`, `-unattended` 없이)에 `py -3 -m Scripts render-doc-inspect --png` 를 돌려 패스 트리 · 마지막 드로우 그림이 나오는지 본다(처음 띄울 때 qrenderdoc 분석 동의 창에 한 번 답한다).
- 임포트 산출물을 Content 로 옮긴 뒤(커밋 05a813673e) 남은 확인: 에디터 콘텐츠 브라우저 시나리오(`contentbrowser` · `savedsearch` · `placement` · `flowedit` · `selectionsync` — `content.open game/testbed/models`)를 돌린다. 이어서 `App --gather-text` 결과를 커밋한다.
- 슈터 적 풀링: `shooter3d_enemydeath` · `shooter3d_dismemberment` · `shooter3d_effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 넣는다(`impostor.hlsl` 은 깊이를 내지 않는다).
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.SceneObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 세 판으로 견준다. (2) 지금(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-package-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 9. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer(Kenney 원본), VFX 25 종(MIT, 시트로 굽기)을 받는다.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로 바꾼다.
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `Content_Raw/common/models/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 사용자에게 받을 것

- 에셋(받으면 쓰는 파일만 `Content_Raw/common/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
