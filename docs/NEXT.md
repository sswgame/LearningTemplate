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
- 큰 switch 표에 `-Wimplicit-fallthrough` 오류를 걸고, 쿠킹 요청에서 그림자 · 깊이 프리패스 표 단계 PS 가 빠졌는지 cook 테스트로 본다(R1). FrameRecorder 의 종류별 엔진 자원 칸을 표로 옮긴다.
- 웹 · Android configure 를 돌린다(R5).
- `preflight --rerun-failed` 가 cpu(ASan nogpu) · linux 단계에서 진 것만 다시 돌게 고친다.

## 2. 결함 수정

- clang-tidy 결함 검사 18 개(약 440 건)와 `google-default-arguments`(가상 함수 기본 인자 554 건)를 `tidy --out` JSON 으로 세어 갈래로 나눠 고친다.
- `FarmPlotViewComponent` 색 넷과 Shooter 효과 색(`_tracerColor` · `_muzzleFlashColor` · `_effectColor`)을 머티리얼 HDR 틴트 매개변수로 옮긴다. `VoxelBlockCatalog::_color` 를 정점 색에 넘길 때 `toLinear` 로 푼다. 다 옮기면 `PropertyGridLayout::isColorRequested` 의 `Meta = "Color"` 갈래와 `Color.h` 의 `decodeSRGB` 경계 문단을 지운다.
- 결정성 후보를 고친다: 빠짐 · 들어옴으로 순위(머티리얼 · 메시를 처음 쓴 칸)가 바뀌어도 구성원 고치기가 배치 차례를 그대로 두는 것(순위를 에셋 GUID 로 바꾸거나 순위가 바뀌면 다시 나눈다), 포인터 키 `unordered_map` 을 도는 렌더 경로. GPU 불투명 배치 안 차례는 원자 연산 차례 그대로 두니(`GPUScene::uploadBatchTable` 주석) 아래 장면이 같은 깊이 겹침 때문인지 본다. 대상 장면: passvisibility · serializepasses · shooter3d_hitdecals · hitdecalbody · skycloudshadow · 넷 교전 결과.

## 3. 단일화

- 에셋 캐시 남은 몫을 합친다(텍스처 · 머티리얼은 참조 횟수 수명, 프리팹 · UI 글은 강한 참조 표). "Registry" 세 뜻을 나눈다. SceneObjectReference 읽기를 읽기 전용 걷기(ObjectReadSession)로 바꾼다. 합친 뒤 `SharedAssetTable::request` 적중 경로 ns(스레드 1 · 8)를 재어 5 % 넘게 느려진 정책 칸만 따로 둔다.
- `RenderPassKindInfo` 표에 뷰 켜짐 칸 · 실행 칸을 더해 `FrameViewResourcesInternal::isPassEnabledInView` · `FrameRecorder::executePass` · `FramePassRecorder::executePass` 의 switch 를 표 읽기로 바꾸고 빈 칸은 `static_assert` 로 막는다.
- `GPUMeshVertexPool` · `GPUMeshMorphPool` · `GPUVertexAnimationPool` 을 `GPUSpanPool` 하나로 모으고(구간 종류 · 올리기 함수는 정책 인자), 같은 입력열에서 올린 바이트 · repack 횟수가 같은지 본다.
- 에디터 편집 기록 남은 입구 `EditorDocumentState::record`(모델 9 곳) · `ProjectSettingsDocument::notifyEdited` 를 `DocumentEditRecorder` 로 옮긴다. 그래프 편집기 틀(복사 · 붙여넣기 4 벌), 시간축 5, 컴포넌트 인스펙터 4, 카탈로그 패널 둘, `[panelViewExempt]` 의 Common/Widgets 미분리 파일을 하나씩으로 합친다.
- 에디터 자체 테스트 케이스를 `Panels/<X>/Tests/` · `Common/GUI/Tests/` 로, `EditorSelfTestMarks` · `EditorSelfTestInput` 을 자동화 낱말로(126 파일), 자동화 훅 5 곳을 `Editor/Automation/` 으로, 에디터를 모르는 셋을 DevTools 로, `Engine/Automation` 의 `Scenario/` · `Watch/` 를 EngineDev 로 옮긴다.
- 테스트를 맨 위 `Test/` 로 옮긴다(FolderLayout.md "테스트"): `move-source --pairs-file` 로 `Source/**/Tests` → `Test/Unit/<경로>`, `Source/Core/TestFramework` → `Test/Framework`, `IntegrationTests` → `Test/Integration`. 옛 판(`SW_DEV_ONLY_SOURCE_PATTERNS` 의 `/Tests/` · 판정 셋의 `Tests/` 갈래 · `IntegrationTests` 뿌리 · Core 의 TestFramework 빼기 줄)과 생성기 · 린트의 `Tests` 판정을 `is_test_path` 로 바꾸고, 배포 헤더가 테스트 헤더를 include 하는 곳(`ThreadTestAccess` 등)을 끊고, `Mods/` 를 테스트 폴더 밖으로 옮기고, 경로 문자열에 기대는 곳을 함께 옮긴 뒤 shipping-check 로 배포 이음매 다섯을 본다.
- 상수를 하나로: C++ 열거와 셰이더 상수 짝 넷(데칼 채널 · 렌즈 플레어 모양 · 캔버스 사각형 플래그 · 입자 정렬)을 binding_slots.hlsli 12 절로, 창 크기 1280x720 일곱 곳 + Config 사본, Online JSON 쌍, 스플래시 세 플랫폼 팔레트, `game/` AssetPathRule 41 파일 → `AssetPathRule::game`, 시간 · 비율 · 메모리 단위 약 50 을 단위 함수로. 이어서 허용 오차 계층 약 40, 에디터 레이아웃 px 약 1,150, MeshModifier 파라미터 323, 별칭 상수 308 · 지역 "없음" 표지 56. PROPERTY 기본값을 선언과 생성자 중 하나로 정한다.
- enum 을 정리한다: 서비스 결과 코드, 축, 부분집합 쌍 12, 이름 표 17 곳, 상수 묶음(AudioGraph 매개 번호 17 · TextureLayerBake 루트 상수 11), 둘짜리 enum 중 bool 로 바꿀 것, 압축 enum 쌍. 공통 enum 은 Engine/Foundation 에.
- `findFieldAttribute` 손 확인(Material `_alphaCutoff`, MechCatalog `_range`, CameraPresetCatalog `_boundsMin` · `_boundsMax`, GameDataXML 커브 키, AbilityCatalog 다섯 칸, AppearanceRuleCatalog 다섯 칸, ItemVisualCatalog 둘, ItemCatalog 셋), InputMap `readOptionalEnum`, AIDirector `_lastTime` · `_lastPickTime` 을 optional 칸으로 옮긴다.
- `Set` 접미 18 개(RHILiveCommandListSet · RHISwapChainSet · JoltSoftBodySet · JoltVehicleSet · PostProcessMaterialSet · MaterialPSOVariantSet · DeferredTileLightingPSOSet · MaterialFallbackBufferSet · UIBindingSet · UIStyleSet · PreloadSet · AnimationComponentSet · AnimationPoseNodeSet · FractureLeafShapeSet · NetEndpointShardSet · BodyShapeSet · PluralRuleSet · CustomizationValueSet)를 기전 이름으로 바꾸고, GameObjectStore 를 SlotHandleTable · 컴포넌트 풀 · beginPlay 대기열로 나눈 뒤 남는 소유자를 GameObjectRegistry 로 한다.
- Actor 이름 35 곳을 뜻대로 바꾸고(전투 참가자 · 턴 참가자 · 감사 행위자는 Instigator, 테스트 표본) `Actor` 를 `_bannedTerms` 에 올린다.
- 낱말 통일 물결: 낱말 표 `_concepts` 를 개념마다 한 낱말로 넓혀(D19) 허용 낱말끼리의 겹침을 막고, NamingCpp "용어" 표 · 조사 D2~D16 대로 바꾼다(흐름 동사 · 지우기 · 찾기 · 감시 값 `read…` 536 · 갱신 · 등록 · set/apply · `are` → is · 설정 접미 · folder 대 directory · 줄임말 약 680).
- 원장 자산 id string 칸(`LedgerBalance` · `GuildStorageItem` 과 그 아래 칸 · `TradeSessionRecord` · 리더보드 보상 등급 · `LedgerAuditReport` · `Ledger.h` 레코드)을 `LedgerAssetID` 로, SRPG 리터럴을 상수로 옮긴다(R6).

## 4. 리플레이

- P5 ReplayBar(배속 · 자유 시점 · 불러오기).
- P6 로컬 킬캠(같은 기록의 마지막 N 초 + Restore 표시).
- P7 배포 실행(`ReplayPlayer::play`, 인자 `-replay` · `-replayRecord` · `-replayExit`).
- P8 시나리오를 리플레이 위로 옮긴다(ScenarioPlayback · 시퀀서 Scenario · ScenarioAsset 삭제, `<ReplayRecord>` · `<ReplayPlay>` · `<ExpectReplayHashes>`).
- P9 결정성: Jolt 상태를 키에 넣고(키 복원 뒤 물리 웜스타트), 복원 순서 고정 · 워커 MXCSR · DeterministicMathUtil · 벽시계 · 난수를 고정한다. 서버 쪽 틱 인자를 세션 `finishServerTick` 으로 모은다.
- 테스트: Jolt · Box2D 헤드리스 300 틱 기록 → 재생 틱마다 SceneObjectHash 같음(워커 수 바꿔 두 번, 키 파일 → 새 프로세스 복원), shooter3d 녹화 → 재생 everyTick, D3D12 기록 → Vulkan · GL 재생 해시 같음, 자유 시점 유무 해시 같음, 킬캠 복귀 뒤 전체 해시, shipping-check 줄 넷(녹화 · 재생 검증 · 잘림 거절 · 판 거절). GameStateSnapshot 의 프로세스 의존 값, FixedStepTimer 누산기가 키에 드는지, 병렬 틱 순서, 다른 CPU 의 CRT 수학을 확인한다.

## 5. 컨테이너 · 문자열 최적화

- `Ninja-Release-NoChecks` 로 `bench` 케이스를 5 번 중앙값으로 재어 `Ninja-Release-STL` 과 견준다.
- 잡음보다 빨라진 것만 남긴다: 정수 · 포인터 · 열거형 키 `DefaultHash` 곱셈 한 번(해시 값이 저장 · 네트워크로 나가지 않는지 확인), `hashed_string` 읽기 인라인 · 리터럴 해시 컴파일 때, vector 의 `Memory::copy` · `move` 를 헤더 안 memcpy · memmove 로, small_vector 인라인 버퍼 통째 복사 · `_isUsed` 중복 · 기본 N=32 필수 인자 · size · capacity 4 바이트, StringBuilder `ensureCapacity` 빠른 길 인라인, 해시 표 삽입 · 지우기 · `clear` 중복 일, `formatstring` 접두 바이트 루프.

## 6. RHI

- Vulkan 복사 큐: 전송 전용 큐 패밀리가 있으면 그 큐로 전체 텍스처 업로드를 내고, 그래픽스 큐 `vkQueueSubmit` 을 한 도우미로 모아 타임라인 세마포어 대기 · acquire 배리어를 거기서 건다.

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
