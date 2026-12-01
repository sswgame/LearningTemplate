# 할 일

할 일 · 계획은 이 문서 하나다. 끝난 줄은 지운다(기록은 git). 규칙 · 결정은 `AGENTS.md` 목차의 `docs/agents/`(이 문서를 고치는 법은 AGENTS.md "Writing"), 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`).

## 0. 인계(다음 세션은 여기부터)

- 다음 차례: ① 통합 검증 · push(0.1) → ② 결함 수정(0.2) → ③ 단일화(0.3) → ④ 리플레이(0.5) → ⑤ 컨테이너 최적화(0.6) → ⑥ Linux 검증(`linux-verify`) → ⑦ RHI · 네트워크 구현(0.7).

### 0.1 통합 중

- 묶음 끝에 메인 폴더에서 한 번: `preflight` 의 "생성물 · 골든을 다시 뜨는 큰 통합" 차례로 한다. 골든을 새로 뜰 때 sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터의 옛 골든도 바꾸고, flowterrain 은 카메라가 달라졌는지 본다.
- 통합에서 처음 확인되는 것: TestNetTransport(epoll · IOCP), 응답 형식 복사 불가(Linux · Android 전용 TU), 대소문자만 다른 include(Linux), dzn 체인 RHI.PipelineFeatureMissing, DX11 디버그 레이어로 RAW 버퍼 → BUFFER_STRUCTURED 되읽기 복사(passvisibility · vfxgpumeshslots DX11 · DX12), 변형 풀 예산 LOD 뒤 load.locomotion2d 가 8 명을 그리는지.
- 그림 확인: 카메라 흔들림 · 메시 모디파이어 노이즈, RigIK 방향(-q), TAA · 구름 기록 칸, 픽셀 마을 스프라이트 이름(`walk_Down`). TAA 출력의 앨리어싱 제외를 지울지 `-gv_transientAliasing=0` 로 비교해 정한다.
- 묶음 검증 `--rerun-failed` 가 cpu(ASan nogpu) · linux 단계에서는 진 것만 다시 돌지 못한다.

### 0.2 결함 수정(통합 끝 커밋에서, 위부터)

- clang-tidy 결함 검사 18 개(약 440 건)를 갈래로 나눠 고친다. preflight tidy 로 메인 캐시가 찬 뒤 `tidy --out` JSON 으로 센다. 켜 둔 정책 검사 `google-default-arguments`(가상 함수 기본 인자, 554 건)도 함께 고친다.
- 적는 색 칸을 `SRGBColor` 로 옮긴다(지형 · 식생 · 물 · 데칼은 옮겼다). 남은 칸은 `Meta = "Color"` 를 찾아 다시 뽑는다.
  - `FarmPlotViewComponent` 색 넷: meadow 의 Ready · Grass 값이 1 을 넘는 밝힘 틴트라 `float4` 로 두고 tint 캐시 앞에서 `SRGBColor` 로 감싼다. 머티리얼에 HDR 틴트 매개변수를 두거나 값을 0~1 로 다시 맞춰 옮긴다. Shooter 효과 색(`_tracerColor` · `_muzzleFlashColor` · `_effectColor`)은 HDR 선형 `float4` 칸인데 `ShooterGameModeComponent::spawnEffect` · `spawnTracer` 가 `SRGBColor` 로 감싸 머티리얼 Color 패킹이 sRGB 로 한 번 더 푼다. `SRGBColor` 는 코드에서 만든 값의 범위를 보지 않아 깨지지는 않는다. 같은 HDR 틴트 매개변수로 두 곳을 함께 옮긴다.
  - `VoxelBlockCatalog::_color` 는 정점 색으로 적은 값 그대로 간다. `FractureSettings::_interiorColor` 처럼 정점 색에 넘길 때 `toLinear` 로 푼다.
  - 다 옮기면 `PropertyGridLayout::isColorRequested` 의 `Meta = "Color"` 갈래와 `Color.h` 머리의 `decodeSRGB` 경계 문단을 지운다.
- 결정성: passvisibility · serializepasses(단계 둘짜리 프로세스에서만 4 화소), shooter3d_hitdecals, hitdecalbody · skycloudshadow, 같은 입력의 넷 교전 결과 차이. 렌더 정렬(불투명 · 반투명 · 입자)은 전순서이고 해시 컨테이너는 넣은 순서로 돈다. 남은 후보: GPU 컬링 압축이 원자 증가로 적는 인스턴스 차례(배치 안 그리기 순서), 비동기 에셋 도착 차례를 그대로 쓰는 목록.

### 0.3 단일화(묶음마다 착수 전에 코드로 다시 센다)

- **모듈 관리(통합 확인):** configure 의 `[Module] N of M modules active` · `Bin/Modules` 목록 · configure 시간, Linux-Fuzz 빌드와 `Fuzz.SaveHeader.Smoke`. 서버 Dev 기동(개발 콘솔 · `-gv_serverStartPaused`), 게임 모듈 핫 리로드 뒤 상태 복원 로그(`SceneObjectStateRestored`).
- **Engine:** 에셋 캐시 남은 몫: 텍스처 · 머티리얼(참조 횟수 수명), 프리팹 · UI 글(강한 참조 표). "Registry" 세 뜻. SceneObjectReference 읽기를 읽기 전용 걷기(ObjectReadSession)로. 에셋 캐시를 합친 뒤 적중 경로 ns(`SharedAssetTable::request`, 스레드 1 · 8)가 5 % 넘게 느려지면 그 정책 칸만 따로 두고 숫자를 주석에 적는다.
- **Renderer 패스 표:** `RenderPassKindInfo` 표 행에 뷰 켜짐 규칙 칸을 더해 `FrameViewResourcesInternal::isPassEnabledInView` 의 switch(`default: return true`)를 표 읽기로 바꾸고, 빈 칸은 `static_assert` 로 막는다. 실행 입구 `FrameRecorder::executePass` · `FramePassRecorder::executePass` 의 switch 도 표의 실행 칸으로 옮긴다. 합친 뒤 프레임당 판정 호출 수 × 호출 ns 가 프레임 시간의 0.05 % 를 넘는지 잰다.
- **Renderer GPU 구간 풀:** `GPUMeshVertexPool` · `GPUMeshMorphPool` · `GPUVertexAnimationPool` 이 각자 짠 집합 비교 · `SpanAllocator` · 펜스 지연 반납 · 1.5 배 다시 꾸리기를 `GPUSpanPool` 하나로 모으고, 구간 종류 · 올리기 함수는 정책 인자로 받는다. 같은 입력열(메시 0 → 2000, 셀 교체, 가득 참)에서 올린 바이트 · repack 횟수가 같고 `update` μs 가 잡음 2 배 이내인지 본다.
- **GameFramework:** 허브 nilecity 입구 자리(z=60)가 허브 땅 안인지 통합에서 본다.
- **Editor:** 남은 편집 기록 입구 `EditorDocumentState::record`(편집 전 스냅숏, 모델 9 곳)와 `ProjectSettingsDocument::notifyEdited( label, interaction )` 를 `DocumentEditRecorder` 의 `edit` · `notifyEdited` 로 옮긴다. 스냅숏 정책은 `edit` 이 mutate 앞에서 전 값을 잡고 바뀐 때만 올리며, 알림만 받는 길은 끄는 구간의 시작과 끝에만 직렬화한다(`DocumentEditSpan` 과 같은 꼴). 옮기기 전에 ProjectSettings 큰 페이지 · BodyData 의 편집 한 번 직렬화 시간을 잰다. 그래프 편집기 틀(복사 · 붙여넣기 4 벌), 시간축 5, 컴포넌트 인스펙터 4, 카탈로그 패널 둘, `[panelViewExempt]` 의 Common/Widgets 미분리 파일.
- **테스트 · 자동화:** 에디터 자체 테스트 케이스는 `Panels/<X>/Tests/` · `Common/GUI/Tests/` 로, `EditorSelfTestMarks` · `EditorSelfTestInput` 은 자동화 낱말로(126 파일), 자동화 훅 5 곳 → `Editor/Automation/`, 에디터를 모르는 셋은 DevTools 로. `Engine/Automation` 의 `Scenario/` · `Watch/` 는 EngineDev 로 옮긴다(실행기 창구 `IAutomationRuntime` · `AutomationResult` 는 `EngineDev/Automation/` 으로 옮겼다). 테스트를 맨 위 `Test/` 로 옮긴다(규칙 FolderLayout.md "테스트"): 판정 셋 · 모듈 글롭 짝 · `move-source --pairs-file` 은 준비됐다. 남은 것: (1) 이동 한 번 — 모든 `Source/**/Tests` → `Test/Unit/<경로>`, `Source/Core/TestFramework` → `Test/Framework`, `IntegrationTests` → `Test/Integration`(435 쌍, 1567 파일, include 글 74). (2) 옛 판 지우기 — `SW_DEV_ONLY_SOURCE_PATTERNS` 의 `/Tests/`, 판정 셋의 `Tests/` 갈래, `IntegrationTests` 뿌리, Core 의 TestFramework 빼기 줄, 개발 등록 매크로 오류 글의 `Tests/`. (3) 생성기 · 린트의 `Tests` 판정(`layer_table` · `module_layer_guards` 의 층 목록, `folder_layout` · `naming_words` · `skip_parts` · `cook_code_digest`)과 경로 키 기준선 · `EditorLayers.toml` 예외 줄을 `is_test_path` 와 새 경로로. (4) 배포 헤더가 테스트 헤더를 include 하는 곳(`ThreadTestAccess` 등)을 끊는다 — 배포는 `Test/` include 경로가 없다. `Mods/`(견본 모드)는 테스트 폴더 밖 콘텐츠 자리로. 경로 문자열에 기대는 곳(ModSession · 스킬 · 훅 · `TEST_RESULT=` · `SCENARIO_RESULT=`)을 함께 옮기고, 배포 이음매 다섯은 shipping-check 로 확인.
- **읽기 오버로드 · 서버 getter:** XML · JSON 값 읽기 오버로드 26 · 서버 표 getter 약 40 은 DLL 너머 멤버 템플릿 명시적 인스턴스화 · hashed_string intern 초기화 순서를 빌드로 확인한 뒤 합친다.
- **지연 로드 여섯:** AssetIdentityRules · AssetReferenceFields · ClientOnlyTypeTable · RenderBlendPreset · 셰이더 DDC · AudioBusNameSources · PhysicsNameSources 를 메인 폴더에서 빌드하며 옮긴다(워크트리에서 빌드 없이 못 옮긴다). mutable_statics 가 클래스 정적 멤버 바깥 정의 · inline static const 도 보게 한다.
- **상수 · 리터럴 · 초기화:** P0: C++ 열거와 셰이더 상수의 짝 넷(데칼 채널 · 렌즈 플레어 모양 · 캔버스 사각형 플래그 · 입자 정렬)도 binding_slots.hlsli 12 절 정의로 받는다. P1: 창 크기 1280x720 일곱 곳 + Config 사본, Online JSON 쌍, 스플래시 세 플랫폼 팔레트, `game/` AssetPathRule 41 파일 → `AssetPathRule::game`, 시간 · 비율 · 메모리 단위 약 50(consteval 단위 함수). P2/P3: 허용 오차 계층 약 40, 에디터 레이아웃 px 약 1,150, MeshModifier 파라미터 323, 별칭 상수 308 · 지역 "없음" 표지 56. 규칙 표는 Config/Rules/Lint/MagicLiterals.json 으로. PROPERTY 기본값이 선언(1,392)과 생성자(1,133)에 반반이니 이력을 보고 하나로 정한다.
- **enum(중):** 서비스 결과 코드, 축, 부분집합 쌍 12, 이름 표 17 곳, 상수 묶음(AudioGraph 매개 번호 17, TextureLayerBake 루트 상수 11). 둘짜리 enum 중 bool 로 바꿀 것 10 개 안팎. 공통 enum 자리는 Engine/Foundation. 압축 enum 쌍은 합친다.
- **빈 값 표지 → optional 칸:** 남은 `findFieldAttribute` 손 확인(Material `_alphaCutoff`, MechCatalog `_range`, CameraPresetCatalog `_boundsMin` · `_boundsMax`, GameDataXML 커브 키, AbilityCatalog `_periodSeconds` · `_text` · `_value` · `_minValue` · `_maxValue`, AppearanceRuleCatalog 다섯 칸, ItemVisualCatalog 둘, ItemCatalog `_set` · `_equippedTag` · `_characterTag`)과 InputMap `readOptionalEnum( valueType )` 을 optional 칸으로 옮긴다. "적었는지" 가 뜻이 없는 칸은 손 확인만 지운다. AIDirector `_lastTime` · `_lastPickTime`(런타임 상태 -1)도 같다.
- **흐린 이름 남은 몫(Set 접미 · GameObjectStore):** NamingCpp "용어" 표의 "`Set` 은 GAS 이름과 이름 → 항목 묶음만" 대로 이름 → 항목 표가 아닌 것을 기전 이름으로 바꾼다(수명을 쥐면 `…Manager`, 칸 보관은 `…Pool` · `…Table`). 후보: RHILiveCommandListSet · RHISwapChainSet · JoltSoftBodySet · JoltVehicleSet · PostProcessMaterialSet · MaterialPSOVariantSet · DeferredTileLightingPSOSet · MaterialFallbackBufferSet · UIBindingSet · UIStyleSet · PreloadSet · AnimationComponentSet · AnimationPoseNodeSet · FractureLeafShapeSet · NetEndpointShardSet · BodyShapeSet · PluralRuleSet · CustomizationValueSet. GameObjectStore 는 0.4 결정대로 나눈다(SlotHandleTable · 컴포넌트 풀 · beginPlay 대기열, 남는 소유자 GameObjectRegistry). JoltJobManager(사용자 결정 2026-11-27) · FramePSOManager(PSO 를 만드는 정책과 저장소를 쥔다 — Manager 뜻 그대로) · MeshRenderData(언리얼 FStaticMeshRenderData) · AutomationTextStore(시나리오 `<Store>` 동사)는 그대로 둔다.
- **낱말 통일 물결(지금 도는 갈래가 합쳐진 뒤 한 번에):** NamingCpp "용어" 표와 조사 D2~D16 대로 바꾼다(흐름 동사 · 지우기 · 찾기 · 감시 값 `read…` 536 · 갱신 · 등록 · set/apply · `are` → is · 설정 접미 · folder 대 directory · 줄임말 약 680). 먼저 D19: 낱말 표 `_concepts` 를 개념마다 한 낱말로 넓혀 허용 낱말끼리의 겹침을 린트 데이터로 막는다(지금 이름은 `--ratchet` 기준선).

### 0.5 리플레이(배포 기능)

- 형식(`.swreplay`) 위에 남은 단계: P5 ReplayBar(배속 · 자유 시점 · 불러오기) → P6 로컬 킬캠(같은 기록의 마지막 N 초 + Restore 표시) → P7 배포(`ReplayPlayer::play`, 인자 `-replay` · `-replayRecord` · `-replayExit`) → P8 시나리오를 리플레이 위로(ScenarioPlayback · 시퀀서 Scenario · ScenarioAsset 삭제, `<ReplayRecord>` · `<ReplayPlay>` · `<ExpectReplayHashes>`) → P9 결정성(Jolt 상태를 키에(키 복원 뒤 물리 웜스타트가 가장 큰 위험) · 복원 순서 고정 · 워커 MXCSR · DeterministicMathUtil · 벽시계 · 난수). 서버 쪽 틱 인자는 세션 `finishServerTick` 으로 모은다.
- 규칙: 배속은 렌더 프레임당 기록 프레임 수(시간 배율 금지), 자유 시점은 해시에서 뺀 재생 카메라, 스트리밍은 Arrival 트랙이 몬다, 재생 중 해시가 갈라지면 멈춘다. 넷 스냅숏과 네트 판 킬캠 샷캠 연출만 따로 둔다.
- 테스트: 단위(Jolt · Box2D 헤드리스 300 틱 기록 → 재생 틱마다 SceneObjectHash 같음, 워커 수 바꿔 두 번, 키 파일 → 새 프로세스 복원), 시나리오(shooter3d 녹화 → 재생 everyTick, D3D12 기록 → Vulkan · GL 재생 해시 같음, 자유 시점 유무 해시 같음, 킬캠 복귀 뒤 전체 해시), shipping-check 줄 넷(녹화 · 재생 검증 · 잘림 거절 · 판 거절). 확인할 것: GameStateSnapshot 의 프로세스 의존 값, FixedStepTimer 누산기가 키에 드는지, 병렬 틱 순서, 다른 CPU 의 CRT 수학.

### 0.6 컨테이너 · 문자열 최적화(합친 뒤, 측정 먼저)

- 벤치: 프리셋 `Ninja-Release-NoChecks` 로 `bench` 케이스를 5 번 중앙값으로 재어 `Ninja-Release-STL` 과 견준다(프리셋은 있다).
- 후보(잡음보다 빨라진 것만 남긴다): 정수 · 포인터 · 열거형 키 `DefaultHash` 를 곱셈 한 번으로(해시 값이 저장 · 네트워크로 나가지 않는지 확인), `hashed_string` 읽기 인라인 · 리터럴 해시 컴파일 때, vector 의 `Memory::copy` · `move` 를 헤더 안 memcpy · memmove 로, small_vector 인라인 버퍼 통째 복사 · `_isUsed` 중복 · 기본 N=32 를 필수 인자로 · size · capacity 4 바이트, StringBuilder `ensureCapacity` 빠른 길 인라인, 해시 표 삽입 · 지우기 · `clear` 의 중복 일, `formatstring` 접두 바이트 루프.

### 0.7 RHI · 네트워크(상용 엔진이 기본으로 갖춘 것, 한 줄이 작업자 하나)

- **Vulkan 동적 오프셋:** 슬롯 세트(`VulkanRHIDevice::_slotSetLayout`)의 b 범위(b0..b2, `shaderslot::kConstantBufferSlotCount` 3)를 `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC` 으로 바꾸고 `createSlotPool` 의 풀 크기도 같은 종류로 잡는다. `VulkanRHICommandContext::resolveSlot` 은 상수 칸을 (버퍼, 구간 크기)로만 견주고 오프셋(링 칸 · 페이지 구간)은 동적 오프셋 배열에 둔다. `flushBindings` 는 오프셋만 바뀐 드로우에서 세트를 새로 받지 않고 같은 세트를 `vkCmdBindDescriptorSets` 의 `pDynamicOffsets` 로 다시 건다. 장치 고르기는 `maxDescriptorSetUniformBuffersDynamic` 이 3 이상인지 본다(Vulkan 1.0 코어, 명세 최솟값 8). 확인: 같은 시나리오에서 `RT.Bind.descriptorSetFlushes` 가 줄고 골든은 그대로다.
- **DX12 복사 큐:** `D3D12RHIDevice` 에 COPY 큐 · 펜스를 더하고 `beginTransferJob` 이 리스트 종류(DIRECT · COPY)를 받게 한다. `submitTextureUploadNative` 는 추적 상태가 COMMON 인 텍스처(스트리밍 밉 승격 `Texture2D::beginUploadMips` 가 새로 만든 것)만 COPY 리스트로 내고, 영역 업로드 · 되읽기는 지금처럼 DIRECT 다. 큐가 둘이면 끝나는 순서가 시리얼 순서와 갈리므로 `_transferFenceQueue` 워터마크를 큐마다 두고 작은 쪽을 쓴다. 능력 `RHICapabilities::_bCopyQueue`, 감시 값 `RHI.CopyQueueSubmits`. 확인: 두 큐 워터마크 단위 테스트, 텍스처 스트리밍 시나리오 골든 그대로.
- **Vulkan 복사 큐:** `VulkanRHIDevice` 장치 생성이 전송 전용 큐 패밀리(TRANSFER 만, GRAPHICS · COMPUTE 없음)를 찾으면 `_transferCommandPool` 을 그 패밀리로 만들고 DX12 줄과 같은 범위의 업로드를 그 큐에 낸다. 소유권은 전송 쪽 release 배리어와, 티켓이 끝난 뒤 첫 사용 앞 그래픽스 쪽 acquire 배리어(업로드 배치 `takeUploadBatch`)로 넘긴다. 그런 패밀리가 없는 장치(Android 대부분)는 `_bCopyQueue` 거짓이고 지금 길 그대로다.
- **기믹 복제 코덱:** `GimmickSnapshotCodec::encode` 가 `NetSnapshot` 에 직접 넣지 않고 `ReplicationServer::setEntity` 로 조각 엔티티를 내게 하고, `decode` 는 `ReplicationClient::getLatest` 의 스냅숏에서 묶음을 모은다. 단위 테스트: 문 회로가 있는 서버 씬에서 상태를 바꾸면 스냅숏 하나 뒤 클라이언트의 `GimmickStateSnapshot::computeHash` 가 서버와 같다.
- **기믹 복제 연결:** 서버 틱(`HubPawnReplicationComponent` · `ShooterNetPawnComponent` 의 `endTick` 앞)이 `GimmickStateSnapshot::collect` 결과를 코덱으로 싣고, 클라이언트는 새 스냅숏을 받으면 `GimmickStateSnapshot::apply` 한다(언리얼이 레벨의 문 · 엘리베이터 액터를 복제하는 자리). 엔티티 id 범위는 두 게임의 다른 엔티티와 겹치지 않게 정한다. 기믹이 없는 씬은 실리는 엔티티가 없다.
- **서버 링크 지연:** `CacheEndpoint` 가 `createPlatformTransport` 로 만들어 `RESPCacheStore::initialize` 에 넘기는 전송을, 개발 설정(Config/Dev)의 지연 값이 0 보다 크면 `DelayedStreamTransport` 로 감싼다. 서버 버스(`CacheServerBus`)가 그 위로 가므로 다중 서버 왕복에 지연이 걸린다(UDP 의 `NetEmulationTransport`, 언리얼 PktLag 자리). 배포 구성에는 컴파일하지 않는다. 확인: RESP 테스트에 지연 판 하나(왕복이 지연 × 2 이상, 조건 대기).

### 이름 바로잡기에서 남긴 몫

- 에디터 Job 파일 · Commands 값 형식 옮기기(층 껍데기에 걸린다).
- N11 기준선(NamingWordsBaseline · FolderLayoutBaseline)의 옛 이름 · 파일 이름은 그 파일을 고칠 때 줄인다(`--ratchet`).
### 리팩토링 1 물결에서 남긴 몫

- R1: FrameRecorder 의 종류별 엔진 자원 칸, 다른 큰 switch 표에 `-Wimplicit-fallthrough` 오류 걸기. 쿠킹 요청에서 그림자 · 깊이 프리패스 표 단계 PS 가 빠진 것을 cook 테스트로 확인.
- R3: FrameClock 후보. Linux 전용 Alsa · X11 은 Linux 빌드로 확인.
- R5: A1 · A4 · E6, test_tool_policy.py 의 Verify.json 직접 읽기. 웹 · Android configure 확인.
- R6: 원장 자산 id 가 아직 string 인 칸을 `LedgerAssetID` 로(`LedgerBalance` · `GuildStorageItem` 과 그 아래 칸 · `TradeSessionRecord` · 리더보드 보상 등급 · `LedgerAuditReport` · `Ledger.h` 레코드), SRPG 리터럴. 합성 대조 메시지(GUID) · 우편 첨부는 끝.

## 1. 다음 순서

1. 2 절 통합 실행 → 3 절 Linux.
2. 10 절 이름 · 폴더 바로잡기(물결 차례), 0.7 줄을 갈래로 나눠 병렬로.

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

## 9. 감사 열린 항목

줄 앞은 감사 ID 와 옛 번호 `[n]`(주석이 가리킨다, 다시 매기지 않는다).

- **P-4 [14] Android IME 조합:** 실기기(4 절).
- **O-12 [30] 원장 경로 부하:** PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Playground.external.json`), 재시도 · busy · 버린 도착 수. 종료 코드 5 는 재화 보존 깨짐.
- **A-13 [36] · K-11 [50]:** 2 절.

## 10. 이름 · 폴더 바로잡기

낱말 규칙의 정본은 naming-words 표 · docs/agents/NamingCpp 다. 남은 몫은 0 절 "이름 바로잡기에서 남긴 몫".

## 11. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer 는 Kenney 원본, VFX 25 종(MIT, 시트로 굽기).
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로(판정: 0).
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `models_raw/quaternius` 에, UBC 리타깃 상체 층.

## 사용자에게 받을 것

에셋 손으로 받기(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.

영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신(받으면 D3 공유 DDC), 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소(받으면 원본을 `store:<SHA-256>` 로 옮긴다 — `AssetSourceLocator` 는 준비됐다), 외부 CI 러너(받으면 여러 머신 샤드 시간 균형 T3), 온라인 서버 호스팅(받으면 MMO 키트 운영 비용을 셈한다).

판단을 받을 것: 훅 규칙 둘(하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지), Tony McMapface LUT. 네이버 액세스 토큰 로그인은 실제 서비스 테스트 때 공식 문서로 토큰 검증을 확인한 뒤 설정 거절(c655eb8efd)을 푼다.
