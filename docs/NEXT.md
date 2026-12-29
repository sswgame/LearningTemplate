# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 새 작업자를 띄우지 않는다 — 새 작업은 사용자 승인을 받고 시작한다(사용자 결정 2026-12-29). 이미 도는 갈래는 마저 한다.
- 남은 갈래를 모두 합친다 → `w-integ` 를 빌드 · 검증 · push 한다(사용자 지시 2026-12-28). 이 문서의 나머지 줄은 사용자가 승인한 것만 시작한다. 승인받을 차례: 테스트 틀 개편(5 절, 전체 검증 20 분 — 남은 몫은 5 절의 20 분 줄) · 1 ms 성능(0 절 — 이미 잰 값(`reports/perf-candidates.md` · load 결과)으로 지금 고치고, push 뒤 다시 잰다) → code-simplifier 의 남은 몫(2 절) → 검증 · push → 미니게임(3 절). code-simplifier 동안에는 기능 갈래를 띄우지 않는다.
- GameFramework 층에서 두기로 한 여섯 건은 소비자가 바뀔 때만 다시 본다(까닭과 형식 이름은 `reports/w-layer4.md` 「남긴 것」): `Runtime` 의 Arcana · Taming · Population · Dispatch(사용자 지시) · 한 장르만 쓰는 `Runtime` · `Client` 헤더 14 개(장르 뜻이 없는 부품) · Feature 키트만 쓰는 온라인 · SQL 형식 8 개와 `GameModuleExports`(엔진 서비스 경계) · `ActionCombatRoom`(쓰는 키트가 하나) · 사본에 읽고 갈아 끼우는 상태 읽기 20 줄(서로 빌리는 데이터라 필요하다) · 배우기 표와 지역 조우 표와 물약 충전(공통 몫이 한두 칸이다).
- 성능 작업(부하 측정 · load 예산 초과 119 건 · 0 절)은 사용자가 성능 최적화를 지시할 때만 한다. 묶음 검증의 load 단계 · 주기 검증의 부하 · `load-budget fill` 도 그때만 돈다(사용자 결정 2026-12-28).

## 00. 진행 중인 물결

- 병합할 때 갈래 커밋 본문 · 보고의 남긴 것은 고치거나 이 문서의 줄로 옮긴다.
- WGSL 표본을 굽는 단계를 둔다(`reports/w-left10.md` 남긴 것 7).
- 쿠킹본(씬 · 프리팹) 바이트 골든 해시 테스트를 둔다(커밋 남긴 일 59): 고정 XML 입력을 `writeBinary` · `writeCookedBinary` 로 쓴 해시를 한 번 실행해 얻어 적는다. 같은 줄의 50 은 확인만 남았다: RenderDoc 을 붙인 무인 시나리오에서 `renderdoc.capture` 가 `.rdc` 를 만드는지 본다(`reports/w-left13.md`).

## 00-1. 병합 대기 갈래

없다.

## 2. 개명 · 구조 정리

- 파일 · 형식 · 함수 · 변수 이름과 폴더 배치의 일관성을 전체에서 맞추고 린트로 올린다(조사는 세션 보고 `reports/consistency-*.md`). 기준은 `NamingCpp.md` 에 적힌 사용자 컨벤션이고 업계 기준은 그 문서가 정하지 않은 것에만 쓴다(사용자 결정 2026-12-29). 규칙은 사용자 승인 없이 바꾸지 않는다. Kind → Type · 함수와 변수 이름 개명 뒤 남은 몫:
  - 옛 낱말 `kind` 를 막는 범위(`NamingWords.json` 의 `_scopedWords`)를 `Scripts` · `cmake` · `Tools` 와 문자열로 넓힐지 정한다(지금은 `Source` · `Test` 식별자만 본다). 그대로 두는 것: 일반 영어 "other kind" 5 곳(`AnimationSet.cpp` · `AnimationGraphAsset.cpp` · `XMLSerializer.cpp` · `RHIDrawDiagnostics.cpp` · `IRHIDevice.cpp`)과 외부 철자(VS Code API · clangd AST · LSP · `.vscode/tasks.json` · libclang) — `reports/w-kind.md` 남긴 것 2 ~ 4.
  - NEXT 가 적지 않았던 나머지 `…Type` 열거를 Type(무엇인지) · Mode(어떻게 도는지)로 다시 판정한다(기준은 NamingCpp, `reports/w-verbs.md` 남긴 것 2).
  - 금지 동사 가운데 업계 용어 자리가 있어 린트가 막지 못하는 것(`setup` · `startup` · `build` · `construct` · `generate` · `tick` · `push`)을 린트로 볼지 정한다. `startup` 은 생성자 초기화 목록의 `_startupExtension( … )` 을 함수로 읽는 오탐부터 고친다(`reports/w-verbs.md` 남긴 것 1).
  - 컨테이너 · 변수 이름을 사용자의 원래 컨벤션(컨테이너는 접두어 list · arr · map · unique 와 단수)으로 되돌린다(w-container, 사용자 지시 2026-12-29). 복수 명사로 바꾼 것은 승인받지 않은 변경이었다. 그 갈래를 합치기 전에 들어온 복수 꼴 컨테이너 이름은 합친 뒤 같은 쌍 표로 옮긴다.
- code-simplifier 의 남은 몫. 연관된 것끼리 나눈 열셋 묶음은 끝나 합쳤다. 새 헤더 · 파일 분리는 하지 않는다. 묶음마다 덮은 범위와 두기로 한 까닭은 `git log -S'덮은 묶음' -- docs/NEXT.md` 와 묶음의 병합 커밋에서 찾는다.
  - 데이터 · XML 읽기(`reports/w-simplread.md`): (1) 읽기 실패를 따로 남기는 14 곳과 형식별 손 루트 판정 18 형식(목록은 보고 「남긴 것」 1 · 2)을 하나씩 보고 `readTextAssetOrLog` · `loadAssetDocument` 로 옮길 수 있는 것을 옮긴다. (2) `AnimationSet::parseChained` 가 손으로 합치고 파싱하는 곳을 문서 입구로 옮긴다(재귀와 판 올리기가 있다). (3) SRPG 의 모르는 기본 지형은 오류를 남기고도 막힌 칸으로 계속 간다 — 설정 함수가 실패를 돌려주게 한다. (4) 상속 로더 셋(`RigAsset` · `RetargetProfile` · `AnimationGraphAsset`)이 합친 글을 `parseData` 로 한 번 더 합치는 비용을 잰다.
  - 렌더 데이터 · 셰이더에 남은 같은 묶음(`reports/w-simplpass.md` 남긴 것 1 ~ 4): (1) `forward_pipeline.xml` 과 `deferred_pipeline.xml` 에 같은 패스가 아직 있다(109 · 74 · 51 · 50 줄: 블룸 피라미드, 피사계 심도 ~ 모션 블러, 사본 · 왜곡, 볼륨 안개 근처). 공통 뼈대를 `scene_view.pipelinebase.xml` 에 두고 고유 패스를 `_before` 로 끼우면 고치는 곳이 1 이 된다. 먼저 장면 색 첨부 이름 `LitColor` · `SceneColor` 를 하나로 해야 하고, `LitColor` 는 C++ 6 파일과 셰이더가 안다. 골든을 돌릴 수 있는 갈래에서 한다. (2) 반투명 누적 · 합성 패스 29 줄이 `forward_order_independent` 와 `deferred_order_independent` 에 있다(부모가 하나뿐이고 renderfeature 는 뷰 패스를 싣지 않는다 — 실을 수 있게 하면 모인다). (3) `lighting.hlsli` 와 `shading_model.hlsli` 의 `SurfaceBRDF` 선언 · 초기화 27 줄. (4) 빛 커서 고리(`hair_shading.hlsli` · `toon.hlsl`) · 에뮬 바인딩 `switch`(`binding_texture.hlsli`) · 머티리얼 칸 구조체 · DBuffer 첨부 3 줄의 반복. (3) · (4)는 셰이더마다 몸통이나 칸 순서가 달라 모을 수 있는지부터 본다.
  - 열셋 묶음이 줄 단위로 보지 않은 곳을 같은 기준(단일화 / 공통화 · 과설계 · 과분할 · 이름 · 컨벤션 · 헤더와 cpp 합치기 · 어긋난 주석)으로 본다:
    - 에셋 참조가 걸리는 `Source` 826 파일의 주석 · 과설계: 799 파일을 아직 전문으로 읽지 않았다(읽은 27 개와 세는 스크립트는 `reports/w-simplwatch.md`). `Engine/Data` 에서는 `AssetPaths` · `AssetIO` · `AssetDatabase` 와 `Asset/Cook` · `Asset/Image` 가 남았다.
    - 저장: 24 줄을 넘는 컴포넌트 `serializeState` 의 뒷부분과 컴포넌트가 아닌 시뮬레이션 클래스의 `serializeState` 본문(깃발과 끝까지 읽음 판정만 전수로 봤다).
    - 시나리오: hub 밖 시나리오(editor · testbed · engine)의 단계 본문.
    - 입력 · 에셋 참조 헤더에서 읽고 남긴 두 가지(`reports/w-simplwatch.md` 남긴 것 1 · 2): `InputMapParams.h` 의 Bind · Axis1D · Chord 인자 구조체가 `_layer` · `_time` · `_bNegate` · `_taps` 를 따로 적는다 — 기반 구조체로 올릴 수 있는지 리플렉션 상속부터 본다. `AssetRefBase.h` · `CatalogKey.h` 의 쓰지 않는 전방 선언 `class SerializeContext;` 2 곳은 여기에 기대는 파일이 없는지 전체 빌드로 보고 지운다.
  - 풀이 없는 약칭 번호(`G1` · `P9` · `S5` · `(R2)` 등, 지운 계획 문서의 번호)를 주석에서 뜻으로 풀거나 지운다(`reports/w-simpldata.md` 남긴 것 5): hub 시나리오 XML 만 43 파일이고 Source · Scripts 주석에도 있다. 표기가 갈리지 않게 한 갈래에서 모두 고친다.
  - 읽고 두기로 해 다시 보지 않는 것:
    - 에셋 · 저장 · 데이터: 자동 저장 읽기 · `AssetReferenceFields` · `EditorAssetIndex::findDependencies` · 상태 저장의 씬 참조 셋 · 테스트의 바이트 복사 54 곳 · `ScenePhysicsSubsystem` 의 부분 구간과 `StateIO.cpp` 의 이어 붙이기 · 씬 서브시스템 셋의 `readSaveState` · `Material::loadComposed` · `InputMap::loadDefinition` 의 파일 없음 경고 · `loadRootOrWarn` 을 쓰는 곳 · 없어도 되는 사용자 파일의 기본값 · 값을 돌려주는 바이트 복사 4 곳(`AssetHotReloadSubsystem` · `ObjectClipboardSubsystem` · `EditorUndoHistorySubsystem` · `ImGuiEditor`) · `collectHashes` 의 안정 정렬과 `std::unique`(같은 틱의 처음 것을 남긴다) · `UserAppearancePresetStore` 와 캐릭터 에디터 프리셋의 읽기 콜백.
    - 틱 · 에디터 · RHI: 태스크 만들기 → 그룹 → 제출의 반복 17 곳 · `TestNetEndpointThread.cpp` 의 재시도 고리 4 곳 · 테스트의 `ThreadUtil::yield` 46 곳 · 키트의 경과 시간 누적 · 틱 뒤에 비우는 시간 칸 13 파일 · `SceneNavigationSubsystem` 의 태스크 서비스 nullptr · `EditorDocumentPanel.cpp` 의 작업 공간 없음 3 곳 · `ClipTrackEditModel` 과 `PairedAnimationEditModel` 의 고른 번호 · D3D12 `registerBindless*Native` 머리 5 곳 · DX12 와 Vulkan 의 전송 작업 배관 · bindless 조회의 한 줄 override 10 곳 · 플레이 사본 편집을 허용하는 `InspectorViewModel::renameObject` · `InspectorImportEditModel::setOverride` 의 루프 · 앞단 판정이 다른 `loadDocument` 셋(MaterialGraph · Sequencer · PairedAnimation) · `AdminToolConnection` 의 실패 반환 5 곳 · `AdminToolSubsystem` 의 요청 조립 · `RHITextureTransferUtil` 의 `releaseTakenReadback` · GL 그래픽스 · 컴퓨트의 링크와 저장 반복 · 템플릿 인자 이름 `FnRetire` · `IsDoneFn` · D3D12 루트 시그니처 실패의 덧로그 · 장치마다 긴 `initializeInternal` · `RHIDiagnosticSwitches.h` 의 구성 셋을 고르는 상수(삼항을 없애면 즉시 호출 람다가 된다).
    - 렌더 · 진단 · 도우미: `applyInternalPassRenderState` · `formatMaterialColor` · 표본의 최소 · 최대 · 평균 3 곳 · `WaterBodyComponent.cpp` 강 선분 비율 · `CharacterGeometryUtil::makeUnitOr` · `PixelPerfect` 와 `BattleRoyale` 의 `floor( x + 0.5 )` · 한 영역만 쓰는 도우미 · 테스트의 손 기대값 · 글 도우미(`indentLines` · `escapeCell` · `joinFrom` · `makeUniqueKey` 류) · 제곱한 반경을 미리 셈해 견주는 거리 판정 17 줄 · Engine 층의 파괴 변형 감쇠 2 곳 · `MSDFShape` 의 double 벡터(쓰는 파일이 하나) · `ProfilerViewModel.cpp` 의 객체 · 컴포넌트 세기(루트 수와 타입 표를 한 번에 센다) · 단위가 열 이름인 HUD 줄과 전송률 · 로그 · 카운터의 KB 나눗셈.
    - 게임 · UI · 몸: Fighting · LaneBattle 의 `int32` 승자 판정 · 장르별 상태 효과 열거 · 입력 액션 선언만 보는 2 곳(RTS · 도시 건설)과 `MetroidvaniaViewComponent` 의 지도 닫기 · 월드 앞 방향 `transformVector( float3{ 0, 0, 1 }, world )` 약 25 줄 · `CharacterMovementComponent::findButton` 과 `PawnComponent::findOwnerButton` · 2D / 3D 컨트롤러 · 캡슐 끝점 2 곳 · 움직이는 바닥의 yaw 2 곳(`HubPawnReplication` · `ShooterFloorStep`) · 테스트의 바닥 · 골격 도우미 · `PhysicsSettings.cpp` 의 "foot IK" 영어 문구 · `GameModeViewComponent::ensureHUDViewModel`(디렉터가 고른 형식을 담는다) · 부르는 곳이 하나씩인 `UIOwnedScreen( ui, X::open(…) )` 5 곳(옷장 · Metroidvania 지도 · 가방 · 상점 · 로딩 확인 창) · Engine UI 의 `Widget` · `WidgetTree` · `Layout` · `Style` 과 메뉴 화면에 남은 2 곳 이하의 중복 · 키트별 HUD 뷰모델의 `setPhase`(열거형이 다르다) · `FriendListScreen` 과 `ServerBrowserScreen` 의 `rebuild` 틀 · `CustomizationScreen` · `AreaMapScreen` · `ChatScreen` · `InventoryShopDemoComponent` 의 시연 흐름 · 테스트만 넣는 `NetSimulationSampleSettings::_pfnMoveSource` · 입력 초점을 `sendMove` 와 `readKeyboardMove` 에서 두 번 보는 `NetSimulationSampleGame`(테스트가 넣는 입력 원천은 초점을 검사하지 않는다).
    - 온라인 · 스레드: `PartyLobbyLogic::submitStep` 의 라우터 없음(종료 뒤에만 닿는다) · `EconomyOnlineServerKit` 의 초기화 실패 길 · 소유자를 정하지 않는 오디오 스레드 역할 · Shipping 에서도 묻는 스레드 id 원자값(`EventDispatcher` · `AudioEngine::_gameThreadID` · `TaskSubsystem` · D3D12 `_frameThreadID` · `IRHIDevice` · GL 컨텍스트 소유자) · `SeqlockWriterCheck` · `AdminService` 의 GM 지시자 두 벌 · `MatchQueueLogic` 의 완료 만들기 · `EconomyStoreLogic` 의 `probe` 반복 · 밖에서 볼 수 없어 회귀 테스트가 없는 `LoginLogic::_abandonedTagSet` 정리.
    - 시나리오 · 스크립트: `WaitUntil` 바로 뒤의 같은 조건 `Expect` 52 줄(`Expect` 는 다음 프레임에 돌아 지우면 뒤 단계의 프레임이 밀린다) · `shooter_3d_enemy_death` 와 같은 `shooter_3d_slice` 의 앞부분(합치면 골든 기준선이 바뀐다) · `setup.py` 의 post-checkout 덮어쓰기(WSL 클론까지 setup 을 다시 돌린 뒤에는 지운다) · `FrameProfileReport::_allocationsPerFrameX10` 의 고정소수점(보고 데이터 칸이다) · Scripts 의 `_MASK64` 와 `DIGEST_MASK` · `DEV_CONFIG_PATH` · 한 줄 정규식 · `WORD_PATTERN` · `source_domain` 과 `development_domain` · `_CacheField` · `resolve_modules` 와 `serialized_rename` 의 닮은 코드 · `tool_install` 의 LLVM 최소 풀기.
- 코딩 컨벤션 위반에서 남은 것을 고친다(`reports/w-convention.md` 남긴 것 3 ~ 6. 나머지 항목은 고치고 린트로 올렸다):
  - TU 도우미의 꼴이 CppStyle "Internal 규칙" 과 다르다: 상수만 든 `XxxInternal` 구조체 약 229 는 익명 네임스페이스의 맨 `constexpr` 로, 함수 하나짜리 약 377 은 자유 함수로 바꾼다. 기계 작업이라 다른 갈래가 적을 때 한 번에 한다.
  - 사용자 승인 필요 — 셰이더에서 낱말 표에 없는 낱말 378 줄(iris · brdf · scanline · footprint · lane · `g_SwBindlessTex2D` 의 tex 등). 정할 것은 낱말마다 표(`Scripts/lint/tables/NamingWords*.json`)에 올릴지 이름을 풀어 쓸지다. 권고: 그래픽스 용어(iris · brdf · scanline · footprint · lane)는 올리고 줄임말(tex)은 `Texture` 로 푼다.
  - 사용자 승인 필요 — 린트 `naming-words` 의 범위를 넓힐지. 지금은 구조화 바인딩(`auto& [ key, value ]`)의 이름과 `Tools/DCC` 의 모듈 파일 이름을 보지 않는다. 권고: 둘 다 넓힌다(이미 있는 규칙을 그 자리에도 대는 것이라 규칙 문서는 그대로다).
- 하나를 더할 때 고치는 곳이 2 이상인 확장 지점의 남은 몫을 줄인다(형식 이름과 건별 까닭은 `reports/w-extpoints6.md` 「남긴 것」, 손 표 `Source` 154 줄 · `Test` 7 줄): (1) 저장 · 데이터 글에 쓰여 열거로 남는 종류 약 60 형식 — 생성기가 열거자 옆의 구조체 값을 실어야 1 이 된다. 이것을 만들지부터 정한다(생성기를 빌드할 수 있는 메인 폴더에서). (2) 이름은 헤더, 줄은 `.cpp` 의 함수를 드는 14 형식과 `switch` · 여러 표가 함께 쓰는 10 형식 — 지금 꼴로는 줄 포인터로 바꿔도 2 다. (3) 다른 층 · 모듈의 열거에 제 값을 주는 표 24. (4) 엔진 서비스 없이 도는 글 표 7. (5) 카탈로그의 손 줄: 손 읽기가 섞인 `readChildrenInto` 46 줄(22 파일), 비대칭 공포 규칙의 칸 안의 칸 7 줄, Game 편집 모델의 원소 이름 상수 31 개. (6) `Test/` 의 손 표 3. (7) 온라인 서비스에서 표의 줄 밖에 또 적는 둘(`reports/w-onlinetable.md` 「남긴 것」): 다른 서버로 중계하는 알림의 `OnlinePushRelayEntry` 11 줄(빠지면 받는 서버가 실행 중에 오류를 남긴다)과 메서드를 묶어 다르게 다루는 판정 5 개(`AdminProtocol` 의 셋, `EconomyService.cpp` 의 `isShopTrade` · `needsIdempotencyKey`). RHI 백엔드 · 플랫폼 OS · 서드파티 값 대응은 예외다(CommonStructures).
- 헤더 자유 함수를 기존 클래스의 static 으로 옮긴다(연산자 · std 호환 · 셰이더 호환 제외). formatstring 계열은 그 함수 외의 것을 .cpp 로 숨기거나 지운다(w-freefnservice · w-freefnowner, 사용자 지시 2026-12-29). 서식 함수는 formatstring 하나만 남긴다.
- enum 가운데 뜻이 같은 것을 합쳐 공용화한다(w-enum, 사용자 지시 2026-12-29).
- Core · Foundation 공개 함수 합치기(사용자 지시 · 승인 2026-12-29, 조사 표 `D:/Projects/Personal/LT-wt/notes/w-overload.md`, 작업자 자리가 비면 띄운다): 권고 42 개와 판단 항목의 삭제 · 합침, `handleMessage` 테스트 판도 지우고 테스트를 고친다. 기본 인자를 늘리지 않는다(사용자 지적): 호출처가 적으면 기본값 없이 필수 인자로 합치고, 많으면 오버로드를 남긴다. `CommandLine` 항목은 `tryGetArgument` 개명 병합 뒤에 한다.
- 리플렉션 키를 정리한다(사용자 지시 · 승인 2026-12-29, 작업자 자리가 비면 한 갈래로 띄운다): `Transient` → `NoSave`, `CustomState` → `CustomSave`. `SkipIfEmpty` 를 지우고 객체 · 에셋 쓰기도 기본값과 같은 칸을 뺀다. `DevCommand` 를 적으면 자동으로 개발 전용이다. `XMLAttribute` 삭제, `ExternalKey` 는 `Name` 으로 합치고 적은 그대로 쓴다(`_` 로 시작하게 적은 곳을 고친다), 구조체 · 구조체 목록은 기본이 자식 원소(`ChildElement` 는 예외만), `RepeatedElement` · `ElementText` 는 `XmlForm = Repeated` / `Text` 한 키, `RawJSON` · `ExtraAttributes` 는 전용 타입으로 판단. 이어서 합친다(승인 2026-12-29): `Removed` → `ValueAlias`, `Exec` 는 이름 없는 `DevCommand` 로, `Watch` + `Clock` → `WallWatch`, `EditConditionHides` → `VisibleCondition`, `HideInInspector` · `InspectorExtension` → `Inspector = Hidden / Custom`, `NonEmpty` 는 필수를 겸해 `Required` 를 함께 적지 않는다, `Default` 는 헤더 초기값으로 옮기고 삭제, `RequiredAtRoot` 삭제. `Abstract` · `Static` 은 남긴다.
- 공개가 불필요한 공개 함수를 private 으로 내리거나 .cpp 의 Internal 로 감춘다(사용자 지시 2026-12-29, 승인됨. 작업자 자리가 비면 바로 띄운다). 테스트 · 개발 도구만 부르는 함수는 런타임 클래스에 두지 않는다(사용자 지적 2026-12-29): 테스트는 공개 동작으로 확인하고, 안에 든 값을 봐야 하면 Test 쪽에 정의한 friend 접근자를 쓴다. 개발 도구는 `REFLECT( DevOnly )` 나 DevTools 모듈로 옮긴다. 예외는 하나다(사용자 결정 2026-12-29): 게임 기능인데 아직 쓰는 게임이 없어 테스트만 부르는 함수는 남긴다.
- 값을 하나 더할 때 두 곳 이상을 고치는 열거 19 종이 남았다(자리와 까닭은 `reports/w-switch7.md` 「남긴 것」, 판정은 합칠 때 코드를 읽고 정했다). 외부 API 값 대응은 예외다.
  - 런타임 글 메타데이터 칸 하나를 더하려면 세 곳을 적는다: `PredefinedAnnotationField.xxx` 의 줄 · `ParsedPropertyInfo` 멤버 · `PropertyMetadata` 멤버(`reports/w-enums.md` 「남긴 것」). 플래그 칸 · 에디터 칸도 함께 쓰는 애노테이션 표 전체의 구조라 표가 멤버까지 내게 할지부터 정한다(생성기를 빌드할 수 있는 메인 폴더에서).
  - 고치지 않는 1 종: `LayoutValueType` — 값 하나가 새 인코딩이라 형식 분류(`MemberCollector`)와 코드 내기(`LayoutSchemaGenerator`)가 값마다 다른 구현이다. 표로 묶어도 새로 쓸 코드가 줄지 않는다.
  - 층이나 주인마다 구현 코드가 다른 18 종(`SerializeFormat` · `PropertyFieldCategory` · `CacheOperation` · `KartItemType` 등)은 한 줄에 담으면 층을 거스른다. 같은 주인 안에서 두 번 나열하는 자리가 새로 보일 때만 고친다.
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- 게임 프리셋의 `_packRoot` 칸을 지울지 통합 빌드에서 정한다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 옛 `generated` · `Lib` · `Bin/Packs` · `LocalState` · `DerivedData`, `CookedPacks.txt`)을 지우고 다시 쿠킹한다.
- `REFLECT_CONTAINER` 삭제 여부(보류).
- 허브 현지화 키 101 개의 ja 번역 여부와 데이터의 한글 원문 157 줄(`Content/game/hub/resource`)의 원문 언어를 함께 정한다(영어 원문 + ko 번역으로 바꿀지. 허브 프로젝트의 문화권이 ko 뿐이다).
- 인스펙터의 Unparent 단추를 누르는 회귀 테스트를 만든다(`reports/w-simpleditor.md`): 돌리고 옮긴 부모 아래의 오브젝트를 떼도 월드 위치가 그대로이고, 플레이 중에는 거절하고, 되돌리기 하나로 돌아온다. `EditorSceneCommands::unparent` 를 부르는 테스트가 지금 없다.
- 저장 코드에서 같은 것을 여러 번 적는 자리 셋을 고친다(`reports/w-simplsave.md` 남긴 것 3 · 9 · 10): (1) `uint8` 깃발을 `StateIO::value` 로 읽으면 0 · 1 밖의 바이트를 받아들이는데 형식이 막지 못한다 — 저장되는 `uint8` 깃발 칸을 `bool` 이나 깃발 형식으로 바꿔 `value` 하나로 거절되게 한다. (2) 새 에셋 글의 `formatVersion="0"` 4 곳(머티리얼 그래프 · 프리팹 · 씬 템플릿, `MaterialGraphCompileResult.cpp`)을 그 종류의 지금 판에서 만들어, 판을 올릴 때 고칠 곳을 하나로 줄인다. (3) 바이트를 글 뷰로 보는 `reinterpret_cast<const utf8*>( x.data() ), x.size()` 45 줄(40 파일)을 `StringUtil` 의 뷰 함수 하나로 모은다.
- 기술 데이터의 남은 몫(`reports/w-onesource.md` 「남긴 것」. 격투 기술과 출격의 총 · 탄 · 방어구 · 치료는 한 줄로 모았다):
  - 프레임 데이터 창(`MoveCatalogPanel`)이 `.moves.xml` 만 연다. 격투 기술은 `.fighters.xml` 로 옮겨져 일반 카탈로그 편집기로 고쳐야 하니 창이 그 파일도 열게 한다.
  - `belfry_run` · `platformer_combat` · `mask_relay` · `mech_arena` · `action_combat` · `medieval` · 에디터 `duel` 의 데이터에서 기술 이름을 적은 `<Cancel moves>` 17 줄을 묶음(`<Cancel groups>`)으로 바꾼다.
  - `CommandMoveDef`(ActionCombat · Medieval 데모)는 기술 하나를 더할 때 커맨드와 프레임 두 곳에 적는다. `FighterMove` 처럼 `MoveFrameData` 를 물려받게 한다.
  - 데이터 참조 표(`DataCatalogReferenceRules`)의 `file` · `defaultAttribute` 기능은 쓰는 데이터가 없어져 단위 테스트만 쓴다. 지운다.
- 항구 심부름꾼 씬의 `CurbCar` 가 통행 차 프리팹(`prefabs/city/traffic_car.prefab.xml`)의 노드를 베껴 적은 사본이다. 프리팹 인스턴스와 덮어쓰기로 바꾼다. 먼저 노드 id 핸들이 덮어쓰기에서 풀리는지 확인한다.

## 3. 게임

- 병합 뒤 `hub_portals` 로 허브 복귀 시간을 재고, 남으면 문서 내용 짓기 · 등록까지 건너뛴다. `hub.scenario.xml` 에 복귀 한 번의 게임 모드 시작 수 단언(`WesternGameMode.Opened` 1 줄)을 넣는다.
- 처음 보는 셰이더를 쓰는 맵의 첫 진입 시간을 단독 실행으로 잰다(`Automation.Timeline` 에 느린 프레임의 상위 구간을 싣고, 로딩 화면이 PSO 준비를 기다리게 할지 정한다).
- 항구 심부름꾼(`harborrunner`)에 남은 것(`reports/w-harbor.md`): 빼앗겨 차로를 떠난 차를 뒤차가 앞차로 세지 않고 지나간다. 쓰러짐이 동작 없이 몸만 눕힌다. 총구 화염 · 탄도선이 없다. `HarborGunnerComponent` 의 단위 테스트가 없다.
- 미니게임 열하나(지하 등불 · 종루 · 철갑 전선 · 골짜기 · 가라앉은 사원 · 가면 릴레이 · 별길 순례 · 마지막 야영지 · 고철 원정 · 달빛 결투 · 항구 심부름꾼)에 전용 모델 · 그림을 넣고, 공용 팩에 들어 있는 CC0 음악(`Content/common/resource/music/komiku`)을 오디오 이벤트로 등록해 잇는다(지금 쓰는 곳 0).
- 사격장 보스에 전용 몸(모델)을 준다(전용 공격은 끝났다. 메인 폴더에서 임포트한다 — 미니게임 전용 모델 줄과 함께).
- 허브의 서버 가방에 남은 몫을 채운다(`reports/w-bagclient.md` 남긴 것 1 ~ 4):
  - 버린 사람과 주운 사람의 저장이 한 트랜잭션이 아니다. 서버가 비정상 종료하면 그 사이의 아이템이 겹치거나 사라진다.
  - 바닥의 아이템은 서버를 다시 띄우면 남지 않는다.
  - 허브에는 플레이어가 아이템을 얻는 규칙이 없다(`giveItem` 은 서버 · 개발 명령 전용). 지금은 서버에서 넣어 줘야 가방이 찬다.
  - 바닥 아이템의 서버 → 클라이언트 왕복(`HubPickupReplication::publish` · `applyVisible`)과 가방 화면 조작에 자동 테스트가 없다. 위의 얻는 규칙이 생기면 두 클라이언트 시나리오(`login-connect-session mmo`)에 버리기 · 줍기를 더한다.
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
- clang-tidy 진단이 0 건인지 본다: `bdeebe2ae70` 의 7 건은 `63cd4e4a8b1` 에서 고쳤고, `66713151bc2` 를 push 하며 시작한 tidy 의 결과는 다음 preflight 의 첫 줄에 나온다. 그 밖에 `NOLINT(bugprone-branch-clone)` 7 곳 · `const optional<기본형>&` 128 곳. 끈 검사 셋은 끈 채 둔다.
- CMake 구성 시간을 재고 줄인다: `cmake --preset Ninja-Release` 다섯 번과 `--profiling-format=google-trace` 로 소스마다 도는 고리 10 곳 · `Generating done` 을 잰다.
- 예산 50 ms 를 넘는 린트 규칙의 남은 몫을 줄인다(`reports/w-lintfast.md`, 값은 C++ 세 파일 커밋의 최솟값 ~ 중앙값이고 부하가 덜할 때다): `cpp-style` 104 ~ 139 ms(파일마다의 inspect 약 25 ms · include 그래프의 기억된 JSON 약 800 KB · 전방 선언 요약 덩어리 4.7 MB), `layers` 59 ~ 87 ms(첫 규칙이 내는 판 해시 13 ~ 24 ms · 색인 셋), `folder-layout` 84 ~ 123 ms(부하가 있을 때 잰 값, `file_rules.py` 의 `_find_single_folder_problems` · `_find_test_place_problems`). 조용한 기계에서 `ab.py` 로 다시 재어 `naming-words` · `feature-refs` 가 50 ms 아래인지도 본다.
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
- 결정성 비교를 다시 돌려 20 건을 확인한다(고침은 `w-determinism` 갈래로 들어갔고 실행으로는 확인하지 않았다. 원인별 판정 근거는 `reports/w-determinism.md`): 에디터 4(screen_rect_view · mesh_modifiers · ui_capture · terrain_brush)는 벽시계 글이 든 PNG 를 견주지 않는다. material_switch 는 스위치를 파일 값으로 되돌린다. hdr_output 은 로그 대신 `Display.SDRFallback` 을 본다. character_surface · hub_card_table_foil · hub_moving_floor · bone_lod · lens_blood · leaking_pane · lens_water · arrival_cut · sand · hit_decals 는 `Assets.Pending` 대기 동안 게임 시간을 멈춘다(붙잡힌 프레임 수로 확인한 것은 character_surface 하나다). auto_exposure 는 노출 되읽기를 기다린다. cctv_monitor · enemy_death · slice 는 추정 원인(뷰 기록을 새로 시작하는 프레임)을 고친 것이라, 이 셋이 또 지면 그 추정이 틀린 것이다. 함께 볼 것: 단위 테스트 `MaterialXMLTest.RestoreFileValuesUndoesRuntimeSwitch`, 시나리오 `time_clocks`(에셋 대기 뒤 흐른 초의 단언). 다음 실행(`bdeebe2ae70`, 2026-12-29 04:00 시작)이 병렬 틱 파괴 단언(`병렬 틱(…)에서 … 을 파괴했다`)을 묶음 검증 범위 밖의 시나리오에서도 본다.
- 골든이 바뀌었는지 본다: 에셋 대기 뒤의 게임 시각이 앞당겨지고 렌더 정착이 한 프레임 늦어져 사진이 달라질 수 있다. 그림을 보고 그 까닭뿐이면 다시 기록한다. 에셋을 기다리는 동안 흐르던 게임 시간에 기대던 시나리오는 여기서 진다(그 시나리오에 게임 시간 대기를 따로 적는다).
- 겹친 미니게임에서 돌아온 바로 다음 프레임의 누름이 발동으로 잡히지 않는 까닭을 찾는다(`card_room` 이 두 걸음을 지나 누르게 피해 갔다 — 입력 맵 다시 읽기 · `resetFrameState` · 게임 레이어 켜고 끄기는 그 구간에 없고, 4 프레임을 눌러도 잡히지 않는다. 가상 입력이 그 프레임에 장치 상태를 비우는지부터 본다).
- 온라인 서비스의 창 셈 대기와 설정으로 뺀 값을 본다(`reports/w-onlineleft.md`): `UnitTests.OnlineKits`(새 `EconomyServiceTest` · `MatchmakingServiceTest.InviteLimitCarriesTheRetryTime` · `LiveOpsLogicTest` 포함)와 개발 테스트 `EconomyReceiptsTest`, 새 `PROPERTY` 의 생성 코드. 서버 설정에 필수 칸 넷이 늘었다 — 경제 `_policy` 의 `_maxPendingReceiptPerAccount` · `_maxPendingReceiptCount`, 라이브 운영의 `_eventReloadPeriod` · `_eventStartGrace`. 이 칸이 없는 설정 파일로는 서버가 뜨지 않으므로 저장소 밖에 둔 설정에도 적는다.
- 항구 심부름꾼의 차 빼앗기 · 수배 · 도보 총격 · 심부름 받기를 본다(`reports/w-harbor.md`): `UnitTests` 의 `TrafficVehicleTest.CarWithADriverLeavesTheLane` · `HarborMissionRulesTest.ErrandIsTakenOnFootInsideTheMarker` · `HarborMissionRulesTest.FineNeverTakesMoreThanTheRunnerHas` · `DataCatalogReferencesTest.FieldTableMatchesReflection`, 시나리오 `harbor_runner_city`(새것) · `harbor_runner_slice` · `city_population`(인구 데이터 · 프리팹을 `resource/` 로 옮겼다). 두 항구 시나리오의 위치 · 시한은 재지 않고 계산한 값이다. 가장 약한 곳은 `harbor_runner_city` 끝의 붙잡힘 단계다 — 수배가 4 초면 식으므로 그 안에 차를 세워야 하고, 초소가 `WatchmanA` 를 먼저 보낸다고 가정했다.
- 눈금 맞추기 · 자릿수 반올림 · 거리 안 판정 · 폭발 감쇠를 정본 함수로 옮긴 것을 본다(`reports/w-helpers.md`): 단위 테스트 `MathTest.SnapToStepRoundToFractionAndWithinDistance` · `GimmickDamageHealthTest.BlastScaleIsLinearToEdge` 와 고친 키트의 테스트. 동작은 같아야 한다. 0.01 을 곱하던 백분율은 100 으로 나눠 끝 1 ulp 가 달라질 수 있다 — VRM 표정 가중치나 네트워크 흉내 값을 비트로 견주는 테스트가 지면 이 까닭이다.
- 격투 기술을 `.fighters.xml` 한 줄로, 출격의 총 · 탄 · 방어구 · 치료를 `items.xml` 한 줄로 모은 것을 본다(`reports/w-onesource.md`): 새 반사 칸(`MoveFrameData` 의 `_group` · 캔슬의 `_groups` · `ExtractionRaid` 의 조각 넷 · `FighterWeaponDef`)의 생성 코드, 단위 테스트 `FightingTest.*` · `FightingRulesTest.*` · `FightingGameModeTest.*` · `ExtractionRaidTest.*`, 시나리오 `Scenario.game.moon_duel` · `Scenario.game.scrap_run` 과 `fighting`. 놀이와 수치는 그대로여야 한다.
- 진단 값과 게임 UI 의 사본을 정본으로 모은 것을 본다(`reports/w-diagui.md`): 생성기가 바뀌어 생성물이 모두 다시 만들어진다(일괄 틱 등록 줄 `TickBatchOf<형식>`). 전투 · 생존 HUD 는 값을 넣기 전에 뷰모델을 걸고, 카드 탁자는 전용 서버에서도 뷰모델을 만들고, 되감기 패널과 `anim.rewind` 답의 크기는 고정 KB 대신 크기에 맞는 단위로 나온다. 옵션 메뉴(숫자 행 문서가 `setting_number.ui.xml` 하나다) · 상점 · 서버 목록 · 핑 휠 · HUD 화면의 시나리오와 골든, 단위 테스트 `DebugSceneStatLinesTest.*` · `TickModesTest.*` · 틱 주기 테스트.
- 에디터의 선택 · 되돌리기 정리를 본다(`reports/w-simpleditor.md`): 인스펙터의 Unparent 가 계층 창과 같은 명령을 쓴다 — 떼도 월드 위치가 그대로이고, 플레이 중에는 거절하며, 뗀 오브젝트를 선택한다(인스펙터를 잠갔어도). 씬 밖 대상(환경설정 · 문서)의 프로퍼티 편집 알림과 도형 손잡이 끌기, 계층 창의 위 · 아래 키와 범위 선택은 그대로여야 한다. 단위 테스트 `TestPropertyGridViewModel` · `TestHierarchyViewModel` · `InspectorMultiSelectionTest.*` 와 에디터 자체 테스트, `editor.undoCoverage` 를 부르는 시나리오.
- RHI 정리를 본다(`reports/w-simplrhi.md`): 정점 셰이더가 없는 그래픽스 서술을 다섯 백엔드가 같은 앞단에서 `RHI.PipelineNoVertexShader` 로 거절한다(전에는 컴퓨트 경로만 든 서술이 DX11 등에서 만들어질 수 있었다). 새 테스트 `RHIPipelineFrontTest.GraphicsDescWithoutVertexShaderIsRejected` 와 `RHIPipelineFrontTest.*` · 전송 · 스테이징 단위 테스트, 백엔드별 시나리오(`-scenario-backends=all`)와 골든이 그대로인지.
- 저장 상태의 깃발 읽기와 저장 코드 정리를 본다(`reports/w-simplsave.md`): 깃발 23 곳이 0 · 1 밖의 바이트를 거절한다(온전한 저장은 바이트가 그대로다). 회귀 테스트 `CommerceTest.NPCGuildStateRefusesCorruptMemberFlag` 와 `CommerceTest.*`, 프리팹 덮어쓰기 · 리플레이 · RTS · 도시 건설 · 카메라 · 격투 · 강체 상태 저장 단위 테스트, 환경설정 파일 읽기, 옛 세이브를 읽는 시나리오.
- 파이프라인 앞머리 패스와 스프라이트 보간 칸을 한 벌로 모은 것을 본다(`reports/w-simplpass.md`): 그림자 · 대기 LUT · 구름 그림자 패스 9 개가 `scene_view.pipelinebase.xml` 로 옮겨 가 `_base` 사슬이 세 단이 됐다. 전후 비교는 합치기 규칙을 흉내 낸 파이썬으로만 했으니 엔진이 읽은 결과를 본다 — `RenderPipelineAssetTest` 와 셰이더 쿠킹 커버리지 테스트, `App --cook-shaders`(디퍼드 셋의 Shadow · LocalShadow 에 기본값과 같은 `_shaderPath` 가 적혔다), 포워드 · 디퍼드 · 스프라이트 골든, 셰이더 핫 리로드(렌더 스레드가 있을 때와 없을 때).
- UI · 입력 정리를 본다(`reports/w-simplwidget.md`): 주 창을 찾는 39 곳이 `MainWindowSubsystem::findMainWindow` 하나를 쓴다 — 마우스 가두기 · 커서, 클립보드, HDR, 자동화의 클릭과 창 닫기 단계. 패딩을 더하는 차례(`UILayoutPass::getPaddingSize`)가 바뀌어 UI 골든의 끝자리가 달라질 수 있다. UI 시나리오와 골든, 단위 테스트 `UIAccessibilityTest` 와 UI 레이아웃 · 애니메이션 · 바인딩 · 스타일 전환, 입력 맵(조합 키 억제 · 커맨드 순서), 허브 온라인 창구의 로그인 뒤 명령 14 곳.
- 온라인 서버 정리와 고친 결함 7 곳을 본다(`reports/w-simplserver.md`): 버린 로그인 요청의 태그가 쌓이던 것(1) · 세션 연결을 읽지 못해도 계정을 지우던 것(1) · 금칙어 파일의 UTF-8 이 아닌 줄을 조용히 버리던 것(1) · 처음 부른 스레드를 소유자로 보던 코드와 주석(4, `AudioEngine::releaseAudioThread` 를 지웠다). `UnitTests.OnlineKits` 의 새 테스트 `LoginStoreLogicTest.DeletionWaitsWhileTheSessionLinkCannotBeRead` · `ChatModerationTest.BannedWordFileRejectsBadEncoding`, 로그인 · 거래 · 우편 · 길드 · 순위표 테스트, `AudioRenderThreadTest`, Debug 에서 렌더 스레드를 세우고 풀 때 `ThreadRole` 단언이 나지 않는지. 배포한 금칙어 파일이 CP949 면 이제 채팅 서버가 서지 않는다.
- JSON 읽기 · 감시 값 · Scripts 의 손 사본 정리를 본다(`reports/w-simpldata.md`): `Test/Integration/Fuzz/FuzzJSONDocument.cpp` 는 Ninja-Debug 빌드 표에 없어 작업자가 구문 검사를 하지 못했다 — 퍼즈 타깃을 한 번 짓는다. 단위 테스트 `JSONDocument` · `JSONSerializer` · 프로젝트 설정 JSON 문서, 온라인 채널 · 거래 감시 값을 읽는 시나리오, 캐시 적중률 로그(끝 자리가 버림에서 반올림으로 바뀌었다). 도구 설치(JDK · Android · RenderDoc · Ninja · LLDB)의 압축 풀기가 `extracted_archive` 하나로 모였으니 새 장비나 빈 `Tools` 에서 `setup --install` 을 돌릴 때 본다.
- 열거 5 종을 한 곳만 고치게 바꾼 것을 본다(`reports/w-enums.md`): 새 생성기가 낸 `.gen.cpp` 의 글 칸(`&PropertyMetadata::_x`)은 아직 컴파일된 적이 없다 — 리플렉션 파서 픽스처 `CatalogKeyParams.h` 와 `ReflectionTypeInfo` 테스트를 먼저 본다. 모양이 바뀐 것(배포 전이라 이전 코드 없음): GM 롤백 응답(`AdminRollbackStatus::Blocked` + `_blockReason`, 스키마 해시), 괴물 사냥 스킬 효과 상태 칸, `PawnAutoPossess` 의 값 번호(쿠킹본을 다시 굽는다). 클래식 JRPG 는 적지 않은 능력치가 0 이다. 새 테스트: 폰 자동 빙의의 플레이어 번호, 막힌 롤백의 까닭, 모르는 성장치 이름 거절, 적지 않은 능력치 0.
- 씬 · 프리팹 저장이 읽은 덮어쓰기를 잃지 않게 한 것을 본다(`reports/w-prefaberr.md`): 단위 테스트 `SceneAssemblyTest.*`(새로 둔 것 다섯) · `ObjectStateSerializerTest.*`(새로 둔 것 둘) · `RemoteControllerTest.DataCannotPlaceIt` 와 씬 · 프리팹 쿠킹 테스트. 새 테스트 7 개는 아직 돌린 적이 없다. 바이너리 형식 판이 올라(`SWPF` 1 · `SWSC` 2) 로컬 쿠킹본과 캐시를 다시 굽는다. 물려받은 씬(`_base`)을 에디터에서 다시 저장하면 전체 상태이던 노드가 `<PrefabOverrides>` 로 바뀌어 차이가 크게 보이는 것이 맞는 결과다.
- 가방 명령을 원격으로 연 것을 본다(`reports/w-bagremote.md`): 거절 테스트 `RemoteCallTest.DataFunctionRateRejectsOnlyThatFunction` · `BadDataFunctionRateRefusesTheServer`, `HubNetSessionTest.EquipmentCommandsAreLimitedAndReleased` · `EquipmentCommandFromAnotherConnectionIsDisconnected`, `AppearanceReplayKeyTest.PickUpCommandRefusesItemsOutOfReach`, `PlayerStateComponentsTest.PayingWalletIsNeverSomeoneElses` 와 `InventoryCommandTest.*`. 새 생성 코드(`RemoteCallFunctionRate` · 서버 함수 `pickUpItem` 과 그 검증 짝)가 처음 만들어진다. `hub.scene.xml` 의 `_remoteCallRates` 줄이 없는 함수를 가리키면 허브 서버가 서지 않는다(로그 `RemoteCall.FunctionRateRefused` 가 없어야 한다). 시나리오 `hub_return` · `inventory` · `inventory_replay_read_only`(줍기 거리 3 m 가 생겼다. 시연 씬의 아이템은 모두 1.4 m 안이다).
- 접속한 허브의 가방을 화면 · 바닥 · 저장까지 이은 것을 본다(`reports/w-bagclient.md`): `HubNetSessionTest` · `HubProfileRecordTest` · `HubPickupStateTest` · `HubPawnStateTest` · `InventoryCommandTest`. 진행 레코드의 가방 칸과 복제 타입 하나가 늘어 앞 빌드의 서버 · 클라이언트와는 접속되지 않는다(둘 다 새로 짓는다). 새 생성 코드(`HubBagComponent` · `CharacterEquipmentComponent` · `HubPawnReplicationComponent`)가 처음 만들어진다. 접속한 허브에서 I 가 가방을 열고 L 이 가까운 바닥 아이템을 줍는다.
- 남은 이름 정리와 투사체 태그를 본다(`reports/w-namesleft.md`): 생성 코드를 다시 만든다(`ProjectileDef` · `CreatureTownViewComponent` · 이름을 바꾼 테스트 컴포넌트). `ProjectileDef` 의 태그가 두 멤버에서 `TagContainer _tags` 하나가 됐다 — `TestProjectile` · `TestBattleRoyaleGameMode` · `TestMechArenaGameMode` · `TestMechArenaSimulation` 의 `tags="…"` 읽기와 받음 조건. 초원 마을 씬이 새 키 `_objectViewDefs` · `_creatureViewDefs` 로 물체 · 생물을 세운다. 테스트 형식 이름이 넓게 바뀌어 단위 테스트 전체를 다시 짓는다.
- 허브의 복제 타입 표를 본다(`reports/w-reptype.md`): 새 테스트 `NetMessageChannelTest.TypeTableRegistersEveryStateRow` · `HubNetObjectStateTest.EveryTableStateHasReplicatedSchema` · `HubNetObjectStateTest.HubSnapshotAcceptsOnlyItsNetObjectTypes`, 그리고 `StructRowsTest` · `HubPawnStateTest` · `HubPickupStateTest` · `HubNetSessionTest` · 스냅샷 · MMO 복제 · 사격장 네트워크 테스트. 말(6 번)의 상태가 핸드셰이크에 올라 스키마 해시가 바뀌었다 — 앞 빌드의 서버 · 클라이언트와는 접속되지 않는다(둘 다 새로 짓는다).
- 넷 메시지 표를 본다(`reports/w-netmsg.md`): `NetMessageRouterTest` · `NetSessionMessage` 본문 테스트 · 원격 호출 · 스냅샷 · 락스텝 · MMO · 턴 릴레이 · 주거 · 좌석 · 파티 · 허브 경기 네트워크 테스트와 네트워크 시뮬레이션 단계. 처리기가 받는 종류가 표의 방향에서 나온다. 와이어 판은 그대로다.
- 온라인 메서드 표를 본다(`reports/w-onlinetable.md`): `OnlineProtocolTableTest` · `OnlineServiceTableTest` 와 OnlineCore · Economy · Admin · Mailbox · Trade · Matchmaking 의 서버 단위 테스트, 온라인 시나리오의 감시 값 `Hub.AccountLastMethod`(열거에서 글로 바뀌었다). 서버 사이 중계 봉투의 칸이 바뀌어 앞 빌드의 서버와 섞어 띄우지 않는다.
- 익명 네임스페이스를 파일마다 하나로 모은 것을 본다(`reports/w-anonone.md`): `PassTypeExecutorTest`(배포 표의 모든 종류가 원형을 찾는다)와 Shipping 링크. 실행 원형 23 곳의 등록이 `PassExecutorBody` 특수화의 `static inline` 멤버가 됐다. 파일 안 정적 초기화 순서가 바뀐 셋(`DevToolsClientSubsystem` 의 감시 값 `App.AssertDialogInstalled`, `SequenceNetSimulationGame` · `NetSimulationSampleGame` 의 등록)도 본다.
- 감시 값 · 입력 · 에셋 캐시 정리를 본다(`reports/w-simplwatch.md`): `AssetStreamingQueueSubsystem.h` 가 include 를 `unordered_set.h` 에서 `unordered_map.h` 로 바꿨다 — 전체 빌드가 통과해야 기대던 파일이 없는 것이다. 허브 온라인 감시 값(`Hub.*`) 21 곳을 읽는 시나리오(로비에서 뺀 까닭 `Hub.LobbyRemovedReason` 은 등록 매크로가 바뀌었다), 좌우 Shift · Ctrl · Alt 와 가상 조이스틱의 입력 테스트, 연령 등급 화면의 숫자판(취소 · 틀린 PIN).
- 폰 없이 입력을 읽는 6 곳(주문서 · 윈치 갈고리 · 직업 · 표식 · 동행 신호 · 허브 가방)이 UI 가 입력을 먹었을 때 · 모달 화면이 열렸을 때 · 리플레이를 트는 동안 나가지 않는 것을 `ControlSystem::wasLiveActionTriggered` 의 단위 테스트로 단언한다(`reports/w-simplui.md`). 나가야 할 때 나가는 쪽은 시나리오가 통과했다(`66713151bc2`).
- 가라앉은 사원의 늑대 몸을 화면으로 본다(`reports/w-temple.md`): 방향(+Z 를 앞으로 보았다) · 크기 · 걷기 섞임. `sunken_shrine_slice` 에는 사진 단계가 없다.
- Blender 애드온을 Blender 안에서 한 번 돌린다(`reports/w-convention.md`): 모듈 파일과 이름이 snake_case 로 바뀐 뒤 bpy 를 쓰지 않는 모듈만 불러 봤다.
- Linux · Android · 웹만 짓는 코드를 처음 컴파일한다(이 묶음의 개명 · 상수화 뒤 한 번도 짓지 않았다): `GL/Linux` · `Backend/Linux` · `Device/Web` · `WebWindow.cpp`, `InputSubsystemX11.cpp` · `WaylandTextPainter.cpp` · `WaylandShmBuffer.cpp` · `WaylandSplashBackend.cpp`(뒤는 구문 검사도 하지 못했다) · `LinuxGamepadBackend.cpp` · `ATSPIAccessibilityBridge.cpp` · `ScopedAndroidJNI.cpp` · `PlatformInputSubsystem.cpp` 의 Android 갈래, `X11Window.cpp` · `TestFilePosix.cpp` · `TestServiceManagerChannelSocket.cpp`(`w-internal` 의 개명), GCC · emcc · NDK 의 `StructRows` 단언 · `RHIPlatformBackendTable` · `getEnumText`, Linux 의 libEngine.so 링크(`undefined reference to inflate` 류) · Vulkan 백엔드의 `VulkanRHIBarrier.h` 와 `VulkanRHISwapChain.cpp` 의 Linux 갈래, 끝에서 `<이름>.cpp.gen.inl` 을 include 하는 Linux 전용 `.cpp`. `w-folders` 가 옮긴 폴더도 이 구성들에서 처음 짓는다.
- 리그 · 임포트를 다시 한다: `knight` · `ubc_player_body` 리그에 `LookAt` 눈 오프셋과 `bend_direction` · `soft_ratio` 를 적고 골든을 다시 뜬다, 얼굴 클립 규칙에 허용 오차를 주고 다시 임포트한다, 계단 모프 가중치 원본을 다시 임포트한다, MToon 노멀 · 림 · 마스크 텍스처 임포트 뒤 골든을 본다.
- `AnimationGraphParameterEditor.cpp` 의 탭 글을 현지화 키로 옮기고 `App --gather-text` 로 표를 다시 짓는다.
- 묶음 검증을 20 분 안으로 줄이는 남은 몫(`reports/w-fastverify.md`). 잰 값(넓은 헤더를 바꾼 큰 묶음): `813ba6f8094` build 54분 44초(앞 20 여 분은 전체 clang-tidy 와 CPU 를 나눠 썼다) · cpu 49 초 · gpu-release 32분 27초(236 항목), `424cf7545c3` build 34분 55초(다른 작업자의 구문 검사와 CPU 를 나눠 썼다) · changed 2분 12초 · cpu 43 초 · gpu-release 17분 58초(221 항목), 일곱째 묶음(바뀐 파일 1270) build 33분 10초(`b864bbbfe01`, 셰이더 굽기 14분 45초가 가장 길다) · `7c4ef6d227c` 에서 changed 3분 48초 · cpu 41 초 · gpu-release 24분 26초(222 항목). 고침 몇 개를 얹은 재실행(`5cc65fdff9c`): build 3분 11초 · changed 1분 32초 · cpu 3 초 · gpu-release 1분 11초, `bdeebe2ae70`: build 2분 39초 · changed 1분 15초 · cpu 42 초 · gpu-release 2분 19초. 여덟째 묶음(바뀐 파일 381): `63cd4e4a8b1` build 32분 09초 · changed 1분 36초 · cpu 42 초 · gpu-release 11분 00초(210 항목), 고침을 얹은 재실행 `4dc7822f9a6` build 8분 33초 · changed 2분 07초 · cpu 1분 02초 · gpu-release 4분 33초(29 항목), `66713151bc2` build 7분 56초 · changed 1분 48초 · cpu 41 초 · gpu-release 2분 11초(12 항목). 줄일 곳은 build 를 CPU 를 나눠 쓰지 않고 다시 재는 것과 가장 긴 줄 `Scenario.hub.onebackend` 를 나누는 것이다.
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
- `RHI/GL/Linux/GLXPlatformContext.cpp` 가 컴파일되는지 본다: 매크로 상수를 `constexpr` 로, 함수 형식을 `using` 으로 바꾸고 실패한 컨텍스트의 해제 조건을 한 겹으로 줄였다(Windows 에서는 검사할 수 없다).
- UI · 입력 정리(`w-simplwidget`)가 고친 Linux 전용 파일 넷이 컴파일되는지 본다: `InputSubsystemX11.cpp` · `LinuxGamepadBackend.cpp`(진동 지우기를 `stopVibration` 하나로) · `X11PlatformClipboard.cpp` · `ATSPIAccessibilityBridge.cpp`(`-DSW_ENABLE_ATSPI=ON`). `PlatformInputSubsystem.cpp` 와 `MicrophoneDevice.cpp` 의 Linux 구간도 함께 보고, 두 파일의 웹 · Android 구간은 8 절의 웹 · Android 빌드에서 본다. 넷에 남긴 `EngineSubsystems.h` include 가 아직 쓰이는지도 본다.
- 이름 계약을 맞추며 고친 Linux · 웹 전용 파일 다섯이 컴파일되는지 본다(`reports/w-contracts.md` 남긴 것 2, Windows 에서는 검사할 수 없다): `PosixPlatformFileSystem` · `ImGuiX11PlatformBackend` · `WaylandTextPainter` · `ATSPIAccessibilityBridge` · `WebSocketStreamTransport`(이것만 웹 빌드).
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
