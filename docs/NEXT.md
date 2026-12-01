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

- clang-tidy 결함 검사(bugprone · cert · clang-analyzer)를 `tidy --out` JSON 으로 세어 검사별 갈래로 나눠 고친다.
- 결정성: GPU 불투명 배치 안 차례는 원자 연산 차례 그대로 두니(`GPUScene::uploadBatchTable` 주석) 아래 장면이 같은 깊이 겹침 때문인지 본다. 대상 장면: passvisibility · serializepasses · shooter3d_hitdecals · hitdecalbody · skycloudshadow · 넷 교전 결과.

## 3. 단일화

- `GPUMeshVertexPool` · `GPUMeshMorphPool` · `GPUVertexAnimationPool` 을 `GPUSpanPool` 하나로 모으고(구간 종류 · 올리기 함수는 정책 인자), 같은 입력열에서 올린 바이트 · repack 횟수가 같은지 본다.
- 에디터 편집 기록 남은 입구 `EditorDocumentState::record`(편집 전 스냅숏 — Appearance · BodyData · BonePose · Socket · PairedAnimation · CatalogDocument · ProjectSettingsJSONDocument)를 `DocumentEditRecorder` 의 `edit` 로 옮긴다. `edit` 이 mutate 앞에서 전 값을 잡고 바뀐 때만 올린다. 합치기 키는 끄는 구간으로 바꾸되, 캐릭터 편집기의 기즈모 끌기는 상호작용 읽기 함수가 기즈모 상태도 봐야 한다. `EditorDocumentState.h` 는 View 가 include 하는 허용 헤더라 창구를 값으로 들지 못한다(앞 선언 · 바깥 .cpp). 옮기기 전에 BodyData 편집 한 번의 직렬화 시간을 잰다. 그래프 편집기 틀(복사 · 붙여넣기 4 벌), 시간축 5, 컴포넌트 인스펙터 4, 카탈로그 패널 둘, `[panelViewExempt]` 의 Common/Widgets 미분리 파일을 하나씩으로 합친다.
- 에디터 자체 테스트 케이스를 `Panels/<X>/Tests/` · `Common/GUI/Tests/` 로 옮긴다. 등록 매크로 `SW_EDITOR_SELF_TEST` 가 7 층 `SelfTest/EditorSelfTest.h` 에 있어 아래 층 케이스가 보지 못하니 먼저 이 헤더를 `Common` 층으로 내린다. `Engine/Automation` 의 `Scenario/` · `Watch/` 는 Engine · 게임 프레임워크 본체가 include 하는 작은 형식(`AutomationComponentWatch.h` · `AutomationReadiness.h` · `AutomationStepRegistry.h` · `ScenarioPlayback.h`)만 Engine 에 남기고 나머지를 EngineDev 로 옮긴다.
- 테스트를 맨 위 `Test/` 로 옮긴다(FolderLayout.md "테스트"): `move-source --pairs-file` 로 `Source/**/Tests` → `Test/Unit/<경로>`, `Source/Core/TestFramework` → `Test/Framework`, `IntegrationTests` → `Test/Integration`. 옛 판(`SW_DEV_ONLY_SOURCE_PATTERNS` 의 `/Tests/` · 판정 셋의 `Tests/` 갈래 · `IntegrationTests` 뿌리 · Core 의 TestFramework 빼기 줄)과 생성기 · 린트의 `Tests` 판정을 `is_test_path` 로 바꾸고, 배포 헤더가 테스트 헤더를 include 하는 곳(`ThreadTestAccess` 등)을 끊고, `Mods/` 를 테스트 폴더 밖으로 옮기고, 경로 문자열에 기대는 곳을 함께 옮긴 뒤 shipping-check 로 배포 이음매 다섯을 본다.
- 상수를 하나로: C++ 열거와 셰이더 상수 짝 넷(데칼 채널 · 렌즈 플레어 모양 · 캔버스 사각형 플래그 · 입자 정렬)을 binding_slots.hlsli 12 절로. 이어서 허용 오차 계층 약 40, 에디터 레이아웃 px 약 1,150, MeshModifier 파라미터 323, 별칭 상수 308 · 지역 "없음" 표지 56. PROPERTY 기본값을 선언과 생성자 중 하나로 정한다.
- Online JSON 쌍: `Config/Server/Online/Playground.online.json` 과 `Playground.external.online.json` 이 잎 168/170 을 같이 적는다. 바깥 판이 바탕 파일 위에 다른 칸만 덮게 한다(언리얼 ini 계층). `PlatformConfigOverride` 가 `_listKit` 배열을 통째로 바꾸니 키트 목록을 이름 → 설정 객체로 바꾸거나 배열을 `_name` 으로 맞춰 합친다. `PlaygroundOnlineDevCommands` 의 `kArrDevLoginName` 도 같은 JSON 에서 읽는다.
- enum 을 정리한다: 온라인 키트 결과 열거의 NotFound · CapExceeded · InsufficientFunds 를 `OnlineError` 범주와 하나로 맞추고, 부분집합 쌍 12 를 하나로 합쳐 범위 판정을 두고, 남은 손 이름 표(`TerrainBrushMode` 콤보 · 명령 이름, 애니메이션 상태 반복 콤보 등)를 ENUM 이름과 `EditorWidgets::comboEnum` 으로 옮기고, 둘짜리 enum 중 뜻이 둘뿐인 것 10 개 안팎을 bool 로 바꾼다. 공통 enum 은 Engine/Foundation 에.
- GameDataXML 곡선 키의 `findFieldAttribute`(`time` · `value`) 손 확인을 지운다. `FloatCurveKey` 를 다른 형식이 기본값으로 쓰므로 `Required` 를 둘 수 없다.
- GameObjectRegistry 에서 컴포넌트 풀(ComponentPoolEntry 맵 · 목록)과 id 표(ObjectSlotTable · 넘침 맵 → SlotHandleTable)를 뗀다.
- Actor 이름 35 곳을 뜻대로 바꾸고(전투 참가자 · 턴 참가자 · 감사 행위자는 Instigator, 테스트 표본) `Actor` 를 `_bannedTerms` 에 올린다.
- 낱말 통일 물결: 낱말 표 `_concepts` 를 개념마다 한 낱말로 넓혀(D19) 허용 낱말끼리의 겹침을 막고, NamingCpp "용어" 표 · 조사 D2~D16 대로 바꾼다(흐름 동사 · 지우기 · 찾기 · 갱신 · 등록 · set/apply · 설정 접미 · 줄임말 남은 몫: `_scopedWords` 줄임말 경로 300 곳 — 우리 합성 이름(pSrc · srcSize · pDst · dstCapacity · _pPrev · _dstOffset · arg0 · val64 따위)은 rename-symbol 로 풀고, 같은 함수에 새 이름이 이미 있어 못 푼 지역 이름은 다른 이름으로, 바깥 헤더 철자(srcAccessMask · SrcAlpha · MSG)와 매크로는 둔다).
- 등록 짝 맞추기 남은 몫(조사 D6, 낱말 표 `_concepts` "나중에 불리는 것 등록" 줄): GPU 자원 · 입력 키 밖의 `bind*` 약 80 개를 함수 몸통대로 `link` · `attach` · `register` 로 바꾼다. 서브시스템 · 모듈 배선(`bindEngineSubsystems` · `bindEditorSubsystems` · `bindSubsystemSlots` 와 `EngineSubsystemBindResult` · `EngineSubsystemBindKind`, `bindModuleSubsystems` · `bindScopedSubsystem` · `bindService` · `bindUIService` · `bindUISystem` · `bindMetricRegistry` · `bindStore` · `bindRouter` · `bindLogContext` · `bindGameAPI` · `bindEditorAPI` · `bindGlobalVariableEnumNames` · `bindEnumNames`)은 link, 캐릭터 · 리그(`bindSocketParts` · `bindRigUnits` · `bindRig` · `bindUnit` · `bindRigidUnit` · `bindRigidComponentUnit` · `bindObject` · `bindExternalTargets` · `bindPoints` · `bindParticipants` · `bindRoles` · `bindToAbilitySystem`)는 attach · link, 스레드(`bindToCurrentThread` · `bindToThread` · `bindUpdateThread` · `bindBusThread`)는 attach(언리얼 `AttachToThread`). `bindSpawned` 는 짝인 `registerSpawned` 와 맞춘다. 키트 · 에디터(`bindCatalog` · `bindGameMode` · `bindLand` · `bindParty` · `bindScreen` · `bindSource` · `bindRow` · `bindNodes` · `bindParams` · `bindComponents` · `bindPreviewScope` · `bindSelection` · `bindConsentSetting` · `bindEvent` · `bindActive` · `bindAddress` · `bindToken` · `bindBodyOwner` · `bindOwner` 따위)는 몸통을 보고 고른다. UI 데이터 바인딩(`UIBindingManager` · `bindHUDViewModel` · `bindStateValue`), SQLite `bindValue`, `ObserverSlot` · `DelegateSlot` 의 `bind`(register 는 C++ 예약어)는 둔다.

## 4. 리플레이

- 명령줄 재생(`-replay`) 중에 `ReplayBar` 를 열고, 재생 카메라에 포토 모드 조작 맵을 붙인다.
- P8 시나리오를 리플레이 위로 옮긴다(ScenarioPlayback · 시퀀서 Scenario · ScenarioAsset 삭제, `<ReplayRecord>` · `<ReplayPlay>` · `<ExpectReplayHashes>`).
- P9 결정성 남은 몫: 키를 다른 프로세스에서 되돌릴 때 오브젝트 id 를 복원한다(지금은 새 id 라 물리 상태의 사용자 값 짝이 없어 거절된다). `PhysicsContactTracker` 접촉 쌍을 키에 싣는다. Jolt 관절 구속 · `CharacterVirtual` 상태 · Box2D 월드 상태(API 가 없어 같은 차례로 다시 짓는 길을 정한다)를 키에 넣는다. DeterministicMathUtil 을 시뮬레이션 경로에 쓰고, 시뮬레이션이 벽시계 · 전역 난수를 읽지 못하게 형식으로 막는다. 서버 쪽 틱 인자를 세션 `finishServerTick` 으로 모은다.
- 테스트: Jolt · Box2D 헤드리스 씬 300 틱 기록 → 재생 틱마다 SceneObjectHash 같음(워커 수 바꿔 두 번, 키 파일 → 새 프로세스 복원, Jolt 씬 단독 300 스텝은 `PhysicsScene3DTest.SimulationStateReplaysNextStepsExactly`), shooter3d 녹화 → 재생 everyTick, D3D12 기록 → Vulkan · GL 재생 해시 같음, 자유 시점 유무 해시 같음. 병렬 틱 순서, 다른 CPU 의 CRT 수학을 확인한다.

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
