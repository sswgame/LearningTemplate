# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 1. 통합 빌드에서 할 일(메인 폴더)

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든을 함께 다시 뜨고, flowterrain 카메라가 바뀌었는지 본다.
- 처음 확인할 것을 돌린다: TestNetTransport(epoll · IOCP), 응답 형식 복사 불가(Linux · Android 전용 TU), 대소문자만 다른 include(Linux), dzn 체인 `RHI.PipelineFeatureMissing`, DX11 디버그 레이어의 RAW → BUFFER_STRUCTURED 되읽기 복사(passvisibility · vfxgpumeshslots), load.locomotion2d 가 8 명을 그리는지.
- 그림을 본다: 카메라 흔들림, 메시 모디파이어 노이즈, RigIK 방향(-q), TAA · 구름 기록 칸, 픽셀 마을 스프라이트 이름(`walk_Down`). `-gv_transientAliasing=0` 로 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 묶음을 돌린다: `net-pair`(mmo · match · respawn), `lockstep-pair`, `online-local run`, `telemetry-local`, Server · Shipping · 웹 · Android 구성 링크.
- 네 백엔드 체인을 `-rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- `--cook-shaders -webgpu`(vfx_simulate · mesh_morph · scene_voxelize)를 돌리고 DX11 GPU 컬링 뒤 `#if DX11` 갈래(vfx_simulate.hlsl:446 등)를 본다.
- `IntegrationTests/Pack/RunCookedContent.cmake`(A-13 [36])를 돌리고 모든 쿠킹에서 `PackCookNoIdentity` 0 을 본다.
- `py -3 -m Scripts server-image` 를 돌린다.
- 모델 전체를 다시 임포트하고(`.mesh` 판), `--gather-text` 결과를 커밋한다.
- 슈터 적 풀링(K-11 [50]): `enemydeath` · `dismemberment` · `effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- impostorforest 여유(9.1 %/10 %)가 네 백엔드에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로, 뿌리 그늘 0.55 를 foliage · impostor 공유 hlsli 로 옮긴다.
- 허브 nilecity 입구 자리(z=60)가 허브 땅 안인지 본다.
- 모듈 관리를 본다: configure 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간, Linux-Fuzz 빌드와 `Fuzz.SaveHeader.Smoke`, 서버 Dev 기동(개발 콘솔 · `-gv_serverStartPaused`), 게임 모듈 핫 리로드 뒤 `SceneObjectStateRestored`.
- XML · JSON 값 읽기 오버로드 26 개와 서버 표 getter 약 40 개를 합치고, DLL 너머 멤버 템플릿 명시적 인스턴스화 · hashed_string intern 초기화 순서를 빌드로 확인한다.
- 지연 로드 여섯(AssetIdentityRules · AssetReferenceFields · ClientOnlyTypeTable · RenderBlendPreset · 셰이더 DDC · AudioBusNameSources · PhysicsNameSources)을 빌드하며 옮기고, mutable_statics 가 클래스 정적 멤버 바깥 정의 · inline static const 도 보게 한다.
- 렌더러 밖 큰 switch 표에 `-Wimplicit-fallthrough` 오류를 걸고, 쿠킹 요청에서 그림자 · 깊이 프리패스 표 단계 PS 가 빠졌는지 cook 테스트로 본다(R1).
- 웹 · Android configure 를 돌린다(R5).
- `preflight --rerun-failed` 가 cpu(ASan nogpu) · linux 단계에서 진 것만 다시 돌게 고친다.

## 2. 결함 수정

- clang-tidy 결함 검사 남은 몫을 `tidy --out` JSON 으로 다시 세어 검사별 갈래로 나눠 고친다: 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트, 분석기의 널 · 미초기화 경로, 이동 뒤 사용(실패하면 옮기지 않는다는 약속을 rvalue 인자로 하는 `ConcurrentQueue::enqueue` · `DedicatedWorker::submit` 은 `T&` 로 받아 성공할 때만 옮기는 꼴로 바꾼다).
- 결정성: GPU 불투명 배치 안 차례는 원자 연산 차례 그대로 두니(`GPUScene::uploadBatchTable` 주석) 아래 장면이 같은 깊이 겹침 때문인지 본다. 대상 장면: passvisibility · serializepasses · shooter3d_hitdecals · hitdecalbody · skycloudshadow · 넷 교전 결과.

## 3. 단일화

- `GPUMeshVertexPool` · `GPUMeshMorphPool` · `GPUVertexAnimationPool` 을 `GPUSpanPool` 하나로 모으고(구간 종류 · 올리기 함수는 정책 인자), 같은 입력열에서 올린 바이트 · repack 횟수가 같은지 본다.
- 에디터 편집 기록 남은 입구 `record` 를 지운다. 캐릭터 편집기 다섯 모델 · Catalog · ProjectSettingsJSON 은 `getEditRecorder().edit` 로 옮겼다. 남은 쓰는 곳은 `ProjectSettingsDocument`(그리드가 값을 먼저 고치고 `notifyEdited` 로 알린다 — 그리드 편집을 mutate 로 받거나 `_baseline` 을 전 값으로 넘기는 창구가 필요하다)와 `MeshModifierEditorSubsystem::recordUndo`(`EditSnapshotHistory<string>` 를 직접 든다) 둘이다. 둘을 옮긴 뒤 `EditorDocumentState::record` · `endCoalescing`, `EditSnapshotHistory::record` 의 키 인자, `SnapshotUndoRecorder::canCoalesce` · `_lastCoalesceKey` 를 지우고 옛 이름을 금지 표에 올린다. 통합 빌드 뒤 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다. `EditorTimeline` 밖에 남은 시간축 둘(프로파일러 타임라인은 끌기 = 이동 · 재생 머리 없음 정책과 행 그래프 콜백으로, 시퀀서 ImSequencer 구간 항목), `[panelViewExempt]` 의 Common/Widgets 미분리 파일을 하나씩으로 합친다. 합친 틀마다 테스트 하나를 둔다.
- `Panels/Scene/Tests/` 에 통째로 옮긴 `EditorDevToolsSelfTests.cpp`(console · toolbar · layout · inspector 케이스) · `EditorAutomationInputSelfTests.cpp`(input.* 케이스)를 케이스 주인 폴더(`Panels/OutputLog/Tests` · `Common/GUI/Tests` · `Common/Input/Tests` 들)로 나눈다(도우미는 `Common/GUI/Tests/EditorSelfTestProbe`).
- 테스트를 맨 위 `Test/` 로 옮긴다(FolderLayout.md "테스트"): `move-source --pairs-file` 로 `Source/**/Tests` → `Test/Unit/<경로>`, `Source/Core/TestFramework` → `Test/Framework`, `IntegrationTests` → `Test/Integration`. 옛 판(`SW_DEV_ONLY_SOURCE_PATTERNS` 의 `/Tests/` · 판정 셋의 `Tests/` 갈래 · `IntegrationTests` 뿌리 · Core 의 TestFramework 빼기 줄)과 생성기 · 린트의 `Tests` 판정을 `is_test_path` 로 바꾸고, 배포 헤더가 테스트 헤더를 include 하는 곳(`ThreadTestAccess` 등)을 끊고, `Mods/` 를 테스트 폴더 밖으로 옮기고, 경로 문자열에 기대는 곳을 함께 옮긴 뒤 shipping-check 로 배포 이음매 다섯을 본다.
- 상수를 하나로: C++ 열거와 셰이더 상수 짝 넷(데칼 채널 · 렌즈 플레어 모양 · 캔버스 사각형 플래그 · 입자 정렬)을 binding_slots.hlsli 12 절로. 남은 몫: 에디터 레이아웃 px(`XxxInternal::k…` 상수에 `* EditorThemeUtil::getDPIScale()` 을 손으로 곱하는 약 20 곳 — SequencerPanel · MaterialPanel · BehaviorTreePanel · GimmickGraphPanel · CharacterEditorPanel 등 — 을 글자 칸 수(`EditorChrome::measureColumns`)나 `EditorPx` 로 옮기고, 나머지 에디터 float 약 900 은 px 가 아니라 드래그 속도 · 범위 · 투명도라 뜻별로 가른다), 헤더의 재수출 별칭(`AssetGUID::kTextLength` · `PlatformFileSystem::kNativeSeparator` · `SceneTransformStorageSubsystem::kInvalidSlot` · `AudioGraphDef::kExtension` 류, 쓰는 파일까지 원 이름으로), `return -1` · 함수 인자 `-1` 표지, 생성자 초기화 목록의 PROPERTY 기본값 남은 몫(초기화 목록에 주석이 낀 클래스 15 · 생성자가 둘 이상인 클래스를 옮기기, 규칙은 CppStyle Constants).
- enum 을 정리한다: 부분집합 쌍을 하나로 합쳐 범위 판정을 둔다(운영 제어 결과 둘은 합쳤다. 남은 같은 뜻 후보: `SerializeFormat` · `OpaqueFormat`, `CoordinateAxis` · `AnimationMirrorAxis`, `UserSettingValueResult` ⊂ `UserSettingSetResult`, `FieldReadResult` ⊂ `ContainerReadResult`, `NavMoveStatus` ⊂ `NavCrowdMoveState`, `CacheResult` ⊂ `ServiceStoreResult`, `PairedAnimationPreviewStage` ⊂ `PairedAnimationRoleStage`, `TradeMethodName` ⊂ `TradeOperation`, `AccountMethodName` ⊂ `LoginOperation` — 열거자 이름 집합을 견주는 스크립트로 찾았고 키 · 색 · 테스트 표본처럼 이름만 겹치는 쌍은 뺐다), `EditorWidgets::combo` 에 손 이름 배열을 넘기는 곳(InputMap 값 종류 · MeshModifiers 축 · Retarget 이동 방식 · CharacterEditor 붙는 곳)이 열거 값이면 ENUM 이름과 `EditorWidgets::comboEnum` 으로 옮기고, 둘짜리 enum 중 뜻이 둘뿐인 것 10 개 안팎을 bool 로 바꾼다. 공통 enum 은 Engine/Foundation 에.
- GameObjectRegistry 에서 컴포넌트 풀(ComponentPoolEntry 맵 · 목록)과 id 표(ObjectSlotTable · 넘침 맵 → SlotHandleTable)를 뗀다.
- Actor 이름 35 곳을 뜻대로 바꾸고(전투 참가자 · 턴 참가자 · 감사 행위자는 Instigator, 테스트 표본) `Actor` 를 `_bannedTerms` 에 올린다.
- 낱말 통일 물결: 낱말 표 `_concepts` 를 개념마다 한 낱말로 넓혀(D19) 허용 낱말끼리의 겹침을 막고, NamingCpp "용어" 표 · 조사 D2~D16 대로 바꾼다(감시 값 `read…` 536 · 갱신 · 등록 · set/apply · `are` → is · 설정 접미 · folder 대 directory · 줄임말 약 680). 흐름 동사 · 찾기는 개념표에 올렸고, 남은 것: 같은 클래스에 start 짝이 이미 있는 흐름 이름(`beginFight`/`startFight` ActionCombatRoom, `beginVerification`/`startVerification` LoginLogic, `openGame`/`startGame` 훅 GameModeComponent)과 키트 `open…` 초기화 도우미(openMatch · openSession · openQuest · openBattle · openRace — 흐름인지 자원 열기인지 갈라 정한다), 지우기 개념(업무 층 erase 약 15 · purge 4 · delete 업무 이름 · discard 를 remove · destroy · clear 로, 컨테이너 erase 는 `_scopedWords` paths).
- 개발 명령 결과 형식(`DevCommandResult`) 남은 몫: 시나리오 20 개 파일의 `DevCommand.Reply` 대조 약 50 곳(킬캠 `cheat.shooter.down` 포함)을 감시 값 · `<DevCommand expect="Failed">` 로 옮기고, 성공 답에 까닭을 싣는 남은 명령(`face.expression` 꼴의 빌더 답, `netplay.wait` 시한 초과, `asset.*` 사본 거절)을 찾아 실패로 낸다. 답 글 칸과 bool 을 함께 돌리는 기능 도우미(`readDiskPathArgument` · `BugReport::goTo` · `ProfilerTraceExport::*` · `ExecFunctionCommand::run`)도 결과 형식으로 바꿔 `makeResult` 를 지운다.

## 4. 리플레이

- 명령줄 재생(`-replay`) 중에 `ReplayBar` 를 열고, 재생 카메라에 포토 모드 조작 맵을 붙인다.
- P9 결정성 남은 몫: 하위 레벨 오브젝트의 바디는 문서를 비동기로 읽어 복원 자리에서 세우지 못해 물리 상태에 짝이 없다(셀 · 레이어 묶음은 `ScenePartInternal::buildHeld` 가 세운다). 시뮬레이션 층(물리 · AI)이 벽시계(`MonotonicClock`)를 읽지 못하게 막는다. 게임 틱 층(gameframework · kit · game 가드)은 이미 `Core/Time/MonotonicClock.h` 를 막고, 그 층의 `WallClock` 은 세이브 시각 · 매치메이킹 · 순위표의 서비스 시각뿐이다. 물리 · AI 는 렌더러 · 오디오 · IO 와 같은 Engine 타깃이라 타깃 단위 층 가드(`TargetLayers.toml`)로 가르지 못하니, 소스 폴더 단위 가드를 두거나 물리 · AI 를 따로 짓는 타깃으로 떼는 길을 고른다(지금 시뮬레이션 결과에 닿는 읽기는 없다).
- 테스트: Jolt · Box2D 헤드리스 씬 300 틱 기록 → 재생 틱마다 SceneObjectHash 같음(워커 수 바꿔 두 번, 키 파일 → 새 프로세스 복원, Jolt 씬 단독 300 스텝(다른 차례 · 다른 오브젝트 id, 접촉 이벤트 포함)은 `PhysicsScene3DTest.SimulationStateReplaysNextStepsExactly`, 관절 · 캐릭터는 `SimulationStateWithJointsAndCharacterReplaysExactly`, id 표는 `GameStateSnapshotTest.ReadReportsObjectIDMap`), 시나리오 `shooter3d_replay_roundtrip` · `_crossbackend` · `_freecamera` · `_killcam`(감시 값 `Replay.Recording` · `Replay.Playing` · `Replay.Seeking`)을 통합에서 처음 돌린다. 병렬 틱 순서, 다른 CPU 의 CRT 수학을 확인한다.

## 5. 컨테이너 · 문자열 최적화

- `Ninja-Release-NoChecks` 로 `bench` 케이스를 5 번 중앙값으로 재어 `Ninja-Release-STL` 과 견준다.
- 잡음보다 빨라진 것만 남긴다: 정수 · 포인터 · 열거형 키 `DefaultHash` 곱셈 한 번(해시 값이 저장 · 네트워크로 나가지 않는지 확인), `hashed_string` 읽기 인라인 · 리터럴 해시 컴파일 때, vector 의 `Memory::copy` · `move` 를 헤더 안 memcpy · memmove 로, small_vector 인라인 버퍼 통째 복사 · `_isUsed` 중복 · 기본 N=32 필수 인자 · size · capacity 4 바이트, StringBuilder `ensureCapacity` 빠른 길 인라인, 해시 표 삽입 · 지우기 · `clear` 중복 일, `formatstring` 접두 바이트 루프.

## 6. RHI


## 7. Linux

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
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `models_raw/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 사용자에게 받을 것

- 에셋(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 판단: 훅 규칙 둘(하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지), Tony McMapface LUT, 네이버 액세스 토큰 로그인 설정 거절(c655eb8efd)을 풀 때.
