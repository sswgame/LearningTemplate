# 할 일

할 일 · 계획은 이 문서 하나다. 끝난 줄은 지운다(기록은 git). 규칙 · 결정은 `AGENTS.md` 목차의 `docs/agents/`(이 문서를 고치는 법은 AGENTS.md "Writing"), 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`).

## 0. 인계(다음 세션은 여기부터)

- 다음 차례: ① 통합 검증 · push(0.1) → ② 결함 수정(0.2) → ③ 단일화(0.3) → ④ 리플레이(0.5) → ⑤ 컨테이너 최적화(0.6) → ⑥ Linux 검증(`linux-verify`) → ⑦ 에셋 GUID 데이터 이전(8 절).

### 0.1 통합 중

- 묶음 끝에 메인 폴더에서 한 번: `preflight` 의 "생성물 · 골든을 다시 뜨는 큰 통합" 차례로 한다. 골든을 새로 뜰 때 sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터의 옛 골든도 바꾸고, flowterrain 은 카메라가 달라졌는지 본다.
- 통합에서 처음 확인되는 것: TestNetTransport(epoll · IOCP), 응답 형식 복사 불가(Linux · Android 전용 TU), 대소문자만 다른 include(Linux), dzn 체인 RHI.PipelineFeatureMissing, DX11 디버그 레이어로 RAW 버퍼 → BUFFER_STRUCTURED 되읽기 복사(passvisibility · vfxgpumeshslots DX11 · DX12), 변형 풀 예산 LOD 뒤 load.locomotion2d 가 8 명을 그리는지.
- 그림 확인: 카메라 흔들림 · 메시 모디파이어 노이즈, RigIK 방향(-q), TAA · 구름 기록 칸, 픽셀 마을 스프라이트 이름(`walk_Down`). TAA 출력의 앨리어싱 제외를 지울지 `-gv_transientAliasing=0` 로 비교해 정한다.
- 묶음 검증 `--rerun-failed` 가 cpu(ASan nogpu) · linux 단계에서는 진 것만 다시 돌지 못한다.

### 0.2 결함 수정(통합 끝 커밋에서, 위부터)

- clang-tidy 결함 검사 18 개(약 440 건)를 갈래로 나눠 고친다. preflight tidy 로 메인 캐시가 찬 뒤 `tidy --out` JSON 으로 센다.
- clang-tidy 정책 검사 4 개를 정한다. CppStyle Booleans 와 `readability-implicit-bool-conversion` 이 부딪히니 끌 후보다.
- 구간 최대로 단계 오차를 잡는 다른 LOD 빌더(임포터 `ModelImportGeometry` LOD · HLOD 쿠커)를 charlod 의 `clampRangeErrors` 꼴로 맞춘다.
- 적은 색 경계 남은 곳: `TerrainLayer::_color` · 식생 `_tint` 가 "Linear RGB" 곱이다(씬 21 곳 값을 sRGB 로 다시 적어 통일). Meta=Color 없는 float4 색 칸(파괴 안쪽 색 · GameFramework 키트)을 센다.
- voice 를 바꿔도 에디터 핫 리로드가 입모양 트랙을 다시 굽지 않는다(`--import-models` 만 굽는다).
- 새 산출물 종류를 더할 때 기존 에셋 `.meta` 에 산출물 GUID 를 적어 다시 커밋하는 단계가 없다. 테스트가 `.meta` 를 고쳐 저장소를 더럽히지 않게 임포트 · 쿠킹 단계에 넣는다.
- 결정성: passvisibility · serializepasses(단계 둘짜리 프로세스에서만 4 화소), shooter3d_hitdecals, hitdecalbody · skycloudshadow, 같은 입력의 넷 교전 결과 차이. 후보: GPUTransparentSorter 동률 처리, 포인터 키 `unordered_map` 을 도는 렌더 경로. GPUSceneBuilder 정렬 단위 테스트를 더한다.
- 상태 해시 남은 틈: `appendBytes64` · `addBytes` 가 void* 로 float 을 섞는다, AIDirector 가 hashed_string `getHash` 를 쓰고 Component 는 글자를 쓴다.
- 등록 겹침 남은 틈: TypeRegistry 짧은 이름(registerPendingTypes 가 RegistrationReloadScope 안이면 리로드 밖 거절로 좁힌다), MaterialGraphNodeRegistry · 외모 카탈로그 addError. raw 포인터 목록을 범위 for 로 돌며 알리는 다른 레지스트리를 센다.
- 쓰기 남은 틈: 사용자 설정 · 장치 키 · 텔레메트리 스풀의 `FileUtil::write*` 를 로컬 저장 슬롯으로. 쿠커 밖 `normalizePath(joinPath(...))` 꼴(PackManager 등)을 형식 경로로.
- RHIFormat 전수 switch 24~31 누락 가능, `RHICheckedTextureBlit::isChannelSwizzlePair` 를 UNORM 짝만으로, `ReplayFile::saveToFile` · `ReplayRawInputTrack::saveToFile` 을 테스트 전용으로.
- 부모 머티리얼 늦은 알림 경로(matrt2)에 테스트가 없다.
- MinigameReplicationServer 와 `_listObserver` 의 중복을 합친다.
- Editor `CatalogInheritanceView.cpp` 의 `isMetaAttribute` 사본을 `DataInheritance::isMetaAttribute` 로(taste-skill).
- 테스트 파일 이름 잔재(TestEditorDocumentOpenUtil · TestEditorAssetReferenceUtil · TestAudioGraphEditUtil · TestAdminToolUtil.cpp)를 주인 이름으로.

### 0.3 단일화(묶음마다 착수 전에 코드로 다시 센다)

- **Core 헤더 묶기:** 네트워크 작은 헤더 7 → 3, 압축 타입 헤더 넷. VectorBase 비트는 통합에서 결정성 테스트로 본다.
- **컨테이너:** `IDAllocator` + `IndexFreeList` → `IDAllocator<TID, Monotonic|Reuse>`, LRUCache 를 DenseHashTable 위로(키 · 해시 한 번). 후보: ConstantBufferPagePool 의 getReuseKey 붙들기 → SlotHandleTable TReuseClock 정책, 2 거듭제곱 올림을 MathUtil 로.
- **모듈 관리 M7~M11:** 작은 것. 통합 확인: configure 의 `[Module] N of M modules active` · `Bin/Modules` 목록 · configure 시간, Linux-Fuzz 빌드와 `Fuzz.SaveHeader.Smoke`.
- **ReflectionParser 로그 위치:** 로그 87 건에 선언 위치를 싣는다. 생성물 바이트 비교로 검증.
- **Engine:** 정적 등록부 남은 것: GameFeatureSubsystem 손 registerEntry, SQLDriverRegistry(키트에 둔 결정의 이력부터), StatefulComponent(두 표 함께). 에셋 캐시 남은 몫: 텍스처 · 머티리얼(참조 횟수 수명), 프리팹 · UI 글(강한 참조 표). RHI 어댑터 인터페이스 2 + 디바이스 안 어댑터 7 → 디바이스 가상, 백엔드 커맨드 리스트 5 + 전달 클래스 → 0, 안개 · 비 가림 · 바람 컴포넌트 ↔ Settings 필드 복제, 이름 검증 3 구조체 → NameSource 메타, SplashWindow 겉틀, INavMesh + INavMeshTileStore, "Registry" 세 뜻. SceneObjectReference 읽기를 읽기 전용 걷기(ObjectReadSession)로. 성능이 걱정인 U5 · U7 · U4 · U8 · V1 · A1 · S1 은 기준(잡음 2 배, 캐시 +5 %)을 넘을 때만 정책 칸을 남긴다.
- **GameFramework:** 아이템 곁표 Def 9 → ItemDef 조각, 잠금 · 문 · 장치 Def 7 → LockDef + 기믹 회로 데이터, 온라인 제공자 그룹 3 → 템플릿, 날씨 곁표 2, 이벤트 → 소리 표 18 곳, RTS 기반 가상 · Util 3, PartyItemSpawner. 허브 nilecity 입구 자리(z=60)가 허브 땅 안인지 통합에서 본다.
- **Editor:** 값 비교로 미저장을 보는 남은 모델(ReflectedXML · ProjectSettings 두 문서, 씬 미저장 비트)을 문서 스택에 묶는다. `CommandStack::load` 가 판 번호를 새로 매겨 리로드 뒤 문서 밖 명령을 문서 편집으로 센다. 그래프 편집기 틀(복사 · 붙여넣기 4 벌), 파일 막대 단추 16 곳 → 하나, 시간축 5, 컴포넌트 인스펙터 4, ImGui 표 직접 사용 67 곳 → 표 도우미, 카탈로그 패널 둘, FixedFrameDelta · EnvironmentFreeze 서브시스템 모양, `[panelViewExempt]` 의 Common/Widgets 미분리 파일.
- **테스트 · 자동화:** EditorSelfTest 를 Core TestRunner 로(자체 거르개 삭제 → `SW_TEST_CASE_STEPPED` + 프레임 구동기, `gv_editorSelfTest*` · `editor.unitTests` 다리 삭제). 케이스는 `Panels/<X>/Tests/` · `Common/GUI/Tests/` 로, `EditorSelfTestMarks` · `EditorSelfTestInput` 은 자동화 낱말로(126 파일), 자동화 훅 5 곳 → `Editor/Automation/`, 에디터를 모르는 셋은 DevTools 로. `Engine/Automation`(31 파일, 배포 사용 0) + GameAutoplay 3 → `Source/Engine/Dev/`. 중복: 기준선 쓰기 정책 enum 2, 로그 게이트 2, 결과 줄 · 보고 쓰기 4 · 읽기 C++ 2 + 파이썬 6, 종료 코드 12 손 적기, 글롭 맞춤 2. `IntegrationTests` → `TestHarness/{Drivers,Fixtures}`, `Mods/`(견본 모드)는 테스트 폴더 밖 콘텐츠 자리로. 경로 문자열에 기대는 곳(ModSession · 스킬 · 훅 · SourceTree.cmake · `TEST_RESULT=` · `SCENARIO_RESULT=`)을 함께 옮기고, 배포 이음매 다섯은 shipping-check 로 확인.
- **읽기 오버로드 · 서버 getter:** XML · JSON 값 읽기 오버로드 26 · 서버 표 getter 약 40 은 DLL 너머 멤버 템플릿 명시적 인스턴스화 · hashed_string intern 초기화 순서를 빌드로 확인한 뒤 합친다.
- **지연 로드 여섯:** AssetIdentityRules · AssetReferenceFields · ClientOnlyTypeTable · PhysicsNameValidation · RenderBlendPreset · 셰이더 DDC 를 메인 폴더에서 빌드하며 옮긴다(워크트리에서 빌드 없이 못 옮긴다). mutable_statics 가 클래스 정적 멤버 바깥 정의 · inline static const 도 보게 한다.
- **굽기 판:** 다른 오프라인 굽기(OutfitAtlas · VAT)도 굽기 판을 임포트 해시에 섞는다(MeshImpostor `kBakeVersion` 꼴 공통화).
- **상수 · 리터럴 · 초기화:** P0: Material.cpp:161 과 RHIConstants.h:48 의 같은 정렬 상수, HLSL ↔ C++ 같은 이름 · 값 34 쌍(+ HLSL 끼리 약 11 묶음 → 셰이더 계약 hlsli 하나), 프로파일 키 15 개 → ProfileKey 형식, SceneCooker ↔ SceneCellSplitter 사본, 자동화 보고 JSON 키. P1: 창 크기 1280x720 일곱 곳 + Config 사본, Online JSON 쌍, 스플래시 세 플랫폼 팔레트, `game/` AssetPathRule 41 파일 → `AssetPathRule::game`, "SWGame" 4 곳, 시간 · 비율 · 메모리 단위 약 50(consteval 단위 함수). P2/P3: 허용 오차 계층 약 40, 에디터 레이아웃 px 약 1,150, MeshModifier 파라미터 323, 텍스처 역할 이름 표 셋, 별칭 상수 308 · 지역 "없음" 표지 56. 규칙 표는 Config/Rules/Lint/MagicLiterals.json 으로. PROPERTY 기본값이 선언(1,392)과 생성자(1,133)에 반반이니 이력을 보고 하나로 정한다.
- **enum(중):** 서비스 결과 코드, 우선순위 남은 둘, 심각도 남은 하나, 축, 부분집합 쌍 12, 1:1 병렬(DisplayOutputKind/RHIColorSpace, ShaderTargetFormat/RHIBackend), 열거자 하나짜리 `…PushName` 9, 이름 표 17 곳, 상수 묶음(AudioGraph 매개 번호 17, TextureLayerBake 루트 상수 11). 둘짜리 enum 중 bool 로 바꿀 것 10 개 안팎. 공통 enum 자리는 Engine/Foundation. 압축 enum 쌍은 합친다.
- **흐린 이름(31 건):** NamingCpp "용어" 표로 정한다(IModuleStateStore · INavMeshTileStore · JoltJobManager · FramePSOManager · MaterialRenderData · Set 접미 · Bundle). Bundle 은 `_bannedTerms`(예외 Bundled)에 올린다.
- **낱말 통일 물결(지금 도는 갈래가 합쳐진 뒤 한 번에):** NamingCpp "용어" 표와 조사 D2~D16 대로 바꾼다(흐름 동사 · 지우기 · 찾기 · 감시 값 `read…` 536 · 갱신 · 등록 · set/apply · `are` → is · 설정 접미 · folder 대 directory · 줄임말 약 680). 먼저 D19: 낱말 표 `_concepts` 를 개념마다 한 낱말로 넓혀 허용 낱말끼리의 겹침을 린트 데이터로 막는다(지금 이름은 `--ratchet` 기준선).

### 0.5 리플레이(배포 기능)

- 형식(`.swreplay`) 위에 남은 단계: P4 탐색(가장 가까운 키 복원 + 나눠 다시 돌기, 키 복원 뒤 물리 웜스타트가 가장 큰 위험) · `replay.play/seek/diff` → P5 ReplayBar(배속 · 자유 시점 · 불러오기) → P6 로컬 킬캠(같은 기록의 마지막 N 초 + Restore 표시) → P7 배포(`ReplayPlayer::play`, 인자 `-replay` · `-replayRecord` · `-replayExit`) → P8 시나리오를 리플레이 위로(ScenarioPlayback · 시퀀서 Scenario · ScenarioAsset 삭제, `<ReplayRecord>` · `<ReplayPlay>` · `<ExpectReplayHashes>`) → P9 결정성(Jolt 상태를 키에 · 복원 순서 고정 · 워커 MXCSR · DeterministicMathUtil · 벽시계 · 난수). 서버 쪽 틱 인자는 세션 `finishServerTick` 으로 모은다.
- 규칙: 배속은 렌더 프레임당 기록 프레임 수(시간 배율 금지), 자유 시점은 해시에서 뺀 재생 카메라, 스트리밍은 Arrival 트랙이 몬다, 재생 중 해시가 갈라지면 멈춘다. 넷 스냅숏과 네트 판 킬캠 샷캠 연출만 따로 둔다.
- 테스트: 단위(Jolt · Box2D 헤드리스 300 틱 기록 → 재생 틱마다 SceneObjectHash 같음, 워커 수 바꿔 두 번, 키 파일 → 새 프로세스 복원), 시나리오(shooter3d 녹화 → 재생 everyTick, D3D12 기록 → Vulkan · GL 재생 해시 같음, 자유 시점 유무 해시 같음, 킬캠 복귀 뒤 전체 해시), shipping-check 줄 넷(녹화 · 재생 검증 · 잘림 거절 · 판 거절). 확인할 것: GameStateSnapshot 의 프로세스 의존 값, FixedStepTimer 누산기가 키에 드는지, 병렬 틱 순서, 다른 CPU 의 CRT 수학.

### 0.6 컨테이너 · 문자열 최적화(합친 뒤, 측정 먼저)

- 벤치: `SW_DO_CHECKS` 를 끈 Release 프리셋을 두고 std 별칭 구성(`Ninja-Release-STL`)과 견준다. `bench` 태그 · 5 번 중앙값.
- 후보(잡음보다 빨라진 것만 남긴다): 정수 · 포인터 · 열거형 키 `DefaultHash` 를 곱셈 한 번으로(해시 값이 저장 · 네트워크로 나가지 않는지 확인), `hashed_string` 읽기 인라인 · 리터럴 해시 컴파일 때, vector 의 `Memory::copy` · `move` 를 헤더 안 memcpy · memmove 로, small_vector 인라인 버퍼 통째 복사 · `_isUsed` 중복 · 기본 N=32 를 필수 인자로 · size · capacity 4 바이트, StringBuilder `ensureCapacity` 빠른 길 인라인, 해시 표 삽입 · 지우기 · `clear` 의 중복 일, `formatstring` 접두 바이트 루프.

### 이름 바로잡기에서 남긴 몫

- 에디터 Job 파일 · Commands 값 형식 옮기기(층 껍데기에 걸린다). 메인 폴더의 빈 폴더 Core/Console · Core/Diagnostics/Dev 를 지운다.
- N4 밖의 contentRoot · assetID · _listAssetFolder · EditorAssetKindCount* · CookInputKind::Resource, 시나리오 이름 resourcecondition · resourcesave · netresourcedigest. Vulkan StaticSamplerDesc · RigIKNodes NamedJointLimit. 키트 Dev/ 의 `*GameModeComponentDevTools` · `*DevCommands` 접미. SharedConditionsRun(Engine/Behavior 와 함께).
- N11 기준선(NamingWordsBaseline · FolderLayoutBaseline)의 옛 이름 · 파일 이름은 그 파일을 고칠 때 줄인다(`--ratchet`). 린트 규칙 id 와 파일 이름이 다른 곳(feature_references.py ↔ feature-refs).

### 리팩토링 1 물결에서 남긴 몫

- R1: trait 깃발 전체 private 화(외부 사용 약 60 곳), FrameRecorder 의 종류별 엔진 자원 칸, 다른 큰 switch 표에 `-Wimplicit-fallthrough` 오류 걸기. 쿠킹 요청에서 그림자 · 깊이 프리패스 표 단계 PS 가 빠진 것을 cook 테스트로 확인.
- R2: 열거 없이 수로 내는 감시(Editor.GizmoOperation · Fighting.MatchWinner · Voxel · Shooter ControllerKind · Editor.HoveredObject · DebugTargetFollowsSelection).
- R3: AtomicSlot · FrameClock 후보, 토큰 없는 set…Rule setter(Engine · GameFramework). Linux 전용 Alsa · X11 은 Linux 빌드로 확인.
- R4: 로더로 옮기지 않은 종류(NavMesh · PhysicsSettings · FontCatalog · TimeZone · AudioGraph · PhysicsAsset · AudioEvent 프리셋), loadFromXMLText 비공개화, validate 결과 형식 다섯 가지 통일, CharacterDataReader ↔ XMLReadUtil.
- R5: Core 층 판정(CMake ↔ lint) 이중 정의, A1 · A4 · E6, test_tool_policy.py 의 Verify.json 직접 읽기. 웹 · Android configure 확인.
- R6: 와이어 · 저장 구조체 `_assetID` 의 string 칸, compareBuild · CharacterMirrorUtil, 봇 조향 비율 · SRPG 리터럴.

## 1. 다음 순서

1. 2 절 통합 실행 → 3 절 Linux.
2. 8 절 데이터 이전.
3. 10 절 이름 · 폴더 바로잡기(물결 차례), 5 · 6 절 줄을 갈래로 나눠 병렬로.

## 2. 통합 빌드에서 볼 것

- **합친 묶음:** `net-pair` 전체(mmo · match · respawn), `lockstep-pair`, `online-local run`, `telemetry-local`, Server · Shipping · 웹 · Android 구성이 온라인 키트와 클라이언트 키트를 링크.
- **RHI 메모리(VMA · D3D12MA):** 네 백엔드 체인 `-rhi-validation`, 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 없음.
- **셰이더:** `--cook-shaders -webgpu`(Tint 변환: `vfx_simulate` · `mesh_morph` · `scene_voxelize`). DX11 GPU 컬링 뒤 셰이더의 다른 `#if DX11` 갈래(vfx_simulate.hlsl:446 등)를 본다.
- **쿠킹본 실행:** `IntegrationTests/Pack/RunCookedContent.cmake`(A-13 [36]), 모든 쿠킹에서 `PackCookNoIdentity` 0.
- **배포 도구:** N2 `py -3 -m Scripts server-image`.
- **임포트 산출물:** 모델 전체 다시 임포트(`.mesh` 판), `--gather-text` 결과 커밋(EditorViewTargetUtil.h · CommandPalettePopup.cpp 출처 줄 포함).
- **슈터 적 풀링(K-11 [50]):** `enemydeath` · `dismemberment` · `effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지.
- **임포스터:** impostorforest 여유 9.1 %/10 % 가 네 백엔드에서 남는지. 판 자기 그림자 PDO(머티리얼 훅), 뿌리 그늘 0.55 를 foliage · impostor 공유 hlsli 로.

## 3. 알려진 실패 · 흔들림

- **Linux:** sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(`all` 에서만, 사진 앞 대기를 정착 조건으로). 빈 골든은 `scenario_bisect.py --golden-coverage` 로 찾아 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든도 이때 본다.
- 흔들리는 게임 골든: 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 적는다.

## 4. 플랫폼

- **웹 실행:** Web-Shipping → `py -3 -m Scripts web-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `playground/web/dominput`. 링 컨테이너도 웹에서 확인.
- **웹 온라인:** `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번.
- **Android 실기기:** `CookAssets` → `py -3 -m Scripts package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]).
- **Fileserve 실기기:** `adb reverse` + `-fileserve` 기동.
- **실장치:** Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯.

## 5. 성능 구조(상용 엔진과 견줘 아직 정하지 않은 것)

- **RHI 큰 것:** RHI 스레드, 복사 큐, SM6.6 동적 자원, Vulkan 동적 오프셋 · 푸시 디스크립터, RT · 메시 셰이더. 기능을 쓸 게임 요구가 생길 때.

## 6. 설계 할 일

### 에디터 · 도구

- 에디터 체인 단계의 뷰 누수를 막는다(다시 보일 때).
- 공유 DDC(D3) · T3 샤드 균형: 머신 · 외부 CI 가 정해진 뒤.

### 게임플레이

- MMO 키트 부하 목표 · 운영 비용(측정).
- 허브 미니게임의 네트워크 판이 기믹(문 · 엘리베이터)을 쓰면 서버 스냅샷에 `GimmickSnapshotCodec` 의 엔티티 덧붙이기, 클라이언트에 그 스냅샷 적용을 건다.
- 온라인 다중 서버 왕복 측정 시나리오가 서면 서버 사이 스트림을 `DelayedStreamTransport` 로 감싼다(온라인 저장 형식 작업 뒤).

## 8. 에셋 정체성(GUID)

- **3 단계 원본 저장소 떼기:** 데이터 이전(코드 `store:<SHA-256>` · `AssetSourceLocator` 위에서). 원본 2 GB 또는 LFS 비용이 문제일 때.

## 9. 감사 열린 항목

줄 앞은 감사 ID 와 옛 번호 `[n]`(주석이 가리킨다, 다시 매기지 않는다).

- **P-4 [14] Android IME 조합:** 실기기(4 절).
- **O-12 [30] 원장 경로 부하:** PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Playground.external.json`), 재시도 · busy · 버린 도착 수. 종료 코드 5 는 재화 보존 깨짐.
- **A-13 [36] · K-11 [50]:** 2 절.

## 10. 이름 · 폴더 바로잡기

낱말 규칙의 정본은 naming-words 표 · docs/agents/NamingCpp 다. 남은 몫은 0 절 "이름 바로잡기에서 남긴 몫".

## 11. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer 는 Kenney 원본, VFX 25 종(MIT, 시트로 굽기), PixelFX Piper 는 조건 확인 뒤.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로(판정: 0).
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `models_raw/quaternius` 에, UBC 리타깃 상체 층.

## 사용자에게 받을 것

에셋 손으로 받기(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.

영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너.

판단을 받을 것: 훅 규칙 둘(하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지), Tony McMapface LUT. 네이버 액세스 토큰 로그인은 실제 서비스 테스트 때 공식 문서로 토큰 검증을 확인한 뒤 설정 거절(c655eb8efd)을 푼다.
