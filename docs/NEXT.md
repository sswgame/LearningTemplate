# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 남은 갈래를 모두 합친다 → `w-integ` 를 빌드 · 검증 · push 한다 → 이 문서가 빌 때까지 잇는다(사용자 지시 2026-12-28). 그 뒤의 차례: 테스트 틀 개편(5 절, 전체 검증 20 분 — 남은 몫은 5 절의 20 분 줄) · 1 ms 성능(0 절 — 이미 잰 값(`reports/perf-candidates.md` · load 결과)으로 지금 고치고, push 뒤 다시 잰다) → code-simplifier 의 남은 몫(2 절) → 검증 · push → 미니게임(3 절). code-simplifier 동안에는 기능 갈래를 띄우지 않는다.
- GameFramework 층의 남은 7 건(3 차까지 끝났다. 까닭과 형식 이름은 `reports/w-layer4.md` 「남긴 것」). 할 일은 하나다: `Source/Game` 밖(Editor · Engine · Programs · Foundation)의 지역 백분율 상수 약 10 곳을 `constant::ratio::kPercent` 로 바꾼다. 여섯은 두기로 했고 소비자가 바뀔 때만 다시 본다: `Runtime` 의 Arcana · Taming · Population · Dispatch(사용자 지시) · 한 장르만 쓰는 `Runtime` · `Client` 헤더 14 개(장르 뜻이 없는 부품) · Feature 키트만 쓰는 온라인 · SQL 형식 8 개와 `GameModuleExports`(엔진 서비스 경계) · `ActionCombatRoom`(쓰는 키트가 하나) · 사본에 읽고 갈아 끼우는 상태 읽기 20 줄(서로 빌리는 데이터라 필요하다) · 배우기 표와 지역 조우 표와 물약 충전(공통 몫이 한두 칸이다).
- 성능 작업(부하 측정 · load 예산 초과 119 건 · 0 절)은 사용자가 성능 최적화를 지시할 때만 한다. 묶음 검증의 load 단계 · 주기 검증의 부하 · `load-budget fill` 도 그때만 돈다(사용자 결정 2026-12-28).

## 00. 진행 중인 물결

- 병합할 때 갈래 커밋 본문 · 보고의 남긴 것은 고치거나 이 문서의 줄로 옮긴다.
- 익명 네임스페이스가 둘 이상 남은 33 파일을 하나로 모은다(구조를 손으로 바꿔야 한다. `reports/w-anon.md` 남긴 것 1, `#if` 갈래만 다른 6 파일은 빌드마다 하나라 대상이 아니다): `*PassExecutor.cpp` 23(익명 블록의 열쇠 형식 → `sw` 의 `PassExecutorBody` 특수화 → 익명 블록의 등록 순서) · 사이의 선언에 기대는 7(`DevToolsClientSubsystem` · `RenderDiagnosticsVariables` · `RenderFrameVariables` · `AssetPaths` · `AssetComposition` · `AssetRemap` · `TestSharedAssetCache`) · 바깥 이름공간이 `sw` · `sw::editor` 로 갈린 2(`SequenceNetSimulationGame` · `NetSimulationSampleGame`) · Linux 만 짓는 `ATSPIAccessibilityBridge`.
- WGSL 표본을 굽는 단계를 둔다(`reports/w-left10.md` 남긴 것 7).
- 쿠킹본(씬 · 프리팹) 바이트 골든 해시 테스트를 둔다(커밋 남긴 일 59): 고정 XML 입력을 `writeBinary` · `writeCookedBinary` 로 쓴 해시를 한 번 실행해 얻어 적는다. 같은 줄의 50 은 확인만 남았다: RenderDoc 을 붙인 무인 시나리오에서 `renderdoc.capture` 가 `.rdc` 를 만드는지 본다(`reports/w-left13.md`).

## 00-1. 병합 대기 갈래

없다.

## 2. 개명 · 구조 정리

- 파일 · 형식 · 함수 · 변수 이름과 폴더 배치의 일관성을 전체에서 맞추고 린트로 올린다(조사는 세션 보고 `reports/consistency-*.md`). 기준은 게임 업계(상용 게임 엔진 · 스튜디오 코딩 표준)이고, 규칙을 바꿀 것은 사용자에게 먼저 묻는다. Kind → Type · 함수와 변수 이름 개명 뒤 남은 몫:
  - 옛 낱말 `kind` 를 막는 범위(`NamingWords.json` 의 `_scopedWords`)를 `Scripts` · `cmake` · `Tools` 와 문자열로 넓힐지 정한다(지금은 `Source` · `Test` 식별자만 본다). 그대로 두는 것: 일반 영어 "other kind" 5 곳(`AnimationSet.cpp` · `AnimationGraphAsset.cpp` · `XMLSerializer.cpp` · `RHIDrawDiagnostics.cpp` · `IRHIDevice.cpp`)과 외부 철자(VS Code API · clangd AST · LSP · `.vscode/tasks.json` · libclang) — `reports/w-kind.md` 남긴 것 2 ~ 4.
  - NEXT 가 적지 않았던 나머지 `…Type` 열거를 Type(무엇인지) · Mode(어떻게 도는지)로 다시 판정한다(기준은 NamingCpp, `reports/w-verbs.md` 남긴 것 2).
  - 금지 동사 가운데 업계 용어 자리가 있어 린트가 막지 못하는 것(`setup` · `startup` · `build` · `construct` · `generate` · `tick` · `push`)을 린트로 볼지 정한다. `startup` 은 생성자 초기화 목록의 `_startupExtension( … )` 을 함수로 읽는 오탐부터 고친다(`reports/w-verbs.md` 남긴 것 1).
  - 복수 이름이 같은 범위의 다른 이름과 겹쳐 `…List` · `…Array` 로 둔 12 개의 이름을 정한다(`reports/w-names2.md` 남긴 것 1): `_processList` · `_functionList` · `_boneList`(`RigDebugViewModel`) · `_shadowTileViewList` · `_skinResultOffsetList` · `_pPrimitiveList` · `_roomRuleList` · `_objectViewList` · `_creatureViewList` · `_tagList`(`ProjectileDef`) · `kGateInputArray` · `kValueArray`.
  - 이름 계약(`NamingContractsBaseline` — try-out · mutable-query · failing-require, 목록 `reports/w-baseline-naming-contracts.tsv`)을 0 으로 줄인다. `DevMacrosBaseline`(허용 꼴 등록부) · `HeaderIncludeLimitsBaseline`(상한 표)은 줄이는 대상이 아니다. `NetFlowLog.cpp` 를 Dev 모듈로 옮길지 본다.
- 테스트 형식 이름에 남은 `Probe`(`ScopeProbeSubsystem` · `InstanceStateProbeSubsystem` · `CompanionSenseProbeComponent` 와 그 지역 변수 `probe`)를 `Fixture` · `TestState` 류로 바꿀지 정하고, 주석 · 문장 속의 줄임말 `FQN` 을 풀어 쓴다(`reports/w-anon.md` 남긴 것 5).
- `NamingCpp.md` 의 상수 규칙 근거 "구글 `kName`" 을 게임 업계 기준으로 다시 정한다.
- 가방 명령을 원격으로 열 때: 장비 컴포넌트를 원격 대상으로 등록하고, 함수별 호출률 상한(데이터)과 줍기의 거리 판정을 넣는다.
- code-simplifier 의 남은 몫. 연관된 것끼리 나눈 열셋 묶음은 끝나 합쳤다. 새 헤더 · 파일 분리는 하지 않는다. 묶음마다 덮은 범위와 두기로 한 까닭은 `git log -S'덮은 묶음' -- docs/NEXT.md` 와 묶음의 병합 커밋에서 찾는다.
  - 온라인 요청과 응답(`reports/w-simplonline.md`): (1) 코드에 남은 운영 상수 5 개(영수증 검증의 동시 대기 계정당 4 · 서버당 256, 비밀번호 해시 동시 2, 라이브 이벤트의 시작 유예 600 초 · 다시 읽기 30 초)를 서버 설정으로 뺀다. (2) 종료 때 창 셈을 기다리는 호출을 끝내는 코드 2 벌(`UserContentService` · `EconomyService` 의 `_windowCallSet`)을 기반 클래스로 모은다. (3) 영수증 지급 한도의 거절 몸을 와이어 픽스처로 테스트한다. (4) 파티 초대의 거절 몸을 서비스까지 테스트한다. (5) 같은 프로세스의 경제 호출은 `kRateLimited` 에 기다릴 시간을 싣지 못한다 — 응답 형식에 칸을 더할지 정한다.
  - 데이터 · XML 읽기(`reports/w-simplread.md`): (1) 읽기 실패를 따로 남기는 14 곳과 형식별 손 루트 판정 18 형식(목록은 보고 「남긴 것」 1 · 2)을 하나씩 보고 `readTextAssetOrLog` · `loadAssetDocument` 로 옮길 수 있는 것을 옮긴다. (2) `AnimationSet::parseChained` 가 손으로 합치고 파싱하는 곳을 문서 입구로 옮긴다(재귀와 판 올리기가 있다). (3) SRPG 의 모르는 기본 지형은 오류를 남기고도 막힌 칸으로 계속 간다 — 설정 함수가 실패를 돌려주게 한다. (4) 상속 로더 셋(`RigAsset` · `RetargetProfile` · `AnimationGraphAsset`)이 합친 글을 `parseData` 로 한 번 더 합치는 비용을 잰다.
  - 셰이더(`reports/w-simplrender.md`): `sprite_2d.hlsl` 과 `sprite_3d_lit.hlsl` 에 똑같이 있는 보간 칸 구조체와 `computeMaterialVaryings` 를 공용 셰이더 헤더 하나로 옮긴다.
  - 진단 값(`reports/w-simpldiag.md`): (1) `GT.Scene.tickBatch.%#` 이름을 리플렉션 생성기(`CodeGenerator.cpp`) · `TickBatchRegistrySubsystem.h` 가 쓰고 `DebugSceneStatLines.cpp` 가 읽는다 — 생성 코드가 런타임 헤더의 상수를 쓰게 할 수 있는지 본다. (2) 객체 · 컴포넌트 수 세기 두 벌(`EngineDebugSections::writeObjects` · `SceneStatDebugSections::countScene`)을 모은다. 앞의 것은 기본으로 켜져 싸야 한다. (3) `AnimationRewindPanel` 의 KB 를 `StringUtil::formatByteSize` 로 바꾼다(단위가 번역 문장 안에 있어 번역도 고친다).
  - 지역 도우미(`reports/w-simplhelper.md`): (1) 눈금 맞추기 `round( v / step ) * step` 9 곳을 `MathUtil` 함수 하나로 모을지 정한다. (2) 소수 자리 반올림 3 곳(`KartTrackEditModel` · `SpawnTableEditModel` · `MoveCatalogPanel`)을 하나로 모은다. (3) `MSDFShape` 의 double 벡터 도우미를 둘 정본(double2)이 필요한지 본다. (4) `AdventureShadowWorld` · `AdventureRelicState` 의 거리 안 판정 2 곳을 새 헤더 없이 모을 자리를 찾는다.
  - 게임 규칙(`reports/w-simplrule.md`): (1) 폭발 피해 감쇠 `1 - 0.5 * 거리 / 반경` 2 곳(`BattleRoyaleGameModeComponent.cpp` · `ShooterPlayerComponent.cpp`)을 하나로 모은다. (2) `applyDamage( x, 0.0f, nullopt )` 처럼 기본값을 다시 적은 인자 8 곳(`BattleRoyaleMatch` 1 · `RuinTrial` 4 · `AsymmetricHorror` 3)을 지운다.
  - 게임 UI(`reports/w-simplui.md`): (1) 폰이 아닌 HUD 컴포넌트 7 곳의 "뷰모델이 없으면 만들고 건다" 3 줄을 모은다(바인딩 답을 쓰는 곳과 값을 넣은 뒤 거는 곳이 섞여 있다). (2) 명령을 낸 줄 번호 찾기 3 곳과 글 단추 줄 만들기 2 곳을 모은다. (3) `RadialMenuScreen::open` 을 `UIOwnedScreen` 으로 감싸는 2 곳을 `RowPanelScreen::openOwned` 처럼 바꾼다. (4) 내용이 같은 `setting_float.ui.xml` 과 `setting_int.ui.xml` 을 하나로 모은다(설정 형식별 참조가 따로다).
  - 열셋 묶음이 줄 단위로 보지 않은 곳을 같은 기준(단일화 / 공통화 · 과설계 · 과분할 · 이름 · 컨벤션 · 헤더와 cpp 합치기 · 어긋난 주석)으로 본다:
    - 에셋 참조가 걸리는 828 파일의 주석 · 과설계, `module.json` · `clangd` 잔여.
    - 저장: `ReplayRecorder` · `ReplayPlayer` · `ReplayRawInputTrack` · `ObjectStateSerializer` · `PrefabOverrides` 본문, `UserAppearancePresetStore` 와 에디터 설정 저장소, `ServiceRecordUtil` 을 쓰는 키트, 컴포넌트마다의 `serializeState` 본문, 콘텐츠 등급과 캐릭터 에디터 프리셋의 읽기 콜백.
    - 틱 · 스레드: `ThreadRole` 과 실행 중 스레드 ID 원자값의 대조, 게임(Hub)의 태스크 사용처(누적 · 대기 모양만 봤다).
    - 에디터: `Editor/Panels/Level`(계층 · 인스펙터)과 프로퍼티 그리드 안쪽의 선택 · 되돌리기, `Editor/Automation`, `Base/Commands/Scene` 의 되돌리기 단계, 문서를 직접 여는 곳, 온라인 키트의 `Editor` 모델.
    - RHI: 장치 `.cpp` 의 나머지(본 것은 bindless · 장치 소실 · 디버그 메시지 · 전송 · 타임스탬프 · 스왑체인 · 메모리 예산), 자원 생성 함수(`createBufferNative` · `createTextureNative` · 파이프라인), 플랫폼 GL 컨텍스트, `RHI/Transfer` · `Pipeline` · `Diagnostics` 의 몸통.
    - 렌더: `MaterialCache` · `MaterialTagIndex` · `MaterialChangeLog` · `EnvironmentMaterial`, `RenderPSOCache.cpp` 대부분 · `PreparedGraphicsPSO`, 패스 실행기(둘만 읽었다), `ShaderBindingValidator` · `ShaderBindingLayout`, 셰이더 캐시 · 쿠커 · 핫 리로드, `MaterialDevCommands` · `MaterialGraphNodeRegistry`, 파이프라인 XML 의 줄 단위 사본, 셰이더(HLSL)의 손 사본.
    - 온라인: `Samples/Hub/Online` 의 클라이언트 상태 반영, `LoginLogic` · `LoginStoreLogic` · `MatchQueueLogic` · `EconomyStoreLogic` 본문, `SocialLogic` 의 친구 상한, `LeaderboardLogic` 의 제출 뒤 길.
    - 진단 · 데이터: `Samples` · `Kits` 의 감시 값과 디버그 줄 본문, 자동화 시나리오 XML, `Core` · `Foundation` 의 캐시 통계(`CacheStats`), JSON 읽기 안쪽, `Scripts` 의 손 사본.
    - UI: Engine UI 의 Widget · Layout · Style · Animation · Accessibility · Binding 안쪽, `Engine/Platform/Input` 안쪽, 키트별 HUD 뷰모델, Menu · Shop · Online 화면의 몸통, NetSimulation 샘플의 입력 읽기.
  - 읽고 두기로 해 다시 보지 않는 것:
    - 에셋 · 저장 · 데이터: 자동 저장 읽기 · `AssetReferenceFields` · `EditorAssetIndex::findDependencies` · 상태 저장의 씬 참조 셋 · 테스트의 바이트 복사 54 곳 · `ScenePhysicsSubsystem` 의 부분 구간과 `StateIO.cpp` 의 이어 붙이기 · 씬 서브시스템 셋의 `readSaveState` · `Material::loadComposed` · `InputMap::loadDefinition` 의 파일 없음 경고 · `loadRootOrWarn` 을 쓰는 곳 · 없어도 되는 사용자 파일의 기본값.
    - 틱 · 에디터 · RHI: 태스크 만들기 → 그룹 → 제출의 반복 17 곳 · `TestNetEndpointThread.cpp` 의 재시도 고리 4 곳 · 테스트의 `ThreadUtil::yield` 46 곳 · 키트의 경과 시간 누적 · 틱 뒤에 비우는 시간 칸 13 파일 · `SceneNavigationSubsystem` 의 태스크 서비스 nullptr · `EditorDocumentPanel.cpp` 의 작업 공간 없음 3 곳 · `ClipTrackEditModel` 과 `PairedAnimationEditModel` 의 고른 번호 · D3D12 `registerBindless*Native` 머리 5 곳 · DX12 와 Vulkan 의 전송 작업 배관 · bindless 조회의 한 줄 override 10 곳.
    - 렌더 · 진단 · 도우미: `applyInternalPassRenderState` · `formatMaterialColor` · 표본의 최소 · 최대 · 평균 3 곳 · `WaterBodyComponent.cpp` 강 선분 비율 · `CharacterGeometryUtil::makeUnitOr` · `PixelPerfect` 와 `BattleRoyale` 의 `floor( x + 0.5 )` · 한 영역만 쓰는 도우미 · 테스트의 손 기대값 · 글 도우미(`indentLines` · `escapeCell` · `joinFrom` · `makeUniqueKey` 류).
    - 게임 · UI · 몸: Fighting · LaneBattle 의 `int32` 승자 판정 · 장르별 상태 효과 열거 · 입력 액션 선언만 보는 2 곳(RTS · 도시 건설)과 `MetroidvaniaViewComponent` 의 지도 닫기 · 월드 앞 방향 `transformVector( float3{ 0, 0, 1 }, world )` 약 25 줄 · `CharacterMovementComponent::findButton` 과 `PawnComponent::findOwnerButton` · 2D / 3D 컨트롤러 · 캡슐 끝점 2 곳 · 움직이는 바닥의 yaw 2 곳(`HubPawnReplication` · `ShooterFloorStep`) · 테스트의 바닥 · 골격 도우미 · `PhysicsSettings.cpp` 의 "foot IK" 영어 문구.
- 코딩 컨벤션 위반에서 남은 것을 고친다(`reports/w-convention.md` 남긴 것 3 ~ 6. 나머지 항목은 고치고 린트로 올렸다):
  - TU 도우미의 꼴이 CppStyle "Internal 규칙" 과 다르다: 상수만 든 `XxxInternal` 구조체 약 229 는 익명 네임스페이스의 맨 `constexpr` 로, 함수 하나짜리 약 377 은 자유 함수로 바꾼다. 기계 작업이라 다른 갈래가 적을 때 한 번에 한다.
  - 단수로 보이는 vector 이름 455 개(1156 곳, 목록 `w-convention/before/plural-containers.txt`)를 하나씩 본다. 대부분 바이트 버퍼와 불가산 명사라 그대로 두고, 여럿을 담은 것만 복수로 바꾼다.
  - 사용자 승인 필요 — 셰이더에서 낱말 표에 없는 낱말 378 줄(iris · brdf · scanline · footprint · lane · `g_SwBindlessTex2D` 의 tex 등). 정할 것은 낱말마다 표(`Scripts/lint/tables/NamingWords*.json`)에 올릴지 이름을 풀어 쓸지다. 권고: 그래픽스 용어(iris · brdf · scanline · footprint · lane)는 올리고 줄임말(tex)은 `Texture` 로 푼다.
  - 사용자 승인 필요 — 린트 `naming-words` 의 범위를 넓힐지. 지금은 구조화 바인딩(`auto& [ key, value ]`)의 이름과 `Tools/DCC` 의 모듈 파일 이름을 보지 않는다. 권고: 둘 다 넓힌다(이미 있는 규칙을 그 자리에도 대는 것이라 규칙 문서는 그대로다).
- 하나를 더할 때 고치는 곳이 2 이상인 확장 지점의 남은 몫을 줄인다(형식 이름과 건별 까닭은 `reports/w-extpoints6.md` 「남긴 것」, 손 표 `Source` 154 줄 · `Test` 7 줄): (1) 저장 · 데이터 글에 쓰여 열거로 남는 종류 약 60 형식 — 생성기가 열거자 옆의 구조체 값을 실어야 1 이 된다. 이것을 만들지부터 정한다(생성기를 빌드할 수 있는 메인 폴더에서). (2) 이름은 헤더, 줄은 `.cpp` 의 함수를 드는 14 형식과 `switch` · 여러 표가 함께 쓰는 10 형식 — 지금 꼴로는 줄 포인터로 바꿔도 2 다. (3) 다른 층 · 모듈의 열거에 제 값을 주는 표 24. (4) 엔진 서비스 없이 도는 글 표 7. (5) 카탈로그의 손 줄: 손 읽기가 섞인 `readChildrenInto` 46 줄(22 파일), 비대칭 공포 규칙의 칸 안의 칸 7 줄, Game 편집 모델의 원소 이름 상수 31 개. (6) `Test/` 의 손 표 3. RHI 백엔드 · 플랫폼 OS · 서드파티 값 대응은 예외다(CommonStructures).
- 값을 하나 더할 때 두 곳 이상을 고치는 열거 24 종이 남았다(자리와 까닭은 `reports/w-switch7.md` 「남긴 것」, 판정은 합칠 때 코드를 읽고 정했다). 외부 API 값 대응은 예외다.
  - 지금 고칠 수 있는 5 종. 작은 것부터: (1) `PawnAutoPossess` — `Player0`~`Player3` 을 끝에 잇달아 두고 `PawnComponent::findPlayerIndex` 가 `값 - Player0` 으로 센다(쿠킹한 값 번호가 바뀐다). (2) `BeastHuntEffects` — 칸 여섯을 `EnumArray<BeastHuntSkillEffect, float32>` 하나로 두고 갈무리 횟수만 쓰는 자리에서 정수로 바꾼다(저장 배치가 바뀐다). (3) `JRPGStats` · `JRPGStat` — `EnumArray<JRPGStat, int32>` 로 두고 직업 · 적 XML 의 `hp mp str …` 속성을 다시 쓴다. (4) `LedgerRevertBlockReason` · `AdminRollbackStatus` — 까닭 열거를 원장의 `Runtime` 헤더로 옮기고 `AdminRollbackLine` 에 까닭 칸을 더해 상태는 `Blocked` 하나로 줄인다(배포 전이라 와이어를 바꿔도 된다. 관리자 패널이 까닭의 글을 보인다. `security-and-hardening` 을 따른다). (5) `PropertyMetadataTextType` — 글 칸 줄이 `PropertyMetadata` 의 멤버 포인터(`string` · `hashed_string` 생성자 둘)를 들게 하고 열거를 지운다(생성기를 다시 빌드하므로 메인 폴더에서 한다. 픽스처 `CatalogKeyParams.h` 의 기대 글도 바뀐다).
  - 고치지 않는 1 종: `LayoutValueType` — 값 하나가 새 인코딩이라 형식 분류(`MemberCollector`)와 코드 내기(`LayoutSchemaGenerator`)가 값마다 다른 구현이다. 표로 묶어도 새로 쓸 코드가 줄지 않는다.
  - 층이나 주인마다 구현 코드가 다른 18 종(`SerializeFormat` · `PropertyFieldCategory` · `CacheOperation` · `KartItemType` 등)은 한 줄에 담으면 층을 거스른다. 같은 주인 안에서 두 번 나열하는 자리가 새로 보일 때만 고친다.
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- 게임 프리셋의 `_packRoot` 칸을 지울지 통합 빌드에서 정한다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 옛 `generated` · `Lib` · `Bin/Packs` · `LocalState` · `DerivedData`, `CookedPacks.txt`)을 지우고 다시 쿠킹한다.
- `REFLECT_CONTAINER` 삭제 여부(보류).
- 허브 현지화 키 101 개의 ja 번역 여부와 데이터의 한글 원문 157 줄(`Content/game/hub/resource`)의 원문 언어를 함께 정한다(영어 원문 + ko 번역으로 바꿀지. 허브 프로젝트의 문화권이 ko 뿐이다).
- 씬 · 프리팹 저장과 로드 오류의 남은 몫(`reports/w-localid2.md` 남긴 것):
  - 로드를 실패시키지 않는 상태 오류 둘(`ObjectStateSerializer.ComponentNotPlaceable` · `ObjectStateBatch` 의 `AttachKeyNotKeyed`)에 파일 이름을 싣는다(`SerializeContext` · `ObjectStateBatch` 에 출처 칸이 필요하다).
  - 저장 때 프리팹 기준 상태를 만들지 못해 전체 상태로 적으면(실행 중에 프리팹 파일이 사라진 때) 대상 없는 덮어쓰기가 버려진다 — 남긴다.
  - 프리팹이 아닌 기반 씬(`_base`) 노드의 상태 차이는 저장에서 전체 상태가 돼 대상 없는 항목이 빠진다 — 남긴다(콘텐츠의 이런 키는 `lint assets` 가 오류로 낸다).
  - 다른 실행의 바이너리 상태에서 온 핸들 키는 `MissingComponent` 가 들지 않으면 숫자 글로 저장된다 — 키 글을 싣는다.
  - 린트 `assets` 가 프리팹 부품 `<Part path="#…">` 안쪽의 키를 보게 한다(지금 콘텐츠에는 0 곳).
  - `SceneCellSplitter` 의 메시 칸 이름 16 개(`SceneMeshKeys`)와 진단 로그의 칸 이름을 칸에서 얻게 할지 정한다. 앞의 것은 층(`World/Scene` 이 메시 형식을 include 할 수 없다)이 막고 지금은 `StreamingHLODCookTest.CookKeysArePropertiesOfTheMeshTypes` 가 지킨다.

## 3. 게임

- 병합 뒤 `hub_portals` 로 허브 복귀 시간을 재고, 남으면 문서 내용 짓기 · 등록까지 건너뛴다. `hub.scenario.xml` 에 복귀 한 번의 게임 모드 시작 수 단언(`WesternGameMode.Opened` 1 줄)을 넣는다.
- 처음 보는 셰이더를 쓰는 맵의 첫 진입 시간을 단독 실행으로 잰다(`Automation.Timeline` 에 느린 프레임의 상위 구간을 싣고, 로딩 화면이 PSO 준비를 기다리게 할지 정한다).
- 네 미니게임에 빠진 놀이 요소를 넣는다(고칠 파일 · 본보기 · 시나리오는 `reports/w-newgames.md` 의 갈래 B ~ E). 새 규칙은 기본 꺼짐이고 새 맵 · 새 키트는 만들지 않는다. 갈래끼리 파일이 겹치지 않아 함께 띄울 수 있고, 하나씩 하면 적은 차례대로 한다:
  - B 달빛 결투(`moonduel`, 멜티블러드 식): 파워 게이지 · EX 기술 · 필살기 · 시작 스타일 고르기 · 잡기 데이터. 게이지는 정수로 두고 상태 선언과 상태 해시에 실어야 롤백이 갈라지지 않는다. 3D 판 `fighting` 은 바뀌지 않아야 한다.
  - C 고철 원정(`scraprun`, Escape From Duckov 식): 거점의 팔기 · 사기 · 만들기 창구, 의뢰, 무기 장비 칸. `Runtime` 의 상점 · 지갑 · 제작법 · 퀘스트를 쓴다. 돈 · 의뢰도 진행 파일의 두 때(기지를 나설 때 · 정산 뒤)에만 써야 복사 · 소실이 없다.
  - E 가라앉은 사원(`sunkenshrine`, 젤다 황혼의 공주 식): 황혼 겹 · 늑대 모습 · 냄새 감각. 겹은 `velmora` 가 쓰는 `AdventureShadowWorld` 를 잇는다. 겹 넘기가 거울 유물 능력 안에 있어 거울을 주거나 틈 통과 명령을 둔다. `velmora_vale` 도 함께 돌린다(디렉터 공유).
  - D 항구 심부름꾼(`harborrunner`, GTA3 식): 보행자 · 교통, 차 빼앗기와 수배, 도보 총격, 임무 고르기와 돈. 먼저 할 것 둘: 운전석에 사람이 있으면 `TrafficVehicleComponent::drive` 가 멈추게 하고, 개발 전용의 인구 데이터 · 보행자와 통행 차 프리팹을 `move-asset` 으로 `resource/` 에 옮긴다.
- 미니게임 열하나(지하 등불 · 종루 · 철갑 전선 · 골짜기 · 가라앉은 사원 · 가면 릴레이 · 별길 순례 · 마지막 야영지 · 고철 원정 · 달빛 결투 · 항구 심부름꾼)에 전용 모델 · 그림을 넣고, 공용 팩에 들어 있는 CC0 음악(`Content/common/resource/music/komiku`)을 오디오 이벤트로 등록해 잇는다(지금 쓰는 곳 0).
- 사격장 보스에 전용 몸(모델)을 준다(전용 공격은 끝났다. 메인 폴더에서 임포트한다 — 미니게임 전용 모델 줄과 함께).
- 커밋들이 남긴 게임 기능의 남은 몫을 구현한다(판정 근거와 막힌 까닭은 `reports/w-gamefeat2.md`):
  - 지금 할 수 있는 것: 2D 도르래(Box2D 3 에 도르래 관절이 없어 제약을 직접 푼다) · 2D 물과 부력 · 벽을 도는 물 흐름(흐름 지도) · 좀비의 NavAgent 이동(씬이 함께 쓰는 NavGrid 먼저) · 자율 행동이 시설까지 걸어가기와 요리 · 정수(생존 욕구 표의 배고픔 · 목마름 먼저) · 부위 파괴 모습 · 적의 예고 번쩍임과 처치 연출(메트로배니아 적의 보이는 오브젝트 먼저) · 미키리와 점프 반격 · 영웅 역할 상성(영웅끼리 피해를 주는 길 먼저) · 디버그 HUD 의 마우스 누름 고르기와 물체 위 값 표시.
  - 서버 권위 · 복제가 먼저인 것: 길든 생물의 상태와 성장을 클라이언트에 복제 · 육성(`CreatureLife`)의 서버 권위 · 길드 순위의 서버 검증(서버 권위 분대전이나 리플레이 검증).
  - 쓰는 곳이 생기면 하는 것: 방 규칙 값의 클라이언트 복제(클라이언트에 읽는 곳이 없다) · 쥔 물건을 남에게 보이기(복제되는 씬에 집을 것이 없다) · 세력 영역과 여러 지점 순찰의 런타임 부품(항구 심부름꾼은 이것 없이 끝났다).
- 승 · 패 시나리오의 남은 판을 채운다: survivalhorde 의 이기는 판(이름 없이 산 감염체를 고르는 수단 먼저) · 넷 매치 셋(shooter3d_floormatch · shooter3d_raid · world_boss)의 지는 판 · kartsplit 의 이기는 판.
- 고철 원정: 시나리오 시간을 재고 `LoadBudgets.json` 줄을 채운다.
- 거점 창고: `EstateStock` · `EstateShipment` 키에 품질을 더한다(수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때).
- 채널 대기 순번을 창구에 보인다(와우 · 파이널 판타지 14 의 서버 대기열이 순번을 보인다). 응답은 이미 `ChannelReply::_queuePosition` 을 싣지만 앞사람이 빠져도 갱신되지 않는다: 한 사람이 빠질 때마다 줄 전체에 알리지 않고, 창구가 열린 동안 주기로 다시 묻거나 서버가 주기마다 모아 알린다(주기는 설정 칸).
- 임무가 만든 것의 치움 목록을 하나로 모은다(둘째 임무형 미니게임이 생길 때).
- 무료 상용 모델 · 텍스처 · UI 그림을 더 넣는다(소리는 들였다. 메인 폴더에서 임포트한다. 받아 둔 원본과 손으로 받을 목록은 `reports/assets2.md` 남긴 것 1 ~ 3).
- DLC: 스토어 SDK 의 소유 조회를 붙인다.

## 5. 렌더 · 검증 · 도구

- 비동기 컴퓨트 포크 · 조인 비용(147 ~ 335 us/프레임)을 줄인다 — `-gv_asyncCompute=0/1` 을 맞대어 재고, 일이 작은 프레임은 그래픽스 큐에서 돌리는지 본다.
- 켜짐 조합이 늘어 `RenderGraph` 의 계획 수(`RT.Graph.planBuilds`)가 얼마나 느는지 본다.
- 전체 검증을 20 분 안으로 줄인다(어림은 `reports/testspeed2.md` 1 절):
  - 게임 인스턴스가 설 때마다 다시 하는 남은 일을 줄인다: `localizationAndInputMap` 150 ms · `audioAndCharacterData` 123 ms(지난 측정 — gamesettings · 로딩 팁을 뺀 뒤 다시 잰다), 오디오의 엔진 쪽 검사 · 사본 · 클립 요청(`AudioEngine::loadEventLibrary`).
  - 프로세스마다 한 번씩 도는 내비메시 굽기(146 ~ 235 ms)를 줄인다. 구운 타일 캐시(`NavMeshBakeCacheSubsystem`)는 항목을 비우지 않는다: 런타임에 씬을 지어 내는 게임이 생기면 바이트 상한을 두고, 캐시 통계에 항목 수를 올린다.
  - 혼자 도는 항목(`RUN_SERIAL`)의 남은 4 곳을 줄인다: `close_window`(전경 · 커서) · `play_reload`(빌드 트리의 모듈을 다시 짓는다) · `device_lost` · `device_recreate`(`RemoveDevice` 가 다른 프로세스에 닿지 않는다는 근거를 공식 문서에서 찾지 못했다).
- 시나리오 실행 시간을 줄인다(`EditorWaitStable` · `WaitUntil` · OpenGL 시작 멈춤 · 작은 시나리오 모으기). 긴 시나리오부터(`hub_portals` 가 전체의 8%, 상위 50 개가 39%).
- `gv_timeScale` 을 직접 거는 시나리오 4 곳을 옮긴다: `character_surface` 는 골든 `rain` · `snow` 를 다시 기록하며, `auto_exposure` 는 그린 대기에 배율을 거는 기능을 실행기에 낸 뒤.
- OpenGL 시작 멈춤의 원인을 멈춘 자식의 스택으로 가린다(프로그램 읽기 · 재컴파일 안내는 아니다).
- 1 배속과 8 배속의 판정을 대조한다.
- 시험 틀 · 시나리오를 개편한다(시간 · 흔들림 · 중복, 층 나누기, 빠지는 단언 0).
- 기능 목록과 대조해 모든 기능에 결과를 단언하는 시나리오(화면 없는 층은 단위 테스트)를 만들고, 없는 기능은 구현한다.
- 부하 테스트: 누수 한도 실측, 애니메이션 LOD 끄고 다시 재기, 미루는 길 시나리오.
- 빈 캐시 셰이더 굽기 시간을 줄인다(다음 후보: 리플렉션용 레이아웃 변형을 조명 없이 컴파일 — appearance_lit DX11 픽셀 시간의 18 %. 리플렉션 결과가 같은지 실행으로 본다).
- 셰이더 편집 도우미(`shader-assist`): 변형을 켠 상태의 오진 수를 잰다(서버 확장에 변형을 켜는 명령이 없다 — `d83bed918d9` 본문의 남은 것).
- clang-tidy 를 다시 돌려 진단 0 건인지 본다: 전체 실행(`b9149fb5643`, TU 3062)의 30 건은 모두 고쳤고(24 건은 `1643e388aca` · `9b101064144`, 6 건은 `w-metaflags` 와 그 병합 뒤 커밋) 고친 뒤로 돌리지 않았다. 그 밖에 `NOLINT(bugprone-branch-clone)` 7 곳 · `const optional<기본형>&` 128 곳. 끈 검사 셋은 끈 채 둔다.
- CMake 구성 시간을 재고 줄인다: `cmake --preset Ninja-Release` 다섯 번과 `--profiling-format=google-trace` 로 소스마다 도는 고리 10 곳 · `Generating done` 을 잰다.
- 예산 50 ms 를 넘는 린트 규칙의 남은 몫을 줄인다(`reports/w-lintfast.md`, 값은 C++ 세 파일 커밋의 최솟값 ~ 중앙값이고 부하가 덜할 때다): `cpp-style` 104 ~ 139 ms(파일마다의 inspect 약 25 ms · include 그래프의 기억된 JSON 약 800 KB · 전방 선언 요약 덩어리 4.7 MB), `layers` 59 ~ 87 ms(첫 규칙이 내는 판 해시 13 ~ 24 ms · 색인 셋), `folder-layout` 84 ~ 123 ms(부하가 있을 때 잰 값, `file_rules.py` 의 `_find_single_folder_problems` · `_find_test_place_problems`). 조용한 기계에서 `ab.py` 로 다시 재어 `naming-words` · `feature-refs` 가 50 ms 아래인지도 본다.
- changed 단계의 `run_changed`(`Scripts/verify/changed_tests.py`, 한 함수 약 240 줄, 안쪽 함수 11 개가 지역 변수를 함께 쓴다)를 고르기와 돌리기로 나눈다: 돌리는 동안의 상태(통과 기록 · 진 실행 · 못 끝낸 몫)는 형식 하나가 든다(`reports/w-vsplit.md` 남긴 것 2. 파일은 나누지 않기로 정했다).
- codegraph 인덱스 반영 시간을 잰다.
- 구간 기록의 남은 것을 채운다(`reports/w-framestats.md`): 구간 전체의 스코프 요약 · 창 전체 보고의 가장 긴 다섯 프레임의 스코프 표 · 구간이 많은 시나리오의 JSON 할당(`toJSON` 의 reserve).
- 여러 GPU 프로세스가 겹칠 때 RHI 종료가 길어지는 원인을 가려 고친다(`reports/w-netexit.md`): 주기 검증의 `net_conditions` 에서 DX12 클라이언트의 RHI 종료가 약 13 초 걸려 15 초 시한에 강제로 끝났다(`NetPlay.DidNotExitWithin`). 같은 때 DX12 에디터 20.8 초 · GL 에디터 54.2 초였고, 겹치지 않으면 0.25 ~ 0.75 초다. 다시 지면 경고의 `last line` 과 자식 로그의 `Shutdown.PhaseEnded`(주인 `RHI <백엔드>`) 시각 차이로 단계(`gpuIdle` · `releases` · `resources` 등)를 고른다. 시한은 늘리지 않는다.

## 0. 1 ms 측정(전후 값을 커밋에 적는다)

보류: 사용자가 성능 최적화를 지시할 때(사용자 결정 2026-12-28 — 줄은 지우지 않는다).

- load 초과를 가려 고치거나 예산을 다시 채운다(`bash Scripts/verify/preflight.sh --from load --until load` — 고르면 부하 항목 전부를 재고 초과는 실패로 끝난다. 검증 `0c5f0240298` 에서 초과 119 건 · 재지 않은 항목 37 — 거의 모든 시나리오에 `Audio 최고치 43.1 MB > 예산 0.8 MB` 가 있다. 원인은 보지 않았다. 계측 정의가 바뀐 것인지부터 가린다: 바뀐 것이면 `FrameProfileReport::kInstrumentationVersion` 을 올리고 예산을 다시 채운다. 지금은 보고와 예산이 모두 판 0 이라 119 건이 그대로 나온다).
- 끊김 · 증가율이 있어 `load-budget fill` 이 채우지 않는 시나리오 4 개를 고친다: kit_round_action(구간 안 kit_nightswarm 60.0 ms — p95 32.5 ms 로 고르게 느리다 · kit_ruintrial 62.0 ms. 빌드 뒤 구간 기록의 `worstFrameScopes` 로 스코프를 얻은 뒤 고친다 — 명령은 1 절의 구간 기록 줄) · fracture_warm(파괴 적용 29 ms — 안쪽 구간 넷 `fractureApply.solve` · `.renderUnits` · `.groupBodies` · `.staticBodies` 로 가른다) · cloth x16(`FrameEnd` 천 하나 0.3 ~ 0.4 ms 를 기대한다) · instance_churn(증가율). kit_round 의 kit_voxelcraft 는 구간 최대 32.7 ms 로 문턱까지 0.6 ms 다.
- 새 끊김 판정으로 재지 못한 시나리오를 잰다: ui_screens(구간 없이 창 안에서 연다) · kit_round_story · kit_round_strategy.
- UI 글 배치를 태스크로 나눈 뒤 2.15 → 3.41 ~ 4.19 ms 다: 본문의 잠금 한 곳(문화권 언어 조회)은 고쳤다. push 뒤 1 절의 UI 글 배치 줄 명령으로 재고 손해면 나눈 커밋 둘을 되돌린다. 남은 공유 자리 2(`TextLayoutEngine.cpp` 의 `shapeSegment` · `FontSubsystem.cpp` 의 면 조회).
- panels_documents 의 창 내내 이어지는 텍스처 읽기(프레임당 2.6 회)의 원인을 가리고, 자동화 실행에서 폴더 트리 노드마다 `toAssetID` 로 표식 글을 짓는 것(`ContentBrowserPanel.cpp:1134`)과 조회마다 키 글을 새로 짓는 맵 찾기 5 곳(`EditorAssetIndex.cpp:678 · 692` · `AssetHotReloadSubsystem.cpp:661` · `PreloadJob.cpp:230` · `AssetDatabase.cpp:440`)을 없앤다.
- `ActionRogueRun::getBonus` 가 부를 때마다 `StatBlock` 을 새로 세는 비용을 잰다(`hurt` · `getMaxHealth` · `getMaxMana` 가 부른다. 측정하지 않았다. `reports/w-simplrule.md`).
- `SurvivorsRun` 의 걸음 · 적 생성이 능력치 키 `hashed_string` 을 매번 만드는 비용을 잰다(측정하지 않았다. `reports/w-simplrule.md`).
- `MaterialTintCache::getOrCreate`(`MaterialTintCache.cpp:16-35`)가 색을 선형으로 찾는 비용을 잰다. `applyLinear` 가 프레임마다 메시 수만큼 부를 수 있다(측정하지 않았다. `reports/w-simplrender.md`).
- `FreeTypeRasterizer::getKerning` 의 전역 잠금을 줄인다(kern 표가 있는 대체 글꼴의 글을 나눠 배치하면 글자 쌍마다 잠근다).
- 모든 `parallelFor` 의 부른 스레드 · 워커 청크 수를 `TaskSubsystem::WaitStats` 로 낸다(내보내는 곳은 `Engine.cpp:841-846`).
- 에디터 문서 패널의 첫 그리기 동기 준비 둘(catalog_editor 57 ms · audioevents 37 ms)과 multiplayer 패널의 세션 띄우기 306 ms 를 줄인다.
- 렌더 텍스처 뷰(뷰 하나에 542 us)의 빈 패스를 뺀 뒤 뷰 패스 시간을 load 로 다시 잰다.
- 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- 메모리 태그 예산을 다시 잰다.
- 태그 없는 메모리를 고치고 `Unknown` 비율 상한을 더한다.
- 1 ms 넘는 구간을 줄인다: 내비 군중 · 에디터 그리기 스냅숏 · 패널 · 캐릭터 이동 · 애니메이션 평가 · `submitGraph` · `PrepareHook` · 외형 틱 · `updateUI` · GPUScene.
- load 가 밟지 않는 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` · `TickRegistryBench`(게임 스레드 서브틱을 더한 뒤 — 칸 길에 서브틱 항목마다 목록 훑기 하나) · `BodyDataEditBench` · `ui_widgets` 의 `Job.UI.Paint` 를 잰다.
- 천 부하: 병합 빌드에서 `testbed.load.cloth` 의 `GT.Scene.fixedStep.FrameEnd` · `GT.Mesh.dynamicTangents` 를 재고 `LoadBudgets.json` 의 `_minFramesPerSecond` 30 → 60 을 올린다.
- 동적 메시가 고유 정점 + 인덱스를 받게 한다(천 3072 → 578 정점. 정렬을 뺀 뒤에도 `GT.Mesh.dynamicTangents` 가 0.1 ms 를 넘으면).
- `WeaponTrailComponent::rebuildVertices` 가 UV 의 u 를 정점마다 나눗셈으로 구하는 것을 줄인다.
- 보간 프레임에서 모델 공간 행렬을 바로 섞어 본 섞기 + 모델 공간 재구성을 뺀다(골든을 다시 본다).
- 외형 조립에서 같은 차림을 조립 입구에서 통째로 건너뛴다(appearance_churn x200 의 교체 프레임 29.4 ms — 소켓 캐시 · 체형 · 표면 상태 · 보임 · 굽기 낡음을 함께 본다).
- `AnimationSubsystem::rebuildComponents` 를 성분 단위 증분으로 바꾼다(`GT.Animation.rebuild` 0.54 ms · `collect` 0.71 ms, 유닛 1000).
- 끊김을 없앤다: materialgraph 문서 여는 프레임 167 ms(새 구간 값을 본 뒤 `onPanelOpened` 가 띄우는 잡으로) · 내비 굽기 277 ms(내비메시를 쿠킹한다) · 물 표면 다시 짓기 256 ms · 새 차림의 첫 굽기 `Appearance.MeshBuild.assemble` 235 ms.
- 게임 스레드 직렬 구간 `GT.Scene.fixedStep.FrameBegin` 0.22 ms(character_move x500) · `GT.Navigation.writeAgents` 0.32 ms(nav_crowd x1000)를 줄인다.
- 캐릭터 쉬기의 한계 둘을 고친다: 쉬는 캐릭터 안에 새로 놓인 정적 바디는 다음에 움직일 때 밀어낸다, 시간이 멈춘 캐릭터의 옮김 깃발이 남아 이웃이 쉬지 못한다.
- 웹 패드 폴링의 `mapStandardButton`(배열 짚기 → 14 줄 훑기) 비용을 잰다.
- 성능 후보를 잰다: 인스펙터 다중 선택 비교 · 내비 직렬 훑기 · 비동기 컴퓨트 이득 · GPUScene 배치 값 · 메시 수집의 직렬 구간.
- 에디터 계층 창 · 내비메시 시각화 · 메시 LOD · 먼 라이트 그림자를 주기 · 예산으로 나눈다.
- LightGrid: cloth x16 의 그래픽스 패스와 겹치지 않은 55 us 의 원인을 가린다(instance_churn 몫은 `1f0d4b4b12d` 로 끝났다).
- instance_churn · locomotion_2d · townsfolk 의 GPU 패스 비용을 줄인다. instance_churn x200000 은 보이는 수 = 후보 수 200010 · 삼각형 240 만이라 컬링이 빼는 것이 없다.
- 깊이 · 그림자 패스의 정점 바이트와 프레임 시간을 dx12 에서 잰다.
- 컴퓨트 후보를 옮기고 잰다: 먼 캐릭터 애니메이션 평가 · 인스턴스 LOD 고르기.
- Vulkan `GPU.DepthPrepass` 가 DX12 보다 느린 원인을 가린다.
- 캐릭터 8000 을 재고 팔레트 · 스키닝 · 화면 밖 그림자를 줄인다. 래그돌 다시 세우기 시나리오를 만든다.
- `gv_cloudFarBake` 기본값을 정한다.
- NoChecks 빌드에서 `ContainerBenchTest` 로 vector · small_vector 복사를 잰다.
- `FileWriteTarget::open` 과 `allowWrite` 의 비용을 잰다.
- `load/characters` 로 RHI 검증 겹 비용을 잰다.
- 저장 · 직렬화의 복사 넷을 재고 1 ms 를 넘으면 줄인다(`reports/w-simplsave.md` 남긴 것 5 ~ 8): 세이브를 풀 때 `applySlot` 과 `restoreSlot` 이 머리와 미니게임 스택을 각각 읽는다 · `SceneDocument::writeBinary` 가 아카이브 둘을 파일 아카이브에 다시 복사한다 · 상태 쓰기마다 `Archive::writeData` 가 버퍼를 한 번 더 복사한다(다 쓴 아카이브면 `Archive::releaseBytes` 로 바꾼다) · `GameStateSnapshot::upgradeEnvelope` 가 옛 판의 본문을 복사했다 붙인다.
- bindless 번호가 살아 있는지 묻는 비용을 잰다(`reports/w-simplrhi.md` 8): `RHIBindlessState::isLive` 가 공유 잠금을 잡고 DX11 · OpenGL · Vulkan · WebGPU 가 쓴다. DX12 만 잠금 없는 표를 본다. 병렬로 기록하는 Vulkan 에서 개발 검사 겹을 켜고 재고, 경합이 보이면 이미 있는 `_bufferReadSlots` 로 바꾼다.

## 1. 통합 빌드에서 할 일(메인 폴더, 시나리오는 `dev/automation` 아래)

- `-scenario-backends=all -rhi-validation` 으로 시나리오 전체를 돌려 장치 소실 · `RHI.AllocationLeak` 0 을 본다(묶음 검증의 로그에서 `Serialization.*` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed` 는 일부러 틀린 입력을 넣는 테스트의 것뿐이다).
- 주기 검증(`0c5f0240298`)에서 진 결정성 20 건('혼자' 와 '두 번 이어' 의 바이트가 다르다)을 고친다: 에디터 4(screen_rect_view · mesh_modifiers · ui_capture · terrain_brush) · hdr_output(둘째 실행에 `Display.OutputUnsupported` 가 없다) · material_switch(둘째 실행에 그림이 바뀌지 않는다) · character_surface · hub_card_table_foil · hub_moving_floor · bone_lod · auto_exposure · wild_west 2(arrival_cut · sand) · shooter_3d 7(lens_blood · leaking_pane · lens_water · cctv_monitor · enemy_death · hit_decals · slice). `b059a5b1b4f` 의 주기 검증(2026-12-28 15:39 시작, 부하 없음, 로그 `build/Verify/periodic.log`) 결과로 다시 본다. 그 실행이 병렬 틱 파괴 단언(`병렬 틱(…)에서 … 을 파괴했다`)을 묶음 검증 범위 밖의 시나리오에서도 본다.
- 겹친 미니게임에서 돌아온 바로 다음 프레임의 누름이 발동으로 잡히지 않는 까닭을 찾는다(`card_room` 이 두 걸음을 지나 누르게 피해 갔다 — 입력 맵 다시 읽기 · `resetFrameState` · 게임 레이어 켜고 끄기는 그 구간에 없고, 4 프레임을 눌러도 잡히지 않는다. 가상 입력이 그 프레임에 장치 상태를 비우는지부터 본다).
- 열거의 `Count` · `Text` 정리(`reports/w-switch7.md`)를 본다. 짓기 전에 CMake 를 다시 구성한다 — `ENUM()` 을 새로 단 헤더 둘(`AutomationTimeline.h` · `TestRunOutputParser.h`)이 그때 반사 입력에 든다. 레이아웃 스키마 해시와 쿠킹 다이제스트가 바뀌어 옛 쿠킹 산출물을 다시 굽는다(상태 저장 바이트는 그대로다). 현지화 gather 를 다시 돌린다 — 쓰는 곳 없는 키 `EdCommon.MoveRefusedTitle` 이 `editor.strings.xml` · `ko.translation.xml` · `po/ko.po` 에 남았고, 파괴 미리보기 절 제목 키의 출처가 `Model/DestructionPreviewViewModel.cpp` 로 옮겨졌다. 돌릴 것: 단위 테스트 `MeshModifierSweepTest.*`(새것 `EveryCurveInterpolationSurvivesTheDocumentRoundTrip`) · `TestCardRun` · `StateIOTest.*` · `ShaderBindingValidatorTest.*` · `TestTestRunner`, 시나리오 `card_run` · `hero_shooter`.
- 장르 바탕 키트 셋(StrategyBase · ActionBase · RPGBase)을 본다(`reports/w-layer4.md`). 새 모듈 넷(`Game_StrategyBase` · `Game_Client_StrategyBase` · `Game_ActionBase` · `Game_RPGBase`)이라 CMake 를 다시 구성하고 링크부터 본다 — 내보내기 매크로 `SW_KIT_BASE_API` · `SW_KIT_BASE_CLIENT_API` 는 빌드만 확인한다. 감시 이름이 `PreparedMatch.Preparing` · `GroundWalk.PlayerX` · `StepEncounter.BattleCount` 로 바뀐 시나리오를 돌린다: `beast_hunt/*` 13 · `boss_raid/*` 8 · `ruin_trial/*` 4 · `classic_jrpg/*` 2 · `monster_collector_*` 2 · `monster_hunt_rpg_slice` · `star_road_slice` · `hub_match_ember_keep_client` · `hub_match_ember_keep_host`. 뷰를 합친 `nile_city` · `star_skirmish` 도 돌린다. 스냅숏 바이트 모양이 바뀌었다: 폐허 시련의 떨어뜨린 통화 칸, 보스 레이드의 준비 비트 — 그 둘을 싣는 스냅숏 · 리플레이 골든이 지면 다시 적는다. 단위 테스트는 `RuinTrialGameModeTest.*` 와 `Test/Unit/Game/Framework/Kits/Genre/{Action/ActionBase,RPG/RPGBase,Strategy/StrategyBase}`.
- 에디터 참조 색인이 머리를 대문자로 쓴 글(`GUID:…`)을 참조로 세지 않게 된 것을 본다(엔진과 같은 규칙이다. 지금 `Content` · `Config` · `Test` 데이터에 그런 글은 0 곳이다): 단위 테스트 `EditorAssetIndexTest.*` · `AssetIndexTest.*` · `DataInheritance` 계열.
- 저장 · 직렬화의 사본을 모은 것을 본다(`reports/w-simplsave.md`, 바이트 · 로그 id 는 그대로다): 단위 테스트 `TestProgressFile*` · `ArchiveTest.*` · 로컬 플랫폼 서비스 · 상태 스냅숏 · 자동 저장과, `StateBytesTestUtil.h` 를 쓰는 키트 테스트.
- 코딩 컨벤션 정리를 본다(`reports/w-convention.md`). `ENUM()` 365 곳을 새로 달아 반사 입력 181 파일(헤더 153 · `.cpp` 28)이 처음 생성을 거친다. 짓기 전에 CMake 를 다시 구성한다 — `.cpp` 는 끝에서 `<이름>.cpp.gen.inl` 을 include 하므로 그 파일이 없으면 컴파일이 멈춘다. 함께 볼 것: 표식이 붙은 열거의 칸은 이제 인스펙터에 개발용 속성으로 나온다(`MemberCollector::isDevPropertyValue`), 셰이더 이름을 고친 뒤 셰이더를 컴파일하지 않았다, Blender 애드온은 bpy 없는 모듈만 불러 봤다(모듈 파일 이름도 snake_case 로 바뀌었다), Linux 전용 `.cpp` 의 생성 코드는 Linux 빌드에서만 컴파일된다.
- 틱 · 병렬 작업의 사본을 모은 것을 본다(`reports/w-simpltick.md`): 프레임 시스템의 사용자 수는 `GameObjectManager::acquireFrameSystem` · `releaseFrameSystem` 이 센다(짝 없는 놓기는 배포에서도 `SW_ENSURE` 에 걸린다), 한 프로세스 멀티플레이 재생의 고정 스텝은 `FixedStepTimer` 다(누적이 float32 로 바뀌었다). 단위 테스트 `TestFixedStepTimer.cpp` · `TaskManagerTest.*` · 넷 세션 티켓 링크 · 프레임 시스템 테스트. 로그 id `Task.StageAlreadySet` · `Task.StageAfterSchedule` 은 `Task.GroupAlreadySet` · `Task.GroupAfterSchedule` 이 됐다.
- 에디터 문서 편집의 사본을 모은 것을 본다(`reports/w-simpledit.md`): 편집 창구를 걸지 않은 문서를 고치면 이제 단언에 걸린다(`ReflectedXMLDocument` · 충돌 응답 · 파괴 모델). 에디터 단위 테스트 `ReflectedXMLDocumentTest.*` 와 `Test/Unit/Editor/Panels/Asset` · `TestPairedAnimationEditModel.cpp`. 눈에 보이는 변화는 셋이다: 짝 애니메이션에서 더한 알림이 골라진다 · 그 저장 거절이 접근 거부 오류로 나온다 · 능력 목록 거르개가 앞뒤 공백을 자르고 0 건이면 안내를 띄운다.
- RHI 백엔드의 사본을 모은 것을 본다(`reports/w-simplrhi.md`): 백엔드마다 시나리오 한 바퀴(인덱스 폭 판정 · DX11 버려 쓰기 · D3D 디버그 메시지 비우기). `VulkanRHISwapChain.cpp` 의 Linux 갈래와 배포 구성의 D3D11 장치는 컴파일해 보지 않았다.
- 온라인 거절 응답의 기다릴 시간을 본다(`reports/w-simplonline.md`): 단위 테스트 `PartyLobbyLogicTest.*` · `MatchmakingServiceTest.GraceEndsPerAccount` · 계정 · 경제 · 사용자 콘텐츠 서비스 테스트. 몸 없이 `kRateLimited` 를 보내면 이제 단언에 걸린다. 서버와 `OnlineLoadBot` 은 새 설정 칸 넷이 없으면 뜨지 않으니 `py -3 -m Scripts online-service-session` 의 기동으로 확인한다.
- 실시간 GI 의 발광과 머티리얼 값 읽기를 본다(`reports/w-simplrender.md`): 발광이 GPU 에 올리는 값을 따른다 — sRGB 를 풀고 Range 를 자르며, 머티리얼 인스턴스가 덮어쓴 색 · 세기와 실행 중 바뀐 값도 본다. 시나리오 `game.lighting.realtime_gi_extras` 의 골든 `realtimegi_extras.{dx11,dx12,gl,vk}` 가 어두워지는 것이 맞는 결과다(발광색 `1 0.45 0.15` 가 sRGB 칸이다). 그림을 보고 맞으면 다시 적는다(`vk.linux` 는 7 절의 골든 줄에서). `realtime_gi` 는 발광 배율이 0 이라 그대로여야 하고, 달라지면 결함이다. 단위 테스트 `RealtimeProbeTest.EmissionFollowsMaterialInstanceOverrides` · `SceneVoxelizerTest.*` · `MaterialInstanceTest.ReadersFollowThePackingAndDefineRules` · `TestMaterialPacking` · `RenderPipelineAssetTest.WaveOperationVariantFollowsDeviceCapability`. 저장된 머티리얼 값은 확인했다: `.material` · `.xml` 499 파일의 숫자 값에 쉼표 · 빈칸 밖의 구분 글자가 0 개라 모두 읽힌다.
- 폰 없이 입력을 읽던 5 곳의 거르기를 본다(`reports/w-simplui.md`): 주문서(주문 · 외침) · 윈치 갈고리 · 직업(지원 · 근무) · 표식 · 동행 신호가 `ControlSystem::wasLiveActionTriggered` 를 지난다. UI 가 입력을 먹었을 때 · 모달 화면이 열렸을 때 · 리플레이를 트는 동안에는 나가지 않아야 하고, 그 밖에는 전처럼 나가야 한다. 시나리오 `spell_altar` · `harvest_valley_career` 와 윈치 · 표식 · 동행 무대, 줄 화면(규칙 · 매크로 · 업적 · 육성 · 기술 · 훈련 · 폰 · 창구)을 여는 시나리오. 새 단위 테스트는 없다.
- 발소리 · 발밑 표면(`GroundSurfaceComponent` · `ZoneContactComponent`) · 탈것 높이와 표면의 광선이 땅 층(`physics_settings.xml` 의 `_groundQueryLayers` — Default · Static)만 보게 된 것을 본다(`reports/w-simplbody.md`). 캐릭터 · 파편 위에 바퀴나 발소리가 올라타지 않아야 하고, 다른 프로필의 몸에 둔 표면은 이제 잡히지 않는다(콘텐츠의 위험 표면은 Default · Static 뿐이다). 배율이 0 에 가까운 부모 아래의 뼈 이동은 1 m 로 바뀌지 않고 값이 남는다. 단위 테스트 `SurfaceReactionTest.SurfaceBelowSkipsCharacters`(새로 둠)와 Pose · 소켓 · 탈것 · 구역(`TestZone.cpp`) · 물리, 시나리오는 발소리와 탈것 · 좌석 무대.
- 종루의 커서 겨눔과 무기 두 칸을 본다(`reports/w-belfry.md`): `belfry_run_slice` 의 마우스 창 비율 좌표(0.9, 0.697 · 0.275, 0.222)가 등을 맞히는지와 방 10 개(`RogueRoomCleared`)로 끝나는지는 손 계산뿐이라 처음 확인된다. 게임패드를 쓰는 동안은 커서로 겨누지 않고 걷는 쪽을 본다(공격로 대전은 가까운 적). 함께 돌릴 것: `lane_battle_control`, 슈터의 바닥 판정, 단위 테스트 `RayMathTest.*` · `GameModeViewTest.*` · `HousingLayout` · `ModifierGizmo` 계열.
- 물리 질의가 볼 층을 반드시 고르게 한 것을 본다(`reports/w-raymask.md`). 바뀐 판정: 지붕 · 그늘(`WeatherShelter`, 눈 밝기)이 남의 캐릭터 · 래그돌 · 파편을 세지 않는다(새 트레이스 채널 `Sky`), 범위 표시의 바닥과 내려찍기의 발밑 상자가 땅 층만 본다, 소리 가림이 사이에 선 캐릭터 · 파편을 세지 않는다(새 트레이스 채널 `Sound`, `reports/w-soundmask.md`). 시나리오: `outdoor/rain_occlusion` · `outdoor/weather_garden` · `avatar/body_dynamics` · `cloud_step/cloud_step_pound` · `simulation/turret_lead` · `simulation/laser_cube` · `simulation/portal_gun` · `parallel_world/portal_momentum` · `shooter_3d/shooter_3d_camera_occlusion` · `shooter_3d/shooter_3d_hit_decals` 와 슈터의 사격 · 근접. 단위 테스트: `PhysicsTest.LayerMaskHoldsOnlyChosenLayers` · `CollisionProfileTest.*` · `WeatherShelterTest.*` · `AreaIndicatorTest.*` · `MeleeSweepHistoryTest.*` · `AudioOcclusionTest.*`(새 테스트 `AudioOcclusionTest.SceneRaysSkipCharactersAndHitWalls` 는 물리 몸이 첫 `manager.update` 안에서 선다고 가정했다).
- 요 · 각 접기 정본으로 바꾼 곳을 본다(`reports/w-simplhelper.md`): 값은 그대로이거나 마지막 비트만 다르다(햅틱 핑퐁 · 슈터 이동 길이 자르기). 결정적 재생 · 롤백 해시가 달라지면 여기부터 본다. 단위 테스트 `MathTest` · `BattleRoyaleFieldTest` · `HapticEffectTest` · `CoopPawnNetSimulationTest` · `LowLevelReportTest`, 이동 · 조종 · 배틀로얄 시나리오.
- 체력 · 채우기 · 승패를 공용 함수로 바꾼 곳을 본다(`reports/w-simplrule.md`): 달라지는 것은 둘이다 — 진영 대전은 레벨업으로 최대 체력이 내려가면 지금 체력도 자르고, 생존 판 · 괴수 사냥 보드의 체력은 0 에서 멈춘다. 단위 테스트 `DepletionUtil` · `GameModeTest.TeamResultIsSeenFromTheLocalTeam` · `TestHealthStateLimits`, 키트의 판 끝 시나리오(MechArena · AsymmetricHorror · Skirmish · LaneBattle · KartRacing · PartyArena).
- 진단 값의 바뀐 글을 본다(`reports/w-simpldiag.md`): 렌더 디버거의 스트리밍 줄과 패키징 완료 글은 크기에 따라 KB · MB · GB 로 나오고 메모리 보고 로그의 소수는 반올림이다. HUD 줄은 그대로여야 한다. HUD 예산(`hud.budget`)을 보는 시나리오와 렌더 디버거 · 프로파일러 · 패키징 창을 여는 시나리오, 단위 테스트 `TestRHIMemoryTracker`.
- 데이터 읽기의 바뀐 판정을 본다(`reports/w-simplread.md`): 문서 입구(`XMLReadUtil::loadAssetDocument` · `loadDetachedDocument`)로 옮긴 로더는 읽기 함수가 true 여도 검사 문맥에 오류가 하나라도 있으면 false 다. 못 읽은 파일과 없는 루트는 이제 경고가 아니라 오류이고, 깨진 XML 은 `Xml.ParseError` 뒤에 `Xml.ParseFailed` · `Xml.ReadFailed` 도 남긴다(테스트는 선언하지 않은 로그에 진다). 단위 테스트 `BoneMaskHierarchyTest.*` · TileSet · AnimationGraph · Rig · RetargetProfile · InputMapSourceList · VertexAnimationCookList · NileCityPlanner · LocalizationTools · `AssetCacheReloadResult` · ContentRules · GameSettings 와, 시작 로그의 `Xml.*` 오류 0.
- Linux · Android · 웹만 짓는 코드를 처음 컴파일한다(이 묶음의 개명 · 상수화 뒤 한 번도 짓지 않았다): `GL/Linux` · `Backend/Linux` · `Device/Web` · `WebWindow.cpp`, `InputSubsystemX11.cpp` · `WaylandTextPainter.cpp` · `WaylandShmBuffer.cpp` · `WaylandSplashBackend.cpp`(뒤는 구문 검사도 하지 못했다) · `LinuxGamepadBackend.cpp` · `ATSPIAccessibilityBridge.cpp` · `ScopedAndroidJNI.cpp` · `PlatformInputSubsystem.cpp` 의 Android 갈래, `X11Window.cpp` · `TestFilePosix.cpp` · `TestServiceManagerChannelSocket.cpp`(`w-internal` 의 개명), GCC · emcc · NDK 의 `StructRows` 단언 · `RHIPlatformBackendTable` · `getEnumText`, Linux 의 libEngine.so 링크(`undefined reference to inflate` 류) · Vulkan 백엔드의 `VulkanRHIBarrier.h`. `w-folders` 가 옮긴 폴더도 이 구성들에서 처음 짓는다.
- 리그 · 임포트를 다시 한다: `knight` · `ubc_player_body` 리그에 `LookAt` 눈 오프셋과 `bend_direction` · `soft_ratio` 를 적고 골든을 다시 뜬다, 얼굴 클립 규칙에 허용 오차를 주고 다시 임포트한다, 계단 모프 가중치 원본을 다시 임포트한다, MToon 노멀 · 림 · 마스크 텍스처 임포트 뒤 골든을 본다.
- `AnimationGraphParameterEditor.cpp` 의 탭 글을 현지화 키로 옮기고 `App --gather-text` 로 표를 다시 짓는다.
- 묶음 검증을 20 분 안으로 줄이는 남은 몫(`reports/w-fastverify.md`). 잰 값(넓은 헤더를 바꾼 큰 묶음): `813ba6f8094` build 54분 44초(앞 20 여 분은 전체 clang-tidy 와 CPU 를 나눠 썼다) · cpu 49 초 · gpu-release 32분 27초(236 항목), `424cf7545c3` build 34분 55초(다른 작업자의 구문 검사와 CPU 를 나눠 썼다) · changed 2분 12초 · cpu 43 초 · gpu-release 17분 58초(221 항목). 고침 몇 개를 얹은 재실행(`5cc65fdff9c`): build 3분 11초 · changed 1분 32초 · cpu 3 초 · gpu-release 1분 11초. 줄일 곳은 build 를 CPU 를 나눠 쓰지 않고 다시 재는 것과 가장 긴 줄 `Scenario.hub.onebackend` 를 나누는 것이다.
- 하나씩 도는 체인을 본다: 범위 실행에서 건너뜀(13)으로 끝나는 체인 항목의 단계 표시, `scenario-bisect --chain` · `golden-review` 를 `.onebackend` 이름으로 돌려 본다.
- `reports/w-left7.md` 의 빌드 · 장비가 필요한 9 건을 본다.
- tidy 단계(`w-tidy` · `w-tidystage`)를 본다: `.clang-tidy` 가 바뀌어 `TidyCache` 가 모두 무효다(첫 전체 tidy 의 캐시 적중 0), tidy 가 `%TEMP%/sw-pinned-tree` 의 고정 트리에서 돈다(만들기 136 초 — git-lfs 가 PATH 에 없으면 `FAILED 고정한 트리를 만들지 못했다`), 시작 줄 `[tidy] 진단 N 건 가운데 K 건은 <sha> 뒤 바뀐 파일의 것이라 가린다` 와 `STALE` 결과.
- 장부 고침(`w-left10`)의 남은 확인: 인벤토리 상태 바이트의 칸 차례가 바뀐 옛 세이브(판 0 그대로 — 검증 · 개발 기계의 옛 세이브 · 진행 파일을 지운다), LaneBattle HUD 를 눈으로 본다.
- 게임의 작은 다섯 줄(`w-gamesmall`)의 남은 확인: 서버를 띄운 채널 창구의 거절 줄(`HubKiosk.ChannelRefused`) — 이 로그를 내는 시나리오가 없다.
- 범위 선택 · tidy 고정 트리(`w-scope`)의 남은 확인: 묶음 검증이 도는 중의 `merge-branch` 가 거절되는지.
- 저장소 밖 운영 도구가 제재 조회 글을 읽으면 맞춘다: `mute=` · `match=` 가 `chat_mute=` · `match_ban=` 으로 바뀌었다(`w-switch5`, 저장소 안에서 옛 글을 읽는 곳은 0).
- 게임 기능의 남은 건(`w-gamefeat2`)에 시나리오 판정을 넣는다(`reports/w-gamefeat2.md`, 단위 테스트 · `debug_stats` · `monster_collector_slice` 는 통과): 허브의 방 창구(`LobbyDesk`) · 초원 마을의 육성 판(`SproutBoard`) · 전장의 전투기 총과 파괴.
- 체형 마디 비율(`w-body`)의 남은 확인(단위 테스트 · `shooter_3d_body_shape_hands` · 슈터 골든은 통과): 시나리오가 보지 않는 화면 — `Body.Weight` 양 극값의 몸통 · 넓적다리 · 정강이, 짧은 팔 · 어깨 폭 양 극값의 3인칭 두 손 견착, 3인칭에서 체형을 바꾸고 1인칭으로 돌아온 첫 프레임의 시점 총 자리.
- 감시 글 · 기여 서브시스템의 메모리 용도 · 읽기 지문(`w-misc2`)의 남은 확인(단위 테스트는 통과): 언어를 바꾼 뒤 게임을 다시 시작할 때 현지화 프로젝트 · 입력 맵 · 오디오 이벤트를 다시 읽지 않는지, 에디터 확장을 핫 리로드한 뒤 기여 서브시스템의 할당이 제 메모리 태그에 쌓이는지.
- 저장소 밖 서버 설정을 옮긴다: Trade 의 `_inviteTimeout` · `_idleTimeout` 이 `_session` 아래로, `admin` 이 `_roleLimit` 꼴로 갔다(`Hub.online.json` · `LoadBot.online.json` 은 옮겼다). Matchmaking 의 `_partyLobby` 에 필수 칸 `_inviteSentBurst` · `_inviteSentRefill` · `_inviteReceivedBurst` · `_inviteReceivedRefill` 을 더한다(없으면 기동 오류다).
- 게임 기능(`w-feat7`)의 남은 확인: 적 상태 바이트의 SENM 칸 셋(호환), 에디터 UI PSO 의 다시 만들기 · 되돌리기(`imgui.hlsl` 을 고쳐 Ctrl+F8 한 번).
- 슈터의 엄폐 · 명중 표시 · 때맞춘 장전에 시나리오 판정을 넣는다(`reports/w-gamefeat.md`): 한 번 돌려 값을 얻은 뒤 적는다.
- 대시 · 자기 몸 예측 · `imported` 제거 재임포트를 확인한다(시나리오 이름으로 통과 줄을 찾지 못했다).
- 그림을 본다: camera_shake · mesh_modifiers · rig_debug_panel · kaykit_rig · taa_line_grid · sky_clouds · pixel_town_slice · water_wake · content_thumbnails · wild_west 동물 · TAA 앨리어싱 제외.
- 비어 있는 시나리오 값을 채운다: 화면 분할 이탈 · 슈터 · JRPG · 사냥 흥정 · 서부 · 서식지 상실 · 틸트 시프트.
- `pixel_gallery` 타일 텍스처를 `import-assets --textures` 로 만들어 커밋한다.
- dev_feature_reload 와 웹 · Android 정적 링크의 `DevFeature.Attached` 를 본다.
- 모듈 관리: `Fuzz.SaveHeader.Smoke`, Server 개발 콘솔, `module.reload SWGame`.
- `Web-Release` · `Android-Release` 링크를 본다.
- Dawn 시나리오 체인과 `web-package-check` 를 돌린다.
- `server-image` 를 돌린다.
- `render-doc-inspect --png` 를 돌린다.
- 보류(사용자가 성능 최적화를 지시할 때 — 부하 측정은 그때만 돈다): `load-budget fill --all`(예산 95 건 · panels_documents · panels_play 의 새 구간 31 개 · `editor.load.net_kits` 줄), dx11 `panels` 의 `GPU.ForwardOpaque` 전 · 후(늘면 `2d653601ca7` 을 되돌린다), 뷰 패스 시간(capture_views), `testbed.load.(appearance_churn|character_move|character_parts)`, `GameInstance.StartPhases` 의 `localizationAndInputMap` · `subsystems` · `audioAndCharacterData` · `firstScene` 과 `[CacheStats]` 적중 수(집계 `scratchpad/ts2/phases.py`), 부하 보고의 `GT.Mesh.dynamicWeldSorts`, `testbed.load.ui_widgets` 의 `bodyMicros / 120` · fracture_warm(`reports/w-perftext.md`), 이동 스코프(걸음마다 버튼 이름을 찾는 비용), kit_round_action 의 `worstFrameScopes`(`reports/w-framestats.md` 3 번), `load/locomotion_2d` 가 8 명을 그리는지 · `impostor_forest` 여유.

## 4. 리플레이

- Windows 에서 기록한 `.swreplay` 를 WSL 에서 재생해 본다.

## 7. Linux(사용자가 요청할 때)

- `linux-verify` 를 돌려 진 것을 고친다(TestNetTransport · include 대소문자 · dzn · 시퀀서 · 에디터 입력 초점 · theme_park · lavapipe blend · screen_rect_view · 오디오 3 TU · Debug 긴 테스트 시한).
- `.linux` 골든을 다시 뜨고 editor.flowterrain GL 크래시를 본다.
- Linux · Android clang 빌드에서 `-Wthread-safety` 경고가 없는지 본다(`SW_GUARDED_BY` 를 붙인 `LoopbackNetworkState` · `StreamMessageEndpoint::Connection` · 스트림 전송). `EpollStreamTransport.cpp` 는 잠금 계약을 붙인 뒤(`w-contracts`) 처음 컴파일된다.
- 스킬 `linux-verify` 의 "머리 상수" 자리가 지금 파일과 맞는지 본다.

## 8. 플랫폼 · 실기기

- Web-Shipping 의 `web-package-check` 와 `web/dominput` 시나리오.
- 웹에서 물 픽셀 단계의 텍스처 칸 수를 재고 물결을 읽게 한다(지금 웹은 물결을 읽지 않는다).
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
