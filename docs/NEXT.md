# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 검증 · push → 시나리오 전부를 네 백엔드로 돌려 골든 기준선 세우기(진 것은 고친다) → 개명 · 폴더 이동(2 절) → GameFramework 층 재정리 → 폴더별 code-simplifier(2 절) → 검증 · push → 시험 틀 개편(5 절) · 성능 측정(0 절) → 미니게임(3 절). code-simplifier 동안에는 기능 갈래를 띄우지 않는다.
- GameFramework 층 재정리: 모든 게임 공통은 올리고, 장르 공통 기능은 다시 만들고, 게임 고유만 하위에 남긴다. `Runtime` 의 Arcana · Taming · Population · Dispatch 는 남긴다. 조사는 세션 보고 `reports/gameframework-*.md` · `kit-rules-*.md`.

## 00. 진행 중인 물결

- 이 세션 한정: 작업자는 모두 fable, 상한 16. 끝나면 이 줄과 `HookRules.json` `_agentPrompt.kinds` 의 fable 등급을 지운다.

## 00-1. 병합 대기 갈래

- `w-pytests`: 병합 빌드에서 `Scripts.*` CTest 항목이 등록되는지 본다.

## 2. 개명 · 구조 정리

- 함수 · 형식 이름을 한 번에 바꾼다. code-simplifier 앞에 끝낸다.
- 입력 액션 이름 상수(`UIActionName` · `CommonInputActions`)를 입력 맵 XML 에서 빌드 때 만들고 손으로 적은 표를 지운다.
- `Source` · `Test` 폴더 이동(개명 뒤 `move-source`):
  - 나눌 곳: `Audio` → Mix · Voice · Spatial · Asset, `Base` → Subsystem · Frame, `System/Config` → Pack · Net, `Scene` → Streaming, `RHI` → Resource · Command · Pipeline, `Editor/Panels` → Asset · Diagnostics · Level · Session · Settings, `Dev` → 영역별, `Engine/Net/Network` → `Net/HTTP` · `Net/Session`(include 방향 먼저), 게임의 `Appearance` → Catalog · Component, `Inventory` → Shop · Currency · Item, `Progression` → Collection · Growth · Reputation, `Match` → HideSeek · BombMission, `Samples/Hub` → Net · Simulation · CardTable · Shooter3D · Component.
  - `Editor/Common` 을 `Editor/Base` · `Shell` 로 풀고 FolderLayout · EditorLayers · `editor_layers.py` · `layer_rules.py` 를 함께 고친다.
  - `Foundation/File` → `Foundation/AsyncFile`.
  - 합칠 곳: `Data/Compression` → `Foundation/Compression`(CMake 압축 라이브러리 연결 먼저), `Foundation/Object` → Base, 글꼴 백엔드 넷 → `Text/Backend`, `Physics/Wind` → Field, `QuickSlot` → Inventory, `Frame/Screen` → PostProcess, `Stealth` · `Survival` 의 `Component/` 펴기.
- 개명 · 폴더 이동 준비: `naming-words` 기준선의 RestaurantSim 3 줄을 키트 폴더 이동과 함께 고친다(`RestaurantSimulation` 은 기존 이름과 겹친다). 파일 배정은 세션 보고 `reports/rename-plan.md`.
- code-simplifier 의 범위: 폴더별로 `Source` 전체. 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 · 단일화 / 공통화를 보고 `new-api-names` 이름 검토 · 컨벤션 위반 · 헤더와 cpp 합치기 · 에셋 참조 guid · `module.json` · `clangd` 잔여 · 어긋난 주석을 함께 끝낸다. 새 헤더 · 파일 분리는 하지 않는다.
- 코딩 컨벤션 위반을 고치고 린트로 올린다: 해시된 이름을 값으로 받기 · `ENUM()` 빠진 열거 · 목록 접두사 · 복수형 이름 · 생성자 괄호 초기화 · Internal 이름 · 포인터 접두사 · 지역 epsilon · 소유자 도우미 풀어 쓰기 · bool 접두사 · 셰이더 낱말과 약어 · `Tools/DCC` 파이썬.
- `LoopbackNetworkState` 의 칸과 `StreamMessageEndpoint::Connection` 의 디코더 · 스크래치 · TLS 세션 칸에 `SW_GUARDED_BY` 를 붙인다.
- `relayTo` 판정이 읽기 앞의 오류 수를 넘겨받게 한다.
- 하나를 더할 때 고치는 곳이 2 이상인 확장 지점을 1 로 줄이고 `CommonStructures.md` 를 맞춘다:
  - `WatchRule` · `TamerComponent::Action`(`serialized_rename.py` 의 `_read_members` 와 리플렉션 파서가 매크로 안 `PROPERTY` 를 읽게 한다)
  - `RHIBackendInfo.h` 의 플랫폼 `#elif` 3 곳
  - `PawnComponent::findOwnerButton` 호출(버튼 이름과 번호를 함께 든 반사 값 형식)
  - `MaterialPacking.cpp` 의 크기 → 셰이더 타입 갈래
  - 열거와 표를 따로 적는 곳, CMake 명단, 띠 구조 버퍼, 손 표 단언, `kFeaturePassTable`, `XMLCatalog` 키트의 카탈로그 원소
- 끝 표식을 "적지 않음" 값으로 쓰는 칸(`ActionTrigger::Count`, `ENUM( Invalid = Count )`)을 `optional` 이나 실제 열거자로 바꾼다.
- 진행 파일: BossRaid · Survivors · BeastHunt · MechArena · ActionPlatformer · ExtractionRaid 디렉터의 시작 검사 테스트를 넣는다.
- 진행 파일: 저장소 열기를 `GameInstance` 로 올리거나 테스트만 쓰는 생성자를 지운다.
- 진행 파일: 깨진 파일(상태 머리가 다른 바이트)을 읽는 테스트를 넣고 `CommonStructures.md` 에 저장하는 디렉터의 규칙을 적는다.
- `EconomyBalanceSyncUtil::applyToInventory`(테스트만 부른다)를 지우거나 잇는다.
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- 게임 프리셋의 `_packRoot` 칸을 지울지 통합 빌드에서 정한다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 옛 `generated` · `Lib` · `Bin/Packs` · `LocalState` · `DerivedData`, `CookedPacks.txt`)을 지우고 다시 쿠킹한다.
- `REFLECT_CONTAINER` 삭제 여부(보류).

## 3. 게임

- 허브 월드 미니게임으로 게임 추가: 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight · SD건담 G 제네레이션 이터널 식. 조사 → 키트 대조 → 설계 → 구현. 이름 · 그림 · 음악은 새로 만든다.
- 게임 요소를 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더)별로 구현한다. 기능마다 단위 테스트 · 콘텐츠 · 시나리오를 만든다.
- 미니게임 열하나에 전용 모델 · 그림 · 음악을 넣는다.
- 승 · 패 값을 정해 시나리오 단언을 채운다: mecharena · klondike · kitdemo_hook · kitdemo_respawn · kitdemo_platformercombat · bombmission · cardrun · hiddenrole · monstercollector · kitdemo_tactics · kartreef · kartsplit · shooter3d_raid · world_boss · floormatch · survivalhorde.
- 고철 원정: 시나리오 시간 · `LoadBudgets.json` 줄 · 자동 플레이 · `scrap_run_slice` 의 벽 단계 · HUD 메시지를 입력이 바뀔 때만 만들기.
- 새 미니게임마다: `hub.minigames.xml` · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오 · `hub_portals` 자리.
- 거점 창고: `EstateStock` · `EstateShipment` 키에 품질을 더한다(수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때).
- 세력 영역 · 여러 지점 순찰을 런타임에 둔다(항구 심부름꾼이 쓸 때).
- `RunBuild` 에 태그별 덧수를 더한다.
- 로그라이트 선택지가 영구 강화를 선행으로 걸게 한다.
- `ActionRogueDef` 에 귀환 금화 상한을 더한다.
- 로그라이트 콘텐츠 규칙 넷(태그 단계 4 안팎 · 영구 강화는 기본 능력치 · 음식은 회복과 능력치 한 벌 · 재사용 대기는 속도)을 `Gameplay.md` 에 적는다.
- `ActionMaskDef` 에 랭크와 `<PerRank>` 를 더한다(버린 가면이 남은 가면을 올린다).
- 로그라이트 `roll` 에 가진 태그의 가중치 배율 칸을 더한다.
- `*.flags.xml` 에 수명(영구 · 판 · 방) 칸을 더한다.
- 임무가 만든 것의 치움 목록을 하나로 모은다(둘째 임무형 미니게임이 생길 때).
- 무료 상용 리소스를 더 넣는다(모델 · 텍스처 · UI 그림은 메인 폴더에서 임포트).
- DLC: 스토어 SDK 의 소유 조회를 붙인다.

## 5. 렌더 · 검증 · 도구

- 렌더 패스 다섯 종류(DepthPrepass · MeshOutline · MeshOutlineDepth · Distortion · WeightedTransparent)를 지오메트리 원형 하나로 합치고, 옛 클래스 이름을 가리키는 셰이더 주석을 고친다.
- 전체 검증을 20 분 안으로 줄인다.
- `read_gpu_plan` 이 바뀐 입력이 자체 테스트뿐이면 그 `Scripts.*` 항목만 돌리게 한다.
- 구성 명령에 `-DSW_UNITY_VERIFIED_COMMIT` 을 잇고 `test_preflight.py` 를 맞춘다.
- 시나리오 실행 시간을 줄인다(`EditorWaitStable` · `WaitUntil` · OpenGL 시작 멈춤 · 작은 시나리오 모으기).
- `gv_timeScale` 을 직접 거는 시나리오 4 곳을 실행기 배속으로 옮긴다.
- 1 배속과 8 배속의 판정을 대조한다.
- 시험 틀 · 시나리오를 개편한다(시간 · 흔들림 · 중복, 층 나누기, 빠지는 단언 0).
- 기능 목록과 대조해 모든 기능에 결과를 단언하는 시나리오(화면 없는 층은 단위 테스트)를 만들고, 없는 기능은 구현한다.
- 부하 테스트: 누수 한도 실측, 애니메이션 LOD 끄고 다시 재기, 미루는 길 시나리오.
- 빈 캐시 셰이더 굽기 시간을 줄인다(FXC 그림자 PCF 변형부터).
- 셰이더가 읽지 않는 머티리얼 표지 define 여섯이 변형을 가르지 않게 한다.
- 파이프라인에 없는 뷰 패스 종류의 PSO 생성 · 쿠킹을 줄인다.
- `shader-assist`: 편집기에서 서버를 띄워 오진 수를 재고, 변형 올리기 · 서버 다시 띄우기 테스트를 만든다.
- `CatalogScannerTest.js` 가 RHI 백엔드를 더해도 지지 않게 한다.
- clang-tidy 진단을 고친다.
- CMake 를 단순화한다: `cmake/Modules/Build` 나누기 · 키트 DLL 배포 줄 서기 · 두 번 적는 표 2 곳 · 구성 시간.
- 린트 · 훅 시간을 줄인다(`layers` 부터).
- codegraph 인덱스 반영 시간을 잰다.

## 0. 1 ms 측정(전후 값을 커밋에 적는다)

- load 초과를 가려 고치거나 예산을 다시 채우고 `_loadBlocksPush` 를 1 로 되돌린다.
- 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- 메모리 태그 예산을 다시 잰다.
- 태그 없는 메모리를 고치고 `Unknown` 비율 상한을 더한다.
- 1 ms 넘는 구간을 줄인다: 내비 군중 · 에디터 그리기 스냅숏 · 패널 · 캐릭터 이동 · 애니메이션 평가 · `submitGraph` · `PrepareHook` · 외형 틱 · `updateUI` · GPUScene.
- load 가 밟지 않는 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` · `BodyDataEditBench` · `ui_widgets` 의 `Job.UI.Paint` 를 잰다.
- 천 부하의 물리 비용을 줄이고 최소 fps 를 60 으로 올린다.
- 성능 후보를 잰다: 인스펙터 다중 선택 비교 · 내비 직렬 훑기 · 비동기 컴퓨트 이득 · GPUScene 배치 값 · 메시 수집의 직렬 구간.
- 에디터 계층 창 · 내비메시 시각화 · 메시 LOD · 먼 라이트 그림자를 주기 · 예산으로 나눈다.
- LightGrid 의 DX12 비용 원인을 가려 고친다.
- instance_churn · locomotion_2d · townsfolk 의 GPU 패스 비용을 줄인다.
- 깊이 · 그림자 패스의 정점 바이트와 프레임 시간을 dx12 에서 잰다.
- 컴퓨트 후보를 옮기고 잰다: 먼 캐릭터 애니메이션 평가 · 인스턴스 LOD 고르기.
- Vulkan `GPU.DepthPrepass` 가 DX12 보다 느린 원인을 가린다.
- 캐릭터 8000 을 재고 팔레트 · 스키닝 · 화면 밖 그림자를 줄인다. 래그돌 다시 세우기 시나리오를 만든다.
- `gv_cloudFarBake` 기본값을 정한다.
- NoChecks 빌드에서 `ContainerBenchTest` 로 vector · small_vector 복사를 잰다.
- `FileWriteTarget::open` 과 `allowWrite` 의 비용을 잰다.
- `load/characters` 로 RHI 검증 겹 비용을 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더, 시나리오는 `dev/automation` 아래)

- 전체 로그에서 `Serialization.*` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed` 를 보고, `-scenario-backends=all -rhi-validation` 에서 장치 소실 · `RHI.AllocationLeak` 0 을 본다.
- 골든을 `golden-review` 로 보고 `regen-goldens` 로 다시 뜬다.
- 그림을 본다: camera_shake · mesh_modifiers · rig_debug_panel · kaykit_rig · taa_line_grid · sky_clouds · pixel_town_slice · water_wake · content_thumbnails · wild_west 동물 · TAA 앨리어싱 제외.
- 배틀로얄 · harvest_valley · sea_voyage · 대시 · forward_multisample(검증 레이어) · 자기 몸 예측 · 마을 규칙 · `imported` 제거 재임포트를 확인한다.
- 비어 있는 시나리오 값을 채운다: 화면 분할 이탈 · 클론다이크 씨앗 · 슈터 · JRPG · 사냥 흥정 · 서부 · 서식지 상실 · 틸트 시프트.
- DX11 · GL 가상 그림자 첫 실행, water_wake 의 `RHI.ValidationHazard`, pass_visibility · vfx_gpu_mesh_slots(dx11 검증)를 본다.
- `load/locomotion_2d` 가 8 명을 그리는지, `impostor_forest` 여유를 본다.
- 슈터 적 풀링: enemy_death · dismemberment · effect_pool.
- 후처리 · HDR · screen_rotation · 렌더 텍스처 뷰를 돌린다.
- 에디터 콘텐츠 브라우저 시나리오를 돌린다.
- `pixel_gallery` 타일 텍스처를 `import-assets --textures` 로 만들어 커밋한다.
- play_reload · capture_window_minimized · `AutomationHotReloadStepsTest.*` 를 본다.
- dev_feature_reload 와 웹 · Android 정적 링크의 `DevFeature.Attached` 를 본다.
- 모듈 관리: configure 출력, `Fuzz.SaveHeader.Smoke`, Server 개발 콘솔, `module.reload SWGame`.
- `Web-Release` · `Android-Release` 링크를 본다.
- Dawn 시나리오 체인과 `web-package-check` 를 돌린다.
- `server-image` 를 돌린다.
- `render-doc-inspect --png` 를 돌린다.

## 4. 리플레이

- Windows 에서 기록한 `.swreplay` 를 WSL 에서 재생해 본다.

## 7. Linux(사용자가 요청할 때)

- `linux-verify` 를 돌려 진 것을 고친다(TestNetTransport · include 대소문자 · dzn · 시퀀서 · 에디터 입력 초점 · theme_park · lavapipe blend · screen_rect_view · 오디오 3 TU · Debug 긴 테스트 시한).
- `.linux` 골든을 다시 뜨고 editor.flowterrain GL 크래시를 본다.

## 8. 플랫폼 · 실기기

- Web-Shipping 의 `web-package-check` 와 `web/dominput` 시나리오.
- `wss://` 세션을 실제 브라우저 · 서버로 돌린다.
- Android 실기기: 패키지 기동 · 회전 · 터치 · 클립보드 · AAudio · IME.
- 실장치에서 Vulkan AMD 브레드크럼 · 타임스탬프 슬롯을 본다.
- PostgreSQL · RESP 로 `OnlineLoadBot ledger_mix` 를 돌린다.
- Linux ARM64 전용 서버를 실기에서 확인한다.

## 사용자에게 받을 것

- 가면 릴레이 한국어 번역 21 줄을 훑어본다(`hub/ko.translation.xml`).
- 손으로 받을 에셋: KayKit itch 전용, 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle(`asset_sources.md`).
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 키, 인코더 라이선스, 공유 DDC, Git LFS · 이력 다시 쓰기, 원본 저장소, 외부 CI, 서버 호스팅.
- 연령 정보를 서버에 모을지 정한다(확률 상품 검사).
- 캐시 상점의 실제 결제 연동 여부.
