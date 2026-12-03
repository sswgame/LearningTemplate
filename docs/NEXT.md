# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 0. 구조 개편(사용자 요청 2026-12-04)

목표: 최상위를 `Core` · `Foundation`(새 층: 반사 몸통 · Network · Compression · AsyncIO · 오브젝트 핸들) · `Engine` · `Game`(GameFramework + Games) · `Editor` · `Dev`(EngineDev + DevTools + GF/Developer) · `Host`(App · Server · ModuleManager · ModuleAPI) · `Programs` 로 나눈다. 높이(Core → Foundation → Engine → Game → Host)와 종류(Runtime → Dev → Editor) 두 축이고, 한 칸은 높이 · 종류가 같거나 낮은 칸만 include 한다. 배포에는 Runtime 만 든다. Dev 기능은 배포에 들지 않는 DLL 로 두고 데코레이터 · 관찰자로 붙으며 핫 리로드된다(Web 은 정적 링크). 반사는 Foundation 위 모든 층이 쓴다. 단계마다 그 단계가 옮기는 파일의 이름(함수 · 변수 · 형식 · 매크로 · 설정 키)도 고친다. 반사가 Core 에 못 드는 까닭은 ReflectionParser 가 Core STATIC 을 링크하기 때문이다.

가. 규칙 먼저
- 규칙 줄을 새 방향으로 고친다: CppStyle.md:181(반사를 Core 로 내리지 않는다) · CppStyle.md:22(에디터 쪽 개발 코드를 Dev 모듈로 나누지 않는다) · TargetLayers.toml 의 devtools 가드, NamingCpp 에 층 낱말 · 잠금 접미 · 알림 수신 꼬리 · RAII 이름 · `…Util` 정본 · `…Runtime` 금지 · `Service` 줄을 더한다.
- 층 격자 데이터(Config/Rules/Layers 에 새 LayerGrid.toml, 경로 접두 → 높이 · 종류)와 lint `layer-grid` 를 세우고 지금 어긋남을 기준선으로 둔다.
- lint `dev-macros`: Dev · Editor 밖의 `#if SW_SHIPPING`(157 줄) · `kShipping` · `SW_DEV_ONLY_FUNCTION`(68) 을 파일별 기준선으로 두고 늘면 진다.
- 배포 링크 검사: Shipping 링크 폐쇄에 Dev · Editor 종류 타깃이 있으면 configure 를 멈추고, `shipping_check.py` 가 Dev 등록 이름을 바이너리에서 훑는다.

나. 이름 겹침 풀기와 Foundation 층
- `Core/Foundation` · `Engine/Foundation` 폴더와 Engine pch `Foundation.h` 의 이름을 바꾸고, 주석의 "Foundation 층(바닥)" 을 고친다(ReflectionParser · `Scripts/scaffold` 의 경로 문자열 포함).
- 새 Foundation 폴더(Source 바로 아래) 뼈대(CMakeLists · 층 표 · 가드 · pch · 테스트 뿌리)를 세운다.
- Compression(9) · Network(소스 83 · 테스트 37, ws2_32 포함) · File 의 AsyncIO 묶음(약 13)을 Foundation 으로 옮긴다.
- TypeRegistry 를 서브시스템 조회 대신 Foundation 이 가진 칸으로 찾게 하고(11 곳), EngineMinimal 의존 13 곳 · 프로파일 구간 2 곳을 끊고, ComponentHandle · GameObjectHandle 을 내린 뒤 반사 몸통 약 50 파일을 옮긴다. Foundation 반사 생성 단계를 둔다.
- Foundation 으로 간 열거(CompressionCodecKind · Net 3 · AsyncIO 2)를 `ENUM()` 으로 바꾸고 손 switch · `CoreEnumReflectionInternal` 손 등록을 지운다. ShutdownSignal 구현 구역을 떼어 옮기고 ShutdownCause 도 바꾼다.
- Engine 층 안 순환 5 곳과 파일 단위 층 예외 25 개를 끊고, 파서가 여는 Engine 헤더 허용 23 개를 지운다.

다. 최상위 이동(폴더별 병렬)
- GameFramework · Games → `Game`, EngineDev · DevTools · GF/Developer → `Dev`, App · Server · ModuleManager · ModuleAPI → `Host` 로 `move-source` 로 옮기고 Config 경로를 손으로 고친다.
- 내보내기 매크로를 층 낱말로 맞춘다: `SW_GF_API`(744) → Game, `SW_ENGINE_DEV_API` · `SW_DEVTOOLS_API` · `SW_HOST_DEV_API` 를 하나로, `SW_GAMESERVICE_API` 를 바로잡는다. 모듈 id `GF_*`(660) · 문자열 `"GameFramework"`(120) · `GameFrameworkComponent`(파생 62) · Engine/Network 의 `GameNet*`(499) 이름을 고친다.
- 키트 · 게임 하위 폴더 이름 규칙(Runtime · Client · Server · Dev · Editor)을 lint 로 세운다.

라. 정적 등록 · 서브시스템 단일화
- 등록 장치 일곱 벌(RegistrationList · RegistrationSlot · NameRegistry · NamedEntryRegistry · RegistrationChain · StaticRegistrar · EditorExtensionRegistry)을 정본 하나로 모으고 핫 리로드 처리를 한 곳에 둔다. 가변 정적 허용(260)을 줄인다.
- 서브시스템 종류(여섯 이상)와 상향 호출 칸 다섯 벌(ObserverSlot 약 80 곳 등)을 정리한다.

마. Dev 분리와 핫 리로드
- Dev 기능 등록 뼈대: Dev 기반 DLL(등록부 `DevFeatureRegistrySubsystem` · 모듈 리로드 · 파일 감시, 리로드 안 함)과 영역별 Dev 기능 DLL(매니페스트 Dev, 핫 리로드), `SW_DEV_FEATURE` 등록 줄, 해제 토큰 묶음 `DevFeatureLease`, 프레임 경계에서만 바꾸는 `DecoratorSlot<T>`.
- 견본 Dev 기능 DLL 과 시나리오: `module.reload` 앞뒤로 명령 · 관찰자 · 데코레이터가 다시 붙는지, 매니페스트에서 빼면 모두 떨어지는지 본다.
- DevCommand · DebugHUD 등록부를 Dev 로 옮긴다.
- RHI 디버그 이름 · 마커 · bindless 검증(약 36 줄 / 25 파일)을 검증 RHI 장치 데코레이터로 옮긴다(백엔드별 병렬, 감싸기 전후 프레임 시간을 잰다).
- FrameCapture 를 Dev 로 옮기고 렌더러 확장점 뒤로 둔다. Core 메모리 · 태스크 프로파일 훅을 관찰자로, StateIO 검증을 검증기 인터페이스로 바꾼다. 런타임 트리의 `Dev/` 폴더(Engine 1 · GF 43 · Games 32)를 Dev 기능 DLL 로 옮긴다.

바. 반사로 바꾸기(폴더별 병렬)
- 손 열거 이름 switch(14 파일) · `NamedValue` 표(6) · 손 이름 함수 `to*String`(67 파일)을 `ENUM()` · `getEnumName` 으로 바꾼다.
- 필드를 읽기만 하는 감시 값(등록 586 가운데)을 프로퍼티 경로 감시로, 필드를 고치는 개발 명령을 반사 콘솔 변수로 바꾼다.
- 손 상태 직렬화(약 228 파일)와 필드 목록을 두 번 적는 `serializeGameState`(44)를 반사 직렬화로 옮긴다.
- 이름 정리 남은 몫: `Memory::wipe` → `secureZero`(187), `…Unlocked` 9 를 `…Locked` 계약과 맞춘다, `FileWatchService` · `ShaderCookService` 개명, `…Runtime` 9 형식 → `…State`.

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
- `PrefabPool::acquireRecycling` 이 `resetToSpawnState` 를 건너뛰지 않게 한다(풀에서 다시 꺼낸 객체의 상태 누락).
- `AutomationLogCapture` 가 2 만 줄을 넘으면 조용히 버려 로그 게이트가 거짓 통과한다 — 넘침을 세어 게이트를 실패시킨다. 상한 있는 수집기 전수(넘침을 알리지 않는 것)를 같이 본다.
- Wayland 키 반복(repeat_info 를 버림)을 만들고, 키 반복 판정을 `InputSubsystem` 한 곳으로 모은다. Win32 만 채우는 `RawInputEvent::_modifierMask` 는 지운다.
- 결정성이 필요한 바람 · 물 시뮬(WindComponent · WaterBodyComponent)의 `MathUtil` 삼각함수를 `DeterministicMathUtil` 로 바꾸고, GameFramework 시뮬 경로의 `MathUtil::` 호출을 전수로 본다.
- 폴리지 셀 키의 uint16 절단을 고친다.
- Linux · Android 메모리 상한이 cgroup 한도를 읽게 한다.

## 3. 단일화

- 통합 빌드 뒤 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.
- 파생 스폰 열쇠를 강형(`DerivedKey`)으로 바꾸고 `Component::spawnDerived` 한 길로 모아 `recordDerivedSpawn` 을 비공개로 돌린다(날 uint64 열쇠 13 곳).
- `serializeGameState` 44 곳이 `SW_CODEC_STATE` 표지와 같은 목록을 두 번 적는다 — 표지 하나에서 직렬화를 만든다.
- 자동 플레이 조종 동기화 4 벌과 뷰 동기화 모델 셋을 하나로 모은다.
- 개발 명령 인자 개수 검사(`invalidArguments()` 266 곳 / 93 파일)를 사용법 글에서 최소 · 최대를 구해 `DevCommandRegistrySubsystem::run` 입구에서 한 번 하게 한다.
- 에디터 `giveUpWait` 문구 9 곳, `EditorListFilter` 를 거치지 않는 목록 필터 3 곳, 공통 문서 패널을 쓰지 않는 그래프 편집기 4 개를 모은다.
- 서버 HTTP 클라이언트 4 개, `ToolHostScope` 와 `ServerApp` 부팅 중복, 상수 시간 비교 2 벌, 환경 변수 토큰 읽기 2 곳, Source 의 sleep 폴링 5 곳을 하나씩으로 모은다.
- `GridTopology` 를 Core/Spatial 로 올리고 Engine 의 손 인덱스(`y×폭+x`, TileMapComponent · TileGridUtil · SurfaceDeformGrid)를 바꾼다.
- 백엔드 다섯의 되읽기 poll · take · discard 를 `RHITextureTransferDriver` 로 올리고, 셰이더 해시 · `computeViewDepth` · `loadArgsWord` 중복을 hlsli 로, 전환 도우미 · Vulkan 간접 그리기 · post_chain 오버로드 세 벌을 하나로 모은다.
- 스크립트의 include 닫힘 · 파일 지문 계산 9 곳과 병렬 풀 3 벌(tidy · syntax · shader_syntax)을 하나로 모은다.
- 통합 끝에서 새로 갈라 `PassConstant` → `EngineConstant` 개명, `rename-symbol --reapply --dry-run` 의 옛 이름 75 개 확인, HousingLayout 류 배치 제외 칸 찾기를 한다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 5. 성능

- vector<uint32> 65536 복사(8.5M ns/1000)가 STL(6.1M)보다 느리다. 잡아 둔 용량에 대입하면 5.6M 이고 할당 · 해제만은 21k 라, 해제 때 힙이 페이지를 돌려줘 새 블록 첫 쓰기마다 페이지 폴트가 나는지 힙 되돌림(purge) 설정으로 재 본다(할당 헤더 48 B 가설은 65524 개 측정으로 버렸다). small_vector size · capacity 4 바이트는 좁히는 변환 약 50 곳이라 빌드하며 한다(`Ninja-Release-NoChecks` bench 5 번 중앙값, 잡음 10 %).
- 엔진 pch 줄이기: `Engine/Foundation/Foundation.h` 가 아직 담는 일곱(deque · map · set · unordered_set · FileUtil · fixed_string · SpinLock, Core pch 에서는 뺐다)을 빼려면 header-include-limits 에 걸리는 다이어트 헤더 약 15 개(ConfigSubsystem.h 7 · Scene.h 4 · Wallet.h 3 · FrameRecorder.h 3 · GameInstance.h 2 …)부터 .cpp · 전방 선언으로 줄인다. 쓰는 곳 직접 include 는 들어가 있다(엔진 pch 83 -> 68 예상).
- `RegistrationList.h`(1,359 TU)를 `NamedEntryRegistry.h` 에서 뗀다. `SW_DEFINE_NAMED_ENTRY_REGISTRAR` 의 생성자가 `registerEntry` 주소를 잡아 헤더를 읽는 TU 마다 목록 정의가 필요하다. 생성자를 의존 기본 인자 템플릿으로 바꾸고, 결과 · 정책 열거 · `StaticRegistrar` · 전방 선언을 작은 헤더로 내린 뒤, `getEntries()` 를 인라인으로 부르는 헤더 10 개와 등록 · 찾기 TU 에 include 를 더한다.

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
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `models_raw/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 10. 에이전트 도구

- 작업자 지시문에 매번 붙이는 상용구(C++17 · 빌드 금지 · 커밋 양식 등 9 문구)를 공식 문서로 확인한 SubagentStart 훅 주입으로 옮길 수 있는지 보고, 되면 `HookRules.json` 의 필수 문구 검사를 줄인다.
## 사용자에게 받을 것

- 에셋(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 판단: 훅 규칙 둘(하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지), Tony McMapface LUT, 네이버 액세스 토큰 로그인 설정 거절(c655eb8efd)을 풀 때.
