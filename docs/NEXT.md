# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결(2026-12-06)

- 이 물결은 작업자를 병합 · 검증 담당 포함 9 명까지 띄운다(사용자 결정 2026-12-20, 이번 세션만).
- 순서(사용자 지시 2026-12-20): ① preflight 통과분을 push 한다 → ② 이 파일의 끝난 줄을 정리한다 → ③ `Source` 전체를 성능(1 ms 넘는 비용) · 과설계 최소화 · 과분할 최소화 · 단일화 / 공통화 기준으로 다시 리팩토링한다(작업자 갈래로 나눠 띄우고, 폴더별 `code-simplifier` 를 돌린다).
- ③ 전체 리팩토링 갈래(2026-12-21 띄움, 갈래마다 맡은 폴더의 파일을 모두 읽고 "읽은 파일 N / 전체 N" 을 보고한다): w-fa `Source/Core` · w-fb `Engine/Graphics` + `Engine/Renderer` · w-fc `Engine` 나머지 · w-fd `Editor` · w-fe `Game/Framework/Kits/Feature` · w-ff `Game` 나머지. 폴더 단위 갈래는 한 작업자의 문맥(파일 15–30 개)에 안 들어가 w-fa(346 중 12) · w-fb(600 중 6) · w-ff(1537 중 15) · w-fg(590 중 25)가 읽다 멈췄다. 모양 단위로 `Source` 전체를 훑는 갈래로 바꾼다(CLAUDE.md 원칙 1): w-fh 이중 조회(`contains`/`find` 뒤 삽입 · 조회)와 큰 값 복사 순회, w-fi 프레임 경로(`onTick` · 갱신 · 렌더 준비)의 할당 · 문자열 만들기 · `std::function` 복사 · 이름 찾기, w-fj 같은 일을 하는 함수 · 형식 사본(이름이 달라도 본문이 같은 것), w-fk 통과 래퍼 · 한 줄 함수 사슬 · 쓰는 곳이 하나뿐인 추상화. w-fl: `GuildLogic.cpp:309` · `SocialLogic.cpp:285` 의 `Conflict -> nullopt` 람다 사본 둘을 `ServiceCommitRunner` 로 합치고, `Game/Online` 서버 논리 파일을 모두 읽는다. w-fm: `Renderer/Frame` · `Execute` · `RenderGraph` 의 지역 컨테이너 약 40 곳이 프레임마다 도는지 끝까지 따라가 고친다(w-fi 가 못 따라간 몫). 병합 빌드 뒤 `_strideNode` 칸 형식(string → hashed_string)을 Hub 시나리오로 확인한다. w-fn: w-fj 가 남긴 헤더의 `isValidX` 멤버 10 곳 · `NetLiveItemList.h` 2 곳(include 상한을 보고 `VectorUtil::isValidIndex` 로 합친다)과 셰이더 이진 경로 이음 5 곳(`PathText::joinPath`)을 고친다. 폴더 갈래(파일을 모두 읽는다): w-fo `Renderer/VFX`(`VFXGPUMeshReadback.cpp:105` 의 `vector<uint8> bytes` 지역 할당 포함) · `Renderer/Scene` · `Renderer/Lighting`, w-fp `Graphics/Material` · `Mesh` · `Texture`, w-fq `Renderer/Canvas` · `Capture` · `Debug` · `Extension` · `Graph` · `Pipeline`. w-fr: w-fh 가 남긴 이중 조회 약 55 곳(`GPUSceneBuilder:287/306` · `MemoryProfiler:776` · `FixedStepTickList:29` · `ShaderBindingLayout:233` · `MeshFractureUtil:418` · `VectorUtil` contains → push_back 약 40 곳)과 `routeChangedFile` 의 `_deferredFile.add( relPath )` 이동, 큰 값 복사 순회 전용 스캔을 고친다. w-fs: w-fq 가 남긴 `Renderer/Pipeline` 미독 파일(RenderGraphPassDesc · RenderPassKindInfo · RenderPassKindTable.inl · RenderPassInputSignature · GBufferLayout · RenderPassEngineResource · RenderPipelineAsset.cpp 800 줄 이후)을 읽고, `RenderGraphPassContext` 이중 해시 조회 · `_listCompiledExecutionOrder` 이중 보관 · `findUniquePass` 선형 검색을 하나로 고친다. w-ft: w-fo 가 못 읽은 `Renderer/Scene`(GPUSceneBuilder · GPUMeshMorphPool · GPUSceneSnapshot.h · GPUScene.h)을 모두 읽고, 남긴 지역 컨테이너 19 곳(`FrameShadowData::populateLocalShadows` 의 `PriorityEntry` 는 헤더로 올려 멤버로)을 판정해 고친다. w-fu: 근거가 약해 남겼던 것을 다시 고친다. 근거 없는 "저위험" · "1 ms 미만" · "설계상 필요"는 받지 않고 측정 또는 코드 줄로 판정한다: `Extension collectFrame` 프레임 복사, 델리게이트 값 복사 8 곳(재진입 안전이 정말 사본을 요구하는지 호출 경로로 증명하고, 아니면 참조로), `WindowsProcess.cpp` 의 `_wcsicmp` 순서 규칙(자체 비교로 통일), w-fm 이 "사건 때만 돈다" 고 남긴 56 곳 가운데 사건이 프레임마다 일어나는 곳, w-fp 가 남긴 `MaterialCache::acquireForDraw` 이중 조회 · `updateStreaming` 프레임 할당. w-fv: `Core/Container` 의 컨테이너 형식(vector · small_vector · UniqueList · 정렬 · 평탄 map · 링 · 풀 · 슬롯 · 핸들 표)을 모두 읽어 같은 기능을 하는 것을 하나로 합치고 호출처를 모두 옮긴다. w-fw: 도우미 함수군(`ContainerUtil` · `VectorUtil` · `UniqueList` 멤버 · 알고리즘 · `PathText` · 문자열 · 수학)에서 이름만 다르고 하는 일이 같은 함수를 모두 찾아 정본 하나로 합친다. 합치지 못한다는 이유는 호출 계약이 다름을 코드 줄로 보일 때만 받는다. w-fx: w-fs 가 못 읽은 `RenderPipelineAsset.cpp` 280–1110 · 1180–2130 줄과 `RenderGraphPassDesc.h` 를 모두 읽고 고치며, `hasFramePass` 선형 검색은 호출 빈도를 확인해 고친다. w-fy: w-fk 가 몸통을 읽지 못한 구현 하나뿐인 인터페이스 약 80 곳을 읽고(층 · DLL 경계 · 형식 지움 · 리플렉션 포트가 아니면) 합치며, 멤버 위임 약 90 곳과 에디터 View → ViewModel 래퍼 4 곳도 통과만 하는 것을 판정해 지운다. w-fz: `MaterialPSOVariantManager.cpp:423` 이 이미 있는 키에도 배타 잠금을 거는 것을 읽기 잠금 먼저(없을 때만 배타)로 고치고, `MaterialPSOBuilder` · `RenderGraph` 계열 "사건 때만 돈다" 남김의 호출자 가드를 줄 단위로 증명하며, `takeLatest` 지역 벡터 2 곳을 판정한다. 병합 때 w-fu 와 w-fp 가 `MaterialCache::acquireForDraw` · `TextureCache::updateStreaming` 에서 겹치니 충돌을 푼다. w-ga: w-fy 가 판정하지 못한 호출 1 곳짜리 래퍼와 데이터 멤버 위임 후보(약 1690)를 호출처 수 1 이하부터 모두 판정해 지우고, `HeaderIncludeLimitsBaseline.json` 34 행 `_reason` 의 `IPropertyObserver` 언급은 `--ratchet` 으로 맞춘다(손 편집은 훅이 막는다). w-gb: w-ga 가 남긴 테스트만 부르는 접근자 약 17 곳(테스트를 리플렉션 읽기로 고치고 접근자를 지운다)과 호출처 2 곳짜리 래퍼를 판정해 지운다. `HeaderIncludeLimitsBaseline.json` 34 행 `_reason` 의 `IPropertyObserver` 언급은 생성기가 글을 안 고치므로 생성기 규칙을 고쳐 `_reason` 이 지운 형식 이름을 안 적게 한다. w-gc: w-fw 가 몸통을 읽지 못한 6 곳(`Blackboard::findIndex` · `SubsystemCollection::findNodeIndex` · `VrmAvatarDef::convertVrm1Vector` · `MSDFShape::quantize` · `quantizeColorChannel` · `failFormat`)과 위치를 못 찾은 `float3{ v._x, v._y, 0 }` 2 곳(Avatar:187 · GameMode:286)을 읽고 정본으로 합친다. 병합 빌드 뒤 `WebGPURHIDevice.cpp` · Linux 전용 `WaylandWindow.cpp`(Windows 에서 컴파일되지 않는다) · `requestSceneEdit` 템플릿과 `Delegate` 오버로드 모호성을 확인한다. w-gd: w-fv 가 남긴 `InputCommandBuffer` 링(`InputCommandBuffer.h:127-133` 리플렉션 칸 · 롤백 바이트 배치)을 `RingBuffer` 로 합치고 링용 `IContainerWrapper` 를 더하며, 오디오 지연선(`AudioEffect.cpp` 콤 · 올패스 · 프리딜레이 · 딜레이)을 `RingBuffer` 로 합친다(나눗셈이 늘면 인덱스 감김을 2 의 거듭제곱 마스크로 고르고 합친 뒤 벤치로 잰다. "측정 없이" 는 합치지 않을 이유가 아니다). 병합 빌드 뒤 `PagedArray` CAS `getOrCreate`(FrameProfiler · ProfilerTimeline · HashedStringPool) · `SpanAllocator` 의 `RHIRetireList` 이동 · `InputMapPanel` 멤버 포인터 람다를 확인한다. w-ge: `float3{ v, 0.0f }` 생성자와 `float3::fromPlanar` 가 같은 일의 두 철자로 공존하는 것을 하나로 정한다(상용 엔진 이름과 견주어 정본 하나를 고르고 호출처를 모두 옮겨 다른 쪽을 지운다). w-gc 가 남긴 부호가 다른 평면 변환 8 곳과 `float3` 원본 변환도 같은 갈래에서 판정한다. 병합 빌드 뒤 `const utf8* == string_view` 견주기 · `ParseContext` 의 `static constexpr kLogID` · `fromPlanar( float2 )` 오버로드를 확인한다. 병합 뒤 폴더별 `code-simplifier`(2026-12-21 띄움, 폴더가 겹치지 않는다): w-sa `Core` · w-sb `Engine/Graphics` · w-sc `Engine/Renderer` · w-sd `Engine` 나머지 · w-se `Editor` · w-sf `Game` · w-sg `Dev` · `Host` · `Programs`. 병합 빌드 뒤 w-fm 의 `FrameAutoExposure` const 변경 · 그림자 타일 프레임 아레나 변환을 확인한다. 읽지 못한 폴더(`Game/Runtime/Gameplay` 285 · `Character` 188 · `Base` 141 · `Online` 128 · `Plugin/Editor` 163 · `Kits/Genre` 442 · `Graphics/RHI` 209 · `Renderer/Frame` 109 · `Dev/Tools/Client` 119)는 이 모양 갈래 뒤에 폴더 갈래(100 파일 이하)로 잇는다. 끝나면 폴더별 `code-simplifier` 를 돌린다.
- 단일화 · 결함 남은 몫(병합 담당이 묶음마다 줄인다):
  - 되돌리기 스냅샷마다 XML 을 한 번 직렬화하는 비용을 잰다.
  - friend TestAccess 는 Core 6 파일만 남긴다(사용자 결정 2026-12-20). 나머지 52 파일은 공개 창구 없이 리플렉션이 비공개 멤버 · 함수도 읽게 넓혀 테스트가 `TypeInfo` 로 읽게 한다(갈래 w-rj).
  - 남은 몫(2026-12-20 w-rv · rx · ry · rz · sx · sy 뒤): `UserSettingsSubsystem.cpp:1186` 의 `-unattended` 자동화 폴더가 `_run` 아래인지, 덮어쓰기 층 뿌리(`_listAssetLayer`)는 참조 칸이 아니라 린트가 옛 위치를 못 잡는 틈, 참조 없는 에셋 약 2600 개 중 이름 · 폴더로 읽는 것을 가르고 지운다.
  - 과분할 조사 후보를 모두 고친다(사용자 결정 2026-12-18): 함수 사본 R1-1..21, 겹친 형식 R2-1..25, 매크로 R3-1..3, `Test` R4-T1..16, `Scripts` R4-P1..7, `cmake` R4-K1..6, HLSL R4-H1..9, 일부만 합쳐진 c11 · c13 · c16 · c17 · c18 · c20 · c21 · c25 와 안 합쳐진 c24. 후보 표는 세션 스크래치패드 `reports/overseg-rest.md`.
  - Kits/Feature(498 파일) · Engine/Graphics(175 파일) · Editor/Panels 중 앞 점검이 읽지 못한 파일의 과설계 · 사본을 모두 읽고 고친다.
  - 서식 글을 `string` 으로 돌려주는 도우미(`SequenceNetSimGame.cpp:34` · `NetSimSampleGame.cpp:60`)와 NetSim 샘플의 `readValue` 키 사슬(`AutomationWatchValue` 정수 오버로드)을 고친다. `PrimitiveMeshBuilder` 이름 표와 생성 함수 표 이원화도 하나로 모은다.
- 전수 감사(구조 · 성능 · 결함, 청크 목록은 감사 작업 폴더 `audit/index.txt` 104 개, 청크마다 파일을 모두 읽고 "읽은 파일 N / 전체 M" 을 보고):
  - 아직 안 읽은 청크: Scripts 001–005 · 104, Dev 014–019, Editor 020–033, Engine 034–069, Foundation 070–074, Game 075–101, Host · Programs 102–103. 8 개씩 물결로 돌리고 찾은 것은 파일별로 묶어 고침 갈래에 맡긴다.
- Content 배치 재설계 남은 것(게임마다 팩 `Content/game/<게임>/`, 허브 `game/hub` 가 게임 프리셋 팩 루트): ④ 옮긴 원본 149 개와 허브 정리가 옮긴 원본(testhead · avatarsample_d · vrm 텍스처 · valley 높이 · Space Kit 16)의 산출물은 1 절의 전체 다시 임포트가 만든다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. `engine/automation/editor/flowterrain` 의 카메라가 바뀌었는지 본다.
- 처음 확인할 것: `preflight` 의 TestNetTransport(IOCP). `linux-verify` 의 TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`. `cmake --build --preset Android-Release` 의 Android 전용 TU. `passvisibility` · `vfxgpumeshslots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사. `load/locomotion2d` 가 8 명을 그리는지.
- 그림을 본다: `camerashake`, 메시 모디파이어 노이즈(`engine/automation/editor/meshmodifiers`), RigIK 방향 -q(`engine/automation/editor/rigdebugpanel` · `kaykitrig`), TAA(`taalinegrid`) · 구름 기록 칸(`skyclouds`), 픽셀 마을 `walk_Down`(`pixeltown_slice`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 웹 · Android 링크를 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다.
- 네 백엔드 체인을 `-scenario-backends=all -rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-package-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다. 그룹 0 을 명시 레이아웃 · 동적 오프셋으로 바꿨다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1`(되돌림 끔, mimalloc 3.5.3 기본 1000 ms)을 주고 다시 잰다. 그래서 빨라지면 해제 뒤 새 블록의 첫 쓰기 페이지 폴트가 원인이니 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳, 빌드하며).
- 쓰기 입구 비용을 잰다: `App -scenario=engine/automation/editor/saveroundtripcatalog.scenario.xml -EnableEditor -unattended` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`canReach` · `isUnder` 의 `resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다(쓰기 문 서명을 상태를 쥐는 델리게이트로).
- `ctest --test-dir build/Ninja-Release -R Pack.CookedContent` 를 돌리고 모든 쿠킹에서 `PackCookNoIdentity` 0 을 본다.
- `py -3 -m Scripts server-image` 를 돌린다.
- `App -renderdoc` 로 뜬 dx12 · vk 캡처(`<DevCommand line="renderdoc.capture"/>`, `-unattended` 없이)에 `py -3 -m Scripts render-doc-inspect --png` 를 돌려 패스 트리 · 마지막 드로우 그림이 나오는지 본다(처음 띄울 때 qrenderdoc 분석 동의 창에 한 번 답한다).
- 임포트 산출물을 Content 로 옮긴 뒤(커밋 05a813673e) 남은 확인: 쿠킹(`Pack.CookedContent`)과 에디터 콘텐츠 브라우저 시나리오(`contentbrowser` · `savedsearch` · `placement` · `flowedit` · `selectionsync` — `content.open game/testbed/models`)를 돌린다. 이어서 `App --gather-text` 결과를 커밋한다.
- 슈터 적 풀링: `shooter3d_enemydeath` · `shooter3d_dismemberment` · `shooter3d_effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 넣는다(`impostor.hlsl` 은 깊이를 내지 않는다).
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.SceneObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 병합한 트리에서 `py -3 -m Scripts tidy --out <파일>.json` 을 다시 돌려 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 가 0 인지 본다(w-tidy 는 메인 컴파일 DB 와 폴더 배치가 달라 TU 2929 개 가운데 1664 개를 열지 못했다).
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 네 판으로 견준다. (1) 이 묶음 앞 커밋, (2) 이 묶음(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.
- 캡처 창구 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 `d2f561d38f`(캡처가 렌더러 멤버 `FrameCapture`)와 `96f96408e6`(캡처가 `IFrameCapture` 창구 뒤, 개발 도구가 건다)에서 견준다. 사진이 없는 프레임은 뷰의 Present · Canvas 패스마다 가상 호출 `isPresentActive` 가 늘 뿐이라 잡음 안이어야 한다. 넘으면 `FrameRecorder::resolvePresentTarget` 이 프레임 앞에 한 번 읽어 둔 값을 쓰게 한다.

## 3. 단일화

- 통합 빌드 뒤 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-package-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 9. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer(Kenney 원본), VFX 25 종(MIT, 시트로 굽기)을 받는다.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로 바꾼다.
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `Content_Raw/common/models/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 10. 에이전트 도구

- 새 에이전트 정의(scout · mechanical · implementer)가 합쳐진 뒤 `scout` 를 한 번 띄워 hand-back 이 오는지 본다.

## 사용자에게 받을 것

- 에셋(받으면 쓰는 파일만 `Content_Raw/common/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
