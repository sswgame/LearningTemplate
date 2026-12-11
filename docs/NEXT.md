# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결(2026-12-06)

- 통합: 병합 담당(워크트리 `w-integ`, 대기열 `git branch --no-merged w-integ` 중 깨끗한 갈래를 스스로 합침, 합친 즉시 워크트리 삭제) · 검증 담당(메인 폴더, 준비 sha → `merge-branch @since:<직전 push>` → `preflight --no-linux` → push, push 뒤 브랜치 삭제). origin/main = 2e67c1b64a, 다음 준비 9cd37cd070 이후 검증 중. 서버 구성 구문 검사는 메인 서버 빌드 PCH 가 낡아 다시 구성해야 본다.
- 합친 물결 4D 뒤 단일화 몫(병합 담당이 다음 묶음마다 줄인다):
  - D4-14 남은 몫: 마지막 열거자 + 1 로 센 개수 셋(`UIBindingValue` 의 `ReflectBuiltinClass` · `UserSettingsSchema` · `OptionsMenuScreen` 의 `UserSettingKind` 표, exhaustive switch 12 곳에 `case Count` 를 함께 더한다), 본문이 정수 색인을 쓰는 `Count` 경계 순회 30(비트 마스크 · 배열 첨자 · 0 이 아닌 시작), 개수로 쓰는 `static_cast<…>( X::Count )` 약 120 → `kEnumCount<E>`(CommonStructures 줄).
  - 오디오 그래프 손 현지화 세 파일에 `--gather-text` · `--check-text` 를 돌린다. 그래프 `canConnect` · 도달 문제의 영어 리터럴은 현지화 키(sourceHash 와 함께)로 바꾼다.
  - 경로 입력칸(w-s-pathfield 뒤): 경로가 아닌 이름 칸 약 12 곳이 아직 고정 버퍼 입력칸이고, `drawAssetPathField` 에 Enter 확정 인자가 없다.
  - 개발 명령 인자 범위(w-s-shaderscalar 뒤): 개발 명령 인자 범위를 손으로 비교하는 곳 9 — `> 0` 실수(AnimationRewindRecorder 254 · ReplayDevCommands 177), int64(PlayerStateDevCommands 73), 끝을 빼는 범위(TerrainBrushViewModel 층), 명령이 아닌 인자 읽기(AutomationScenario 66 · 705, 감시 값 키 CharacterEquipmentComponentWatches · SequencerWatches, ServerDebugControl 252) → DevCommandReply 범위 입구에 끝 제외 실수 · int64 판을 더해 옮긴다.
  - w-s-snapbytes 뒤: 키 · 이름을 만드는 API 가 StringBuilder · string 만 받게 하는 형식 강제(fixed_string 기본 대입 · 이어 붙이기가 아직 자른다, 약 718 곳). "<상수>/" 접두 글 만들기 7 곳(AssetPaths · AutomationScratch · AutomationScenario · PackCooker · ModManifest · EditorAutomationAssetDevCommands · EditorAutosaveCommands) → 공용 도우미 하나. 한 프로세스에 엔진이 여럿이면 오브젝트 이름 몫의 합이 풀 상한을 넘을 수 있다(풀은 프로세스 하나). 되돌리기 스냅샷마다 XML 을 한 번 직렬화하는 비용을 잰다. `AppearanceSelection` 을 반사 형식으로 옮겨 칸 셈 대신 직렬화 크기로 센다.
  - 감시자 3차 결함(w-s-* 몫 밖): 호출처 없는 `CameraComponent::isObjectInFrustum` · `computeObjectScreenSize`.
  - 감시자 3차 단일화(w-s-* 몫 밖): `ServiceTTLRule.cpp:177` 손 진행 키 → ServiceKey. 거절 지표가 `LogOnce::getAttemptCount`(ServerBus · OnlinePushRelay, 백엔드 없으면 0) → 원자 카운터(MetricRegistry, 주인 — 버스 전송 · 서버 조립 — 을 정해야 함수 정적 카운터 금지에 걸리지 않는다). 덜 급함: `FrameResourceRegistry::registerBuffer` → EnumArray, `RHIRetryTracker` 두 일 · 아무도 읽지 않는 record(Rejected).
  - w-s-audiograph 뒤: 기믹 그래프 영어 리터럴 둘(GimmickGraphPanel.cpp:275 "Unknown node kind" · :90 "Could not read the circuit properties")을 그래프 규칙과 같은 `SW_LOCKEY( "EdCommon", … )` 꼴로(editor.strings.xml · ko 번역 · po · tm 함께). 행동 트리 · 대화 · 애니메이션 그래프는 모델이 발급하거나 저장한 id 를 써서 같은 결함이 없다(갈래가 대조).
  - w-s-sceneedit 뒤: `EditorGizmoViewModel::endDrag` 가 allowsSceneEdits() 로 기록을 골라 끄는 중 잠금 · 플레이가 시작되면 기록 없이 남는다(기즈모 끌기 틀 `EditorHandleDragTracker` 와 함께 routeSceneEdit · Lost 알림으로). `requestBroadcast`(이벤트 방송)가 길을 묻지 않는다. 저널의 "다 했으면 커밋, 아니면 되돌리고 못 돌린 경로 알림" 꼬리를 손으로 쓰는 다섯 곳(applyAssetMoves · writeSheetTables · writeTranslation · importModel · unpackImportedFiles) → 공용 꼬리 하나.
  - w-s-autosave 뒤: 자동 저장 `open` 이 실패하면 이미 넘겨받은 폴더를 편집기 종료의 `removeOwned` 가 복구 후보로 보이지 않은 채 지운다(넘겨받은 폴더를 되돌리거나 지우기를 막는다). 끝난 세션 기록을 (void) 로 버리는 자리 둘(`removeOwned` · `SavedCleanupSubsystem::removeRecordedPiles`). 주인 기록이 없는 빈 폴더가 남는다. 배포본 Saved 를 게임마다 가르지 않는다(ProcessRoots 가 설정보다 먼저 서서 게임 이름을 모른다 — 기동 인자나 실행 파일 곁 표로 일찍 받는다). `SW_USER_DATA_ROOT` 가 상대 경로면 ProcessRoots 를 세우는 도중 로그가 ProcessRoots::get 을 다시 부른다(환경 값을 로그 없이 검사하는 입구). `migrate-saved-leftovers` 는 모든 개발 기계에서 한 번 돌린 뒤 지운다.
  - w-s-gameplay 뒤: `SequencePlayerComponent::serializeState` 로 복원한 뒤 클라이언트 원격 구동 표지를 다시 세운다(지금은 endPlayback 만 푼다). `GimmickFlagBinding::collect` 실패가 로그만 남고 `GimmickComponent::getIssues` 에 오르지 않는다.
  - 내비(통합 8154cb4d4c 뒤): 소스 실행은 표면이 없어도 모은 기하 전체로 굽고 쿠킹 실행은 내비가 없다 — 언리얼처럼 두 실행 모두 `NavMeshSurfaceComponent` 를 요구한다(표면 없이 굽는 테스트 · 씬을 표면으로 옮긴다). 첫 굽기와 `NavTileRebaker` 의 "타일 실패" 정책이 다르다(첫 굽기는 종류 전체 실패, 다시 굽기는 그 타일만).
  - 감시자 6차: `ILocalStore::_compressionCodec` 바이트 칸 → `CompressionCodecKind`. `PackPatchBuilder::_pProvider` 널 기본값 → 참조 서명자 생성자만(optional 로 "서명 안 함"). `FileSession` 뿌리를 `UserDataPath` 입구로. `asset_guid.py` 가 `generate.content_roots` 를 import → 공용 모듈 `common/` 으로. 덜 급함: `PackReader` 가 압축 형식 멤버를 들고 다님, 쓰지 않는 `DERIVED_FOLDER`.
  - 감시자 7차(마지막 감시자 보고, 다음부터 검증 담당이 겸한다): `QuestCatalog.cpp:54` `kArrCountedKind` 손 표 → `makeKeyedEnumTable`, 이름 열은 ENUM() + getEnumName(알림마다 hashed_string 을 새로 만들지 않는다). 잃은 편집 까닭 글 사본(PropertyEditTarget.cpp:206 · PropertyShapeViewModel.cpp:853 · 872, 기즈모 Lost 가 오면 세 벌) → 공용 함수 하나. 번호 붙여 빈 이름 찾기 손 루프 넷(TileSetEditModel.cpp:191 · CatalogDocumentChildEdit.cpp:379 · AnimationGraphPanel.cpp:818 · CharacterEditorStoreSubsystem.cpp:58) → `EditorNaming::makeUnique`. `hashed_string.h:368` Core 열거 `Flag` 가 Engine 의 FlagRegistry 를 이름으로 안다. `AssetPaths.cpp:554` 뿌리 표 수 검사가 끝 열거자 `Derived` 에 묶였다(ContentRootKind 에 `Count` 를 더하고 `kEnumCount` 로). 덜 급함: `LedgerTypes.cpp:176` 키를 못 만들면 빈 글이 tryMake 첫 칸으로 들어가 "/gold" 가 통과한다(optional 로) · `Ledger.h:15` 옛 키 꼴 주석, `PropertyEditRequest::tryFindMapKeyText` 가 읽기만 하는데 mutable 컨테이너를 요구한다, `SequencePlayerComponent` 원격 재생 순서가 주석에만 있다(playRemote 입구), `FrameProfilerToolEnableRequest` 두 인자가 같은 객체라는 약속이 주석에만 있다, `EditorFileTransaction::commit` 은 테스트만 부르는 래퍼, RenderDebuggerPanel.cpp:323 별칭 잔재.
  - 검증 담당 지적(72b2c3fe91): `AudioGraphViewModel.cpp:73` restore 가 `loadFromDetachedText`(검사 포함)로 되돌리기 글을 읽어, 잇기 전 중간 상태를 되돌리면 AudioGraphUndoSnapshot 오류와 함께 그래프가 비워진다 → 되돌리기 스냅샷은 검사 없이 읽는다. 머티리얼 그래프 등 다른 문서 모델 restore 도 같은 꼴인지 전수로 본다.
  - 검증 담당 지적(03188a59bb): `VisemeTrack::makePathForAudio`(VisemeTrack.cpp:425)가 `/voice/` 글자로 립싱크 원본을 고르고 `makeImportedID` 를 바로 부른다 → 정본 `AssetIdentityRules::makeOutputID`(정체성 규칙의 팩 포함 원본 줄이 고른다). Animation 층이 규칙 표(`getProjectRules`)를 부를 수 있는지 층 표와 대조한 뒤 옮긴다.
  - 검증 담당 지적(2bdcc8badd): "임시 도메인 팩 매니페스트 선언 + 색인 기록 + 되돌리기" 테스트 픽스처 세 벌(TestParkLayout · TestParkGameMode · TestInputMapViewModel) → Test/Framework 의 RAII 픽스처 하나(TestParkLayout 은 색인을 손으로 `install( previous )` 해 중간 REQUIRE 실패 때 빈 색인이 남는다). 게임 매니페스트가 쿠킹 한 번에 최대 세 번 읽힌다(고르기에 캐시).
  - 검증 담당 지적(310d4183d6 뒤): `GameNetSessionSubsystem.cpp:1012` 에셋 다이제스트가 이제 imported · raw 도메인도 보낸다(동작이 바뀜 — 런타임이 읽지 않는 raw 는 빼고 imported 는 넣는 쪽으로 정한다). Cooked 정책 개발 실행은 raw/… 를 못 읽는다(임포트 원본을 읽는 개발 도구가 그 정책에서 도는지 대조).
  - "콘텐츠는 Content 하나" 전수(통합, 이번 커밋 뒤 남은 것): `cmake/Modules/Build/OutputLayout.cmake:56` 의 `install(DIRECTORY Content)` 가 파생 뿌리를 담지 않는다(설치본이 느슨한 콘텐츠로 돌면 산출물이 없다 — 설치본이 팩만 쓰는지 정한 뒤 Derived/Imported 를 함께 담거나 줄을 지운다). 런타임 `PackManager::visitPacksWithFile` 이 `imported/…` 키를 마운트 도메인으로 찾지 못해 되풀이 찾기로 가고, 폴더 나열(`collectFolderEntries`)은 산출물 폴더를 나열하지 못한다(L3 남은 것 — 뿌리 도메인 키를 전체 키 찾기로 바로 보낸다).
  - w-t-refcheck-config 뒤: 도메인 기준 패턴(PackConfig `_split._listChunkRule._listPattern`)은 모든 도메인에 닿아 한 도메인의 옮기기로 고치지 않는다(지금 비었다). 에디터 옮기기 미리보기(`planAssetMoves`)의 바깥 참조 도메인 묶음에 설정 파일이 들지 않는다(고칠 목록에는 든다). 에디터 moveAsset 이 설정 · CMake 경로 칸과 glob 패턴을 고쳐 쓰지 않는다. 파이썬 있음 집합에 공유 저장소(`_store`) 산출물이 없다(.meta 산출물 표 밖 — 저장소만 가리키는 패턴은 C++ 는 통과, 파이썬은 건다). 쓰는 자리 칸(`_listWriteTargetField`)이 이름 표다 → 리플렉션 메타데이터(PROPERTY 인자 → 파서 표).
  - L7 병합(b1b65bd24c) 때 고친 것과 남은 것: 새 설정 참조 검사가 L7 뒤 아무것도 고르지 않는 패턴 여덟을 잡았다 — PackConfig 의 `game/*/*/…`(옛 playground/<미니게임> 층) 여섯은 `game/*/…` 로 맞췄다. Playground.json 의 UnitModels_JoinedFromName(`starskirmish/models/**` · `nilecity/models/**`)은 게임 규칙이 프리셋 팩 뿌리(game/hub) 아래로만 묶여 다른 게임 팩(game/starskirmish · game/nilecity)을 가리킬 수 없어, 임시로 PackConfig 에 `game/starskirmish/models/**` · `game/nilecity/models/**` 로 옮겼다(엔진 설정이 게임 팩 이름을 안다). "팩 루트 하나 전제" 할 일 갈래가 게임 규칙을 팩마다(프리셋 팩 + 매니페스트 의존) 묶으면 Playground.json 으로 되돌린다.
  - w-s-editqueue 뒤: 손 잠금 + vector 맞바꾸기 꼴을 Editor 밖에서 전수해 `LockedSwapQueue` 로. `FirstPersonCameraComponent` 화각 PROPERTY Max 171.9 가 `CameraFieldOfView` 상한과 다르다(킥 배율을 뺀 상한인지 보고 한 곳으로). 렌더 미리보기 키를 SceneKey 로 옮기는 몫은 w-s-render 가 맡았다.
  - w-s-declname 뒤: `TagIndex` 는 uint64 키로 둔다(TagID 키면 헤더 포함 상한, .cpp 로 옮기면 SW_GUARDED_BY 검사를 잃는다 — 가리키는 칸용 잠금 주석 매크로가 생기면 옮긴다). `LayoutSerializer` · `StateIOReflected` 가 `ObjectReadSession` 을 지나지 않아 읽은 뒤 처리기(태그 목록 정렬)가 돌지 않는다. 객체 읽기 끝마다 잠금 목록을 이름으로 찾는다(측정에 보이면 TypeInfo 에 묶는다). `TagComponent.InvalidTagWritten` · `TagContainer.EmptyTagRead` 가 같은 판정을 두 id 로 낸다. Layout 의 자기 자신 의존(나무 형식)과 마이그레이션이 채운 안쪽 객체에는 처리기를 부르지 않는다. 처리기 표를 형식 키로 미리 풀려면 TypeInfo 에 Engine 이 채우는 세대 캐시 칸이 필요하다(측정 뒤). SpawnDirector · ScavengerFacility 상태 배치 해시와 ARNA · ABIL 세이브 판이 올라 옛 상태 · 세이브는 거절된다(호환 코드 없음).
  - w-s-metrics 뒤: 버스 메시지를 받는 서비스 · 로직 여덟(Account · LiveOps · ServerDirectory · Matchmaking · Chat · MatchQueue · Social · CacheAccountPresence)이 "메시지가 왔으면 앞이 있다" 로 역참조한다 → 호스트가 `onServerBusMessage` 에 앞을 함께 넘긴다. `IServerService` 문맥의 `_pMetricRegistry` 포인터 → 참조. `initialize` 전 상태를 가리는 `unique_ptr<OnlinePushRelayLog>`(AccountService) · `_pMetricRegistry` null 검사(EconomyService). "없으면 안 센다" 꼴 셋(GameNetSessionSubsystem `linkMetricRegistry` · OpsHTTPEndpoint · ScopedMetricTimer). `hashed_string.h` 가 아직 Logger.h 를 끌어온다(RegistrationList 가 그 길로 받는다).
  - w-s-render 뒤: 호스트 ABI(`EditorAPI::getPreviewSceneViews`)를 거치는 미리보기 키 uint32 넷(`PreviewSceneView::_sceneKey` · `EditorRenderViewSubsystem` 제출 키 · `SceneSubsystem::updatePreviewScenes` 그린 키 목록 · `EditorPreviewViewport::_sceneKey`) → SceneKey. 캡처 키를 `SceneKey::makePreview` 에 빌려 싣는다(렌더러 열쇠 형식 — 활성 · 미리보기 · 캡처 — 을 따로 둘지). RenderPipelineAsset `pass._listOutput` string 이름 비교 여섯은 이름 판정 물결 3-4 와 함께. FrameExtensionHost 대소문자 거절 · GPUSceneBuilder 의 구멍 인스턴스는 장치가 있어야 돌아 단위 테스트가 없다(GPU 테스트 · 렌더 시나리오가 본다).
- Content 배치 재설계 남은 것(L7 이전 `migrate-content-layout` 뒤 — 게임마다 팩 `Content/game/<게임>/`, 허브 `game/hub` 가 게임 프리셋 팩 루트): ① 런타임(MinigameSubsystem · GameSettings · GamePackDataUtil)이 팩 루트 하나만 읽어 데이터 줄(카탈로그 · 미니게임 · 게임 설정)이 허브 매니페스트에 남았다 — 게임 팩 매니페스트로 옮기려면 미니게임 · 소유 데이터 찾기를 `<Depends>` 팩까지 넓히고 `owner` 칸을 팩으로 바꾼다. ② testbed 를 자동화 · 편집기 전용으로 선언할 쿠킹 · 패키지 칸이 없어 배포 패키지에 game_testbed.pack 이 담긴다(허브가 localplayers · smoketest 미니게임을 적는다). ③ 항상 담기 glob 의 `game/*/*/…` 줄(GameData · Maps · Input · 씬 패턴)과 Playground.json `UnitModels_JoinedFromName`(허브 팩 뿌리 아래라 이제 고르는 것이 없다)은 실제 쿠킹 목록을 전후로 견준 뒤 지운다. ④ 옮긴 원본 149 개의 산출물을 다시 임포트한다(`migrate-content-layout --clean-legacy-derived` 뒤 App --import-models · --import-textures · --import-heightfields). ⑤ `game/hub/credits.md` 한 장이 모든 게임의 줄을 든다 — 팩 · common 으로 나눈다. ⑥ common 으로 간 starskirmish 유닛 모델 원본 16 개는 `Content_Raw/common/models/` 바로 아래다(FolderLayout `<출처>/<묶음>/` 자리로). ⑦ 이전 명령 `migrate-content-layout` 은 모든 개발 기계에서 `--clean-legacy-derived` 를 한 번 돌린 뒤 지운다.
  - L1(w-d4-01) 남은 것: L2 — 임포터 · ImportedAssetStore · AssetImportDigestUtil(`syncOutputTable` 이 옛 배치 id 로 원본을 찾음, `/Content_Raw/` 표지 판정)을 새 자리 · `makeImportStampID` 로, TestImportedAssetStore id. L3 — PackCooker `readPackedIdentity` 는 `AssetIdentityRules::readIdentity` 사본(읽기 함수를 인자로 받는 한 형식), 팩 포함 원본 제외의 폴더 이름 판정, TestPackReachableSet · TestAnimationSet 의 `common/models/…`. L7 — `.gitignore` 17 줄 · ContentFolders.json 설명이 지운 `_listKeptDerived` 를 가리킴, `kContentRawFolder` static_assert. D4-01 빠진 것 — `CookInput::_contentHash` 0 = 없음 표지(기록 판 올림), 임포트 장부 · 자동 저장 원본 해시가 읽기 실패를 0 으로 접음, 쿠커 이름 `CookerId` 열거 · `CookJobDesc` 생성자 비공개.
- 이름 판정 제거 물결 2 ~ 5(약 33 갈래): 2-1 Duration `PROPERTY(Units=)` 필수 · 2-2 머티리얼 텍스처 번호 · 채움 칸(셰이더 형식 아님 — 리플렉션이 typedef 를 버림, C++ 선언 표 + 매크로) · 2-3 텍스처 `.meta` kind(이름 제안 없음) · 2-4 `Bin/SourceTree.json` · 2-5 에셋 종류 판정 · 2-6 EnumInfo::tryParseText · 2-7 줄 키 표 · DevCommandReply 원격 트리 · 2-8 · 2-9 · 2-10 · 2-11 의도 트랙 kind(옛 기록은 끊고 다시 녹화) · 2-12 · 2-13 에디터 잠금 · 복구의 pid 이름(→ FileSession) · 3-1 자동화 단계 속성 · 3-2 동반 경로 · 3-3 쿠킹 범위 · 3-4 첨부 `_role` 필수 + 첨부 이름 형식(RenderPipelineAsset 대소문자 6 곳) · 3-5 ~ 3-10 · 3-11 `"_generated"` 표지(훅 정책 파일 바꿈 승인됨) · 4-1 AutomationTarget · 4-2 편집기 핸들 · 4-3 에셋 위치(Content 재설계와 합침) · 4-4 HandRead · 4-5 · 4-6 · 4-7 카탈로그 칸(`isGradientChannel` 포함) · 5-1 파서 계약 · 5-2 팩 priority/patchOf(낸 팩 없음, 호환 코드 없이). 계획 원문은 각 물결 착수 때 naming-rules 보고에서 다시 뽑는다.
- 결함 물결 5D(25 갈래: Scene subsys · Dev · Game client · Samples · Online · Plugin · Runtime · Kits 9) · 6D(7 갈래).
- 공용 형식 일괄 전환 남은 것: 개발 명령 응답(DevCommandReply) 호출부, 카탈로그 `required()` 전환.
- 후속: EngineFrameContext 시계 나머지 호출자(입력 녹화 · 개발 세션 입력) GameSeconds/RealSeconds, UI 재귀 깊이(UIPaintContext · UINavigationSolver · collectRecursive), 전역 변수 범위 선언(GV4 와 함께), 푸시 토픽 키 `readClaimWindowEndMs` ServiceKey 로(만드는 쪽을 "%p/%t/%x" 로), 검증된 순위표 보드 id 칸 형식(호출마다 optional 분기를 없앤다), 채팅 탈퇴 다시 돌기 비용(참여자 → 채널 색인), 머티리얼 그래프 생성물을 머리 없이 다시 쓰는 명령, TaskNodePool Task 태그 범위 SW_CHECK_INDEX 크래시, 태그 선택기를 나무로.
- Linux 검증은 사용자가 요청할 때만.

## 0. 구조 개편(사용자 요청 2026-12-04)

목표: 최상위를 `Core` · `Foundation`(새 층: 반사 몸통 · Network · Compression · AsyncIO · 오브젝트 핸들) · `Engine` · `Game`(GameFramework + Games) · `Editor` · `Dev`(EngineDev + DevTools + GF/Developer) · `Host`(App · Server · ModuleManager · ModuleAPI) · `Programs` 로 나눈다. 높이(Core → Foundation → Engine → Game → Host)와 종류(Runtime → Dev → Editor) 두 축이고, 한 칸은 높이 · 종류가 같거나 낮은 칸만 include 한다. 배포에는 Runtime 만 든다. Dev 기능은 배포에 들지 않는 DLL 로 두고 데코레이터 · 관찰자로 붙으며 핫 리로드된다(Web 은 정적 링크). 반사는 Foundation 위 모든 층이 쓴다. 단계마다 그 단계가 옮기는 파일의 이름(함수 · 변수 · 형식 · 매크로 · 설정 키)도 고친다. 반사가 Core 에 못 드는 까닭은 ReflectionParser 가 Core STATIC 을 링크하기 때문이다.

나. Foundation 층
- Engine 의 파일 단위 층 예외 18 개를 끊는다.

다. 최상위 이동(폴더별 병렬)
- 층 낱말에 맞춰 모듈 id `GF_*`(895 곳 · 매니페스트 107 개 — 파일 이름이 `_name` 과 같아야 해 매니페스트를 함께 옮긴다) · 문자열 `"GameFramework"`(147) · Engine/Network 의 `GameNet*`(614) 이름을 고친다. 세이브 · 쿠킹본 · 와이어에는 모듈 이름이 실리지 않는다. 새 접두어는 `Game_`(`GF_Server_X` → `Game_Server_X`)이고, 이름을 글자로 읽는 `Scripts/common/module_manifest.py` 의 `KIT_SHARED_MODULE` 정규식 · `find_kit_target_pairs` 와 Config · Content 의 `GF_` 글도 함께 바꾼다(generated 파일은 다시 생성).
- 내보내기 매크로(`SW_GAME_API` · `SW_DEV_TOOLS_API` 등)를 헤더마다 복사한 3 갈래 조건문 대신 CMake 가 정의하게 한다(언리얼 UBT 의 `<MODULE>_API`): `sw_configure_dll_exports` 를 넓혀 짓는 쪽 PRIVATE 내보내기 · 쓰는 쪽 INTERFACE 가져오기 · 정적 구성 기본값을 주고, PCH 를 나눠 쓰는 키트 매크로 넷은 `sw_set_target_defs_header` 헤더에서 덮는다. 먼저 정할 것 둘: `ModuleManagerAPI.h` 의 `makeHostDevLayer` 선언 자리(배포 호스트는 DevTools 를 링크하지 않는다), 라이브러리를 링크하지 않고 소스를 직접 컴파일하는 타깃(EditorTest 등)에 줄 값. 리플렉션 파서의 `-D` 목록도 같이 고친다.
- 키트 · 게임 하위 폴더 이름 규칙(Runtime · Client · Server · Dev · Editor)을 lint 로 세운다.
- `Host/ModuleManager` 를 하는 일로 나눈다: `GameModuleManager`(프레임 루프 · 기동 · 장치 교체)는 게임 호스트 루프로 이름을 바꾸고(언리얼 `FEngineLoop`), 모듈 로드 방식은 상속(`DynamicGameModuleManager` 8 · `EditorGameModuleManager` 13 재정의) 대신 멤버로 든 로더 인터페이스(정적 · 동적 · 에디터)로 바꾼다. Dev 만 쓰는 `ModuleLibrary` · `ModuleCatalogLoader` · `EditorAPI` 는 Dev 로, `DeviceChangeSequence` 는 렌더 쪽으로 옮긴다. 등록 장치 통합 갈래 뒤에 한다(`ModuleRegistrarHeads` 가 겹친다).

라. 정적 등록 · 서브시스템 단일화
- 등록 장치 정본은 저장 `RegistrationList`(값 소유 `addOwnedLogged` · 덮기 그림자 `addOverride` 포함) · 형식 있는 읽기 `NamedEntryRegistry` 다. 지연 사슬 `ModuleObjectRegistrar` 는 `Core/Registry` 로 내렸다. 남은 몫: 즉시 등록자 `StaticRegistrar`(정의 65 파일 · 테스트 3 파일)를 그 지연 한 벌로 모은다. 쓰는 곳은 매크로 셋(`SW_DEFINE_STATIC_REGISTRAR` · `SW_STATIC_REGISTRATION` · `SW_DEFINE_NAMED_ENTRY_REGISTRAR`)을 거치므로, `StaticRegistrar` 를 `ModuleObjectRegistrar` 파생(attach 에서 올리고 자리를 기록, detach 에서 거절 안 된 것만 내림)으로 바꾸면 대부분 따라온다. 그 전에 둘을 한다. (1) 엔진을 세우지 않는 실행(Core 테스트 러너 `TestRunner::run` 의 `collectRejectedStaticRegistrations` 앞, `Programs/ReflectionParser`)도 사슬을 걷는 Core 함수를 부르게 한다. 엔진 쪽 걷기는 `engine::registerHostLibraryTypes` 다. (2) 그 표를 Reflection 기동보다 먼저 읽는 곳(명령줄 · commandlet · 로그 등)을 표마다 찾아 걷는 시점을 앞당기거나 즉시 등록으로 남길 근거를 적는다. 그 뒤 `RegistrationReloadScope` 를 지운다. 쓰는 곳은 `ModuleHotReloadManager` 1 · `TypeRegistry` 2(짧은 이름 대체) · 테스트 3 파일이고, 목록 그림자는 `addOverride` 가 계속 쓴다. 가변 정적 예외 259 줄 가운데 등록 장치 몫은 약 10(SQL 드라이버 손 등록자 둘 · `EngineSubsystemRegistration` s_list 등)이다.
- 서브시스템 종류(여섯 이상)와 상향 호출 칸 다섯 벌(ObserverSlot 약 80 곳 등)을 정리한다. 모듈 오름 · 내림 알림 짝(`TypeRegistry::subscribeModuleTypesRegistered` · `subscribeModuleUnloading`)도 센다. 정본 등록 장치는 실행 중에 지은 항목과 문맥 포인터(`_pBoundFunc` · `_pContext`)를 받아야 한다.
- 책임이 많은 형식을 나눈다(조사 2026-12-05, 표는 이 줄의 후보): `GameObjectManager`(메서드 158 · 프레임 단계 18), `ModuleHotReloadManager`(의존 정렬 · 섀도 복사 · 빌드 이벤트 · 폴더 감시), `UISubsystem`(멤버 45 · 메서드 101 — 화면 스택 · 문서 · 입력 캡처 · 페인트), 가상 함수 몇 개를 바꾸려고 상태 있는 구체 기반을 상속한 파생 28 개(`MeshComponent` · `FractureBaseComponent` · `GamepadDevice` 계열 포함 — 조합으로), 이름과 하는 일이 다른 형식 9 개. 배포 폴더인데 Dev · Editor · Programs 만 쓰는 형식 37 개는 Dev 로 옮기고(반사로 만드는 컴포넌트 · 위젯 약 15 개는 원문으로 가린다), Test 만 쓰는 66 개는 죽은 코드인지 가려 지운다.

마. Dev 분리와 핫 리로드
- Dev 기능 등록 뼈대: Dev 기반 DLL(등록부 `DevFeatureRegistrySubsystem` · 모듈 리로드 · 파일 감시, 리로드 안 함)과 영역별 Dev 기능 DLL(매니페스트 Dev, 핫 리로드), `SW_DEV_FEATURE` 등록 줄, 해제 토큰 묶음 `DevFeatureLease`, 프레임 경계에서만 바꾸는 `DecoratorSlot<T>`.
- 견본 Dev 기능 DLL 과 시나리오: `module.reload` 앞뒤로 명령 · 관찰자 · 데코레이터가 다시 붙는지, 매니페스트에서 빼면 모두 떨어지는지 본다.
- DevCommand · DebugHUD 등록부를 Dev 로 옮긴다.
- RHI 디버그 이름 · 마커 · bindless 검증(약 36 줄 / 25 파일)을 검증 RHI 장치 데코레이터로 옮긴다(백엔드별 병렬, 감싸기 전후 프레임 시간을 잰다).
- FrameCapture 를 Dev 로 옮기고 렌더러 확장점 뒤로 둔다. Core 메모리 · 태스크 프로파일 훅을 관찰자로, StateIO 검증을 검증기 인터페이스로 바꾼다. 런타임 트리의 `Dev/` 폴더(Engine 1 · GF 43 · Games 32)를 Dev 기능 DLL 로 옮긴다.

바. 반사로 바꾸기(폴더별 병렬)
- Engine 의 Serialization · Config · Content · Behavior 폴더에 남은 손 열거 이름 switch · 표 · 이름 함수를 `ENUM()` · `getEnumName` 으로 바꾼다(다른 폴더는 끝났다). 철자가 와이어 · 설정 · 데이터 · 명령 인자 · 바깥 표준 값이라 열거자 이름과 다른 것은 남긴다: HTTPMethod · HealthState · AudioSpeakerMode · AdminRole · ScheduleConditionClause · CrashReport 둘 · ContainerKind · FunctionNetRole, 명령 인자 NetEmulationDirection(`net.emulation up`) · UICorner(`hud corner topLeft`), 바깥 표준 PluralCategory(CLDR) · MetricRegistry 종류(Prometheus) · MaterialGraphValueKind(HLSL 형식), 와이어 SocialPresenceStatus(`in_game`).
- `Source/Dev/Game` 의 등록 184 줄 가운데 찾기 → 게터 → 변환만 하는 감시 값과 함수 하나를 부르는 명령을 런타임 헤더로 옮기고 Dev 파일을 지운다. 필드 하나면 `PROPERTY( Watch )`(getter 도 지운다), 계산하면 `FUNCTION( Watch )`, 명령은 `FUNCTION( DevCommand )` 다(장치 `ReflectedDevEntrySubsystem`, 옮긴 것 `Save.Written` · `Save.Loaded` · `Minigame.LeakCount` · `Minigame.RestoreCount` · `Zone.SinkVisual` · `game.save` · `game.load`). 남은 `SW_AUTOMATION_GETTER_WATCH` 287 줄은 대상 없이 씬의 첫 컴포넌트를 읽으므로, 옮기려면 반사 감시 값에 "대상이 없으면 활성 씬의 첫 컴포넌트" 규칙을 먼저 더한다(매크로 모양은 갈래 w-macros 가 고친다). 벽시계 감시 값을 옮기려면 `FUNCTION( Watch, Clock = Wall )` 칸을 더한다. 지금 `#include "Game/…"` 는 75 파일 382 줄이고, 줄어드는 만큼 기준선을 둬 늘지 않게 막는다.
- 손 상태 직렬화(약 228 파일)와 필드 목록을 두 번 적는 `serializeGameState`(44)를 반사 직렬화로 옮긴다.
- 이름 정리 남은 몫: `…Runtime` 4 형식(`EditorOverlayBarRuntime` · `FighterRuntime` · `HidingGhostRuntime` · `NodeRuntime`)은 `…State` 형식이 이미 있어 겹친다. 뜻을 가려 합치거나 다른 꼬리(`…Live` 가 아닌 업계 용어)로 바꾼다.

## 1. 통합 빌드에서 할 일(메인 폴더)

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든을 함께 다시 뜨고, flowterrain 카메라가 바뀌었는지 본다.
- 처음 확인할 것을 돌린다: TestNetTransport(epoll · IOCP), 응답 형식 복사 불가(Linux · Android 전용 TU), 대소문자만 다른 include(Linux), dzn 체인 `RHI.PipelineFeatureMissing`, DX11 디버그 레이어의 RAW → BUFFER_STRUCTURED 되읽기 복사(passvisibility · vfxgpumeshslots), load.locomotion2d 가 8 명을 그리는지.
- 그림을 본다: 카메라 흔들림, 메시 모디파이어 노이즈, RigIK 방향(-q), TAA · 구름 기록 칸, 픽셀 마을 스프라이트 이름(`walk_Down`). `-gv_transientAliasing=0` 로 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 묶음을 돌린다: `net-pair`(mmo · match · respawn), `lockstep-pair`, `online-local run`, `telemetry-local`, Server · Shipping · 웹 · Android 구성 링크.
- 네 백엔드 체인을 `-rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- `--cook-shaders -webgpu`(vfx_simulate · mesh_morph · scene_voxelize)를 돌리고 DX11 GPU 컬링 뒤 `#if DX11` 갈래(vfx_simulate.hlsl:446 등)를 본다.
- `Test/Integration/Pack/RunCookedContent.cmake`(A-13 [36])를 돌리고 모든 쿠킹에서 `PackCookNoIdentity` 0 을 본다.
- `py -3 -m Scripts server-image` 를 돌린다.
- 모델 전체를 다시 임포트하고(`.mesh` 판), `--gather-text` 결과를 커밋한다.
- 슈터 적 풀링(K-11 [50]): `enemydeath` · `dismemberment` · `effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- impostorforest 여유(9.1 %/10 %)가 네 백엔드에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 옮긴다.
- 허브 nilecity 입구 자리(z=60)가 허브 땅 안인지 본다.
- 모듈 관리를 본다: configure 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간, Linux-Fuzz 빌드와 `Fuzz.SaveHeader.Smoke`, 서버 Dev 기동(개발 콘솔 · `-gv_serverStartPaused`), 게임 모듈 핫 리로드 뒤 `SceneObjectStateRestored`.
- 웹 · Android configure 를 돌린다(R5).

## 2. 결함 수정

- clang-tidy 결함 검사 남은 몫을 `tidy --out` JSON 으로 다시 세어 검사별 갈래로 나눠 고친다: 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트, 분석기의 널 · 미초기화 경로.
- Wayland 키 반복(repeat_info 를 버림)을 만들고, 키 반복 판정을 `InputSubsystem` 한 곳으로 모은다. Win32 만 채우는 `RawInputEvent::_modifierMask` 는 지운다.
- Linux · Android 메모리 상한이 cgroup 한도를 읽게 한다.
- 크래시 · 텔레메트리: 로그 꼬리 읽기에 상한이 없다(`readTail` 입구, engine-22 T7). `TelemetrySubsystem` 에서 스풀 · 크래시 시동을 떼어 낸다(T10).
- 상한 없는 `EventBuffer` 41 곳 가운데 알림용 5 곳만 `NotificationBuffer` 로 옮겼다. 나머지 36 곳(`MatchQueueLogic` · `LiveOpsLogic` · `RESPConnection` 등)을 응답용인지 대조해 옮긴다. 작은 요청이 큰 신뢰 응답을 부르는 키트 메시지(하우징 `PlotSnapshot` 등)를 같은 눈으로 본다.
- 저장소 레코드 본문(`ServiceRecordUtil::encode` 의 `outBytes`, `ServiceRecord._bytes`)이 지우지 않는 평문 vector 라 비밀번호 해시 · 토큰 요약이 남는다. 개발 명령 `net.ticketconnect` 인자 벡터도 평문이다.
- `ModSession.cpp:312` 가 `mountPatchPack` 이 실패해도 계속 간다. 모드 팩이 선언한 크기와 실제로 풀린 크기가 같은지 `PackReader` 에서 본다.
- "확인한 뒤 실행" 경합: `Source/Editor/Common/Asset/EditorFileTransaction.cpp:85` 이 대상이 있는지 본 뒤 `copyFile` 을 불러 그 사이 생긴 파일을 덮는다(덮지 않는 복사 모드로).
- 되돌리기 글 적용 `applyDocumentText` 가 `void` 라 실패를 되돌리기 층이 모른다(패널 50 여 곳, 계획 E1 과 함께). 속성 격자 새 원소 칸 `_mapContainerAddText` 가 256 고정 버퍼다.
- 세이브 값을 빼기 반복으로 감는 곳이 더 있다: `KinematicVehicleMotor.cpp:385` `_nitroGauge`, `WesternLawState` `_unseenTime`. `RateAccumulator` 로 옮긴다(걸음 거리 · Conquest 생산 주기는 옮겼다).
- 탈퇴 정리 훅을 내놓는 온라인 키트 11 곳(Account · Social · Matchmaking · Chat · Mailbox 등)의 캐시 잔재와 TTL 없는 캐시 키를 점검한다. 핫 리로드한 상품 카탈로그가 기동 때의 화폐 검사를 거치지 않고, 상품이 정의에 없는 자산(item. 등)을 발행하는지 카탈로그 사이 교차 검증이 없다. 파티 초대가 대상 계정이 있는지 보지 않는다.
- Overworld 워프 · 조우 요청을 받을 쪽이 없어 요청 표지가 세이브에 실린다(맵 전환을 여는 경로가 생길 때 잇는다). 아직 올라오지 않은 복셀 청크도 빈 칸이라 그 위의 몸이 떨어진다.
- 자동화: `module.reload` 실패 연쇄의 음성 테스트, `CaptureWindow` 가 가려진 창에서 지는지 자동 확인.
- 테스트가 없는 보안 고침: 파괴 복제 스냅숏 간격 · Shipping 해시 생략(실제 파괴 사건 · 배포 구성), 씬 오브젝트 쓰기 실패가 세이브를 실패로 돌리는지(`SceneObjectWrite::ObjectFailed`), 그래프 패널 · 프리팹 `exitFrame` 의 못 읽음 · 루트 없음. 비밀을 품은 구조체가 통째로 orphan 이 되는 경로는 남았다(JSONFields 재귀 검사가 앞에서 막는다).
- 지우기 · 읽어 올리기를 폴더에 가두는 곳이 글 판정(`PathText::isPathUnderRoot` 23 곳 · `FileUtil::makeRelativePath`)만 해 폴더 안 링크로 밖을 가리키면 지난다. 파괴 · 업로드 자리를 대조해 `FileUtil::isPathUnderFolder` 로 옮긴다.
- 개발 명령 · 디버그 채널: `ServerDebugControl.cpp:158` 이 틀린 `step` 인자에 경고만 남기고 OK 로 답한다.
- 메시 입구: `Mesh::setSkin` 이 불일치면 로그 없이 스킨을 지우고 LOD 0 관절 번호를 보지 않는다. `setMorphTargets` 는 범위 밖 차이를 버리고, `requireCPUVertices` 는 오류 로그 뒤 이어 간다(호출 24 곳). `reloadShared` 는 정점 애니메이션이 있는 메시에서 `setLODs` 에서 질 수 있다.
- RHI 남은 몫: D9 회귀 테스트, D13(`RHIRenderPassBeginInfo::colors` 4 개 초과 · `initAllForDevice` void · DX11 `resizeSwapChainBuffers` (void)), D19(능력 · 뷰포트 · 스왑체인 서술의 허용 쪽 기본값), DX12 입구 18 곳 · GL `_bInitialized` 입구 20 곳이 기록을 조용히 버림, D3D11 `createStructuredBufferResource`(:160 · :296) · Vulkan `recordBufferCopies`(:244) uint32 합, `D3D11RHIDevice::destroyTextureNative` 의 take 앞 정리, 정점 · 인덱스 시작이 크기를 넘는 것을 공통 입구에서 거절, WebGPU 프레임 펜스 콜백의 CallbackCancelled.
- 렌더러: `FrameRendererSubsystem::initializeSubsystem` 이 `findRHI()->getDevice()` 를 검사 없이 부른다. `TextureCache::ensureStandInTextures` 가 `_standInMutex` 를 쥔 채 `acquire` 를 부른다(잎 잠금 위반). 원시 입력 녹화 `maxFrameCount` 0 이면 상한 없음, `LightProbeVolumeComponent::computeLayout` 상한 넘는 격자가 조용히 프로브 0 개.
- 입력: 콜백 안에서 액션을 만들면 `_listActionEntry` 재할당으로 방송 중 델리게이트가 옮겨진다(주소 고정 액션 저장소). `rebindWithResolution` · `hasBindingConflict` 가 해시 순서로 훑는다.
- 수학 · 전역 변수: `MathUtil::abs` 가 부호 있는 최솟값에서 UB 다. bool · int32 · float32 · enum 전역 변수가 맨 변수라 다른 스레드 쓰기와 경쟁한다(GV4, 변수 약 200 · 68 파일). `GridTopology::toCell` · `getNeighbor` 단언 뒤 배포 UB, `toIndex` 격자 밖 좌표.
- 물리 · 내비: Jolt 다시 짓기 안의 실패(`CreateBodyWithID` · `CreateConstraint`)를 되돌리지 못한다. `NavMeshGeometry::add*` 가 void, `NavConvexVolume` 점 유한성, `INavMesh::initialize` 의 areaTable 미사용(NV26).
- 오브젝트 · 씬: 공간 색인 층 열쇠가 서술자 주소라 모듈 재적재 뒤 옛 층을 쓴다(정의 10 곳). 레이어로 껐다 켠 상태 보관 오브젝트가 보관 표에서 빠진다. `SceneSettings::validate` 가 레이어 이름의 쉼표만 막는다.
- 창 · UI: 시한 넘긴 스플래시 스레드가 `XOpenDisplay` · `wl_display_connect` 안에서 멎으면 join 이 기다린다. X11 `discardQueuedPropertyEvents` 가 다른 속성 알림도 버린다. UI 인스턴스 트리 재귀(`UIPaintContext` · `UINavigationSolver` · `collectRecursive`)에 깊이 상한이 없다.
- 키트 시계 남은 곳: 트램펄린 아레나 `-1000` 마법값 둘, KartRace `_firstFinishTime` 음수 표지, `_time += dt` 꼴 Kits 13 · Game/Runtime 12 곳(고정 걸음이면 `StepCount`), `MetroidvaniaDuelist::kNeverPressed` · `AIDirectorIntensityModel::kNeverFought` · 입력 `kNeverPressedSentinel` 은 `optional<float32>`, `BattleRoyaleZone` 손 진행률은 `Countdown::getProgress`.
- fixed_string 기본 대입 · 이어 붙이기가 잘라서 경고한다(266 파일 718 곳). 대입 자리를 `try_assign` · `assignTruncated` · `assignFormat` 으로 나눈 뒤 멈춤으로 바꾼다.
- 서버 기동 · 명령줄: `-workers` 범위를 명령줄 인자 표(Min · Max 칸)가 보게 한다. `AudioSubsystem::initialize` 의 다시 열기 간격 검사가 `AudioSettings::validate` 와 따로 있다. `PackPatchTrust::resolve` 의 NotConfigured 갈래는 부르는 곳이 없다.
- Task 메모리 태그 범위에서 만든 `TaskNodePool` 을 다른 스레드가 풀 때 `SW_CHECK_INDEX`(4/4)로 죽는다. 원인을 찾는다(테스트는 노드 수 단언으로 되돌려 두었다).
- 카탈로그 `<Rules>` 가 RTS · SRPG · CreatureLife 에서 세는 줄로 남아 규칙만 적은 파일이 로드에 성공한다.
- Economy · Admin 의 deleteAccount 가 저장 키를 손으로 조립한다(`ServiceKey` 로).
- 머티리얼 그래프 생성물(`shaders/matgraph` · `*.gen.material`)을 머리 없이 다시 쓰는 길이 없다. `App --cook-shaders -unattended` 는 `-cooked-dir` 없이 `ShaderCooker.ShaderCookNeedsCooked` 로 지고, 다시 쓰기(`MaterialGraphGeneratedPaths::refreshAll`)는 에디터 에셋 동작만 부른다. 명령 하나를 두고 `Scripts/verify/syntax.py` 916 줄 · `docs/agents/Rendering.md` 84 줄의 안내를 그 명령으로 고친다.
- 팩 청크 목록에 서명이 없고 내용 해시가 FNV-1a 다(w-d4-02). 암호 해시와 서명으로.
- `Scene::getOrAssignFileID` 가 const 인데 씬을 바꾼다. `captureSnapshot` 을 expected 로(w-d4-13).
- 셀 색인만 읽은 씬은 `SceneFileIDTable::isHeld` 가 상한 아래 파일 id 를 모두 보류로 답해 지운 오브젝트의 ObjectMissing 판정이 꺼진다. 쿠킹본 셀 색인에 파일 id 목록을 실어 `recordHeld` 로 올린다.
- 서식 쓰기 남은 몫(w-format-overflow): 상수 포인터 · 열거 이름으로 만든 키 · 자동화 표지 · ImGui ID 는 길이를 형식으로 못 봐 자르는 이름으로 옮겼다(넘치면 찾기 실패, 사용자 이름 뒤 ID 는 잘림). 서식 글 자체의 길이는 C++17 형식으로 막지 못한다. 같은 일을 다른 표지로 하는 곳 셋(AutomationRunTitleInput::truncateUTF8 · DebugReplyLine · formatLowLevelMessage)을 하나로.

## 3. 단일화

- 통합 빌드 뒤 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.
- 파생 스폰 열쇠를 강형(`DerivedKey`)으로 바꾸고 `Component::spawnDerived` 한 길로 모아 `recordDerivedSpawn` 을 비공개로 돌린다(날 uint64 열쇠 13 곳).
- `serializeGameState` 44 곳이 `SW_CODEC_STATE` 표지와 같은 목록을 두 번 적는다 — 표지 하나에서 직렬화를 만든다.
- 자동 플레이 조종 동기화 4 벌과 뷰 동기화 모델 셋을 하나로 모은다.
- 개발 명령 인자 개수 검사(`invalidArguments()` 266 곳 / 93 파일)를 사용법 글에서 최소 · 최대를 구해 `DevCommandRegistrySubsystem::run` 입구에서 한 번 하게 한다.
- 그래프 문서 기반(`EditorGraphDocumentPanelBase`)을 쓰지 않는 그래프 편집기 2 개를 옮긴다: `MaterialGraphPanel`(미리보기 패널 파생이라 두 기반이 `EditorDocumentPanel` 에서 겹친다. 미리보기를 멤버로 내리거나 미리보기 기반에 그래프 캔버스를 더한다), `GimmickGraphPanel`(문서 패널이 아니다. 문서로 열 대상부터 정한다).
- 서버 HTTP 프로토콜 엔진 `HTTPClient`(1.1) · `HTTP2Client` 를 ALPN 으로 고르는 클라이언트 하나로 모은다(소유 묶음은 `OwnedClient` 하나로 모았다).
- Source 의 sleep 폴링 루프 25 곳을 조건 변수 · 이벤트 · 완료 알림으로 바꾼다(일부러 쉬는 15 곳 — 재시도 · 물러나기 · 틱 · 프레임 맞춤 · 고장 흉내 — 은 남긴다): Core `PosixProcess.cpp` 624 · 761, `WindowsProcess.cpp` 852, `WindowsCrashHandlerProcessHook.cpp` 260(`s_hReportFinished` 가 있다) / Dev `AutomationHangWatchdog.cpp` 207, `AutomationPerBackend.cpp` 798 / Editor `EditorNetPlaySessionSubsystem.cpp` 822 · `.h` 182 / Engine `OpenGLRHIDevice.cpp` 1136, `DebugChannel.cpp` 238 · 300 / Foundation `IOUringAsyncFileIOBackend.cpp` 266, `IocpAsyncFileIOBackend.cpp` 166, `NetEndpoint.cpp` 765, `INetTransport.cpp` 23 · 169, `IocpStreamTransport.cpp` 755 · 850 / Game `AccountTicketSubsystem.cpp` 118, `PasswordHashQueue.cpp` 189, `RESPCacheStore.cpp` 758, `LocalStoreChannel.cpp` 120, `LocalPlatformServices.cpp` 157, `ServiceStore.h` 574 / Programs `LoadBotLocalServer.cpp` 54.
- Engine 에 남은 손 인덱스(`y×폭+x`)를 `GridTopology` 로 바꾼다: `TileChunkGrid` 2 곳, `NavMeshGeometry` 3 곳(셀 시작 배열은 +1), `TerrainHeightfield` 스플랫 7 곳(텍셀 × 채널 폭).
- 서버 사이 공유 고정 창 카운터(캐시 INCR + TTL, `LoginLogic::recordAttemptInWindow`)를 `Runtime/Online/RateLimit/Server` 정본으로 올리고, 서버마다 따로 세는 파티 초대 한도(`PartyLobbyLogic` 의 `TokenBucketMap` 둘)가 쓰게 한다.
- `PackReachableSet.cpp:86` 의 `kListSeparators` 손 나누기를 `StringUtil::forEachToken` 으로 옮긴다.
- 통합 끝에서 새로 갈라 `PassConstant` → `EngineConstant` 개명, `rename-symbol --reapply --dry-run` 의 옛 이름 75 개 확인, HousingLayout 류 배치 제외 칸 찾기를 한다.
- Vulkan 핸들 소유 형식 `VulkanOwned<T>`(멤버 선언 순서로 해제)를 두고 손 해제 사슬 · `abandonReleases()` 두 번 부르기를 지운다.
- 같은 일 두 벌: 형상 `MergedMesh::merge` · 메시 `CharacterMeshUtil::mergeMeshes`(메시 수준 하나로), 리매핑 파일 형식 `<UserBindings>` · `DebugKeyActionsSubsystem` `<bind>`, 입력 맵 세 목록을 한 구조체로(G2), 2D · 3D 강체 컴포넌트 몸통(S11).
- 표에 없어 만들지 않은 공용 형식을 정한다: 컴파일 타임 형식 키(TaskValue), 씬 오브젝트 소멸 구독(id 키 서브시스템마다 덜어 내기), 정렬 · 겹침 없는 목록(PackChunkManifest), 강형 FileID · WideFileID, 정수 전역 변수 범위 선언, 빌드 타깃 열거, RHI 필수 · 선택 기능 표(`RHIRequiredFeature`, 다섯 백엔드), 상태 바이트 레이아웃 선언(쓰기 · 읽기를 한 선언에서), RHI 텍스처 한 변 상한 상수, WebGPU 콜백 userdata (장치 세대, 시리얼) 등록표.
- 태그 선택기 `DeclaredNameCombo<TagID>`(속성 칸 · CallInEditor 인자)를 이름순 납작한 목록에서 `TagRegistry` 의 부모 · 자식으로 접고 펴는 나무로 바꾼다(언리얼 GameplayTag 선택기). 플래그는 계층이 없어 목록 그대로 둔다.
- `PrimitiveRegistry::getAll` 을 `MeshComponent*` 로 바꿔 `SceneVoxelizer` 의 `static_cast` 를 지운다. 레지스트리 버퍼 표 키를 열거자로 바꿔 `getEngineStructuredBufferKey` 의 `g_` 떼기를 지운다.
- 렌더 이름 칸을 `hashed_string` 으로: 패스 이름(`_name` · `_resolvedName`)과 프레임 그래프 자원 이름 칸 넷(`_name` · `_listIndirectArgs` · `_listCopySource` · `_listCopyDestination`).
- Windows 핸들을 손으로 닫는 곳(`CloseHandle` 8 파일 33 곳)을 `ScopedWindowsHandle` 로 옮긴다(이동 지원부터). `Engine::update` 가 받는 게임 시간을 `GameSeconds` 로.
- 문서 입구 깊이 256 과 자산별 깊이 상수 약 10 곳을 `ReadLimits` 로 옮긴다(가장 큰 자산을 재 XML · JSON 읽기 전체의 개수 · 바이트 상한부터 정한다).
- 조건식 컴파일 뒤 `forEachCall` 로 인자를 따로 대조하는 곳(`AssetTags::compileTest` · 지역 `compileExpr`)을 칸 형식으로 모은다(어트리뷰트 이름 등록표가 먼저 있어야 한다).
- 커브 편집기 `isGradientChannel` 이 칸 이름을 글자로 비교한다(w-d4-14). 이름 판정 제거 계획 4-7(카탈로그 칸 반사 표지)로 옮긴다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 5. 성능

- vector<uint32> 65536 복사(8.5M ns/1000)가 STL(6.1M)보다 느리다. 잡아 둔 용량에 대입하면 5.6M 이고 할당 · 해제만은 21k 라, 해제 때 힙이 페이지를 돌려줘 새 블록 첫 쓰기마다 페이지 폴트가 나는지 힙 되돌림(purge) 설정으로 재 본다(할당 헤더 48 B 가설은 65524 개 측정으로 버렸다). small_vector size · capacity 4 바이트는 좁히는 변환 약 50 곳이라 빌드하며 한다(`Ninja-Release-NoChecks` bench 5 번 중앙값, 잡음 10 %).
- 엔진 pch 줄이기: `Engine/Base/EngineSharedPch.h` 가 아직 담는 일곱(deque · map · set · unordered_set · FileUtil · fixed_string · SpinLock, Core pch 에서는 뺐다)을 빼려면 header-include-limits 에 걸리는 다이어트 헤더 약 15 개(ConfigSubsystem.h 7 · Scene.h 4 · Wallet.h 3 · FrameRecorder.h 3 · GameInstance.h 2 …)부터 .cpp · 전방 선언으로 줄인다. 쓰는 곳 직접 include 는 들어가 있다(엔진 pch 83 -> 68 예상).
- `RegistrationList.h`(1,359 TU)를 `NamedEntryRegistry.h` 에서 뗀다. `SW_DEFINE_NAMED_ENTRY_REGISTRAR` 의 생성자가 `registerEntry` 주소를 잡아 헤더를 읽는 TU 마다 목록 정의가 필요하다. 생성자를 의존 기본 인자 템플릿으로 바꾸고, 결과 · 정책 열거 · `StaticRegistrar` · 전방 선언을 작은 헤더로 내린 뒤, `getEntries()` 를 인라인으로 부르는 헤더 10 개와 등록 · 찾기 TU 에 include 를 더한다.
- 내비 긴 경로 탐색이 한 갱신에 몰린다(w-d4-03). 프레임 예산으로 나눈다.

## 6. RHI

- WebGPU 의 그리기마다 `findBindGroup` 해시 + 맵 검색을 동적 오프셋 + 더티 비트로 줄이고, 잠금 없는 `WebGPUBindGroupCache` 가 병렬 기록에서 불리는지 확인해 막는다.
- DX11 `readReadbackBufferNative` 의 잠금 구간을 줄인다.

## 7. Linux

- `.linux` 골든을 다시 뜬다. 2026-12-04 체인에서 빈 장면까지 거의 모두 100 % 차이(평균 거리는 작다)이고 기록 없는 골든이 30 개 남짓이다. 같은 날 WSL D3D12 드라이버(`/usr/lib/wsl/lib`)가 바뀌었고 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽었다. 표본을 눈으로 본 뒤 `chain --record` → `goldens` 로 뜬다.

- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `playground/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Playground.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 9. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer(Kenney 원본), VFX 25 종(MIT, 시트로 굽기)을 받는다.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로 바꾼다.
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `Content_Raw/common/models/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 10. 에이전트 도구

- 작업자 지시문에 매번 붙이는 상용구(C++17 · 빌드 금지 · 커밋 양식 등 9 문구)를 공식 문서로 확인한 SubagentStart 훅 주입으로 옮길 수 있는지 보고, 되면 `HookRules.json` 의 필수 문구 검사를 줄인다.
- 손으로 쓴 현지화 표(editor.strings.xml · 번역 · po · tm)를 수집기 꼴(순서 · sourceHash)로 다시 쓰는 `Scripts` 명령을 둔다. 작업자가 새 키를 더할 때 임시 스크립트로 맞추고 있다.

## 사용자에게 받을 것

- 에셋(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 판단: 훅 규칙 둘(하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지), Tony McMapface LUT, 네이버 액세스 토큰 로그인 설정 거절(c655eb8efd)을 풀 때.
