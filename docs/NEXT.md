# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 남은 갈래를 모두 합친다 → `w-integ` 를 빌드 · 검증 · push 한다 → 이 문서가 빌 때까지 잇는다(사용자 지시 2026-12-28). 그 뒤의 차례: 테스트 틀 개편(5 절, 전체 검증 20 분 — 남은 몫은 5 절의 20 분 줄) · 1 ms 성능(0 절 — 이미 잰 값(`reports/perf-candidates.md` · load 결과)으로 지금 고치고, push 뒤 다시 잰다) → GameFramework 층 재정리(3 차, 차마다 빌드 · 검증 · push) → 연관된 것끼리 묶은 code-simplifier(2 절) → 검증 · push → 미니게임(3 절). code-simplifier 동안에는 기능 갈래를 띄우지 않는다.
- GameFramework 층 재정리: 모든 게임 공통은 올리고, 장르 공통 기능은 다시 만들고, 게임 고유만 하위에 남긴다. `Runtime` 의 Arcana · Taming · Population · Dispatch 는 남긴다. 조사는 세션 보고 `reports/gameframework-*.md` · `kit-rules-*.md`. 1 차(묶음 01 ~ 10)는 끝났다(판정과 함정은 `reports/w-layer2.md` · `w-layer3.md`).
- 성능 작업(부하 측정 · load 예산 초과 119 건 · 0 절)은 사용자가 성능 최적화를 지시할 때만 한다. 묶음 검증의 load 단계 · 주기 검증의 부하 · `load-budget fill` 도 그때만 돈다(사용자 결정 2026-12-28).

## 00. 진행 중인 물결

- 병합할 때 갈래 커밋 본문 · 보고의 남긴 것은 고치거나 이 문서의 줄로 옮긴다.
- 익명 네임스페이스가 둘 이상 남은 33 파일을 하나로 모은다(구조를 손으로 바꿔야 한다. `reports/w-anon.md` 남긴 것 1, `#if` 갈래만 다른 6 파일은 빌드마다 하나라 대상이 아니다): `*PassExecutor.cpp` 23(익명 블록의 열쇠 형식 → `sw` 의 `PassExecutorBody` 특수화 → 익명 블록의 등록 순서) · 사이의 선언에 기대는 7(`DevToolsClientSubsystem` · `RenderDiagnosticsVariables` · `RenderFrameVariables` · `AssetPaths` · `AssetComposition` · `AssetRemap` · `TestSharedAssetCache`) · 바깥 이름공간이 `sw` · `sw::editor` 로 갈린 2(`SequenceNetSimulationGame` · `NetSimulationSampleGame`) · Linux 만 짓는 `ATSPIAccessibilityBridge`.
- WGSL 표본을 굽는 단계를 둔다(`reports/w-left10.md` 남긴 것 7).
- 쿠킹본(씬 · 프리팹) 바이트 골든 해시 테스트를 둔다(커밋 남긴 일 59): 고정 XML 입력을 `writeBinary` · `writeCookedBinary` 로 쓴 해시를 한 번 실행해 얻어 적는다. 같은 줄의 50 은 확인만 남았다: RenderDoc 을 붙인 무인 시나리오에서 `renderdoc.capture` 가 `.rdc` 를 만드는지 본다(`reports/w-left13.md`).

## 00-1. 병합 대기 갈래

없다.

## 2. 개명 · 구조 정리

- 파일 · 형식 · 함수 · 변수 이름과 폴더 배치의 일관성을 전체에서 맞추고 린트로 올린다(조사는 세션 보고 `reports/consistency-*.md`). 기준은 게임 업계(상용 게임 엔진 · 스튜디오 코딩 표준)이고, 거기서 쓰지 않는 이름 규칙은 규칙부터 바꾼다. Kind → Type · 함수와 변수 이름 개명 뒤 남은 몫:
  - 옛 낱말 `kind` 를 막는 범위(`NamingWords.json` 의 `_scopedWords`)를 `Scripts` · `cmake` · `Tools` 와 문자열로 넓힐지 정한다(지금은 `Source` · `Test` 식별자만 본다). 그대로 두는 것: 일반 영어 "other kind" 5 곳(`AnimationSet.cpp` · `AnimationGraphAsset.cpp` · `XMLSerializer.cpp` · `RHIDrawDiagnostics.cpp` · `IRHIDevice.cpp`)과 외부 철자(VS Code API · clangd AST · LSP · `.vscode/tasks.json` · libclang) — `reports/w-kind.md` 남긴 것 2 ~ 4.
  - NEXT 가 적지 않았던 나머지 `…Type` 열거를 Type(무엇인지) · Mode(어떻게 도는지)로 다시 판정한다(기준은 NamingCpp, `reports/w-verbs.md` 남긴 것 2).
  - 금지 동사 가운데 업계 용어 자리가 있어 린트가 막지 못하는 것(`setup` · `startup` · `build` · `construct` · `generate` · `tick` · `push`)을 린트로 볼지 정한다. `startup` 은 생성자 초기화 목록의 `_startupExtension( … )` 을 함수로 읽는 오탐부터 고친다(`reports/w-verbs.md` 남긴 것 1).
  - 복수 이름이 같은 범위의 다른 이름과 겹쳐 `…List` · `…Array` 로 둔 12 개의 이름을 정한다(`reports/w-names2.md` 남긴 것 1): `_processList` · `_functionList` · `_boneList`(`RigDebugViewModel`) · `_shadowTileViewList` · `_skinResultOffsetList` · `_pPrimitiveList` · `_roomRuleList` · `_objectViewList` · `_creatureViewList` · `_tagList`(`ProjectileDef`) · `kGateInputArray` · `kValueArray`.
  - 이름 계약(`NamingContractsBaseline` — try-out · mutable-query · failing-require, 목록 `reports/w-baseline-naming-contracts.tsv`)을 0 으로 줄인다. `DevMacrosBaseline`(허용 꼴 등록부) · `HeaderIncludeLimitsBaseline`(상한 표)은 줄이는 대상이 아니다. `NetFlowLog.cpp` 를 Dev 모듈로 옮길지 본다.
- 테스트 형식 이름에 남은 `Probe`(`ScopeProbeSubsystem` · `InstanceStateProbeSubsystem` · `CompanionSenseProbeComponent` 와 그 지역 변수 `probe`)를 `Fixture` · `TestState` 류로 바꿀지 정하고, 주석 · 문장 속의 줄임말 `FQN` 을 풀어 쓴다(`reports/w-anon.md` 남긴 것 5).
- `NamingCpp.md` 의 상수 규칙 근거 "구글 `kName`" 을 게임 업계 기준으로 다시 정한다.
- 가방 명령을 원격으로 열 때: 장비 컴포넌트를 원격 대상으로 등록하고, 함수별 호출률 상한(데이터)과 줍기의 거리 판정을 넣는다.
- code-simplifier 의 범위: `Source` 전체를 폴더가 아니라 연관된 것(같은 일 · 같은 사실이 닿는 모든 곳)끼리 묶어 나눈다(기준과 덮은 범위 확인은 Integration 의 묶음 끝 줄). 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 · 단일화 / 공통화를 보고 `new-api-names` 이름 검토 · 컨벤션 위반 · 헤더와 cpp 합치기 · 에셋 참조 guid · `module.json` · `clangd` 잔여 · 어긋난 주석을 함께 끝낸다. 새 헤더 · 파일 분리는 하지 않는다.
- 코딩 컨벤션 위반을 고치고 린트로 올린다: 해시된 이름을 값으로 받기 · `ENUM()` 빠진 열거 · 목록 접두사 · 복수형 이름 · 생성자 괄호 초기화 · Internal 이름 · 포인터 접두사 · 지역 epsilon · 소유자 도우미 풀어 쓰기 · bool 접두사 · 셰이더 낱말과 약어 · `Tools/DCC` 파이썬.
- 하나를 더할 때 고치는 곳이 2 이상인 확장 지점을 1 로 줄인다(목록과 건별 까닭은 `reports/w-extpoints5.md` 「남긴 것」): 같은 모듈이 열거와 표를 따로 적은 39 곳(대부분 딸린 값이 구조체 · 함수 포인터 — 종류를 줄 주소로 드는 구조 변경이 자리마다 필요하다) · 다른 주인의 열거에 값을 주는 손 표 24 곳(위층이 아래층 결과를 옮기는 9 · 다른 모듈의 열거에 제 값 · 위젯 · 글을 주는 13 · 셰이더 컴파일러의 백엔드 줄 2) · CSS 커서 이름(`CursorShape`)과 `ImageUse` · 카탈로그 칸 줄 150(39 형식 — 생성기가 `PROPERTY( Element = … )` 에서 줄을 낸다. 형식 하나로 먼저 돌려 본다. 설계는 보고 3 번. 그 칸이 생기면 Game 편집 모델의 원소 이름 상수 33 개도 칸에서 얻는다 — 지금은 런타임 쪽이 `loadRoot` 안의 글자라 얻을 칸이 없다, `reports/w-names.md`) · `Test/` 의 손 표 3 곳. RHI 백엔드 · 플랫폼 OS · 서드파티 라이브러리 값 대응(ImGui 커서 · Box2D · Jolt)은 예외다(CommonStructures).
- 우리 열거에 값을 더할 때 고쳐야 하는 switch · `== 열거자` 분기를 표 한 줄로 모은다(전수 `reports/w-switch-census.tsv`, 판정 `reports/w-switch2-verdicts.tsv`. push 뒤 새 작업자 여럿이 맡는다). Source 473 곳 가운데 Engine · Core 의 switch 309 · `==` 82 는 모두 판정했고 남은 몫은 아래다. 외부 API 94 곳은 예외다.
  - "분기가 옳다" 로 둔 54 곳을 다시 본다(이중 디스패치 19 · 상태 · 결과 35 — `PropertyFieldCategory` 6 · `SerializeFormat` 6 포함).
  - Editor · Game · Dev · Foundation · Host · Programs 에서 switch 가 하나라 두기로 한 227 곳의 본문을 읽고 확정한다(`reports/w-switch5-verdicts.tsv` 의 판정 `M` 줄). 그 안에 같은 열거를 다시 나열한 문구 · 목록이 있으면 표로 모은다. 먼저 읽을 곳은 `w-switch6/m-priority.txt`(형식 68 개)다. 센서스가 같은 파일의 둘째 switch 를 놓친 적이 있어(`TileSetAsset.cpp`) 센서스만으로 판정하지 않는다. Test 의 switch 는 세지 않았다.
  - 열거자와 줄 두 곳을 고치는 표 셋을 한 곳으로 줄인다(`reports/w-tables.md` 남긴 것 1): 스텝 규칙(`ElementGrid.cpp` 의 `StepRuleOps`) · 자동 저장 계기(`AutosaveController.cpp`) · 컨테이너 읽기 결과(`ContainerVisitor.cpp`).
  - `UserSettingsViewModel.cpp` 가 설정 적용의 성공 결과를 조건으로 나열한다 — 성공 결과를 더하면 그 줄도 고쳐야 하니 결과 열거 곁의 성질로 옮긴다.
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- 게임 프리셋의 `_packRoot` 칸을 지울지 통합 빌드에서 정한다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 옛 `generated` · `Lib` · `Bin/Packs` · `LocalState` · `DerivedData`, `CookedPacks.txt`)을 지우고 다시 쿠킹한다.
- `REFLECT_CONTAINER` 삭제 여부(보류).
- 허브 현지화 키 101 개의 ja 번역 여부와 데이터의 한글 원문 157 줄(`Content/game/hub/resource`)의 원문 언어를 함께 정한다(영어 원문 + ko 번역으로 바꿀지. 허브 프로젝트의 문화권이 ko 뿐이다).
- 감시 값의 글 칸이 "표의 글 / 그대로 보일 글" 을 형식으로 들게 한다(뷰모델 글 칸은 `UIBindingManager` 가 늘 풀고 그대로 보일 글은 `LocalizedMessage::literal` 이다. 감시 값은 지금 자리마다 손으로 푼다 — `Commerce.PanelLabel` · `Career.Summary` 두 곳이 push 뒤에 드러났다).
- 기여 에디터 서브시스템의 초기화가 제 메모리 용도로 돌게 한다(지금은 부르는 쪽 용도 그대로다).
- 값이 안 풀리는 탈퇴 줄을 건너뛰는 귓속말 정리의 속도(`_deleteCount` 32)를 감사 표 크기에 맞춰 설정으로 올릴지 본다.
- 태그가 바뀔 때마다 조건 · 층을 푼 지문이 모두 낡는 것을 지문이 기댄 태그를 적어 좁힌다(`AssetComposition` 의 에셋별 태그 목록을 쓴다). 언어 바꿈도 같은 읽기 문맥 번호를 올려, 언어를 바꾼 뒤의 첫 게임 재시작이 게임 현지화 프로젝트와 쥐어 둔 것을 한 번 다시 읽는다(`LocalizationManagerEngineTest.InitializeKeepsAnUnchangedGameProject`).
- 틱이 멤버나 람다 캡처로 든 쓰기 가능한 `GameObjectManager` 로 지우는 우회를 형식으로 막을지 정한다(지금은 단언 `assertDestroyOutsideParallelTick` 이 검사 구성에서만 잡는다 — `reports/w-selfstate.md` 남긴 것).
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
- 허브 월드 미니게임으로 게임 추가: 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight · SD건담 G 제네레이션 이터널 식. 조사 → 키트 대조 → 설계 → 구현. 이름 · 그림 · 음악은 새로 만든다.
- 게임 요소를 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더)별로 구현한다. 기능마다 단위 테스트 · 콘텐츠 · 시나리오를 만든다.
- 미니게임 열하나에 전용 모델 · 그림 · 음악을 넣는다.
- 사격장 보스에 전용 몸(모델)을 준다(전용 공격은 끝났다. 메인 폴더에서 임포트한다 — 미니게임 전용 모델 줄과 함께).
- 커밋들이 남긴 게임 기능 38 건을 구현한다(`reports/w-left7.md` 의 「남음: 게임 기능 몫」).
- 승 · 패 시나리오의 남은 판을 채운다: survivalhorde 의 이기는 판(이름 없이 산 감염체를 고르는 수단 먼저) · 넷 매치 셋(shooter3d_floormatch · shooter3d_raid · world_boss)의 지는 판 · kartsplit 의 이기는 판.
- 고철 원정: 시나리오 시간을 재고 `LoadBudgets.json` 줄을 채운다.
- 새 미니게임마다: `hub.minigames.xml` · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오 · `hub_portals` 자리.
- 거점 창고: `EstateStock` · `EstateShipment` 키에 품질을 더한다(수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때).
- 세력 영역 · 여러 지점 순찰을 런타임에 둔다(항구 심부름꾼이 쓸 때).
- 채널 대기열에 선 동안 창구에 표시한다. 먼저 서버가 대기 시한(`ChannelLogic::update` 의 `_queueTimeout`)으로 줄에서 뺄 때 알림을 보내게 한다 — 지금은 알리지 않아 표시만 더하면 낡은 채 남는다(`reports/w-gamesmall.md` 남긴 것 1).
- 임무가 만든 것의 치움 목록을 하나로 모은다(둘째 임무형 미니게임이 생길 때).
- 무료 상용 리소스를 더 넣는다(모델 · 텍스처 · UI 그림은 메인 폴더에서 임포트).
- DLC: 스토어 SDK 의 소유 조회를 붙인다.

## 5. 렌더 · 검증 · 도구

- 비동기 컴퓨트 포크 · 조인 비용(147 ~ 335 us/프레임)을 줄인다 — `-g_asyncCompute=0/1` 을 맞대어 재고, 일이 작은 프레임은 그래픽스 큐에서 돌리는지 본다.
- 켜짐 조합이 늘어 `RenderGraph` 의 계획 수(`RT.Graph.planBuilds`)가 얼마나 느는지 본다.
- 전체 검증을 20 분 안으로 줄인다(어림은 `reports/testspeed2.md` 1 절):
  - 게임 인스턴스가 설 때마다 다시 하는 남은 일을 줄인다: `localizationAndInputMap` 150 ms · `audioAndCharacterData` 123 ms(지난 측정 — gamesettings · 로딩 팁을 뺀 뒤 다시 잰다), 오디오의 엔진 쪽 검사 · 사본 · 클립 요청(`AudioEngine::loadEventLibrary`).
  - 프로세스마다 한 번씩 도는 내비메시 굽기(146 ~ 235 ms)를 줄인다. 구운 타일 캐시(`NavMeshBakeCacheSubsystem`)는 항목을 비우지 않는다: 런타임에 씬을 지어 내는 게임이 생기면 바이트 상한을 두고, 캐시 통계에 항목 수를 올린다.
  - 혼자 도는 항목(`RUN_SERIAL`)의 남은 4 곳을 줄인다: `close_window`(전경 · 커서) · `play_reload`(빌드 트리의 모듈을 다시 짓는다) · `device_lost` · `device_recreate`(`RemoveDevice` 가 다른 프로세스에 닿지 않는다는 근거를 공식 문서에서 찾지 못했다).
- 시나리오 실행 시간을 줄인다(`EditorWaitStable` · `WaitUntil` · OpenGL 시작 멈춤 · 작은 시나리오 모으기). 긴 시나리오부터(`hub_portals` 가 전체의 8%, 상위 50 개가 39%).
- `g_timeScale` 을 직접 거는 시나리오 4 곳을 옮긴다: `character_surface` 는 골든 `rain` · `snow` 를 다시 기록하며, `auto_exposure` 는 그린 대기에 배율을 거는 기능을 실행기에 낸 뒤.
- OpenGL 시작 멈춤의 원인을 멈춘 자식의 스택으로 가린다(프로그램 읽기 · 재컴파일 안내는 아니다).
- 1 배속과 8 배속의 판정을 대조한다.
- 시험 틀 · 시나리오를 개편한다(시간 · 흔들림 · 중복, 층 나누기, 빠지는 단언 0).
- 기능 목록과 대조해 모든 기능에 결과를 단언하는 시나리오(화면 없는 층은 단위 테스트)를 만들고, 없는 기능은 구현한다.
- 부하 테스트: 누수 한도 실측, 애니메이션 LOD 끄고 다시 재기, 미루는 길 시나리오.
- 빈 캐시 셰이더 굽기 시간을 줄인다(다음 후보: 리플렉션용 레이아웃 변형을 조명 없이 컴파일 — appearance_lit DX11 픽셀 시간의 18 %. 리플렉션 결과가 같은지 실행으로 본다).
- 깊이 프리패스 뒤의 불투명 슬롯(`ForwardOpaqueNoDepthWrite`)이 대신 그리는 패스의 `_permutations` 을 물려받게 한다.
- 셰이더 편집 도우미(`shader-assist`): 변형을 켠 상태의 오진 수를 잰다(서버 확장에 변형을 켜는 명령이 없다 — `d83bed918d9` 본문의 남은 것).
- clang-tidy 진단을 고친다: 지난 결과 `TIDY_RESULT=FAILED 진단 1000`(`c9407c2125e`)의 새 실행을 보고, 남긴 것(`App.cpp` 의 단계 표 함수 포인터 2 곳 · `ServerDebugControl.cpp` 1 곳 · 다시 돌리지 않은 TU 약 2770 · `NOLINT(bugprone-branch-clone)` 7 곳 · `const optional<기본형>&` 128 곳)을 고친다. 끈 검사 셋은 끈 채 둔다.
- CMake 구성 시간을 재고 줄인다: `cmake --preset Ninja-Release` 다섯 번과 `--profiling-format=google-trace` 로 소스마다 도는 고리 10 곳 · `Generating done` 을 잰다.
- 예산 50 ms 를 넘는 린트 규칙 넷(cpp-style · layers · feature-refs · naming-words)의 시간을 줄인다: 색인 하나를 여는 데 저장소 크기만큼 도는 일(트리 덩어리 약 15 ms × 색인 열 개 — `open_facts` 를 "지난 린트 뒤 바뀐 경로" 로 다시 짠다) · 파일마다의 inspect 와 naming-words 표 준비 약 45 ms. 조용한 기계에서 `ab.py` 로 다시 잰다(`reports/w-tools2.md`).
- `Scripts/verify/changed_tests.py`(1,237 줄) · `load_budget.py`(877 줄)를 하는 일별로 나눌지 정한다.
- 새 워크트리의 첫 커밋에서 린트 모양 검사(`lint-shape`)가 assets 의 `assets-references` 읽기로 한 번 지고 다음 시도에 통과한 원인을 가린다(`w-layer1` 에서는 식은 색인에서 `cmake-path-case … 사실 저장의 2 줄을 읽는다` 로 같은 꼴이 났고 `lint --all` 한 번 뒤 통과했다).
- codegraph 인덱스 반영 시간을 잰다.
- 구간 기록의 남은 것을 채운다(`reports/w-framestats.md`): 구간 전체의 스코프 요약 · 창 전체 보고의 가장 긴 다섯 프레임의 스코프 표 · 구간이 많은 시나리오의 JSON 할당(`toJSON` 의 reserve).
- 범위 선택(`Scripts/verify/affected_tests.py`)이 아직 못 닿는 두 길을 잇는다(`reports/w-scope.md` 남긴 것 3): 형식 이름을 적지 않고 읽는 등록 콜백(시나리오가 쓰는 등록 매크로 이름 1396 개 가운데 3 개 — `RenderQuality.ShadowLocalCullSlotLimit` · `ShadowLocalMinTileResolution` · `TexturePoolMegabytes`) · 두 번 건넌 컴포넌트 부착(붙이는 컴포넌트도 코드가 붙인 것 — 수를 먼저 센다). 넓게 닿는 파일(40 개 초과)은 gpu-release 에서도 표본 3 개만 돈다.
- `editor.self_tests` 의 `sceneView.resizeEveryFrame` 이 dx11 에서 가끔 `RHI.ValidationHazard`(`OMSetRenderTargets: Resource being set to OM RenderTarget slot 0 is still bound on input`)로 진다(이력 11 실행 가운데 1 번) — 크기를 바꾼 프레임에 렌더 타깃으로 묶기 전에 입력 칸을 비우는지 본다.
- 여러 GPU 프로세스가 겹칠 때 RHI 종료가 길어지는 원인을 가려 고친다(`reports/w-netexit.md`): 주기 검증의 `net_conditions` 에서 DX12 클라이언트의 RHI 종료가 약 13 초 걸려 15 초 시한에 강제로 끝났다(`NetPlay.DidNotExitWithin`). 같은 때 DX12 에디터 20.8 초 · GL 에디터 54.2 초였고, 겹치지 않으면 0.25 ~ 0.75 초다. 다시 지면 경고의 `last line` 과 자식 로그의 `RHI.ShutdownPhase` 시각 차이로 단계(`gpuIdle` · `releases` · `resources` 등)를 고른다. 시한은 늘리지 않는다.
- 다 끝난 뒤에만 적는 종료 요약 셋(`ImGuiEditor.EditorScopeShutdownMs` · `ImGuiEditor.ShutdownMs` · `ModuleHotReloadManager.ShutdownPhases`)도 단계가 끝날 때마다 적게 한다 — 도중에 강제로 끝난 프로세스에는 요약이 남지 않는다.

## 0. 1 ms 측정(전후 값을 커밋에 적는다)

보류: 사용자가 성능 최적화를 지시할 때(사용자 결정 2026-12-28 — 줄은 지우지 않는다).

- load 초과를 가려 고치거나 예산을 다시 채운다(`bash Scripts/verify/preflight.sh --from load --until load` — 고르면 부하 항목 전부를 재고 초과는 실패로 끝난다. 검증 `0c5f0240298` 에서 초과 119 건 · 재지 않은 항목 37 — 거의 모든 시나리오에 `Audio 최고치 43.1 MB > 예산 0.8 MB` 가 있다. 원인은 보지 않았다. 계측 정의가 바뀐 것인지부터 가린다: 바뀐 것이면 `FrameProfileReport::kInstrumentationVersion` 을 올리고 예산을 다시 채운다. 지금은 보고와 예산이 모두 판 0 이라 119 건이 그대로 나온다).
- 끊김 · 증가율이 있어 `load-budget fill` 이 채우지 않는 시나리오 4 개를 고친다: kit_round_action(구간 안 kit_nightswarm 60.0 ms — p95 32.5 ms 로 고르게 느리다 · kit_ruintrial 62.0 ms. 빌드 뒤 구간 기록의 `worstFrameScopes` 로 스코프를 얻은 뒤 고친다 — 명령은 1 절의 구간 기록 줄) · fracture_warm(파괴 적용 29 ms — 안쪽 구간 넷 `fractureApply.solve` · `.renderUnits` · `.groupBodies` · `.staticBodies` 로 가른다) · cloth x16(`FrameEnd` 천 하나 0.3 ~ 0.4 ms 를 기대한다) · instance_churn(증가율). kit_round 의 kit_voxelcraft 는 구간 최대 32.7 ms 로 문턱까지 0.6 ms 다.
- 새 끊김 판정으로 재지 못한 시나리오를 잰다: ui_screens(구간 없이 창 안에서 연다) · kit_round_story · kit_round_strategy.
- UI 글 배치를 태스크로 나눈 뒤 2.15 → 3.41 ~ 4.19 ms 다: 본문의 잠금 한 곳(문화권 언어 조회)은 고쳤다. push 뒤 1 절의 UI 글 배치 줄 명령으로 재고 손해면 나눈 커밋 둘을 되돌린다. 남은 공유 자리 2(`TextLayoutEngine.cpp` 의 `shapeSegment` · `FontSubsystem.cpp` 의 면 조회).
- panels_documents 의 창 내내 이어지는 텍스처 읽기(프레임당 2.6 회)의 원인을 가리고, 자동화 실행에서 폴더 트리 노드마다 `toAssetID` 로 표식 글을 짓는 것(`ContentBrowserPanel.cpp:1134`)과 조회마다 키 글을 새로 짓는 맵 찾기 5 곳(`EditorAssetIndex.cpp:678 · 692` · `AssetHotReloadSubsystem.cpp:661` · `PreloadJob.cpp:230` · `AssetDatabase.cpp:440`)을 없앤다.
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
- `g_cloudFarBake` 기본값을 정한다.
- NoChecks 빌드에서 `ContainerBenchTest` 로 vector · small_vector 복사를 잰다.
- `FileWriteTarget::open` 과 `allowWrite` 의 비용을 잰다.
- `load/characters` 로 RHI 검증 겹 비용을 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더, 시나리오는 `dev/automation` 아래)

- 전체 로그에서 `Serialization.*` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed` 를 보고, `-scenario-backends=all -rhi-validation` 에서 장치 소실 · `RHI.AllocationLeak` 0 을 본다.
- 골든을 `golden-review` 로 보고 `regen-goldens` 로 다시 뜬다. 한도 1% 에 가까운 `Automation.GoldenNearLimit` 을 먼저 본다: `shooter_3d` 의 9 장(angled_after · body_after · fight · firstperson_down_b · hair_orbit · hand_shotgun · occlusion_fade 0.91% · occlusion_hole · step_low 0.93%, 네 백엔드 모두)과 `renderscale_half`(OpenGL).
- 주기 검증(`0c5f0240298`)에서 진 결정성 20 건('혼자' 와 '두 번 이어' 의 바이트가 다르다)을 고친다: 에디터 4(screen_rect_view · mesh_modifiers · ui_capture · terrain_brush) · hdr_output(둘째 실행에 `Display.OutputUnsupported` 가 없다) · material_switch(둘째 실행에 그림이 바뀌지 않는다) · character_surface · hub_card_table_foil · hub_moving_floor · bone_lod · auto_exposure · wild_west 2(arrival_cut · sand) · shooter_3d 7(lens_blood · leaking_pane · lens_water · cctv_monitor · enemy_death · hit_decals · slice). `b059a5b1b4f` 의 주기 검증(2026-12-28 15:39 시작, 부하 없음, 로그 `build/Verify/periodic.log`) 결과로 다시 본다. 그 실행이 병렬 틱 파괴 단언(`병렬 틱(…)에서 … 을 파괴했다`)을 묶음 검증 범위 밖의 시나리오에서도 본다.
- 겹친 미니게임에서 돌아온 바로 다음 프레임의 누름이 발동으로 잡히지 않는 까닭을 찾는다(`card_room` 이 두 걸음을 지나 누르게 피해 갔다 — 입력 맵 다시 읽기 · `resetFrameState` · 게임 레이어 켜고 끄기는 그 구간에 없고, 4 프레임을 눌러도 잡히지 않는다. 가상 입력이 그 프레임에 장치 상태를 비우는지부터 본다).
- 경주를 지은 뒤에 켠 자동 플레이가 카트의 사람 차에 닿지 않는 것(`KartGameModeComponent.cpp` 의 `addRacer` — 다른 디렉터는 걸음마다 `isAutoPlayOn` 을 읽는다)을 결함으로 볼지 정하고, `kart_battle` 의 `<Variable>` 을 `<Launch>` 로 맞춘다.
- Linux · Android · 웹만 짓는 코드를 처음 컴파일한다(이 묶음의 개명 · 상수화 뒤 한 번도 짓지 않았다): `GL/Linux` · `Backend/Linux` · `Device/Web`, `InputSubsystemX11.cpp` · `WaylandTextPainter.cpp` · `WaylandSplashBackend.cpp`(뒤는 구문 검사도 하지 못했다) · `LinuxGamepadBackend.cpp` · `PlatformInputSubsystem.cpp` 의 Android 갈래, `X11Window.cpp` · `TestFilePosix.cpp` · `TestServiceManagerChannelSocket.cpp`(`w-internal` 의 개명), GCC · emcc · NDK 의 `StructRows` 단언 · `RHIPlatformBackendTable` · `getEnumText`, Linux 의 libEngine.so 링크(`undefined reference to inflate` 류) · Vulkan 백엔드의 `VulkanRHIBarrier.h`.
- 리그 · 임포트를 다시 한다: `knight` · `ubc_player_body` 리그에 `LookAt` 눈 오프셋과 `bend_direction` · `soft_ratio` 를 적고 골든을 다시 뜬다, 얼굴 클립 규칙에 허용 오차를 주고 다시 임포트한다, 계단 모프 가중치 원본을 다시 임포트한다, MToon 노멀 · 림 · 마스크 텍스처 임포트 뒤 골든을 본다.
- `AnimationGraphParameterEditor.cpp` 의 탭 글을 현지화 키로 옮기고 `App --gather-text` 로 표를 다시 짓는다.
- 검증 시간을 본다: 창을 숨긴 전체 실행 한 번 뒤 `py -3 -m Scripts verify-history cost --commits 1` 로 어림(gpu-release 32 → 28 ~ 29.5 분)을 측정값으로 바꾼다(이번 묶음의 gpu-release 는 237 항목 30 분 33 초였다).
- 하나씩 도는 체인을 본다: 범위 실행에서 건너뜀(13)으로 끝나는 체인 항목의 단계 표시, `scenario-bisect --chain` · `golden-review` 를 `.onebackend` 이름으로 돌려 본다.
- `reports/w-left7.md` 의 빌드 · 장비가 필요한 9 건을 본다.
- tidy 단계(`w-tidy` · `w-tidystage`)를 본다: `.clang-tidy` 가 바뀌어 `TidyCache` 가 모두 무효다(첫 전체 tidy 의 캐시 적중 0), tidy 가 `%TEMP%/sw-pinned-tree` 의 고정 트리에서 돈다(만들기 136 초 — git-lfs 가 PATH 에 없으면 `FAILED 고정한 트리를 만들지 못했다`), 시작 줄 `[tidy] 진단 N 건 가운데 K 건은 <sha> 뒤 바뀐 파일의 것이라 가린다` 와 `STALE` 결과.
- 장부 고침(`w-left10`)의 남은 확인: 인벤토리 상태 바이트의 칸 차례가 바뀐 옛 세이브(판 0 그대로 — 검증 · 개발 기계의 옛 세이브 · 진행 파일을 지운다), LaneBattle HUD 를 눈으로 본다.
- 검증 시간 줄이기(`w-speed`)의 남은 확인: `_overlap` 의 셋(`swap_backends` · `shader_broken_first_load` · `shader_reload`)이 다른 항목과 겹쳐 통과하는지와 줄어든 시간(추정: 체인 약 14 초 · 풀린 항목 합 약 39 초)을 주기 검증이나 전체 실행에서 본다(`b059a5b1b4f` 의 범위 실행은 이 셋을 돌지 않았다).
- 줄 표로 모은 열거(`w-switch3`)의 남은 확인: 키 다시 잡기 시나리오 `shooter_3d_rebind`(`b059a5b1b4f` 의 범위 실행은 이것을 돌지 않았다).
- 익명 네임스페이스 모으기(`w-anon`)를 본다: 블록을 옮긴 147 파일은 구문 검사만 했다 — 묶음 안 컴파일(이름 겹침)과 전체 단위 테스트. `kInitialSize` · `kMipColumns` 를 클래스 상수로 옮긴 텍스처 미리보기 · 렌더 타깃 창과 ImGui 창 id `##EditorSelfTestWindow` 는 `editor.self_tests` 로 본다.
- 검증 도구 고침(`w-verifytools`)을 본다: 바뀐 소스를 유니티 묶음 안에서 한 번 더 짓는 시간(로그 `verify.unity.build.log`, `_preflightBuildSeconds` 상한에 닿으면 그 값을 고친다), 규칙 줄을 지운 허브 현지화 프로젝트의 `App --gather-text` · `--check-text`(`reports/w-verifytools.md`).
- 병렬 틱의 자기 상태와 RHI 잠금 계약(`w-selfstate`)을 본다: 처음 도는 새 테스트 다섯(`TickModesTest` 의 `ParallelFrameSystemsDeferInAttachOrder` · `NestedParallelForInTickDefersInItemOrder` · `DeferInsideDoublyNestedParallelForAsserts` · `MainEntriesStayInObjectIDOrder`, `SceneTeleportCursorTest.TeleportDuringTickShowsWithThePosition`)와 `RewindComponentTest` · `LootGrantTest` · `SmartObjectTest` · `RHIDescriptorRingMirrorTest` · 병렬 for · RHI 전송 테스트, Vulkan · DX12 의 텍스처 업로드 · 되읽기 시나리오와 종료 때 검증 레이어 오류(커맨드 풀을 놓는 차례가 바뀌었다), Main 틱이 오브젝트 id 순으로 바뀐 뒤의 골든 · 결정성 시나리오.
- 진행 중이던 다섯 줄의 고침(`w-wave00`)을 본다(`reports/w-wave00.md`): 처음 도는 새 테스트 일곱(`LocalizationToolsTest.HubProjectGathersRuleChoicesAndRoomKinds` · `UIInputRouterTest.ActionLookupPrefersGameMapThenUIMap` · `SceneSubLevelTest.CellChangesCountOnTheHostWithPlacedBounds` · `SceneNavigationBakeTest` 의 `SubLevelGeometryRebakesTheTilesItTouches` · `CookedNavMeshWithOtherLayersRebakesOnlyTheChangedTiles` · `NavTileStreamingTest.SubLevelGeometryRebakesResidentTiles` · `RecastNavMeshTest.FailedTileAddPutsBackTheOldTile`), `spell_altar` · `court_persuade` · `court_trial` 의 입력 순서(방향 이동 횟수 · `AdvanceSimulation` 간격)와 판 결과 대기 79 곳의 `failIs`, 낡은 쿠킹본이 거절 대신 다른 타일만 다시 굽는지(정보 로그 `CookedNavmeshTilesRebaked`), 스트리밍 씬에서 경고 `SceneNavigationSubsystem.SceneGeometryOutsideNavmesh` 가 새로 나는지, 허브 번역 표의 `App --check-text`(지면 `--gather-text` 로 다시 짓는다).
- 게임의 작은 다섯 줄(`w-gamesmall`)을 본다: `DialogueRunnerTest.RevealedTextFollowsProgressAndLanguage` · `FlagTableTest.PackTableIsDeclaredAtStartup` · `ActionPlatformerHUDViewModelTest.MaskLineCarriesNameAndRank` · `NetObjectTableTest.SharedSceneIDIsReportedAndGivenToNeither` · `HubReplyStateTest` 와 유령 사냥 · 서바이벌 호러 · 메트로배니아 규칙 테스트, 시나리오 `mask_relay_slice` · `court_persuade` · `court_trial`, 서버를 띄운 채널 창구의 거절 줄(`HubKiosk.ChannelRefused`).
- 렌더의 다섯 줄(`w-rendersmall`)을 본다(`reports/w-rendersmall.md`): 2D 파이프라인(`forward_2d`)은 비 가림 맵 · 가상 그림자가 없어져 비가 오면 가려진 면도 젖는다 — 2D 시나리오 골든으로 화면을 확인한다. 시나리오 `occlusion_two_phase`(포워드로 바꾼 단계를 더했다) · `pso_fallback`(골든 `psofallback_end` 는 그대로여야 한다) · `rain_occlusion` · `virtual_shadow`, 단위 테스트 `LensFlare` · `FrameViewResources` · `GPUMaterialRegistryTest` · `RenderPassTypeInfoTest` · `FramePSOManagerTest` · `ShaderCookCoverageTest` · `MaterialRenderStateTest.RenamedTagNamesAreLoadErrors` · `RenderPipelineAssetTest.PassDescriptionOverridesTheMaterialFilter`.
- 폴더 · 테스트 자리(`w-folders`)를 본다(`reports/w-folders.md`): configure 가 옮긴 툴체인 파일(`cmake/Toolchain/LoadCompileFlags.cmake`)을 읽는지와 쿠킹이 한 번 다시 도는 것, Windows Release 의 단위 테스트 수가 줄지 않는지(`TestOpenGLVertexAttribShadow` · `TestWebGPUConstantRingPolicy` 는 그 백엔드가 꺼진 구성에서 빠진다), 모듈이 바뀐 테스트(원격 Store 3 · OnlineCore 에서 온 4 · SQL 연결 풀 · Hub 시뮬레이션 컴포넌트)의 링크, 컴파일 DB 에 없어 이웃 파일의 명령으로만 구문을 본 `TestAdminToolSubsystem.cpp`, 옮긴 폴더를 본 적 없는 Linux · Android · 웹 구성.
- 범위 선택 · tidy 고정 트리 · 계측 판(`w-scope`)을 본다(`reports/w-scope.md`): 고정 트리(`%TEMP%/sw-pinned-tree`)를 지우지 않고 남겨 두 번째 tidy 가 바뀐 파일만 옮기는지와 생성 헤더 사본(Ninja-Release 4955 파일 · 21 MB)으로 도는지(실제 tidy 는 돌리지 않았다), 처음 짓는 `FrameProfileReport.h`(`_instrumentationVersion`) · `MemoryTag.h`, 늘어난 시나리오 범위의 gpu-release 시간, 묶음 검증이 도는 중의 `merge-branch` 가 거절되는지.
- RHI 종료 단계 로그(`w-netexit`)를 본다: 새 테스트 `RHIDeviceShutdownTest.EachPhaseIsLoggedWhenItEnds`, 네 백엔드의 종료 로그에 `RHI.ShutdownPhase` 가 `nativeDevice` 까지 남는지, `net_conditions` 시나리오.
- Engine · Core 밖의 열거 줄 표(`w-switch5`)를 본다(`reports/w-switch5.md`): 리플렉션 생성(끝 표식 `Count` 를 더한 `ENUM()` 열거와 새 `ENUMERATOR( Text )` — `DispatchRadioEvent` · `ServiceSanctionType`, 지운 `HousingLayout::EditType`)이 처음 돈다, 제재 조회 글이 `mute=` · `match=` 에서 `chat_mute=` · `match_ban=` 으로 바뀌었다(저장소 안에서 옛 글을 읽는 곳 0 — 저장소 밖 운영 도구가 읽으면 맞춘다). 먼저 볼 단위 테스트: 상호작용 세션 · 몬스터 전투 · 코스터 트랙 · UI 미리보기 슬롯 끌기 · 집 꾸미기 되돌리기 · 지형 브러시 · 지역 볼륨 · 블랙보드 저장 · 원장 키와 감사 · 영수증 · 로컬 저장 · 예약 일정 · 보스 레이드.
- 그다음 열거 21 개의 줄 표(`w-switch6`)를 본다(`reports/w-switch6.md`): 리플렉션 생성(`Count` 를 더한 열거)이 처음 돈다. 동작이 달라진 곳 — 크기 0 인 나누기 모디파이어를 스택 2 이상 걸면 `-base` 대신 `base`(`EvaluatedModifier::applyToBase`), 종류가 `Count` 이상인 라인 배틀 명령 본문은 거절. 시나리오의 전역 변수 감시 비교(`Expect` · `WaitUntil`)는 9 칸 목록에서 나온다. 먼저 볼 단위 테스트: 능력 이펙트 · 외형 꾸미기 저장과 공유 코드 · 전역 변수 감시 · 자동화 비교 · 일정 · 카메라 포털 연결 · 보스 레이드 · 농장 · 서바이벌 호러 · 라인 배틀 · 하우징 · 허브 카드 · 모디파이어 스택 문서와 GPU 싣기 · 프로퍼티 모양 손잡이 · 타일맵 칠하기 · 번역 진행 · 버전 관리 · 에디터 단추.
- 칸 이름 · 지역 id · 속성 이름 겹침(`w-localid2`)을 본다(`reports/w-localid2.md`): 리플렉션 생성 전체(파서가 한 형식 안의 속성 이름 겹침을 모두 거절한다 — 남은 겹침이 있으면 여기서 멈춘다)와 기동 로그의 `Reflection.PropertySharesDataName` 0 건, 파서 픽스처 `PropertyMemberKeyTwice.h`, 단위 테스트 `ReflectionTypeInfoTest.DerivedPropertySharingBaseAttributeNameIsReported` · `SceneAssemblyTest`(새 케이스 3 개 — `InstanceMemberPartsAreComparedWithTheInnerScene` 는 저장한 것을 다시 읽는 확인까지) · `PrefabOverridesTest` · `ObjectStateSerializerTest` · `BodyDataEditTest` · `PackEntryIDPropertiesTest` · `StreamingHLODCookTest`, 되돌리기 · 붙여 넣기 · 플레이 복원(스냅숏과 클립보드에 덮어쓰기 원문 칸이 늘었다), 로드봇 시나리오 읽기.
- 목록 · 호출체 · 전역 변수 개명(`w-names2`)을 본다(`reports/w-names2.md`): **린트보다 생성 단계가 먼저다** — `build/Cache/AssetReferenceFields.generated.json` 의 키가 `fields` · `writeTargetFields` 로 바뀌어 낡은 표로는 린트가 `Config` 오류를 낸다. 생성 코드의 새 이름(`s_layoutFields` · `s_replicatedFields` · `s_layoutDependencies` · `kEnumTexts`)의 컴파일과 파서 통합 테스트, 전역 변수를 인자로 받는 시나리오(`-g_이름=값`), VS Code 확장 통합 테스트. 개인 `.vscode` 의 `launchArgs.json` 에 남은 옛 접두어 인자는 다시 고른다.
- 동사 · Mode 개명(`w-verbs`)을 본다(`reports/w-verbs.md`): `UIGridTrack` 의 칸이 `_sizeMode` 로 바뀌어 쿠킹본을 다시 구워야 읽힌다(저장소 XML 에 이 칸을 적은 문서는 0 곳). Linux 전용 `Engine/UI/Accessibility/Linux/ATSPIAccessibilityBridge.cpp` 는 컴파일해 보지 못했다(호출 한 줄, 다음 Linux 검증에서 본다).
- 체형 마디 비율(`w-body`)을 본다(`reports/w-body.md`): 단위 테스트 `PoseTest` · `BodyShapeChannelsTest` · `RigIKTest` · `LocomotionSpeedUtilTest` · `FirstPersonCameraTest`, 시나리오 `shooter_3d_body_shape_hands`(새 감시 값 `Shooter.ArmLengthRatio`). 화면: 팔 · 다리 길이 극값에서 손 · 발이 늘어나지 않고 굽힌 관절의 길이가 그대로인지, `Body.Weight` 극값의 몸통 · 넓적다리 · 정강이, 어깨 폭 슬라이더의 + 가 벌어지는지(이전과 반대로 보인다), 3인칭 두 손 견착(짧은 팔 · 어깨 폭 양 극값의 왼손과 개머리), 3인칭에서 체형을 바꾸고 1인칭으로 돌아온 첫 프레임의 시점 총 자리, 해골 전사의 어깨 · 다리 극값(가슴 비율을 팔 · 머리가 물려받지 않는다). 골든이 바뀔 수 있는 시나리오: `customize_body` · `customize_heels` · `harvest_valley_weight` · `body_dynamics` · 아바타 커스터마이즈. `_bodyArmRatio` 가 `RuntimeState` 가 돼 플레이어 상태 바이트가 바뀐다.
- 저장소 밖 서버 설정을 옮긴다: Trade 의 `_inviteTimeout` · `_idleTimeout` 이 `_session` 아래로, `admin` 이 `_roleLimit` 꼴로 갔다(`Hub.online.json` · `LoadBot.online.json` 은 옮겼다).
- 게임 기능(`w-feat7`)의 남은 확인: 적 상태 바이트의 SENM 칸 셋(호환), 에디터 UI PSO 의 다시 만들기 · 되돌리기(`imgui.hlsl` 을 고쳐 Ctrl+F8 한 번).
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
