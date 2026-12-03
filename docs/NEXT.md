# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`)에 둔다.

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

- `Ninja-Release-NoChecks` 로 `bench` 케이스를 5 번 중앙값으로 재어 `Ninja-Release-STL` 과 견준다.
- 잡음보다 빨라진 것만 남긴다: 정수 · 포인터 · 열거형 키 `DefaultHash` 곱셈 한 번(해시 값이 저장 · 네트워크로 나가지 않는지 확인), `hashed_string` 읽기 인라인 · 리터럴 해시 컴파일 때, vector 의 `Memory::copy` · `move` 를 헤더 안 memcpy · memmove 로, small_vector 인라인 버퍼 통째 복사 · `_isUsed` 중복 · 기본 N=32 필수 인자 · size · capacity 4 바이트, StringBuilder `ensureCapacity` 빠른 길 인라인, 해시 표 삽입 · 지우기 · `clear` 중복 일, `formatstring` 접두 바이트 루프.
- 통합 끝에서 새로 갈라 `CoreMinimal.h` 에서 FileUtil.h · deque · fixed_string · map/set · unordered_set 을 빼고(PCH 닫힘 약 17 % 감소, 쓰는 곳에 직접 include), `RegistrationList.h`(1,359 TU)를 `NamedEntryRegistry.h` 에서 떼고, `SubscriptionControl` 정의를 .cpp 로 내려 SpinLock 을 닫힘에서 뺀다.
- 핸들 해시 셋이 `std::hash<uint64>` 에 기대 플랫폼마다 순회 순서가 갈리지 않게 `DefaultHash` 로 바꾼다.
- 지역 처리기: `ZoneModules.cpp` 가 onStay 같은 사건 경로에서 칸을 `hashed_string( "…" )` 이름으로 찾는 31 곳을 컴파일 때 푼 칸 번호로 바꾼다(`ZoneCompiledModule::_nearbyRadiusParam` 과 같은 꼴).
- 에디터: 단축키 조회 40 곳 · `collectTriggeredCommands` 의 호출마다 intern 을 상수 `hashed_string` 으로, CookCache 의 입력 해시 두 번 세기, FileWatch 디스패치 할당을 없앤다. `SW_LOCKEYFORMAT` 그리기 루프 182 곳은 먼저 잰다.
- 서버: WebSocket 보내기마다 프레임 벡터 할당 · 디코더가 받을 때마다 `erase` 하는 것을 없앤다.
- 플랫폼: 지형 · 물 조회 선형 5 곳을 공간 색인으로, 부력의 폰툰마다 높이 중복 계산, 폴리지 팔로어 매 프레임 폴링, Android JNI 클래스 · 메서드 ID 캐시, `CallbackInputWindow` 의 프레임마다 버리는 벡터 용량, X11 `XInternAtom` 왕복을 고친다.
- 파이썬 도구 시작 비용을 잰다(`host_platform` 의 `platform.system()` 을 고친 뒤 훅 p95 · Scripts ctest 시간).

## 6. RHI

- WebGPU 의 그리기마다 `findBindGroup` 해시 + 맵 검색을 동적 오프셋 + 더티 비트로 줄이고, 잠금 없는 `WebGPUBindGroupCache` 가 병렬 기록에서 불리는지 확인해 막는다.
- DX11 `readReadbackBufferNative` 의 잠금 구간을 줄인다.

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

## 10. 에이전트 도구

- 작업자 지시문에 매번 붙이는 상용구(C++17 · 빌드 금지 · 커밋 양식 등 9 문구)를 공식 문서로 확인한 SubagentStart 훅 주입으로 옮길 수 있는지 보고, 되면 `HookRules.json` 의 필수 문구 검사를 줄인다.
## 사용자에게 받을 것

- 에셋(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 판단: 훅 규칙 둘(하위 작업자의 메인 폴더 쓰기 금지, `py -3 -` 금지), Tony McMapface LUT, 네이버 액세스 토큰 로그인 설정 거절(c655eb8efd)을 풀 때.
