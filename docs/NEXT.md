# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결

- 이 물결은 작업자를 병합 · 검증 담당 포함 9 명까지 띄운다(사용자 결정 2026-12-20, 이번 세션만).
- 순서(사용자 지시 2026-12-20): ① preflight 통과분을 push 한다 → ② 이 파일의 끝난 줄을 정리한다 → ③ `Source` 전체를 성능(1 ms 넘는 비용) · 과설계 최소화 · 과분할 최소화 · 단일화 / 공통화 기준으로 다시 리팩토링한다(작업자 갈래로 나눠 띄우고, 폴더별 `code-simplifier` 를 돌린다).
- 리플렉션 옵션은 매크로를 늘리지 않고 지정자로 쓴다(사용자 지시 2026-12-22).
- friend TestAccess 는 Core 6 파일만 남긴다(사용자 결정 2026-12-20).
- 소스 트리의 `DerivedData` · `LocalState` 는 최상위가 아니라 `build/` 아래(구성 공용)에 둔다. 옛 `DerivedData` 는 지우고 `LocalState` 는 옮긴다(사용자 지시 2026-12-22).
- 라이브러리 래퍼 · 플랫폼별 구현 · 템플릿이 아닌데 구현이 헤더에 몰렸거나 cpp 만 따로 나뉜 곳을 `Source` 전체에서 고친다. 없는 cpp 를 억지로 만들지 않는다. 미독 파일은 폴더 갈래(60 파일 안팎)로 계속 읽는다(사용자 지시 2026-12-22).
- 헤더 · cpp 정리에서 파일을 나누지 않고 새 헤더를 만들지 않는다. 작은 파일을 합치는 것만 한다(사용자 지시 2026-12-22).
- 보류(사용자 지시 2026-12-22): 헤더에 몰린 구현 330 파일 · 723 함수와 따로 나뉜 cpp 59 개 고침(새 파일이 있어야 하는 헤더 163 · cpp 46 포함), `REFLECT_CONTAINER` 삭제 여부(제품 사용 0 곳). 다시 분류할 때는 `.h` · `.cpp` 를 같은 폴더 줄기로 짝짓고 템플릿 · 플랫폼 · 래퍼 · 순수 인터페이스를 뺀다.
- 과분할 후보를 모두 고친다(사용자 결정 2026-12-18): 남은 것은 c20(Vulkan · DX12 의 bindless 표와 잠금)과 c21(Jolt · Box2D 의 `drawBodyDebug` · `getBodyType` · `getCharacterState`)이다.
- 갈래 `w-r2`(`b12c0defc7`, 리뷰 승인)를 main 에 합친다. 헤더 함수 17 개를 기존 cpp 로 옮긴 커밋이 들어 있어, 위 보류 범위인지 사용자 답을 받은 뒤 합친다.
- `Source/Engine` 에서 아무도 안 읽은 623 / 2140 파일(Serialization · Object · Physics · Navigation · Visual · Input 등)을 읽고 고친다.
- `Source/Game/Framework/Runtime` 에서 아무도 안 읽은 271 / 775 파일(Gameplay 155 · Character 105 · Online 9 · Instance 2)을 읽고 고친다.
- `Source/Game/Framework` 의 Kits 151 · Plugin/Editor 9 · Client 2 파일(아무도 안 읽음)을 읽고 고친다.
- `Source/Game/Samples` 에서 아무도 안 읽은 110 / 114 파일을 읽고 고친다.
- `Source/Core` 20 · `Source/Foundation` 8 · `Source/Editor` 3 파일(아무도 안 읽음)을 읽고 고친다.
- 12-15~16 감사에서만 읽은 1089 파일(Engine 353 · Editor 283 · Core 276 · Foundation 139 외 38)을 ③ 갈래에서 다시 읽는다.
- 폴더별 `code-simplifier` 를 `Source` 전체에 다시 돌린다(폴더가 겹치지 않게, 하위 폴더 60 파일 안팎).
- 감사 결과(`%TEMP%/claude/s/586098115247/scratchpad/audit/findings_*.md` 39 개, 지적 약 438 건)가 반영됐는지 코드와 대조하고 남은 것을 고친다.
- 테스트만 부르던 Core 함수 남긴 곳(`BVHTree3D::getTreeHeight` · `SpatialHashGrid2D::getActiveBucketCount` · `suspend*` 관찰자 함수 · `beginAssertCapture` 계열 · `MemoryBackend::getUsableSize` · `DisplayEncoding` PQ · 원색 변환 · `PackUtil` / half / RGB10A2 · `ReflectUnit::parseValueInUnit` · 수학 함수 · deque / span 의 std 짝)의 까닭을 코드 줄로 다시 판정한다.
- `ResolvedAppearance.cpp:656` 의 `std::any_of` 를 Core 정본 찾기 함수로 바꾼다.
- `TestConcurrencyPrimitives.cpp:233` 의 SpinLock 테스트 50 ms 대기를 없앤다(잠든 대기자를 사건으로 기다릴 창구가 필요하다).
- 무인 실행의 사용자 설정 폴더(`UserSettingsSubsystem.cpp:1185`, `Saved/Automation/UserSettings/<pid>`)를 실행 뿌리(`_run`) 아래로 옮긴다.
- 덮어쓰기 층 뿌리 `_listAssetLayer` 는 참조 칸이 아니라 린트가 옛 위치를 못 잡는 틈을 막는다.
- 참조 없는 에셋 약 2600 개 중 이름 · 폴더로 읽는 것을 가르고 나머지를 지운다.
- `PrimitiveMeshBuilder.cpp:587` 도형 표와 `MeshAssetFormat::kArrBuiltinName` 의 이름 두 벌(`static_assert` 로 맞춤)을 한 곳으로 모은다.
- `Engine::_quitOutsideSubsystem` 과 `QuitRequestSubsystem` 의 종료 요청 칸 둘을 하나로 줄인다.
- `HeaderIncludeLimitsBaseline.json:34` `_reason` 의 `IPropertyObserver` 언급이 생성기 규칙으로 빠지게 한다.
- Content 배치 ④: 옮긴 원본 149 개의 산출물을 원본 장부와 대조하고 빠진 것을 다시 임포트한다.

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
