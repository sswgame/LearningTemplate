# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다. 도는 갈래 · 병합 대기 · 검증 상태는 적지 않고 git 과 `build/Verify` 로 본다.

## 000. 다음 세션이 먼저 할 일(이 절이 아래의 차례 줄보다 앞선다)

- 사용자 지시(2026-12-27 밤): 계속 진행하고 리팩토링 · code-simplifier · 이름 변경까지 모두 마무리한다. 차례: 검증 · push(메인 폴더 Ninja-Release · Debug 오류 · 경고 0 → `bash Scripts/verify/preflight.sh --no-linux` → 끝 줄 `WINDOWS_OK=<sha>` 의 sha 만 push) → 시나리오 전부를 네 백엔드로 돌려 골든 기준선을 세운다(한 번도 안 돈 시나리오 포함. 진 것은 고치고, 골든은 뜬 그림을 직접 보고 맞는 것만 새로 뜨며 결함이면 코드를 고친다. 볼 곳은 1 절) → 개명 · 폴더 이동(2 절) → GameFramework 층 재정리(아래 줄) → 폴더별 code-simplifier(2 절) → 검증 · push → 미니게임(3 절).
- GameFramework 층 재정리(사용자 지시 2026-12-27): 미니게임뿐 아니라 GameFramework 하위에서 모든 게임 공통을 다시 찾아 올리고, 장르별 공통 기능을 다시 만들고, 게임마다 특색 있는 것만 하위에 남긴다. 조사는 세션 보고 `reports/gameframework-layers.md`.
  - `Runtime` 의 Arcana · Taming · Population · Dispatch(쓰는 게임 0, 27 파일)는 남긴다(사용자 결정 2026-12-27).
- 2026-12-26 차례(사용자 질문)에서 위에 없는 둘: 시험 틀 개편(5 절)과 성능 측정 · 최적화(0 절)는 미니게임 앞에 한다. 지우기 · 합치기(code-simplifier) 동안에는 기능 갈래를 띄우지 않는다.

## 00. 진행 중인 물결

- 이 세션 한정(사용자 지시 2026-12-27): 작업자는 모두 fable, 상한 16. 세션이 끝나면 이 줄과 `HookRules.json` `_agentPrompt.kinds` 의 fable 등급을 지운다.
- push 와 별개로 밀린 일도 함께 진행한다(사용자 지시 2026-12-27). 작업자는 워크트리에 커밋만 하고, 병합은 push 뒤에 한다.
- 조사 보고(세션 scratchpad `reports/`): 시나리오 누락 `survey-scenarios.md` · 시험 틀 개편 10 작업 `survey-testframe.md` · 게임 요소 `research-games.md`(던그리드 출처를 못 읽었다) · 폴더 이동 표 `rename-plan.md`.
- 스크립트 테스트를 `Test/Scripts/<폴더>` 에서 `Scripts/Test/<폴더>` 로 옮긴다(사용자 지적 2026-12-27 "Scripts/Test 처럼 되어야 한다").

## 00-1. 병합 대기 갈래(main 에 들어가면 그 줄을 지운다)

## 2. 개명 · 구조 정리

- 함수 · 형식 이름을 한 번에 바꾼다(사용자 지시 2026-12-25). 정한 이름 전부와 `SceneObject` → `GameObject`(파일 레코드는 `Node` 접미사, 씬 태그 `<entity>` 포함)를 code-simplifier 앞에 끝내, 같은 파일을 이름 때문에 다시 고치지 않는다.
- `Source` · `Test` 폴더 이동(2026-12-25 조사, 개명 뒤 `move-source`): 파일만 모인 큰 폴더를 기능별로 나눈다(`Engine/Audio` · `RHI` · `System/Config` · `Editor/Panels` 를 `Asset`/`Diagnostics`/`Level`/`Session`/`Settings` 로, `Dev` 를 영역별로), `Editor/Common` 을 `Editor/Base` · `Shell` 로 풀고 규칙(FolderLayout · EditorLayers · editor_layers.py)을 함께 고친다, `Engine/Net/Network` 를 `Net/HTTP` · `Net/Session` 으로(include 방향을 먼저 잰다), `Foundation/File` 을 `Foundation/AsyncFile` 로. 키트의 `Component/` 하위 폴더는 그대로 둔다.
  - 나눌 곳: `Audio` → Mix · Voice · Spatial · Asset, `Base` → Subsystem · Frame, `System/Config` → Pack · Net, `Scene` → Streaming, `RHI` → Resource · Command · Pipeline, 게임의 `Appearance` → Catalog · Component, `Inventory` → Shop · Currency · Item, `Progression` → Collection · Growth · Reputation, `Match` → HideSeek · BombMission, `Samples/Hub` → Net · Simulation · CardTable · Shooter3D · Component.
  - 합칠 작은 폴더: `Data/Compression` → `Foundation/Compression`, `Foundation/Object` → Base, 글꼴 백엔드 넷(FreeType · HarfBuzz · MSDF · SheenBidi) → `Text/Backend`, `Physics/Wind` → Field, `QuickSlot` → Inventory, `Frame/Screen` → PostProcess. `Stealth` · `Survival` 의 `Component/` 는 편다.
- 개명 · 폴더 이동 준비(2026-12-27 조사, 기준 w-integ `73cf93adf9a`): `SceneObject` → `GameObject` 와 `ModuleManager` → `GameHost` 는 끝났다. 남은 이름은 `naming-words` 기준선의 RestaurantSim 3 줄이고 키트 폴더 이동과 함께 간다. 폴더 이동은 Source 파일 548 개 + `Editor/Panels` · `Editor/Common` 폴더 단위 표가 세션 보고 `reports/rename-plan.md` 에 있다(파일 배정은 이름만 본 제안). 먼저 풀 것: `Engine/Data/Compression` 이동은 CMake 의 압축 라이브러리 연결을 먼저 옮긴다, `Editor/Common` 분리는 `layer_rules.py` · `EditorLayers.toml` 변경이다, `RestaurantSim` → `RestaurantSimulation` 은 기존 이름과 겹친다, `eraseAt` · `erasePrefix` 는 전체 치환 불가.
- code-simplifier 의 범위(사용자 지시 2026-12-25): 폴더별로 `Source` 전체를 돌고 `new-api-names` 이름 검토, 컨벤션 위반 · 헤더 하나와 cpp 합치기 · 에셋 참조 guid · `module.json` · `clangd` 잔여를 함께 끝낸다. 기준은 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다. 동작 설명이 어긋난 주석은 그 파일을 고칠 때 함께 고친다. 문서의 나머지 줄도 "사용자에게 받을 것" · 보류 · 장비 없는 확인을 빼고 한다.
- 코딩 컨벤션 위반을 고친다(사용자 지시 2026-12-25). 이름은 개명 일괄 뒤 남은 것을 다시 세고, 고친 규칙은 린트로 올린다. 셰이더의 낱말(고유 549) · 약어(58) · 꼴 3 곳과 `Tools/DCC` 파이썬 4 파일도 함께 한다.
  - 많은 것부터(2026-12-27 에 규칙 문서의 글로 다시 센 정규식 어림이다): 이미 해시된 이름을 값으로 받기 359 · `ENUM()` 빠진 열거 359(헤더) + 31(`.cpp`) · 목록 접두사 161 · 복수형 이름 104(647 곳) · 생성자 괄호 초기화 104 · Internal 이름 85 · 포인터 접두사 35 · 지역 epsilon 29 · 소유자 도우미를 풀어 쓴 호출 22(반복자 비교 후보 159) · bool 접두사 20 · `Locked` 함수의 잠금 표시 0 · 이유 없이 버린 읽기 결과 0.
  - 잠금 표시: 테스트 도우미 `LoopbackNetworkState` 의 칸과 `StreamMessageEndpoint::Connection` 의 디코더 · 스크래치 · TLS 세션 칸에 `SW_GUARDED_BY` 가 없다. `relayTo` 는 문맥 전체의 오류 유무로 봐서, 파일마다의 오류 수 차이로 판정하는 읽기는 막지 못한다(읽기 앞의 오류 수를 넘겨야 한다).
- 확장 지점(enum · 등록 표 · 메시지 · 패스 · 설정)마다 하나를 더할 때 고치는 곳을 세어 1 로 줄인다(case · enum · if 비교 줄은 분류 전이다). `CommonStructures.md` 가 실제와 맞는지도 본다. 2 이상으로 남은 것:
  - `WatchRule` · `TamerComponent::Action`(목록 + PROPERTY 칸): `Scripts/source_edit/serialized_rename.py` 의 `_read_members` 가 목록 매크로로 낸 칸을 펴고 리플렉션 파서가 매크로 안 `PROPERTY` 를 읽어야 1 이 된다.
  - `RHIBackendInfo.h` 의 플랫폼 `#elif` 3 곳(툴체인이 따옴표 없는 플랫폼 토큰을 줘야 한 줄이 된다), `PawnComponent::findOwnerButton` 호출(30 여 파일 — 버튼 이름과 찾은 번호를 함께 든 반사 값 형식이 필요하다), `MaterialPacking.cpp` 의 크기 → 셰이더 타입 갈래(목록의 크기 칸과 같은 사실을 다시 적는다).
  - 열거와 표를 따로 적고 `EnumArray::makeKeyed` · `isEnumKeyedTableOrdered` 로 맞추는 곳(115 파일, RHI 백엔드에 많다), CMake 명단, 띠 구조 버퍼, 손 표 단언 7 곳, `RenderPipelineAsset.cpp` 의 `kFeaturePassTable`, `XMLCatalog` 키트의 카탈로그 원소(멤버 · 생성자 목록 · 원소 표 줄).
- 끝 표식을 "적지 않음" 값으로 쓰는 칸(`ActionTrigger::Count`, `ENUM( Invalid = Count )` 3 곳)을 `optional` 이나 실제 열거자로 바꾼다 — 글 · 바이너리 읽기가 열거의 끝 표식을 거절해 왕복과 부딪친다.
- 진행 파일 이름 칸: 시작 검사의 디렉터 테스트는 JRPG · MonsterHunt 둘뿐이다(BossRaid · Survivors · BeastHunt · MechArena · ActionPlatformer · ExtractionRaid 는 디렉터를 세우는 픽스처가 없다). 플랫폼을 받는 생성자는 테스트만 부른다 — 저장소 열기를 `GameInstance` 로 올려 운영 코드도 쓰게 하거나 지운다. 깨진 진행 파일(봉투는 맞고 상태 머리가 다른 바이트)을 읽는 왕복 테스트가 없다. `CommonStructures.md` 에 "저장하는 디렉터는 `startGame` 에서 `findProgressFileName` 이 비면 열지 않는다" 를 적는다.
- `EconomyBalanceSyncUtil::applyToInventory` 는 운영 호출이 0 곳이라(테스트만 부른다) 지우거나 잇는다.
- 금지 이름 표(`NamingWordsBannedNames.json`)를 줄인다(사용자 질문 2026-12-23). 개명 이력 줄은 옛 바탕 갈래를 합칠 때(`rename-symbol --reapply`)만 쓰므로, 병합 안 된 갈래가 없어지는 묶음 끝에 비운다. 다시 만들면 안 되는 모양은 낱말 · 구 규칙으로 올리고, 규칙으로 못 쓰는 것만 손으로 남긴다. `CLAUDE.md` · `NamingCpp.md` · `preflight` 의 해당 문장을 함께 고친다.
- 게임 여러 개 구조의 남은 몫(사용자 결정 2026-12-25): 게임 프리셋의 `_packRoot`(값이 늘 `game` 하나)를 그대로 둘지, 칸을 지우고 `constant::path::kGamePack` 으로 읽을지 통합 빌드에서 정한다. 두 번째 게임을 받을 때 고칠 곳: configure 의 FATAL 두 곳(`cmake/Modules/Config/GenerateConfigConstants.cmake`), id 로 색인하는 린트 갈래 · `move-asset` · `import-assets` 를 게임마다 돌리기(`Scripts/lint/rules/reference_rules.py` 의 `_find_game_list_problems` 문제 줄을 지운다), `PackCooker::mergeGameCookRules` 가 고른 게임의 프리셋만 읽기.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 평평한 옛 `generated` · `Lib` · `Bin/Packs`, `ActiveGame.txt` · `ResolvedModules.txt`, 옛 `LocalState` · `DerivedData`, 아무도 읽지 않는 쿠킹 장부 `Intermediate/Cook/Cooked/CookedPacks.txt`)을 지우고 다시 쿠킹해 새 배치를 확인한다(preflight 뒤).
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부.

## 3. 게임

- 게임 추가(사용자 지시 2026-12-26): 이 세션에서 말한 게임을 모두 허브 월드 미니게임으로 넣는다 — 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight 시리즈 · SD건담 G 제네레이션 이터널 스타일. 조사 → 키트 대조 → 게임별 설계 → 구현. 이름 · 캐릭터 · 기체 · 그림 · 맵 · 음악은 새로 만든다.
- 게임 요소 줄을 모두 구현한다(사용자 지시 2026-12-24). 기능마다 단위 테스트 · 콘텐츠 연결 · `Expect` 시나리오를 만들고, 마지막에 preflight 를 돌린다. 갈래는 게임이 아니라 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더 …)으로 나눈다. 착수할 때 사용자가 말한 게임들에 그 시스템과 이어지는 특이 요소가 더 있는지 웹에서 검색해 빌릴 것을 함께 넣는다(사용자 지시 2026-12-24).
- 미니게임 열하나(지하 등불 · 종루 · 철갑 전선 · 골짜기 · 가라앉은 사원 · 가면 릴레이 · 별길 순례 · 마지막 야영지 · 고철 원정 · 달빛 결투 · 항구 심부름꾼)는 main 에 있다. 남은 몫:
  - 전용 모델 · 그림 · 음악(임포트). 지금은 열하나 모두 이미 든 에셋과 도형을 쓴다.
  - 정해진 승 · 패를 돌려 보며 값을 정해 시나리오 단언으로 채운다: mecharena · klondike · kitdemo_hook · kitdemo_respawn · kitdemo_platformercombat · bombmission · cardrun · hiddenrole · monstercollector · kitdemo_tactics · kartreef · kartsplit · shooter3d_raid · world_boss · floormatch, survivalhorde 이기는 판.
  - 고철 원정: 시나리오 시간과 `LoadBudgets.json` 줄, 자동 플레이로 야드 돌려 보기(`-gv_firstMinigame=scraprun -gv_hubAutoPlay=1`. 보이는 봇을 모두 쏘므로 용접공에게 질 수 있다 — 값은 돌려 보며 정한다), 벽을 값으로 보는 단계를 `scrap_run_slice` 에 더하기, HUD 가 프레임마다 메시지 셋을 만들어 푸는 비용(load 보고에서 걸리면 입력이 바뀔 때만 다시 만든다).
  - 새 미니게임 공통: `hub.minigames.xml` 한 줄 · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오(이기는 판 · 지는 판) · `hub_portals` 자리 확인. 새 규칙은 기본 꺼짐, 배포 전 저장 판은 0 그대로다(CppStyle "Constants"). 뽑기는 게임 안 재화만 쓴다.
- 아이템 품질의 남은 것: 거점 창고의 품질별 재고 · 운송 · 값은 수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때 `EstateStock` · `EstateShipment` 의 키에 품질을 더한다. 세력 영역과 여러 지점 순찰은 항구 심부름꾼이 쓸 때 런타임에 둔다.
- 게임 조사에서 나온 줄(2026-12-27 디컴파일 저장소 넷 · 던그리드 · 스컬 대조, 새 규칙은 기본 꺼짐). 앞 셋은 한 묶음이다(`RunUpgradeCatalog` · `ActionRogueDef`):
  - 아이템에서 오지 않는 태그 수(각인 고정 · 개조): `RunBuild` 에 태그별 덧수 한 벌, `countTag` 가 더하고 `validateTags` 의 상한이 덧수 한도를 본다. 쓰는 게임은 가면 릴레이.
  - 풀 열기: 판의 선택지가 영구 강화를 선행으로 걸 수 있게 `roll` 에 영구 벌을 함께 넘긴다.
  - 귀환 금화 상한: `ActionRogueDef` 에 상한 칸, `captureProgress` 가 자른다. 상한은 영구 강화 능력치로 올린다.
  - 로그라이트 콘텐츠 규칙 넷을 `docs/agents/Gameplay.md` 한 곳에 적는다: 태그 단계는 4 개 안팎에서 끝낸다 · 영구 강화는 기본 능력치 위주로 두고 필수 유틸은 처음부터 준다 · 음식은 회복과 능력치를 한 벌로 · 재사용 대기 보정은 속도로 적는다.
  - 버린 가면이 남은 가면을 올린다: `ActionMaskDef` 에 랭크와 `<PerRank>`.
  - 채우다 만 태그를 미는 뽑기: `roll` 에 이미 가진 태그의 선택지 가중치 배율 칸 하나.
  - 깃발의 수명 범위: `*.flags.xml` 선언에 수명(영구 · 판 · 방) 칸. 미니게임이 끝날 때 손으로 지우는 깃발이 있는지 먼저 센다.
  - 임무가 만든 것의 치움 목록: 항구 심부름꾼의 단계 걸기 · 실패 처리에서 손으로 치우는 것을 목록 하나로. 둘째 임무형 미니게임이 생길 때 한다.
- 무료 상용 이용 가능 리소스를 웹에서 더 찾아 넣는다(사용자 지시 2026-12-25 "지금 너무 적어"). 라이선스는 FolderLayout "5 콘텐츠". 받은 것은 저장소 루트의 `AssetStaging/`(git 제외)에 두고, 쓰는 파일만 새 콘텐츠 배치에 들인다. 효과음 · 음악은 들였고 모델 · 텍스처 · UI 그림은 임포트가 되는 메인 폴더에서 들인다.
- DLC 남은 몫: 스토어 SDK 의 소유 조회(그전까지 배포본은 DLC 를 붙이지 않는다, 견본 AppID 는 자리표시. 전용 서버가 접속한 플레이어마다 소유를 보는 것도 이 조회와 함께 한다).

## 5. 렌더 · 검증 · 도구

- 렌더 패스를 XML 정의로 끝낸다(사용자 지시 2026-11-26 · 12-26): C++ 에는 실행 원형(지오메트리 · 풀스크린 · 컴퓨트 · 복사)만 둔다. 남은 몫: 칸을 더하면 지오메트리 원형 하나로 합칠 수 있는 다섯 종류(DepthPrepass · MeshOutline · MeshOutlineDepth · Distortion · WeightedTransparent)를 합친다. 여는 타깃 · 깊이 로드 · PSO 없는 패스의 Clear 가 그림에 닿으니 4 백엔드 골든으로 본다. 옮긴 원형을 옛 클래스 이름으로 가리키는 셰이더 주석 11 줄도 고친다.
- 전체 검증을 20 분 안으로(사용자 결정 2026-12-27). 아직 못 맞췄다. 2026-12-27 실측: build 9 분 42 초(다 이어 받으면 3 분 35 초), changed 약 24 분(그중 새 시나리오의 결정성 확인 약 16 분), cpu · gpu-release · load 는 재지 못했다. 단계마다 시간을 적고 병렬(구성별 빌드 · 시나리오 프로세스 · 백엔드), 증분, 통과 건너뛰기, 층 나누기(모든 백엔드 × 검증 레이어를 상시에서 빼기)로 줄인다. 느린 곳(changed 보고서, 백엔드 합): 허브는 모의 진행 1044 초 · 시나리오 시작 751 초(570 항목) · 사진 대기 231 초, 에디터는 EditorWaitStable 837 초 · 단계 실행 626 초 · EditorSelfTest 265 초, 긴 프레임의 텍스처 올리기 80 초 · PSO 생성 64 초. `changed` 단계의 `load_check` 48 분도 본다.
  - 검증 입력 가르기의 남은 것: 테스트 파일을 함께 고친 커밋은 build · cpu 는 건너뛰지만 gpu-release 가 돌고, 그때 시나리오 없는 항목 전부(C++ 단위 포함)를 돈다 — `stage_scope.read_gpu_plan` 이 바뀐 입력이 자체 테스트뿐이면 명령줄에 그 파일이 든 `Scripts.*` 항목만 고르게 한다(지운 파일도 보게 `list_changed_between` 으로 판정). 자체 테스트가 import 하는 모듈만 고친 커밋의 자체 테스트는 그 묶음이 아니라 다음 gpu-release 실행에서 돈다.
  - 유니티 값을 묶음 검증에 잇고 비용을 잰다: `StageContext.build`(`Scripts/verify/stage_context.py`)의 구성 명령에 `-DSW_UNITY_VERIFIED_COMMIT=<build 범위 기준>` 을 더하고 `test_preflight.py` 의 `cmake --preset …` 기대 9 줄을 고친다. 잇기 전에는 유니티 빌드가 가리는 빠진 include 가 Windows 에서 멈추지 않는다(사용자 지적 2026-12-26: 리눅스에서만 드러나는 빌드 결함을 Windows 에서 먼저 막는다).
- 시나리오 실행 시간을 줄인다(사용자 지시 2026-12-24 · 지적 12-27): 단계별 시간을 재서 느린 것부터 고치고, 긴 고정 진행은 조건 대기로 바꾸고 작은 시나리오는 모은다. 게임 걸음(프레임 시간)은 그대로 둔다. 가장 긴 대기는 `EditorWaitStable`(몇 프레임에 10 초 넘게 — 긴 프레임이 무엇인지 먼저 잰다)과 `WaitUntil`(넷 · 독립 실행 플레이 수백 프레임)이다. 모을 후보는 `<Launch>` 가 같고 골든이 없는 작은 시나리오 12 묶음 · 44 편이다(`shooter_3d` · `cloud_step` · `star_skirmish` 부터. 앞 단계가 씬을 바꿔 뒤 판정에 닿는지 돌려 본다). OpenGL 앱 시작의 2 초 넘는 멈춤(중앙 2.4 초 · 최대 83 초, 멈춤 직전 줄은 `OpenGL.GLDebugPerformance`)은 GL 디버그 콘텍스트를 끄고 켜며 잰다.
  - `gv_timeScale` 을 4 로 직접 거는 4 곳(`rendering/auto_exposure` 2 · `avatar/character_surface` 2)을 실행기 배속으로 옮긴다. `auto_exposure` 는 GPU 가 되읽은 노출 적응을 그리며 기다려 실행기가 그린 프레임에 배속을 걸어야 하고, `character_surface` 는 놓이는 걸음이 골든(rain · snow) 포즈를 정해 골든을 다시 찍어야 한다.
  - automation 배속: 1 배속과 8 배속의 판정을 대조한다.
- 시험 틀 · 시나리오 전면 개편: 시간 · 흔들림 · 중복을 재고 층을 나눈다. 빠지는 단언 0. Net 두 프로세스 항목은 전용 서버가 있으면 프레임 장벽이 실제 속도로 묶는다(`paced=True`) — 시작 · 대기 비중을 재고, 서버 만료 · 저장소 · 해시를 장벽 시계에 태워 배속한다(사용자 질문 2026-12-27).
- 시나리오 전수 점검(사용자 지시 2026-12-25): 코드의 기능(키트 · 런타임 · 엔진 · 에디터 · 온라인)과 사용자가 요청한 기능 목록을 대조해, 누락됐다가 넣은 기능까지 결과를 `Expect` 로 단언하는 시나리오가 있게 한다. 파일만 있고 단언이 없으면 없는 것으로 친다. 구현이 없는 요청 기능은 구현한다. `Source/Core` · `Source/Foundation`(리플렉션) · `Source/Dev` · `Source/Host/App` · `Source/Programs` 도 대조한다(사용자 지적 2026-12-25). 화면이 없는 층은 시나리오 대신 결과를 단언하는 단위 테스트 · 벤치로 본다.
- 부하 테스트 개편(사용자 지시 2026-12-25, 성능 최적화와 결함 찾기 겸용. 틀과 시나리오는 main 에 있다)의 남은 몫: 누수 한도 실측, `characters` · `locomotion_2d` · `townsfolk` · `appearance_churn` 의 애니메이션 LOD 를 끄고 다시 재기, 미루는 길(플레이 중 스폰이 이어지는 큰 씬 · 내비메시를 켠 씬)을 재는 시나리오.
- 빈 캐시 셰이더 전체 굽기 약 13 분(2026-12-27, 3,548 건 · 컴파일 합 9,687 초 중 appearance_lit 3,961 초). 남은 축(DX12 엔진 PS 414 개 기준)은 등장 디더 269 쌍 · 포워드 속도 131 쌍 · 리플렉션 전용 레이아웃 9 개다. 디더는 변형으로 두고 FXC 변형 하나의 시간(그림자 PCF 반복)부터 줄인다.
  - 셰이더가 읽지 않는 머티리얼 표지 define 여섯(`MATERIAL_OUTLINE` · `MATERIAL_SHADOW_CAST_OFF` · `MATERIAL_MESHLET_CULLING` · `MATERIAL_ORDER_INDEPENDENT` · `MATERIAL_BENCH_CHURN` · `SW_PSO_FALLBACK_PROBE`)이 엔진 도메인에서 VS 77 · PS 75 쌍을 가른다. 머티리얼 define 목록 하나가 패스 거르기와 셰이더 컴파일에 함께 쓰여 둘을 가르는 형식 변경이 필요하다.
  - 런타임이 파이프라인에 없는 뷰 패스 종류의 PSO 를 표만으로 만들고 머티리얼 변형을 올린다(포워드 파이프라인의 G버퍼 변형). 표만으로 만든 PSO 를 실제로 그리는 곳(`FrameRainOcclusion.cpp` 의 그림자 PSO, `FrameRecorder.cpp` 의 깊이 프리패스 뒤 슬롯)을 가려 런타임 PSO 생성과 쿠킹 요청을 함께 줄인다.
- 셰이더 IntelliSense(사용자 요청 2026-12-27): `shader-assist` 가 쿠커의 컴파일 계획에서 shader-validator 설정을 만든다. 남은 확인: 편집기에 서버를 실제로 띄워 오진 수를 잰다(지금 수는 같은 인자로 dxc 를 돌린 대용 측정이다). 변형 올리기 · 서버 다시 띄우기(`Tools/shader-assist/Source/Extension.js`)는 어떤 테스트도 지나지 않는다. 서버가 이동 · 호버를 덮으면 `shader-assist` 의 것을 지운다. `Tools/launch-args/Tests/CatalogScannerTest.js` 의 같은 모양 2 곳은 RHI 백엔드를 더하면 진다.
- 이미 나온 clang-tidy 진단을 고친다(사용자 지적 2026-12-27). `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 빌드 스크립트(CMake)를 `Scripts` 처럼 단순화한다(사용자 지시 2026-12-25: configure · 빌드 시간을 줄이고, 모듈 · 타깃 · 플랫폼을 더하고 뺄 때 고칠 곳 1). 남은 몫: `cmake/Modules/Build` 의 평평한 26 파일을 하는 일별로 나눌지 정하기, 키트 DLL 배포(POST_BUILD)가 줄 서는 비용(서드파티 DLL 을 import 하는 이미지 22 개), 같은 사실을 두 번 적는 표 2 곳(리플렉션 산출 묶음 이름 · 로그 단계의 파일 이름 예외).
  - 구성(`Configuring done`)은 4.7~4.9 s 다(목표 5 s 이내 — 사용자 지시 2026-12-23). 더 없앨 수 있는 것: 모듈 해석 · 도구 체인 `setup` 파이썬 실행을 `run-generators` 에 합친다(해석 인자 가운데 RHI 모듈 이름은 `run-generators` 가 내는 CookContract 에서 와서 파이썬이 직접 읽게 해야 한다) · 유니티 묶음 직접 배정 함수 1.0 s 는 층 타깃의 `Source` + `Test/Unit` 혼합을 풀어야(단위 테스트 별도 타깃) 없어진다. `Generating done` 4 s 는 옵션을 하나씩 바꿔 가며 잰다.
- 린트 · 훅 시간을 줄인다(규칙 예산 50 ms, 사용자 지시 2026-12-25). 커밋 훅에서 예산을 늘 넘는 규칙(`layers` 약 3.2 초)부터 한다.
- codegraph 1.6.7 의 인덱스 반영 시간을 다시 잰다.

## 0. 1 ms 측정(큰 것부터, 전후 값을 적는다)

- Verify.json `_loadBlocksPush` 를 1 로 되돌린다(사용자 지시 2026-12-27, 지금 0). load 초과 92 건(`build/Verify/loadbudget.log`)의 시간 지표는 작업자 없이 다시 재고, 메모리 · 할당(UI 메모리 0 → 2.4 MB · 편집기 시작 할당 83 → 172 회)은 원인을 가려 고치거나 그 줄만 다시 채운다.
- 게임 · 렌더 스레드가 겹친 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다. 예산 42 시나리오 전체를 지우고 다시 채운다. 채우기 전에 `-memory-tracking -memory-export` 한 번으로 lights 의 +3 · star_skirmish 의 +73 · kit_round 의 Scene 최고치 출처를 확인하고, 시한으로 미룬 22 시나리오도 돌린다.
- 메모리 태그 예산 다시 재기: 태그별 분포가 바뀌었다(Scene · UI · Physics · RenderCPU 가 늘고 Game · Editor · Texture · Mesh · Material 이 준다). `_memoryBudget`(UI 64 MB · Physics 128 MB · Scene 512 MB)과 부하 예산의 태그 값을 다시 잰다. 기록 경로의 구간 쓰기마다 드는 태그 읽기 1 · 쓰기 2 가 부하 측정에서 보이면 `writeConstantBufferSlice` 를 열쇠에서 뗀다.
- 태그 없는 메모리(`Unknown`): 에디터 부하 시나리오 `load/hierarchy`(규모 20, 지난 값 56 MB · 17.5 % · 110,387 블록)를 다시 재서 남은 출처를 고치고, `Unknown` 비율 상한을 부하 예산에 더한다.
- 1 ms 에 가깝거나 넘는 구간을 줄일 수 있는 만큼 줄인다(Release · D3D12, load 시나리오, 2026-12-23 재측정):
  - `GT.Scene.serviceJob.SceneNavigationSubsystem` 3.2 ms · 그 안의 `GT.Navigation.waitCrowd` 2.8 ms(`nav_crowd`)
  - `GT.Editor.publishDrawSnapshot` 2.5 ms · `GT.Editor.step.panels` 1.1 ms(`panels`, 규모 20)
  - `GT.Physics.moveCharacters` 2.3 ms(`character_move`, 개수 비례, 감시)
  - `GT.Animation.evaluate` 1.8 ms(`townsfolk`) · 1.4 ms(`appearance_churn` 50 명)
  - `RT.Packet.submitGraph` 1.4 ~ 1.7 ms(안쪽 스코프로 나눠 본다. material_params 는 GPU 0.41 ms 인데 submitGraph 0.90 ms 다 — 일이 작은 패스까지 병렬로 나눈 비용을 잰다)
  - `RT.PrepareHook`: 지난 값 1.9 ms. 이번 load 보고에는 없어 어느 실행에서 도는지부터 본다(에디터 실행)
  - `CharacterAppearanceComponent` 틱: 지난 값 6.7 ms CPU 합(400 명)을 같은 조건으로 다시 잰다
  - 에디터 `Editor.updateUI` 0.89 · GPUScene 갱신 0.37 ms(panels, 규모 20), 애니메이션 평가 2.61 ms(locomotion_2d)
- load 시나리오가 밟지 않는 게임플레이 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` 를 벤치를 더한 커밋과 풀 칸 순서를 바꾼 뒤에서 돌려 전 · 후를 잰다.
- 몸 데이터 편집 한 번의 직렬화 시간은 벤치 `BodyDataEditBench` 로 잰다(감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 는 계측만 한다). 새 카운터 셋이 `load-budget` 의 호출 수 증가율 판정에 드는지 첫 load 실행에서 본다.
- `ui_widgets` 의 `Job.UI.Paint`(분할 전 2.15 ms)를 다시 잰다.
- 천 부하(cloth x16)의 물리 비용(18.9 ms, 48 fps)을 줄인 뒤 기준 층의 최소 fps 를 30 에서 60 으로 올린다.
- 재서 정할 성능 후보(지난 작업자 보고): 인스펙터의 여러 개 고르기가 결정적 실행에서 프레임마다 모든 값을 견준다(어림 49 ms). 내비 8000 명의 직렬 훑기(Detour 안 5 곳과 `syncAgentsIntoCrowds`). 비동기 컴퓨트로 나눈 이득(`-gv_asyncCompute=0` 과 비교). GPUScene 의 배치 값을 매 프레임 다시 계산하는 비용. `collectActiveMeshes` · `updateLOD` · `updateCrowd` · 팔레트 수집의 직렬 구간.
- 프레임 나눠 처리의 남은 몫: 에디터 계층 창 · 내비메시 시각화의 나눈 길을 재고(`GT.Editor.hierarchy.gather`), 메시 LOD 고르기 · 먼 로컬 라이트의 동적 그림자 갱신(그림이 바뀌므로 골든 확인)을 재서 주기 · 예산으로 나눈다. 결정적 실행은 지금처럼 매 프레임 모두 한다.
- LightGrid: DX12 0.49~0.85 ms 대 Vulkan 0.02 ms 의 원인(타임스탬프에 잡힌 큐 대기인지 실제 비용인지)을 가리고 고친다.
- 장면의 GPU 한계: instance_churn 의 ForwardOpaque 1.11 · DepthPrepass 0.89 ms 를 8000 개의 LOD · 삼각형 수로, locomotion_2d · townsfolk 의 ForwardOpaque · Shadow · MeshSkin 을 패스별로 줄인다.
- 깊이 · 그림자 패스의 읽는 정점 바이트와 프레임 시간을 dx12 에서 전 · 후로 잰다(남은 틈은 그림자를 끈 풀 36 → 12 B).
- 컴퓨트 셰이더 후보(사용자 질문 2026-12-24, 옮기기 전 · 후를 잰다): 먼 · 군중 캐릭터의 애니메이션 평가를 `instance_animation` 길로(소켓 · 루트 모션 · 히트 판정이 없는 것만), 인스턴스 메시 LOD 고르기를 `gpu_cull` 에 합치기. 새 기능은 처음부터 컴퓨트로: 군집 이웃 탐색, 눈 · 모래 도장(도장 수를 잰 뒤), 바다 파도 · 항적 · 물거품, 가닥 머리카락 · meshlet 컬링 · 가상 그림자 맵, 그림용 대량 입자(경험치 보석 등). 게임 판정(내비 군중 · 캐릭터 이동 · 탄도 · 붙잡는 힘장 · 트래픽)은 리플레이 · 서버 결정성 때문에 CPU 에 둔다.
- Vulkan `GPU.DepthPrepass`: instance_churn 에서 DX12 892 대 Vulkan 1115 µs(`GPU.Frame` 차이 +0.28 ms 의 대부분). `robustBufferAccess` 는 원인이 아니다(끄고 1125). 다음은 깊이 이미지의 전송 usage, 렌더 패스 load · store · 레이아웃 전이 순서로 가린다.
- 캐릭터 8000 의 남은 몫: 8000 장면을 재고, 보이고 바뀐 유닛만 스키닝 · 팔레트(그 프레임의 뷰로 판정, 칸별 고정 구간과 지난 벌 유효 여부가 먼저), `GPUSkinPaletteCollector::collect` · 내비 `syncAgentsIntoCrowds` 의 전원 순회, 풀이 모자랄 때 화면 밖 캐릭터 그림자(애니메이션 LOD 의 그림자 닿음 판정을 메시 LOD 사본에 싣는다). 래그돌이 바디를 놓고 다시 세우는 시나리오를 만든다. 애니메이션 시간 단계는 매 프레임 그대로 둔다(루트 모션 · 알림의 결정성, `AnimationLODState.h`).
- 먼 구름 굽기 기본값(`gv_cloudFarBake`)을 통합 측정으로 정한다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1` 을 주고 다시 재서, 빨라지면 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳).
- 쓰기 입구 비용을 잰다: 에디터 시나리오 `save_round_trip_*` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다.
- RHI 검증 겹 비용: Release 에서 부하 시나리오 `load/characters`(`-rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20`)의 `<Load>` 창 프레임 시간을 세 판으로 견준다 — 지금(검증 겹이 붙고 수준 Off), 거기에 `-gv_validateBindlessIndex=DeadIndex`, `DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). 첫째와 셋째의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오 이름은 `Content` 의 `dev/automation` 아래 경로다. 기준선 실행(000 절)에서 함께 본다.

- 로그: 전체 테스트 · 시나리오 로그의 `Serialization.UnknownEnumerator` · `Serialization.RestoreFailed` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed`, 네 백엔드 체인(`-scenario-backends=all -rhi-validation`)의 장치 소실 · 창 크기 · 되읽기와 종료 로그 `RHI.AllocationLeak` 0.
- 골든: 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · sky_clouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. 셰이더 변형을 줄인 뒤의 그림자 · 깊이 프리패스 · 강조 · 디퍼드, 포워드 계열 · `lane_battle` ridge · `meadow_village_housing` 의 house 4 개, 글꼴 교체 뒤 골든, 렌더 기법 넷(셰이더를 다시 굽는다)도 다시 뜬다. 에디터 `flow_terrain` 의 카메라가 바뀌었는지 본다.
- 그림을 본다: `camera_shake`, 메시 모디파이어 노이즈(에디터 `mesh_modifiers`), RigIK 방향 -q(에디터 `rig_debug_panel` · `kaykit_rig`), TAA(`taa_line_grid`) · 구름 기록 칸(`sky_clouds`), 픽셀 마을 `walk_Down`(`pixel_town_slice`), `outdoor/water_wake` 의 항적 모양(모든 백엔드, 옛 그림과 견준다), `content_thumbnails` 의 썸네일 그림과 시간, 사슴 · 늑대의 방향 · 크기 · 색(`wild_west_heist` · `wild_west_ecology` · `wild_west_wildlife` · `voxel_craft_island`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 2026-12-26 에 합친 갈래의 확인(병합 때는 컴파일만 했다): 배틀로얄 시나리오 전부와 상태 줄 BREATH 가 HUD 600 px 칸에 드는지, `harvest_valley_gather` · `sea_voyage/deck`, 대시 시나리오의 거리 문턱, `forward_multisample` 을 Vulkan 검증 레이어 · D3D12 디버그 레이어로. 자기 몸 예측은 라우터 · `TestHubServerLink` 테스트와 세 게임의 클라이언트 시나리오, 마을 규칙은 `DataCatalogReferencesTest.FieldTableMatchesReflection` · `kit_demo_rogue` · `harvest_valley_family`, `imported` 제거는 재임포트로 스탬프 말고 바뀌는 파일 · 팩 쿠킹.
- 채우지 못한 시나리오는 실행 값을 재서 채운다: 화면 분할 둘째 사용자 이탈 · 클론다이크 이기는 씨앗 · 슈터 과열 · 엄폐와 근접 · 망토 · 병동 수확, JRPG 의 도망 · 패배 · 부활 · 살펴보기, 사냥 흥정 결렬, 서부의 휘파람 · 날씨 · 명예 가격 · 상점, 서식지 상실, 틸트 시프트.
- 텍스처 칸: DX11 · GL 가상 그림자 첫 실행, DX11 `outdoor/water_wake` 의 `RHI.ValidationHazard`, 웹 비 가림 첫 실행. `pass_visibility` · `vfx_gpu_mesh_slots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사를 본다.
- 부하 시나리오 `load/locomotion_2d` 가 8 명을 그리는지, `impostor_forest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 본다.
- 슈터 적 풀링: `shooter_3d_enemy_death` · `shooter_3d_dismemberment` · `shooter_3d_effect_pool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- 후처리 머티리얼 없는 씬 · 대신/뒤 머티리얼 · HDR(FSR 유무) · `screen_rotation` 캡처 · 렌더 텍스처 뷰를 돌린다.
- 에디터 콘텐츠 브라우저 시나리오(`content_browser` · `saved_search` · `placement` · `flow_edit` · `selection_sync`)를 임포트 산출물을 Content 로 옮긴 배치에서 돌린다.
- `py -3 -m Scripts import-assets --textures` · `--models` 로 산출물(`pixel_gallery` 텍스처, 놀이공원 손님 메시 · 손님 · RTS 임포스터 아틀라스, 사슴 · 늑대)을 만들어 커밋한다.
- 리로드 · 캡처 음성 테스트: 시나리오 `play_reload` · `capture_window_minimized` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. play_reload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 개발 기능 DLL 리로드: `dev_feature_reload` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- 모듈 관리: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.GameObjectStateRestored`.
- 웹 · Android 링크를 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다(Android 전용 TU 포함).
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-package-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다.
- `py -3 -m Scripts server-image` 를 돌린다.
- `App -renderdoc` 로 뜬 dx12 · vk 캡처(`<DevCommand line="renderdoc.capture"/>`, `-unattended` 없이)에 `py -3 -m Scripts render-doc-inspect --png` 를 돌려 패스 트리 · 마지막 드로우 그림이 나오는지 본다(처음 띄울 때 qrenderdoc 분석 동의 창에 한 번 답한다).

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- `linux-verify` 를 돌리고 진 것을 고친다: TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`, sequencer_cuts · sequencer_keys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), theme_park 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), 에디터 `screen_rect_view`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다. 다시 지어 단위 테스트를 돈다(Debug 긴 테스트의 30 초 시한이 남았다).
- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.
- Linux 에서만 컴파일되는 소스의 오류와 Windows 갈래에서만 쓰는 상수의 Linux 경고, 바뀌지 않은 소스가 고쳐진 헤더 탓에 include 를 잃는 경우는 Windows 에서 볼 길이 없어 tidy 와 Linux 빌드가 본다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-package-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합. `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하: PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).
- Linux ARM64 서버 실기 확인(사용자 결정 2026-12-24, 전용 서버만. 트리플릿 · LLVM 도구 · 서버 프리셋은 main 에 있다): x64 에서 팩 · 리플레이를 만들고 → 장비에서 빌드 · 단위 테스트 → 리플레이 대조 → 패키지 서버 기동 → 클라이언트 접속.

## 사용자에게 받을 것

- 가면 릴레이의 한국어 번역 21 줄은 작업자가 지은 글이다. 한 번 훑어본다(`Content/game/hub/resource/localization/hub/ko.translation.xml` 의 가면 릴레이 카탈로그 줄).
- 에셋(받으면 쓰는 파일만 `Content/common/raw/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/resource/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 확률 상품의 연령 검사: 연령 기록이 기기에만 있어 클라이언트에서만 한다. 서버가 거절하려면 연령 정보를 서버에 모아야 한다(개인정보) — 모을지 정해 주면 구현한다.
- 캐시 상점의 실제 결제 연동: 구현 전에 사용자에게 묻는다(지금은 개발 다리 "dev").
