# 할 일

할 일 · 계획은 이 문서 하나다. 끝난 줄은 지운다(기록은 git). 규칙은 `AGENTS.md` 목차의 `docs/agents/`, 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`).

- 작업자는 이 문서를 고치지 않는다 — 통합 커밋이 줄을 지운다(커밋 메시지에 `감사 <ID>`, 주석의 `감사 <ID>` 는 `git log --grep`).
- 게임이 완성되기 전의 측정값은 고칠지를 정하는 기준이 아니다(사용자 결정). 5 절과 "측정 뒤" 줄은 상용 엔진과 구조를 견줘 정한다: 틀린 모양 · 규모에 따라 나빠지는 모양이면 재지 말고 고치고, 이미 정본이거나 상용 엔진도 하지 않으면 줄을 지운다. 측정은 조절 값(합성 벤치)과 고친 뒤 느려지지 않았는지 보는 데만 쓴다.
- 차례: 결함 · 계약 → 구조 장치(형식으로 막기) → 정본과 다른 성능 구조.

## 0. 인계(2026-11-28 — 다음 세션은 여기부터)

- 다음 차례: ① 통합 브랜치 w-integ 를 main 으로 옮겨 검증 · push(0.1) → ② 결함 수정(0.2) → ③ 단일화(0.3, 이름 결정 0.4 와 함께) → ④ 리플레이(0.5) → ⑤ 컨테이너 최적화(0.6) → ⑥ Linux 검증(`linux-verify`) → ⑦ 에셋 GUID 데이터 이전(8 절).
- 리팩토링의 기본값은 "합친다"(사용자 결정 2026-11-28). 따로 둘 근거는 (a) 합치면 성능 · 시간이 숫자로 떨어진다, (b) 형식이 막던 결함이 다시 생기고 그 검사를 테스트 · static_assert · 로드 검증으로 옮길 수 없다, 둘뿐이다. "의미 · 계약이 다르다" · "이미 겉틀" · "층 규칙뿐" · 배포 전 데이터 호환은 근거가 아니다. 계약 차이는 정책 템플릿 인자 · 데이터 · 표로 받고, 판정은 입구가 여럿이어도 함수 하나를 지나게 한다. 차례는 합치기 → 이름 → 최적화.
- 조사 보고서(묶음마다 파일:줄 · 옮길 곳 수 · 위험)는 세션 스크래치에 있어 사라질 수 있다. 아래 줄이 정본이고, 착수할 때 그 묶음을 코드로 다시 센다.
- `[코드]` 는 빌드 없이 지금 짤 수 있는 일, 나머지는 실행 · 실기기 · 계정이 있어야 한다. 맡긴 갈래는 "맡긴 일" 표에 있는 동안 다른 작업자에게 다시 주지 않는다.

### 0.1 통합 중

- 38 갈래를 모두 w-integ(끝 eb9916c548)에 합쳤고 main 에 합쳤다(push 전). 갈래 워크트리 39 개는 지웠다. 남은 워크트리: `LT-wt/integ`(main 검증 뒤 지운다), `LT-wt/review`(읽기 전용 335d504333, 조사용 — 지워도 된다). 병합 상세 · 손으로 합친 곳 · 테스트 없는 동작 변화는 각 병합 커밋 메시지에 있다.
- **지금 멈춘 자리: cmake 구성.** 갈래들이 파일 이름을 바꿨는데 CMake 의 손 목록이 옛 이름을 들고 있어 구성이 하나씩 멈춘다. 고친 것: EditorLayers.toml 의 낡은 `panelViewAllowed` 줄(EditorDragPayload.h), Core `PolygonTriangulation.cpp` → `PolygonTriangulationUtil.cpp`, Engine 결정성 표시 `DestructionDamage.cpp` → `DestructionDamageEvent.cpp` · `PolygonFracture.cpp` → `PolygonFractureUtil.cpp`, Editor UI 테스트 소스 `ImGuiOSInputFilter.cpp` → `ScopedImGuiOSInputFilter.cpp`. 다음에 멈춘 곳: `Source/Editor/CMakeLists.txt:281` — `Common/Asset/ModelImport/MeshFracture.cpp` 의 결정성 표시를 짓는 EditorCore 부분이 없다(파일이 옮겨졌거나 이름이 바뀌었다). `cmake --preset Ninja-Release` 를 오류가 없을 때까지 되풀이한다. 근본 원인은 파일 이름을 손으로 적은 CMake 목록(0.3 CMake "소스 필터 · 결정성 표시 → 표 하나")이라, 다 고친 뒤 그 묶음을 먼저 한다.
- 구성이 서면 메인 폴더에서 한 번: Release · Server 빌드 → 생성물 다시 만들기(.gen.inl 전체, `--gather-text` 번역 sourceHash, 셰이더 쿠킹 전체 — 엔진 텍스처 칸이 32 칸 늘었다, 임포트 스탬프, magic-literals 기준선 새로 만들어 대조) → 새 골든(카트 서킷 · 피격 데칼 · 새 렌더 시나리오, `-scenario-record-missing-golden` 으로 혼자 뜨고 그림 확인) → preflight → api-diff 이름 검토 · folder-layout 데이터 넓히기.
- 통합에서 처음 확인되는 것: epoll · IOCP 전송 수정을 새 연결 상태 구조로 손으로 옮김(TestNetTransport), 새 REFLECT 형식 `SecretBytes`, 응답 형식 복사 불가(Linux · Android 전용 TU 가 복사하면 거기서 진다), RHI `requireBufferKind`(생성 입구를 거치지 않은 핸들 거절), 대소문자만 다른 include(Linux), 캐시 이름 변경(ShaderCache → ShaderCacheSubsystem 등), weathergarden 피 데칼 상한 8 → 32, 파일 감시 사건 200 ms 묶음, Fileserve 는 adb reverse 로만, 내비 쿡이 모든 씬을 짓는다, dzn 체인 RHI.PipelineFeatureMissing.
- 통합 근본 원인: 리팩토링 갈래가 API 꼴을 바꾸고 호출처는 자기 갈래의 일회성 스크립트로만 옮겨, 옛 바탕 갈래가 옛 꼴을 충돌 없이 다시 들인다. 다음부터 꼴을 바꾸는 갈래는 형식으로 옛 꼴을 못 짓게(삭제 · `= delete` · 이름 금지 표) 한다.
- 그림 확인: 카메라 흔들림 · 메시 모디파이어 노이즈, RigIK 정반대 방향(-q), TAA · 구름 기록 칸, 파이프라인 선택 경로, 픽셀 마을 스프라이트 이름(`walk_Down`), 메모리 추적기 · 로그 글 철자(`Allocation size` 등). 판단 남음: TAA 출력의 앨리어싱 제외를 지울지(`-gv_transientAliasing=0` 비교).

### 0.2 결함 수정(통합 끝 커밋에서, 위부터)

- **[코드] 보안:** `Scripts/.../platform_sdk.py:78` tar 경로 검사 없음, `llvm.py:324-329` · `tool_download.py:121-122` 위험 항목을 조용히 건너뜀 → 검사하는 압축 풀기 하나(위험 항목이면 멈춤). 내려받기 해시 고정 0 건 → 공식 배포 sha256 을 `Config/Environment` 에 적고 다르면 멈춤. `server_image.py --game` 이 검증 없이 systemd 유닛 · 루트 tar 경로에(중간), `move_asset.py` 가 `..` 마디 통과(낮음).
- **[코드] 데이터 손실:** `WindowsPlatformFileSystem.cpp:126` 이 `FILE_FLAG_OPEN_REPARSE_POINT` 없이 핸들을 열어 정션 · 폴더 심볼릭 링크가 `_bLink=false` → `FileUtil::removeDirectory` 가 링크 대상 내용을 지운다(테스트 밖 호출 18 곳). 링크 판정 함수 하나 + 정션 테스트, `makeCanonical` · `setWriteTicks` · PlatformFileUtil 링크 판정도.
- **[코드] 에디터:** 미리보기 창 미저장 판정이 명령 수만 봐서 저장 → Ctrl+Z → 새 편집이 닫을 때 확인 없이 사라짐(EditorPreviewPanelScene.cpp:217) → CommandStack 판 번호 + 저장 지점. 스프라이트 클립 빈 클립 저장이 옆 `<이름>.spriteclip.xml` 을 덮음(SpriteClipPanel.cpp:597), 타일맵 Path 칸 다른 맵 덮음(TileMapPanel.cpp:479) → 다른 이름 저장은 새로 만들기 전용, 기준은 읽은 파일만. 콘텐츠 브라우저 컬렉션 경로 참조 · 공유 컬렉션 통째 쓰기 · 데이터 테이블 매 저장 다시 쓰기(낮음). 같은 꼴이 MeshModifierEditorSubsystem · CharacterEditorViewModel 에 있을 수 있다 — 0.3 E-B1 에서 함께.
- **[코드] 씬:** NetObjectTableSubsystem.cpp:74 죽은 오브젝트 씬 번호 항목 남음(하위 레벨 재입장 때 파괴 · 페어드 복제 잃음), SceneStreamingSubsystem.cpp:778 짓는 중 조각으로 넘어온 오브젝트를 짓지 않음, `setCameraSource` NaN 미검사(`StreamingSource::validate` 하나로), 세이브 하위 레벨 자리 NaN, `regroupObjects` 하위 레벨 소속 · `removeSubLevel` 직후 같은 이름 `addSubLevel`(그럴듯함).
- **[코드] 렌더러:** FrameDisplayEncode.cpp:74 새로 만든 HDR UI RT 를 비우지 않고 읽음(`RHITextureSlot::ensure` 가 Created 를 [[nodiscard]] 로, 회전 대기 텍스처도), froxel 크기 두 패스 따로 판정(로드 검증으로), 식생 임포스터 메시 리로드 미반영, SceneCapture 출력 없을 때 렌더러 남음, `castsLocalShadow` · `_params.w` 가 LightKindTable 밖, renderfix 4(빈 LOD 뷰)를 `computeAllowedError` 길에도.
- **[코드] 그 밖:** RaceDetectContext.cpp:64 주인 id 가 첫 읽기 스레드로 남아 겹친 읽기 · 쓰기 놓침, SliderWidget `setRange` 가 NaN 최소 · 최대를 저장(같은 꼴 후보: 애니메이터 레이어 가중치 · ReflectedValue::setNumber · MeshModifier 커브 · MetricRegistry::addFloat), JRPG 능력치 `HealthStateMachine` 은 9473c32da0 일괄 개명 사고(옛 `CombatHealth`, 실제 vit) → `Vitality`, CMake 파이썬 호출 3 곳 `-X utf8` 빠짐(쿠커 지문 · ABI 다이제스트 · 서드파티 고지), `Fuzz.*.Smoke` 라벨 없음(`-L` 실행에서 빠짐), 관절 판정 셋을 `PhysicsJointDesc::validate()` 하나로.
- **[코드] 온라인 남은 비밀 그릇:** 제공자 인터페이스 `const vector<uint8>&`(사본은 없음), 캐시 공용 응답 `CacheReply` · `CacheMessage`, `BitWriter` 원본 버퍼, HTTP/2 · 텔레메트리 외 범용 그릇.

### 0.3 단일화(묶음마다 착수 전에 코드로 다시 센다)

- **범위 구조:** `SubsystemScope` 를 `SubsystemCollection` 에 합친다(이름 SubsystemCollection, 언리얼 FSubsystemCollection 자리). `EditorContext` 를 지우고 ImGuiEditor 가 컬렉션을 소유, `editor::getSubsystem<EditorContext>().getSubsystem<X>()` 우회 79 곳을 한 번 찾기로(약 150 파일 기계 치환), engine · game · editor 의 슬롯 · 찾기 · 범위 가드 3 벌을 한 템플릿으로(`game::` 호출 모양은 그대로).
- **Core:** 작은 Util 넷(ASCII · HexDigit · XorShift32 · FourCC)과 DynamicModules.h 흡수, 경로를 절대 경로로 올리는 입구 5 → 3 과 래퍼 · 비교 키 쌍, ReflectionParser 자체 명령줄 해석기 → CommandLine, AtomicSlot → ObserverSlot 정책, 네트워크 작은 헤더 7 → 3, 시각 형식 → `TimePoint<Tag>`, 구독 목록 둘, 128 비트 id 셋 → `Id128<Tag>`, 문자열 나누기 다섯 → `StringUtil::split`(따옴표 · 괄호 지원), BuildInfo.h · DynamicModules.h → BuildConfig.h, 압축 타입 헤더 넷, BitFlagTrait + EnumUtil, 큐 정책(OverflowConcurrentQueue · SpscQueue → ConcurrentQueue, 큐 벤치 먼저), 덮어쓰는 링 기록기 셋(NetFlowLog · ProfilerTimeline · CrashBreadcrumbStore), 구현 하나인 가상 셋 → 함수 표, float2 · 3 · 4 · double3 공통 연산.
- **가상 인터페이스 기준:** 남길 근거는 실행 중 구현 여럿이 함께 걸림(IContentFileSource · ILogOutput) 또는 층 경계 너머 구현뿐이다. 테스트 가짜만으로는 근거가 아니다. IAsyncFileIOBackend → 컴파일 때 플랫폼 선택, ILogBackend → 함수 표, INetAEAD · ITLSSession · ITLSContext · INetSecurityProvider → 보안 제공자 하나.
- **컨테이너:** std 구성을 감싸기 클래스(Std/StdVector.h · StringStorage · DenseHashIndex · SortedStorage · DequeStorage) 대신 형식 별칭으로(우리만의 확장 멤버는 자유 함수로, 반복자를 `T*` 로 받는 곳은 `data()` 로). 링 5 형식 → 위치용 · 키용 2 클래스 + 정책, ChunkedArray → PagedArray 정책 변형(std::deque 상속 제거), RHIHandleTable → SlotHandleTable 정책, ObjectSlotTable → SlotHandleTable(메모리 안 찾기는 칸 + 세대, 영속 id 는 따로 — 폴백 맵 · 최대 32 MB 청크 제거), IDAllocator + IndexFreeList → `IDAllocator<TID, Monotonic|Reuse>`(손 `_next…++` 약 45 곳도), small_vector 철자 통일(ReflectionParser CONTAINER 표 한 줄 + 표에 없는 별칭 오류), UnionFind → Destruction, SpanAllocator → RHI, frame_vector · SortedTable(상수 정렬 배열 + static_assert) · ModuleDependencyGraph 는 형식을 없앤다, LRUMap → LRUCache(DenseHashTable 위로, 키 한 번 · 해시 한 번). 남김: EnumArray(별칭이면 열거형이 지워짐) · PagedArray · NameHashIndex · DependencyGraph · DynamicBitset · SpatialHashGrid2D.
- **ModuleManager:** M3 에디터 진입점 표 둘 → 하나, M2 라이브러리 올리기 · 내리기 세 벌 → 한 형식, M1 IModuleHotReloadManager 삭제(동적 로드 절반을 DevTools DynamicGameModuleManager 로 — 662582fd9c 의 의존 방향 유지), M4 게임 호스트 둘 · 시작 진입 셋, M5 IModuleLoaderSubsystem → 구체 클래스, M6 모듈 해석 C++ · CMake 두 벌 → 생성기, M7~M11 작은 것, M12 정적 등록 모델 둘(판정 보류). 차례 M3 → M2 → M1 → M4(M1 과 한 작업자) → M5 → M6.
- **ReflectionParser(소스 60 → 약 48):** Min/Max 범위 해석 4 곳 규칙 다름, 쉼표 나누기 5, 식별자 판정 11, 이름 조각 루프 2, 열거자 방문자 2, 프로퍼티 수집 꼬리 2, "같으면 쓰지 않기" 3, 로그 148 건(위치 없음 약 130), AnnotationApply · CursorReader · SourceTokens · AnnotationLookup 합치기, 엔진과의 사본(XML 속성 이름 규칙 · TickMode 철자 · FQN 잎 이름). 생성물 바이트 비교로 검증.
- **Engine:** 손으로 짠 정적 등록부 28 쌍 → NamedEntryRegistry, AssetCacheBase 파생 8 → 템플릿 + 정책, 물리 씬 역할 인터페이스 6 + 빈 대체 3 → 1, RHI 어댑터 인터페이스 2 + 디바이스 안 어댑터 7 → 디바이스 가상, 백엔드 커맨드 리스트 5 + 전달 클래스 → 0, 직렬화 읽기 상태 기계 셋(JSON · XML · 바이너리) + orphan 만들기 셋 → `ObjectReadSession`, ReflectedValueVisitor → ReflectPropertyVisitor 옵션, 볼륨 모양 · 크기 표현 · 가중치 식 · 스트리밍 경계 → `VolumeShape`, 애니메이션 단계 어댑터 12 → `registerFixedStep`, 안개 · 비 가림 · 바람 컴포넌트 ↔ Settings 필드 복제, 이름 검증 3 구조체 → NameSource 메타, SplashWindow 겉틀, INavMesh + INavMeshTileStore, "Registry" 세 뜻. 성능이 걱정인 U5 · U7 · U4 · U8 · V1 · A1 · S1 은 잴 것(RT.* p50/p99 · 패스 판정 호출 수 · 풀 update · 캐시 적중 ns)과 기준(잡음 2 배, 캐시 +5 %)을 정해 넘을 때만 그 정책 칸을 남긴다.
- **GameFramework:** HUD 뷰모델 22 → 값 묶음 뷰모델 하나(엔진 UI 바인딩이 동적 칸을 받게 먼저), 접촉 · 트리거 컴포넌트 → TriggerComponent + 동작 목록(1 단계 BoostPad · LaunchPad · ItemBox `canAccept` 복제), 아이템 곁표 Def 9 → ItemDef 조각, 잠금 · 문 · 장치 Def 7 → LockDef + 기믹 회로 데이터, 온라인 제공자 그룹 3 → 템플릿, 날씨 곁표 2, 이벤트 → 소리 표 18 곳, RTS 기반 가상 · Util 3, 자체 맵 카탈로그 3(MonsterCatalog 는 `unordered_map` 순회라 비결정), PartyItemSpawner. `Source/Games/NileCity` 는 허브 미니게임으로 옮긴다(프리셋 `SW_GAMES NileCity` 4 곳도).
- **Editor:** 씬 · 패널 문서 · 상태 문서의 미저장 · 저장 · 닫기 확인을 문서 개념 하나로(MeshModifier · CharacterEditor 포함, AssetWriter 소유 3 → 1, 되돌리기 소유 7 → 1), 명령 등록 셋 → 하나, 그래프 편집기 틀(7 패널 중 2 만 사용, 복사 · 붙여넣기 4 벌), 파일 막대 단추 16 곳 → 하나, 문서 패널 기반 3 층 → 1, 검색 · 열기 팝업 3 → 1, 시간축 5, 컴포넌트 인스펙터 4, ImGui 표 직접 사용 67 곳 → 표 도우미, 카탈로그 패널 둘, FixedFrameDelta · EnvironmentFreeze 서브시스템 모양.
- **테스트 · 자동화:** EditorSelfTest 를 Core TestRunner 로(먼저 자체 거르개 삭제 · 한 단계 케이스 4 건 단위 테스트화, 다음 `SW_TEST_CASE_STEPPED` + 프레임 구동기로 실행기 · 매크로 · `gv_editorSelfTest*` · `editor.unitTests` 다리 삭제). 케이스는 `Panels/<X>/Tests/` · `Common/GUI/Tests/` 로, `EditorSelfTestMarks` · `EditorSelfTestInput` 은 자동화 낱말로(126 파일), 자동화 훅 5 곳 → `Editor/Automation/`, 에디터를 모르는 셋(정지 판정 · 테스트 선택 · 출력 파서 · 단계 인자 검사)은 DevTools 로. `Engine/Automation`(31 파일, 배포에 지어짐 · 배포 사용 0) + GameAutoplay 3 → `Source/Engine/Dev/`(DevFolders 표 한 줄, include 약 303), 잔재 include 12 파일 삭제. 중복: 기준선 쓰기 정책 enum 2, 로그 게이트 2(DevTools AutomationLogPolicy ↔ Core TestRunner), 결과 줄 · 보고 쓰기 4 · 읽기 C++ 2 + 파이썬 6, 종료 코드 12 손 적기(`TestCaseRegistration.h:49`), 글롭 맞춤 2. `IntegrationTests` → `TestHarness/{Drivers,Fixtures}`, `Mods/` 는 밖으로(`ModSession.cpp:48` 이 경로 문자열로 읽는다), README 는 테스트 시스템 목차 하나. 경로 문자열에 기대는 곳(ModSession · 스킬 · 훅 · SourceTree.cmake · `TEST_RESULT=` · `SCENARIO_RESULT=`)을 함께 옮긴다. 배포 이음매 다섯(종료 감시 · 렌더 수렴 판정 · 시퀀서 Scenario · NetSim readValue · IGameAutoplayQuery)은 배포 빌드에서 shipping-check 로 확인.
- **Scripts:** 명령 입구 둘 → 하나(직접 실행 24 개, preflight 의 프로세스 재호출 8 회), git 호출 약 25 → 5 함수, 인자 편집 3 → 1 · 결과 줄 정규식 3 → 1, 린트 규칙 틀(파일 고르기 11 · 래칫 3 · include 정규식 9 · 접미사 표 약 25 → 선언 + 공용 틀), 설정 읽기 15 · 오류 형식 10 → 하나, 설치 흐름 4 → 1, 같은 사실 두 표, C++ · 파이썬 손 맞춤 9 건, verify 명령 5 → 2~3, package · refactor · scaffold.
- **CMake:** 모듈별 CMakeLists 약 100 개를 매니페스트 루프 하나로(특이 키트 6 개만 남김), KIND · DEV_TYPE · EXPORTS 를 종류에서(KIND 인자 · `SW_DYNAMIC_MODULES_<KIND>` 는 죽은 것), 쓰지 않는 옵션 5(`SW_CPP_STANDARD` 포함) · 호출 0 함수 · GCC · MSVC 컴파일러 파일 · 참조 0 프리셋 삭제(`Ninja-Release-STL` 은 컨테이너 std 비교 기준이라 남긴다), 소스 필터 3 종 + 리플렉션 훑기 사본 → 표 하나, 결정성 표시 8 곳 → 표, 정체성 정의 · PCH · 층 가드 쓰기 셋, ctest 등록 약 45 곳 꼴 넷 → 함수 둘, 플랫폼 · 백엔드 표 셋, vcpkg 위치 셋, 프리셋 되풀이 값, 런타임 복사 형식 5, ThirdParty 한 줄 CMakeLists 약 20.
- **함수(남은 몫):** 읽은 뒤 값을 고치는 `*this = X{}; finishLoad( loadDesc )` 꼴 6(FacialRig · SpriteLibrary · SpriteClipAsset · NetEmulationPresetTable · SurfaceKindTable · ZoneProfile) → `ReflectedXMLReadOptions` 에 읽은 뒤 단계(언리얼 PostLoad) 칸을 두고 `ReflectedXMLAsset` 으로. RESPConnection 이 연결마다 HTTPLink 를 들게 해 평문 쓰기 · 암호문 비우기 사본을 지운다(HTTPLink 는 HTTP 전용이 아니라 이름도 함께). 기믹 고정 간격 onTick 8 은 Engine "애니메이션 단계 어댑터 → registerFixedStep" 묶음에서. XML · JSON 값 읽기 오버로드 26 · 서버 표 getter 약 40 은 빌드로 DLL 너머 멤버 템플릿 명시적 인스턴스화 · hashed_string intern 초기화 순서를 확인한 뒤에.
- **상수 · 리터럴 · 초기화:** magic-literals 기준선은 898 파일 · 4,079 리터럴(상위 값 100 개가 74 %). 규칙이 못 보는 것: 이름 붙은 상수의 같은 값 중복, 문자열, HLSL · Config · 파이썬, 칸 기본값, 한 자리 정수. P0 — Material.cpp:161 이 RHIConstants.h:48 과 같은 정렬 상수를 다시 정의, HLSL ↔ C++ 같은 이름 · 값 34 쌍(+ HLSL 끼리 약 11 묶음 → 셰이더 계약 hlsli 하나), 프로파일 키 15 개(42 곳 → ProfileKey 형식), SceneCooker ↔ SceneCellSplitter 사본, 자동화 보고 JSON 키. P1 — 창 크기 1280x720 일곱 곳 + Config 사본, Online JSON 쌍(잎 168/170 같음), 스플래시 세 플랫폼 팔레트(값이 이미 갈라짐), `game/` AssetPathRule 41 파일(→ `AssetPathRule::game` 팩토리), "SWGame" 4 곳, 시간 · 비율 · 메모리 단위 약 50(consteval 단위 함수). P2/P3 — 허용 오차 계층 약 40 정의, 에디터 레이아웃 px 약 1,150, MeshModifier 파라미터 323, 텍스처 역할 이름 표 셋, 별칭 상수 308 · 지역 "없음" 표지 56. 규칙 표는 Config/Rules/Lint/MagicLiterals.json 데이터로 옮긴다(새 린트 규칙 없이). 결정 필요: PROPERTY 기본값이 선언(1,392)과 생성자(1,133)에 반반 — CppStyle.md 는 생성자가 정본이라 적었으니 이력을 보고 하나로 정한다. 같은 결함이 시나리오 XML ↔ C++ 감시 키, JSON ↔ C++ 칸에 더 있을 수 있다.
- **enum(1445 개, ENUM() 556):** 상 — 대결 결과 12 개 → `MatchOutcome`(Win · Victory · Won · PlayerWon), 열거자 · 철자가 같은 복제 16 쌍(SnapshotWriteMode/GoldenWriteMode, Crash/TelemetryUploadResult, JSON/XMLValueRead, ReflectBuiltinLayout/BuiltinLayoutKind 등), 읽기 결과 갈래 9 → 3, 값 갈래 4 + 변환 셋 → `ReflectBuiltinClass`, 서버 · 클라이언트 역할 9, 비동기 로드 상태 13. 중 — 서비스 결과 코드, 우선순위 4, 심각도 4, 축, 비교 연산, 부분집합 쌍 12, 1:1 병렬(DisplayOutputKind/RHIColorSpace, ShaderTargetFormat/RHIBackend), 열거자 하나짜리 `…PushName` 9, 이름 표 17 곳, 상수 묶음(AudioGraph 매개 번호 17, TextureLayerBake 루트 상수 11). 둘짜리 enum 286 개 중 bool 로 바꿀 것은 10 개 안팎. 공통 enum 자리: 리플렉션이 필요하면 Engine/Foundation(Core 에는 ENUM() 이 없어 X-매크로 `.xxx` 로만). 남김: UILayer/UILayerMask · ShaderStage/ShaderStageFlag, ContainerReadResult/FieldReadResult, 온라인 MethodName/Operation 3 쌍, 모양 enum 부분집합, RHI 번호 enum. 압축 enum 쌍은 저장 호환이 근거라 합친다(Core 제약 때문에 하).
- **흐린 이름(31 건):** 0.4 규칙으로 정한다.
- **낱말 통일 물결(지금 도는 갈래가 합쳐진 뒤 한 번에):** 0.4 "낱말 통일" 과 조사 D2~D16 의 정본대로 바꾼다 — 흐름 동사 약 60, 지우기 약 45(erase 는 컨테이너 API 만), 찾기 잔재 약 20 + resolve 뜻 셋, 감시 값 `read…` 536(시나리오 XML 문자열 확인 먼저), 갱신 약 20, 등록 · 해제 약 50~120(bind 는 GPU · 입력만), set/apply 약 25~80, `are` 44 → is, 설정 · 서술 접미(Options → Params, Data 38, Config · Settings 재분류), 항목 · 보관 · 수명 · 공급 접미, folder(에디터 UI) 대 directory(파일 시스템), 줄임말 약 680. 먼저 D19: 낱말 표 `_concepts` 를 개념마다 한 낱말로 넓혀 허용 낱말끼리의 겹침을 린트 데이터로 막는다(지금 이름은 `--ratchet` 기준선).

### 0.4 이름 결정(2026-11-28 사용자)

- Gimmick 으로 되돌린다(fdb39dfead 를 뒤집음, Circuit · Sensor 낱말은 뺀다): LogicCircuit → Gimmick, LogicCircuitDef → GimmickDef, LogicCircuitNodeDesc · NodeRegistry · State · Component → Gimmick*, LogicCircuitStateBundle → GimmickStateSnapshot, LogicCircuitSensorComponent → GimmickTriggerComponent, LogicCircuitGraphPanel → GimmickGraphPanel, Mechanism* → Gimmick*, 폴더 Gameplay/Mechanism → Gameplay/Gimmick(회로는 그 맨 위), prefabs/mechanisms → prefabs/gimmicks(move-asset), 감시 값 · 패널 id · 명령 · 로그 id · 번역 · 낱말 표 · 금지 이름 표도. 쌍 표는 N9Circuit.json 을 거꾸로 + 위 바뀐 이름.
- 게임 개발 현장에서 널리 쓰는 말은 영어권 업계 용어가 아니어도 둔다. 바꾸기 전에 사용자에게 묻는다.
- Store 는 영속(디스크 · DB · 프로세스 밖) 읽기 · 쓰기 계약만: 메모리 칸 보관은 Pool · Table, 읽어 둔 템플릿은 Library, 쿡 증분 캐시(CookStore)는 Cache, 앱스토어는 AppStore. GameObjectStore 는 컴포넌트 풀 · id 표(SlotHandleTable) · beginPlay 대기열을 떼고 남는 생성 · 파괴 소유자는 GameObjectRegistry.
- 키트 규칙 값 묶음은 Rules(MatgoSettings · PokerSettings 등 약 40 개), 사용자 · 프로젝트 전역 설정은 Settings, 초기화 인자는 Desc(초기화 인자로 쓰인 Config · Params 포함).
- SubsystemScope → SubsystemCollection(합침), LRUMap → LRUCache, EditorContext 는 지운다(Engine 낱말을 쓰지 않는다).
- 낱말 통일(2026-11-28 사용자, 조사는 세션 스크래치 `reports/naming-survey.md` D1~D19): 게임 흐름(판 · 세션 · 라운드 · 대화)은 start / finish(정상 끝) / stop(중도). begin/end 는 짝 범위(프레임 · 패스), open/close 는 자원, enter/exit 는 상태 기계, complete 는 비동기 응답. 인벤토리 · 장비 · 저장 칸은 Slot 을 둔다(칸이 아닌 블랙보드 · 몬스터 슬롯은 뜻 이름으로). 객체는 GameObject(엔진) · Pawn(조종 대상) · Agent(내비 · AI) · Unit(RTS · 전술)로 나누고, Entity 는 NetObject 로, Actor 는 Subject · Instigator 같은 뜻 이름으로. Window 는 OS · UI 창만 쓰고, 시간 구간(격투 hit · cancel window 포함)은 Interval · Span, Stage 는 셰이더 · 틱만, 판 단계는 Phase.
- 흐린 이름 조사의 나머지(IModuleStateStore · INavMeshTileStore · JoltJobManager · FramePSOManager · MaterialRenderData · Set 접미 · Bundle)는 위 규칙에서 따라 정하고, Bundle 은 `_bannedTerms`(예외 Bundled)에 올린다.

### 0.5 리플레이(배포 기능)

- 조각 여섯(InputReplay · ControlIntentHistory · IntentRewindSession/Buffer/ControlSceneRewindWorld · IntentReplayBar · Killcam `_listShot` · ScenarioPlayback · 시퀀서 Scenario 항목)을 `.swreplay`(SWRP) 형식 하나 · `ReplayRecorder` · `ReplayPlayer` 하나로 합친다. 기록은 의도 · 프레임 dt · 씨앗 · 비동기 도착 · 복원 표시 + 탐색용 키 스냅샷 + 상태 해시, 원시 입력은 QA 선택 트랙. 넷 스냅숏(옮길 수 없는 형식)과 네트 판 킬캠 샷캠 연출(성능)만 따로 둔다.
- 자리: `Source/Engine/Replay/`(EngineLayers 에 Replay = 6, 형식 · 덩이 · 검증 · 시계 · 원시 입력 트랙, InputSubsystem 의 세션 기록 빼기), `GameFramework/Runtime/Character/Replay/`(기록기 · 의도 트랙 · 재생기 · ReplayWorld), `GameFramework/Client/Replay/ReplayBar`(배속 · 자유 시점 · 불러오기), 개발 전용 `GameFramework/Developer/Character/Replay/`(replay.record/save/play/seek/diff) · `Engine/Dev/Automation/Scenario`(<ReplayRecord> · <ReplayPlay> · <ExpectReplayHashes>).
- 규칙: 배속은 렌더 프레임당 기록 프레임 수(시간 배율 금지), 탐색은 가장 가까운 키 복원 + 나눠 다시 돌기, 자유 시점은 해시에서 뺀 재생 카메라 · 스트리밍은 Arrival 트랙이 몬다, 로컬 킬캠은 같은 기록의 마지막 N 초 + Restore 표시, 배포 데모 · 어트랙트 · 벤치는 `ReplayPlayer::play`. 거절: 표 · 판(Format.HeadRefused), 빌드 도장(Replay.BuildMismatch), CRC · 잘림 · 끝 표시 없음(Replay.Truncated), 재생 중 해시 갈라짐에서 멈춤. 배포 인자 `-replay` · `-replayRecord` · `-replayExit`.
- 테스트: 단위(모든 트랙 왕복, 모든 바이트 위치 자르기 · 판 · 도장 · CRC 거절, Jolt · Box2D 헤드리스 300 틱 기록 → 재생 틱마다 SceneObjectHash 같음, 워커 수 바꿔 두 번, 키 파일 → 새 프로세스 복원), 시나리오(shooter3d 녹화 → 재생 everyTick, D3D12 기록 → Vulkan · GL 재생 해시 같음, 자유 시점 유무 해시 같음, 킬캠 복귀 뒤 전체 해시), shipping-check 줄 넷(녹화 · 재생 검증 · 잘림 거절 · 판 거절).
- 차례: P0 측정(되감기 세션 테스트 0 개를 먼저, 키 찍기 · 복원 ms · 바이트) → P1 형식 → P2 원시 · P3 의도 → P4 재생기(가장 높은 위험: 키 복원 뒤 물리 웜스타트) → P5 UI · P6 킬캠 · P7 배포 → P8 시나리오를 리플레이 위로(ScenarioPlayback · 시퀀서 Scenario · ScenarioAsset 삭제, Engine/Dev 이동과 순서 맞춤) → P9 결정성 굳히기(Jolt 상태를 키에 · 복원 순서 고정 · 워커 MXCSR · DeterministicMathUtil · 벽시계 · 난수). 약 75 파일. 확인 못 한 것: GameStateSnapshot 의 프로세스 의존 값, FixedStepTimer 누산기가 키에 드는지, 병렬 틱 순서, 다른 CPU 의 CRT 수학.

### 0.6 컨테이너 · 문자열 최적화(합친 뒤, 측정 먼저)

- 벤치 구성: `SW_DO_CHECKS` 를 끈 벤치 전용 Release 프리셋을 둔다(개발 구성 검사는 그대로). 비교는 std 별칭 구성(`Ninja-Release-STL`). 컨테이너 벤치는 지금 0 개 — `bench` 태그 · Release 5 번 중앙값.
- 후보(잡음보다 빨라진 것만 남긴다): 정수 · 포인터 · 열거형 키 `DefaultHash` 를 곱셈 한 번으로(MSVC `std::hash` 는 FNV, uint64 키 맵 약 60 곳 — 해시 값이 저장 · 네트워크로 나가지 않는지 확인), `hashed_string` 해시 · 크기 · 글자 읽기 인라인 · 리터럴 해시 컴파일 때, vector 의 `Memory::copy` · `move` 를 헤더 안 memcpy · memmove 로, small_vector 복사 · 이동 때 인라인 버퍼 통째 복사(`get_allocator()` 값 반환, swap 은 세 번) · `_isUsed` 중복 · 기본 N=32 를 필수 인자로 · size · capacity 4 바이트(GameObject 컴포넌트 목록 64 → 48 B), StringBuilder `ensureCapacity` 빠른 길 인라인, 해시 표 삽입의 노드 한 번 더 옮김 · 지우기 체인 두 번 · `clear` 버킷 전수, `formatstring` 접두 바이트 루프. 해시 표를 Swiss table 로 통째 바꾸지 않는다(넣은 순서 순회 · swap-and-pop 계약).

### 0.7 사용자 결정을 기다리는 것

- 훅 규칙 둘: 하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지(하위 작업자 하나가 훅 해제 · Bash 허용을 요청했다 — 주지 않았다).
- Tony McMapface LUT, MCP 서버 재검토.
- 네이버 액세스 토큰 로그인: c655eb8efd 의 설정 거절을 유지하고, 실제 서비스 테스트 때 공식 문서로 토큰 검증을 확인한 뒤 푼다.

### 맡긴 일(작업 중)

| 누가 | 몫 |
| --- | --- |
| (없음) | |

### 이름 바로잡기에서 남긴 몫

- EditorStability → EditorSettle 은 하지 않는다(11-13 settle → stable 결정). 에디터 Job 파일 · Commands 값 형식 옮기기는 층 껍데기에 걸려 남았다. 메인 폴더의 빈 폴더 Core/Console · Core/Diagnostics/Dev 를 지운다.
- N4 밖의 contentRoot · assetID · _listAssetFolder · EditorAssetKindCount* · CookInputKind::Resource, 시나리오 이름 resourcecondition · resourcesave · netresourcedigest. Vulkan StaticSamplerDesc · RigIKNodes NamedJointLimit. 키트 Dev/ 의 `*GameModeComponentDevTools` · `*DevCommands` 접미. SharedConditionsRun(Engine/Behavior 와 함께). — N11 기준선 또는 다음 묶음.
- N11 기준선(NamingWordsBaseline · FolderLayoutBaseline)에 올라간 옛 이름 · 파일 이름은 그 파일을 고칠 때 줄인다(`--ratchet`). 린트 규칙 id 와 파일 이름이 다른 곳(feature_references.py ↔ feature-refs).

### 리팩토링 1 물결에서 남긴 몫

- R1: trait 깃발 전체 private 화(외부 사용 약 60 곳), FrameRecorder 의 종류별 엔진 자원 칸, 다른 큰 switch 표에 `-Wimplicit-fallthrough` 오류 걸기. 쿠킹 요청에서 그림자 · 깊이 프리패스 표 단계 PS 가 빠진 것을 cook 테스트로 확인.
- R2: 열거 없이 수로 내는 감시(Editor.GizmoOperation · Fighting.MatchWinner · Voxel · Shooter ControllerKind · Editor.HoveredObject · DebugTargetFollowsSelection).
- R3: UnionFind · AtomicSlot · FrameClock 후보, 토큰 없는 set…Rule setter(Engine · GameFramework). Linux 전용 Alsa · X11 은 Linux 빌드로 확인.
- R4: 로더로 옮기지 않은 종류(NavMesh · PhysicsSettings · FontCatalog · TimeZone · AudioGraph · PhysicsAsset · AudioEvent 프리셋 · 손 XML 읽기), loadFromXMLText 비공개화, validate 결과 형식 다섯 가지 통일, CharacterDataReader ↔ XMLReadUtil.
- R5: Core 층 판정(CMake ↔ lint) 이중 정의, A1 · A4 · E6, test_tool_policy.py 의 Verify.json 직접 읽기. 웹 · Android configure 확인.
- R6: 와이어 · 저장 구조체 `_assetID` 의 string 칸, compareBuild · CharacterMirrorUtil, 봇 조향 비율 · SRPG 리터럴.

## 1. 다음 순서

1. 2 절 통합 실행 → 3 절 Linux.
2. 8 절 데이터 이전.
3. 10 절 이름 · 폴더 바로잡기(물결 차례), 5 · 6 절 `[코드]` 줄을 갈래로 나눠 병렬로.

## 2. 통합 빌드에서 볼 것

- **합친 묶음:** `net-pair` 전체(mmo · match · respawn), `lockstep-pair`, `online-local run`, `telemetry-local`, Server · Shipping · 웹 · Android 구성이 온라인 키트와 클라이언트 키트를 링크.
- **RHI 메모리(VMA · D3D12MA):** 네 백엔드 체인 `-rhi-validation`, 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 없음.
- **셰이더:** `--cook-shaders -webgpu`(Tint 변환 — `vfx_simulate` · `mesh_morph` · `scene_voxelize`).
- **쿠킹본 실행:** `IntegrationTests/Pack/RunCookedContent.cmake`(A-13 [36]), 모든 쿠킹에서 `PackCookNoIdentity` 0.
- **배포 도구:** N2 `py -3 -m Scripts server-image`.
- **임포트 산출물:** 모델 전체 다시 임포트(`.mesh` 판), `--gather-text` 결과 커밋.
- **슈터 적 풀링(K-11 [50]):** `enemydeath` · `dismemberment` · `effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지.

## 3. 알려진 실패 · 흔들림


- **Linux:** sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview` 1.09375 %(`all` 에서만 — 사진 앞 대기를 정착 조건으로). 빈 골든은 `scenario_bisect.py --golden-coverage` 로 찾아 채운다.
- 흔들리는 게임 골든: 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 적는다.

## 4. 플랫폼

- **웹 실행:** Web-Shipping → `py -3 -m Scripts web-check --game Playground`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started`), 입력 시나리오 `playground/web/dominput`.
- **웹 온라인:** `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번.
- **Android 실기기:** `CookAssets` → `py -3 -m Scripts android-apk --game <게임>` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]).
- **Fileserve 실기기:** `adb reverse` + `-fileserve` 기동.
- **실장치:** Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯.

## 5. 성능 구조(상용 엔진과 견줘 아직 정하지 않은 것)

남은 줄은 정본과 견줘 고치거나 지운다 — 재서 정하지 않는다.

- **RHI 큰 것:** RHI 스레드, 복사 큐, SM6.6 동적 자원, Vulkan 동적 오프셋 · 푸시 디스크립터, RT · 메시 셰이더 — 기능을 쓸 게임 요구가 생길 때.

## 6. 설계 할 일


### 에디터 · 도구

- 에디터 체인 단계의 뷰 누수를 막는다(다시 보일 때).
- 공유 DDC(D3) · T3 샤드 균형 — 머신 · 외부 CI 가 정해진 뒤.

### 게임플레이

- MMO 키트 부하 목표 · 운영 비용(측정).
- 허브 미니게임의 네트워크 판이 기믹(문 · 엘리베이터)을 쓰면 서버 스냅샷에 `LogicCircuitSnapshotUtil::appendEntities`, 클라이언트에 `extractBundle` → `LogicCircuitStateBundle::apply` 를 건다(지금 쓰는 게임이 없고 단위 테스트만 있다).
- 온라인 다중 서버 왕복 측정 시나리오가 서면 서버 사이 스트림을 `DelayedStreamTransport` 로 감싼다(지금은 단위 테스트만 — 온라인 저장 형식 작업 뒤).

## 7. 허브 흡수

`Source/Games/NileCity` 를 허브 미니게임으로 옮긴다(0.3 GameFramework). 새 게임 폴더를 두지 않는다.

## 8. 에셋 정체성(GUID)

- **3 단계 원본 저장소 떼기:** 코드(`store:<SHA-256>` · `AssetSourceLocator`)는 있다. 데이터는 원본 2 GB 또는 LFS 비용이 문제일 때.

## 9. 감사 열린 항목

줄 앞은 감사 ID 와 옛 번호 `[n]`(주석이 가리킨다 — 다시 매기지 않는다).

- **P-4 [14] Android IME 조합:** 실기기(4 절).
- **O-12 [30] 원장 경로 부하:** PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Playground.external.json`) — 재시도 · busy · 버린 도착 수. 종료 코드 5 는 재화 보존 깨짐.
- **A-13 [36] · K-11 [50]:** 2 절.

## 10. 이름 · 폴더 바로잡기

세 물결과 재발 방지(N11)를 2026-11-27 에 합쳤다. 낱말 규칙의 정본은 naming-words 표 · docs/agents/NamingCpp 다. 남은 몫은 0 절 "이름 바로잡기에서 남긴 몫".

- 낱말 결정: Def(데이터 저작) · Desc(생성 · 등록 서술, 생성 상수 표) · Info(정적 사실) · Spec(GAS 뜻만) · Params. Config · Settings · Preferences(에디터 사용자 환경). Manager(집합 수명) · Controller(FSM 하나) · Subsystem. 온라인 끝점 Service · 업무 Logic · 프로세스 Server. HotReload(Live 금지). layer(tier 금지) · guard/allow(gate · stub · ban · open 금지). require(멈춤) · validate(오류 반환) · check(CMake 탐지만). Asset · Content · Resource(GPU 만). Digest(Fingerprint 금지). Schema(배치 표) · Codec(부호화가 있을 때만). Layout(옛 Fixed). Cache(옛 Ephemeral). Simulation(한 판 규칙, World 는 공간만). NetEmulation. OutputLog. GUID 하나(옛 UUID — 글 표기는 소문자 16진 32 자).
- 사용자 결정(2026-11-27): GlobalVariable 은 그대로(낱말 표에 까닭 한 줄). 훅 ToolPolicyRules.json 의 명령 이름 맞추기와 새 헤더 경로 규칙은 고쳐도 된다. Gimmick → LogicCircuit 은 11-28 에 되돌리기로 했다(0.4).
- 그대로: GameObjectManager · Kit · GameFeature · Engine/Reflection 평평한 폴더 · Graphics/RHI 뿌리 · Window/Windows · RHI/GL · DX · Graphics/DebugDraw · Content/ 대 Asset/.

## 11. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer 는 Kenney 원본, VFX 25 종(MIT, 시트로 굽기), PixelFX Piper 는 조건 확인 뒤.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로(판정: 0).
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `models_raw/quaternius` 에, UBC 리타깃 상체 층.

## 사용자에게 받을 것

에셋 손으로 받기(브라우저 · 계정이 필요해 자동으로 못 받은 CC0 팩 — 받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.

영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너.

## 지킬 결정

코드 규칙에 들지 않는 제품 범위 결정이다. 다시 열려면 조건이 바뀌었는지 먼저 본다.

- **받아 둔 에셋:** `/AssetLibrary/INDEX.md`(저장소 밖, 2026-11-27 — 52 묶음 약 2 GB: KayKit · The Base Mesh · ambientCG · Open HDRI · Glitch · Tabler · Phosphor · Lucide · Xelu · GameArt2D · Effekseer · GGBotNet 글꼴). 저장소에 넣을 때 폴더 LICENSE 와 파일 안 메타데이터(작가 · 라이선스 글)를 다시 대조한다 — Blender Human Base Meshes 는 .blend 안에 CC-BY 글이 있어 뺐다. Xelu 의 콘솔 로고 · Glitch 로고는 상표라 쓰지 않는다.
- **리소스:** 무료 · 공개 라이선스만(CC0 우선, MIT 류는 고지). 금지: 새 Quaternius QAL(기존 여덟 묶음은 둔다) · CC-BY · NC · ND · 불명확 · 상표 · 초상 · 유명 IP. credits 에 파일 · 원본 · 라이선스 URL · SHA-256 · 날짜 · 변환 경로. 직접 그리기 · 유료 생성 API · 자동 다운로드 금지. 받은 팩은 `/AssetLibrary/`, 쓰는 것만 `common/*_raw/<출처>/<묶음>/`(LFS). 온라인 키트는 합성 fixture.
- **들이지 않는 것:** 범용 스크립팅 VM(대신 [Gameplay](agents/Gameplay.md) "게임 기능 · 미니게임"), 네이티브 모드 DLL, 원격 명령 서버, 엔진 안 MCP, 런타임 아틀라스, GC, 별도 테스트 프레임워크, taskflow · magic_enum · FidelityFX SDK, 파이버 잡, 범용 할당기 자체 구현, 전면 ECS · Replication Graph, 물리 step 겹침, 컴포넌트 청크 풀, 모션 매칭, 롤백 넷코드, sccache · C++20 모듈 · 분산 빌드, 테스트 자동 재시도, 함수 핫 패치.
- **게임 · 키트:** 시험용 게임은 Playground 하나 — 모든 기능은 Playground 장소 · 미니게임에서 쓰이고 시나리오로 확인된다. 키트를 켜고 끄는 법은 [Gameplay](agents/Gameplay.md) "게임 기능 · 미니게임". 게임 이름 · "대형 오픈월드" 키트 금지, 장르 키트는 두 번째 사용처에서 같은 계약이 확인될 때 나눈다. DLC 는 세이브를 깨지 않는 선택 확장. 하우징 구조 시뮬 · 동시 건축 제외. 모드는 쿠킹된 데이터만(외부 모드는 서명 · 권한 먼저). 비행 · 코드 에디터 · 마켓 · 클라우드 협업 · 멀티 유저 편집은 범위 밖.
- **에디터:** UI 스레드는 나누지 않고 MVVM 까지(비동기화로도 응답이 기준을 넘는 측정값이 나오면 다시 연다). 소스 관리는 Git 만.
- **길드 창고(O-10):** 이전 불가 자산은 맡긴 당사자가 허용한 권한 안에서만 다른 계정으로.
- **플랫폼 · 빌드:** 웹은 wasm32(memory64 는 Safari 미지원). 교차 빌드는 호스트 빌드(`SW_HOST_BUILD_DIR`)의 ReflectionParser · App. xxh3 금지(느리면 CRC32C). Server 배포 구성은 묶음마다 검증.
- 견본 모드는 테스트 폴더 밖 콘텐츠 자리로 옮긴다(0.3 테스트 · 자동화). App 의 `Dev/` 는 남긴다. 줄끝은 `* text=auto eol=lf`.
