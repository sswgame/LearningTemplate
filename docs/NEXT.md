# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 기능 구현(게임 · 에디터 · Dev · 렌더 디버그)은 성능 작업 뒤로 미루지 않고 함께 한다(사용자 지적 2027-01-01). 아래의 "그 뒤" · "push 한 뒤" 차례보다 이 줄이 앞선다. 성능 측정만은 다른 작업과 겹치지 않게 돌린다.
- 성능 최적화와 결함 수정을 중점으로 한다(사용자 지시 2026-12-31). 아래 차례보다 앞선다: Dev · 에디터 보강 · 구조 개편 · 리팩토링 줄은 그 뒤다. 성능 작업의 기준점은 열한째 묶음의 검증 커밋 `b3759c926be` 이다. 결함 수정은 NEXT 의 결함 줄 · 보고서의 남긴 결함 · 주기 검증과 tidy 결과에서 모은다.
- 차례(사용자 지시 2026-12-29): 1) 지금 범위의 작업과 그 후속 작업을 모두 끝낸다(병합 · 검증 · push 까지) → 2) 테스트 틀 · 시나리오 개편과 검증 시간 최적화(빌드 제외 20 분) → 3) 성능 최적화(0 절 · 부하, 끝나면 검증 시간을 한 번 더 잰다) → 4) 리팩토링. 2 ~ 4 는 앞 단계가 끝난 뒤 시작한다(사용자 결정 2026-12-31: 검증 시간이 push 를 막아 검증 쪽을 먼저 한다). 차례 2 의 테스트 틀 · 시나리오 개편은 지금 묶음에 넣어 함께 push 한다(사용자 결정 2026-12-31). 리팩토링은 성능 최적화에서 잰 값보다 나빠지지 않아야 끝이다.
- 지금 범위: 정말 불가능한 것과 사용자 승인 · 결정이 필요한 것을 빼고 남은 줄 모두(사용자 지시 2026-12-29). Linux(7 절) · 웹과 가상 기기(Android 에뮬레이터, ARM64 는 QEMU)로 되는 확인도 넣고, 실장치 GPU 는 뺀다. 이번 세션에서는 이 지시가 승인을 대신하고, 범위 밖의 새 작업은 승인을 받고 시작한다.
- NEXT 에 일이 없어질 때까지 계속 진행한다(사용자 지시 2027-01-01). 조사에서 우리 구조보다 나은 것은 채택하고, 사용자 승인 · 결정이 필요한 것은 상용 엔진 · 상용 서비스 기준으로 정해 진행하며 고른 값과 이유를 커밋 본문에 적는다. 새 작업 · 새 검증 묶음도 이 지시가 승인을 대신한다. 새 컨테이너 종류는 늘리지 않고 있는 것으로 푼다(사용자 지시 2027-01-01). 법 · 라이선스, 외부 공개, 비용이 드는 연동, 되돌리기 어려운 삭제(이미 승인한 리소스 옛 버전 삭제는 진행)만 남겨 묻는다.
- 묶음 검증의 load 단계 · 주기 검증의 부하 · `load-budget fill` 은 성능 최적화 차례(3)에서만 돈다(사용자 결정 2026-12-28).

## 00. 진행 중인 물결

- 다음 세션 인계(2027-01-02, 처리한 항목은 지운다). 새 작업은 사용자 승인 뒤에 시작한다.
  - Linux 검증: 갈래 `w-linux-verify`(`a95a3767eee`, `w-gl-stall` 포함). 보고 `LT-wt/notes/verify-linux-report.md` 가 없으면 작업자가 세션과 함께 끊긴 것이다: 그 워크트리에서 `py -3 -m Scripts linux-verify stop` 뒤 커밋과 `.scratch` 출력으로 이어 본다. 실제 GPU 는 Vulkan 만 쓴다(GL 전환 단계는 소프트웨어). 2027-01-02 에 호스트 GPU 리셋이 다섯 번 났다(02:50 · 02:51 · 03:42 · 04:10 · 04:13).
  - 병합 검증(묶음 1~4)은 `1471907bab7` 로 push 했다. 남은 것: 주기 검증(`build/Verify/periodic.log` 끝 줄, `editor/play_reload` DirectX12 `WaitTimeout` 이 다시 지는지), 성능 전후 표 · 포워드와 디퍼드 비교표 · 부하 예산(load 단계는 돌리지 않았다), 문턱에 가까운 골든 14 장(`-scenario-update-golden` 이 아니라 `regen-goldens` 로 다시 뜨고 눈으로 본다. `vfxmodules` 는 Vulkan 에서 1 % 문턱과 같다).
  - 그 뒤 Android: `py -3 -m Scripts setup --platform android` → `build-package --platform Android --development` → AVD `sw_api36`.
  - 사용자 승인이 필요한 것: 내장 GPU 의 GL 멈춤 재현, 웹의 실제 GPU 확인.
- Windows 검증이 끝난 뒤 Linux 를 돌린다(갈래 `w-linux-verify`, 끝 `415a987a723`, 병합 전): `linux-verify all`(Vulkan) · 퍼저 2 종 · `sanitize` · 04:40 SIGSEGV 재현. 명령은 `LT-wt/notes/verify-linux-report.md`. 그 갈래는 팩 머리 정렬을 고쳐 옛 `.pack` 을 다시 굽는다.
- Linux 검증의 시나리오는 Vulkan 만 돈다(사용자 결정 2027-01-02). GL 의 렌더 코드는 Windows 와 같은 파일이고, 다른 것은 창 연결(GLX · EGL)뿐이라 그 코드를 바꿨을 때만 소프트웨어 드라이버로 확인한다. `linux_verify.py` · 스킬 `linux-verify` 를 갈래 `w-linux-verify` 에서 맞춘다.
- 플랫폼 에셋 구조를 구현한다(사용자 확정 2027-01-02): 원본은 `<도메인>/raw/` 한 벌이고 고치는 곳은 원본뿐이다. 구운 텍스처는 `<도메인>/platform/<windows · linux · web>/resource/…/x.dds`(BC) · `platform/android/resource/…/x.ktx2`(ASTC) · `platform/web_mobile/resource/…/x.ktx2`(ETC2)에 두고 `a.astc.dds` 꼴 접미사를 없앤다. Android 의 ETC2 는 버린다. Windows on ARM 은 `windows` 를 그대로 쓴다. git 은 지금처럼 BC 만 올린다. 갈래 `w-platform-variants`, `docs/agents/FolderLayout.md` · `Platform.md` 를 함께 고친다.
- 2D 타일 흩뿌리기를 되살린다(사용자 지시 2027-01-02): `TileMapComponent` 의 실제 타일을 배치 표면(`IPlacementSurface`)으로 내준다. 갈래 `w-housing-water` 에서 하고 그 갈래와 함께 합친다.
- 2차 묶음 부하 측정에서 남은 일(2027-01-01, `LT-wt/notes/bundle2/verify.md`): appearance_churn 기울기 판정이 누수 없이 진다(mixed_scene · ragdolls 와 함께 load 단계가 실패) · 메모리 최고치 증가 원인(kit_round_strategy Scene, 에디터 Reflection, action · strategy 의 GPU) · 마르는 캐릭터를 재는 부하 시나리오가 없음 · DX12 character_parts x50 등 0.2 ms 이상 늘어난 것 재측정 · `DeterministicRandom32` 의 작은 씨앗 쏠림 · 읽는 곳 없는 플래그 13 개 · 슈터 `.linux` 골든(Linux 검증 때).
- C++ 와 셰이더의 공유를 언리얼 방식으로 바꾼다(사용자 결정 2027-01-01): 전용 폴더의 `.h` 만 함께 include 한다. 담는 것은 GPU 로 가는 구조체, 양쪽에서 쓰는 상수 · 플래그, C++ 가 크기 · 디스패치 수에 쓰는 상한, 두 언어가 같은 글인 pack · 플래그 함수다. 양쪽이 실행 중에 돌리는 계산 식도 여기에 한 벌로 두고, 셰이더만 쓰는 것은 HLSL 에 두고, C++ 의 `.hlsl` · `.hlsli` include 는 린트 실패다. 이름공간 `sw::shadermath` 를 유지한다.
- 공유 `.h` 남은 일(갈래 w-shared-h 뒤, 보고 `LT-wt/notes/shared-h.md`): 계산 식을 `.h` 로 옮겨 C++ 의 `.hlsli` include 를 0 으로 하고 린트를 켠다 · 셰이더 구문 검사 실패 3 건(`canvas_marker.hlsl` WebGPU 의 `isnan`, 필요한 include 가 없는 헤더 2) · `HookRules.json` 경로 패턴에 공유 `.h` · `GPUInstance::isVisibleInView` 판정 중복 · `move-asset` 이 셰이더 include 를 못 고침 · 에디터 가져오기 목록에 `.h` 가 나옴.

- 성능 최적화를 이어 한다(사용자 지시 2027-01-01): 큰 항목(복합 장면 · 틱 이동체 · 군중/마을 사람/2D 이동 · 외형 메시 만들기 · UI 와 에디터 패널 끊김 · 캡처 뷰)부터 고치고, 나머지도 1 ms 를 넘는 구간 전수 목록으로 전면 재검토한다. 지금 묶음은 예산을 다시 채워 preflight 뒤 push 한다.
- 전면 재검토 뒤에 맡길 것(겹치는 작업자가 끝난 뒤): 렌더 스레드 고정 바닥 약 1 ms(병렬 기록 대기 · 제출에 스코프부터), 외형 교체 때 GPUScene 배치 전체 재분할, Dev 의 셰이더 캐시 적중 판정과 게임 스레드 동기 로드 끊김, 메시 GPU 생성 끊김, 스코프 밖 시간 · 돈 프레임 수 계측.
- 자리가 나는 대로 맡길 성능 항목(2027-01-01 재검토 · 작업자의 남긴 것): 씬 전환 직후 병렬 기록 끊김 5~19 ms, 외형 조립 1.14 ms 와 스폰 · 삭제, 미리보기 첫 그리기(준비를 나눠 만든다 — 다시 재서 그래프 기록 · 세우는 걸음이 1 ms 를 넘는지 본다, `perf8/previewfirst.md`), UI 수집 직렬 0.25 ms 와 두 번째 복사, 에디터 UI 갱신 0.8~1.3 ms, star_skirmish 의 RTS 판 규칙 8 ms(`GT.GameMode.updateGame`. 생성 비용이 아니었다, `LT-wt/notes/perf8/spawnposttick.md`. `w-perf8-spawn` 병합 뒤 다시 잰다), kit_round · net_kits · net_simulation · kit_round_action 의 postTick 최대 8~16 ms(kit_round 카트 진입의 지형 깎기를 부하 측정의 `_listWorstFrameScope` 로 확정, `perf8/posttickspike.md`), 하우징 가구 세우기를 프레임 상한으로 나누기(상용 엔진의 시간 분할 스폰 기준, `HousingPlotComponent::onFlush`), LOD 중요도 조회.
- 이번 부하 측정은 네 백엔드(dx11 · dx12 · vk · gl)로 잰다(사용자 지시 2027-01-01). 지금 예산 판정은 DirectX12 하나라 다른 백엔드는 값을 표로 보고한다.
- 빗마당 사진의 총 아래 검은 선(손 · 소매 가장자리, 네 백엔드 같음)의 원인을 표시 플래그로 마저 좁힌다. 배제: 후처리, 베이스 컬러 · 재질 가림 · 금속성 · 노멀 값, 광원 그림자(끄면 검은 화소 300 개 가운데 291 개가 남는다). LightingOnly 에서도 그 자리만 어둡다.
- 폴더 · 파일 배치 정리도 이번 묶음에 넣는다(사용자 지시 2027-01-01): `Source` 전체의 위치가 맞지 않는 파일(`Core/Registry/DevOnlineExtension.h` 등)을 옮기고, `Core/String` 은 역할별로 다시 나눈다. `Core/ReflectionSchema` 는 `Core` 가 쓰지 않으므로 `Foundation/Reflection/Schema` 로 옮기고 파서에는 `TargetLayers.toml` 의 `[allow]` 로 그 폴더만 연다. 차례: 대기 갈래 병합 → 배치 이동 → `Slot` 이름 바꾸기 → 단일화 → 검증(조사: `LT-wt/notes/layout-*.md`).
- 에디터 헤더의 ImGui 형식(`ImDrawList` · `ImVec2` 등, 15 파일 76 곳)을 자체 그리기 형식으로 바꾼다(사용자 지적 2027-01-01, 이번 묶음). ImGui 는 그 형식의 .cpp 와 백엔드만 알고, 에디터 헤더에 `Im*` 형식이 새로 들면 린트가 막는다. 언리얼 썸네일 렌더러가 `FCanvas` 를 받는 자리다. 먼저 `EditorPlaneCanvas` · `CanvasPainter` 를 쓸 수 있는지 본다. 배치 이동 뒤에 한다.
- `Source/Editor` 구조를 전면 개편한다(사용자 지시 2027-01-01, 이번 묶음). 기능 폴더 하나에 그 기능의 패널 · 뷰모델 · 명령 · 에셋 종류를 모으고 `Model/` · `Base/` 폴더를 없앤다. 역할은 파일 접미사(`Panel` · `Tab` · `ViewModel` · `Document` · `Commands` · `Subsystem` 등 정한 목록)로만 드러내고, 목록 밖 이름과 접미사에 어긋난 include 는 린트가 막는다(`EditorUI.md` · `EditorLayers.toml` 을 함께 고친다). 설계 · 옛 → 새 표: `LT-wt/notes/editor-restructure.md`. 배치 이동 · ImGui 형식 걷기와 한 차례에 한다.
- 파일을 옮기는 김에 리팩토링도 한다(사용자 지시 2027-01-01, 이번 묶음): `Source` 전체(에디터만이 아니다, 사용자 지시 2027-01-01)의 큰 파일 · 섞인 책임 · 중복을 고친다(CLAUDE.md 원칙 1). 이름 · 위치만이 아니라 기능 구조도 고치고, 같은 일은 정본 하나로 모으고 여럿이 쓰는 것은 공통 형식으로 올린다(사용자 지시 2027-01-01, 조사: `LT-wt/notes/unify-*.md`). 이동 커밋과 리팩토링 커밋을 나눠 이력이 따라가게 하고, 이동 뒤 기능마다 작업자를 띄운다(대상은 `LT-wt/notes/editor-restructure.md` 의 쪼갬 · 합침 절과 `layout-*.md`).
- 배치 조사(Game)에서 남은 셋은 리팩토링에 넣는다: `MoveEditModel` 의 격투 키트 의존을 확장점으로 풀기, `HideSeekViewComponent` 이름, 온라인 키트 `Server/` 하위 폴더 예외를 FolderLayout 4 절에 적기(`LT-wt/notes/layout-game.md`).
- 리팩토링 · 단일화 · 파일 이동으로 성능이 떨어지면 안 된다(사용자 지시 2027-01-01, 오르는 것만 받는다). 대기 갈래를 합친 뒤 리팩토링 전에 부하 측정 기준선을 뜨고(`preflight.sh --from load --until load`), 끝난 뒤 같은 조건(DX12)으로 다시 재 프레임 · 스코프 · 할당 수 · 메모리가 잡음보다 나빠진 것은 고치거나 되돌린다. 프레임마다 도는 경로에는 공통화를 이유로 가상 호출 · 할당 · 복사 · 간접 참조 · 잠금을 더하지 않는다.
- 배치 조사(Engine)에서 남은 셋은 리팩토링에 넣는다: 에디터 전용 PIE 스냅숏 함수, 테스트만 쓰는 `PlacementTileSurface`, `FolderLayout.json` 의 낡은 `Automation` 설명(`LT-wt/notes/layout-engine.md`).
- `Core/String` 재편(`LT-wt/notes/layout-core.md` 2 절)에서 `StringConv` · `LexicalConversion` · `StringTokenizer` 형식은 만들지 않는다(사용자 결정 2027-01-01): UTF 변환 · 숫자 ↔ 글 · 나누기 · 합치기는 `StringUtil::` 이름과 `StringUtil.h` 그대로 두고, 파일을 늘리지 않고 `StringUtil.cpp` 안에서 역할별 내부 구조체로 나눠 구현한다. JSON 이스케이프 · 비밀 지우기 · 따옴표 토큰 · 줄/열은 설계대로 주인 형식으로 옮긴다.
- 문자열 나누기에 소유하지 않는 범위 뷰 `StringUtil::splitView` 를 둔다(사용자 의견 2027-01-01: 지워진 `string_splitter.h` 같은 모양). 할당 없이 `for` 로 돌고, 콜백 판 `forEachToken` · `forEachLine` 은 이것으로 바꿔 지운다. 목록을 한 번 훑고 버리는 `split` 호출도 옮긴다.
- Core · Dev 중복 조사에서 남은 셋은 리팩토링에 넣는다: `Dev/Tools` 손 등록 판정, 함수 몸통 단위 복제 검출, `Game` 의 FNV 상수 사본(`LT-wt/notes/unify-base.md`).
- Engine 중복 조사에서 남은 둘은 리팩토링에 넣는다: 직렬화기 본체 안 중복(아직 안 봄), 항목의 같은 모양이 `Rendering` · `Game` 에 있으면 함께 옮기기(`LT-wt/notes/unify-engine.md`).
- `Core/Time` 재편에서 남은 이름 하나는 리팩토링에 넣는다: `_gpuFrameClock` · `GPUFrameClockTest` 를 형식 `GPUFrameTimer` 에 맞춘다(`LT-wt/notes/time-roles.md`).
- `Core/Time` 재편(`w-time-roles`)이 늘린 헤더를 되돌린다(리팩토링에서): `Stopwatch.h` 는 `MonotonicClock.h` 로, `StepCount.h` 는 `FixedTimestep.h` 로 합치고 `Deadline.h` 는 `Countdown.h` 에 넣는다. 합친 뒤 게임 층의 `MonotonicClock` include 가드(`layers`)에 걸리는 곳이 있으면 그 결과를 따져 자리를 정한다.
- 온라인 서버 조사 네 몫의 결함은 고쳤다. 어느 몫에도 없던 파일이 남았는지 네 보고를 대조한다(`LT-wt/notes/unify-online-server-*.md`).
- 배치 파일 없는 팩에서 Park 미리보기가 프레임마다 파일을 확인하는 비용을 잰다(`LT-wt/notes/unify-kit-editor-3.md`).
- RHI 전송 실패 수정(`w-rhi-fix`)에서 남은 셋(이번 묶음): Vulkan · GL 이 장치 손실 전 펜스를 성공으로 보는지 확인, Dawn 콜백 순서 검증, 드문 사건 경로의 할당(`LT-wt/notes/rhi-fix.md`).
- 차단 확인 단일화에서 남은 넷(이번 묶음): 매치 안 음성 · 이모트와 매치메이킹 배정의 차단 확인, 자기 표에만 쓰는 새 기능은 형식으로 막지 못하는 틈 등(`LT-wt/notes/block-check.md`).
- `Scripts` · `Config` 의 구조를 개편한다. 비대한 파일 · 표 · 중복 도구를 단일화하고 둔 자리를 바로잡는다. 이번 병합에 넣는다(사용자 지시 2027-01-01). 설계를 먼저 보고한다(`LT-wt/notes/scripts-config-restructure.md`).
- 온라인 서버 남은 것(`LT-wt/notes/online-fix.md`): 서버가 다른 파티 수락의 짧은 창, 같은 계정 통계 쓰기 둘의 완료 순서가 뒤집힐 때의 메모리 값, 부하 시나리오(`testbed/load/online_services` · `gameplay/online_guild` · `hub/online_people`)가 계정 요청 창에 걸리는지 검증에서 확인.
- `Source` 전체의 include 를 검사해 pch 를 활용하는 구조로 정리한다(사용자 지시 2027-01-01). 파일 이동 뒤에 적용한다. 빌드 시간이 늘지 않아야 한다(`LT-wt/notes/include-pch.md`).
- 함수 이름을 전수 확인해 일관되게 개편한다. 게임 업계 · 상용 엔진에서 쓰지 않는 꼴과 같은 일을 다른 동사로 부르는 이름을 없앤다. 이번 병합에 넣고, 파일 이동 · Slot 이름 바꾸기 뒤에 적용한다(사용자 지시 2027-01-01, `LT-wt/notes/function-naming.md`).
- 멤버 변수 · 지역 변수 이름도 함수 이름과 같은 기준으로 개편한다. 코딩 컨벤션(`docs/agents/NamingCpp.md` 의 접두 · 표기)은 지킨다. 이번 병합에 넣는다(사용자 지시 2027-01-01, `LT-wt/notes/variable-naming.md`).
- 코딩 컨벤션(`docs/agents/CppStyle.md` · `NamingCpp.md` · `FolderLayout.md` 등)에 어긋난 코드를 전수 조사해 고친다. 린트가 못 잡은 까닭도 함께 본다. 이번 병합에 넣는다(사용자 지시 2027-01-01, `LT-wt/notes/convention-audit.md`).
- 빌드 구조 조사에서 남은 것(사용자 지시 2027-01-01, `LT-wt/notes/build-structure.md`): 재구성 18~39 초의 몫을 `cmake --profiling-output` 으로 재고 고친다(메인 폴더가 빈 때). 헤더 줄이기는 include · pch 정리에, 표 생성 합치기는 `Scripts` 개편에 넣는다. Debug 는 unity 를 켜지 않고 테스트 TU 도 빼지 않는다.
- CMake 를 게임 프레임워크의 빌드 정의처럼 읽히게 개편한다(모듈마다 무엇을 만들고 무엇에 기대는지 한눈에 선언, 내부 구현은 감춤). 이번 병합에 넣는다(사용자 지시 2027-01-01). 설계를 먼저 보고한다(`LT-wt/notes/cmake-restructure.md`).
- 부하 기준선은 리팩토링(파일 이동 · 단일화 · `w-start-game`) 전의 병합 커밋에서, 조사 작업자가 없을 때 잰다(`preflight.sh --from load --until load`, DX12 예산 판정). 임시 폴더 `%LOCALAPPDATA%\Temp\sw-guards` 정리도 측정 뒤에 마저 한다.
- 온라인 서버 2·3·4 몫 수정에서 남은 것(`LT-wt/notes/online-fix2.md`): 제재 알림 · 읽기를 놓친 게임 연결이 그대로 남는다, 허브 개발 명령으로 건 제재는 버스에 알리지 않는다, 회귀 테스트 없는 수정 셋(키 지우기 · 놓친 거래를 거두는 시각 · 두 키가 같은 환경 변수일 때의 기동 오류). 배포 설정에는 `_maxRefusedRequestsPerSecond` · 거래 `_invite` · 장터 `_requestSpan` · `_requestLimit` 이 필수다.
- 리플렉션 시스템(`Source/Foundation/Reflection`)과 파서(`Source/Programs/ReflectionParser`)를 개편한다. 이번 병합에 넣는다(사용자 지시 2027-01-01). 설계(`LT-wt/notes/reflection-restructure.md`)의 개선안 열 개를 적용한다(사용자 승인 2027-01-01). 저장 · 네트워크 바이트는 바꾸지 않는다.
- `Scripts` 개편에 재발 방지를 함께 넣는다(사용자 지적 2027-01-01): 다른 규칙이 이미 막는 금지 이름 줄 · 안 쓰는 낱말 · 빈 기준선 · 모든 갈래에 퍼진 개명 줄이 있으면 `lint --all` 이 진다. `rename-symbol` 은 겹치는 줄을 더하지 않는다. 한 번 쓰고 버리는 이전 도구는 `Scripts` 에 커밋하지 않는다. 표를 쓰는 함수는 하나로 둔다.
- `Scripts` 개편에서 쓸 만한 Python 라이브러리가 있으면 설치해 손 코드를 대신한다. 성능과 유지보수를 기준으로 고른다(사용자 지시 2027-01-01). 판을 고정하고 `setup` 이 깔며, 라이선스는 허용형만 쓴다(`LT-wt/notes/scripts-libraries.md`).
- 빌드 시간 요약은 Linux 검증(`linux-verify`)의 WSL 빌드에는 남지 않는다. Linux 검증을 돌릴 때 함께 넣는다(`LT-wt/notes/build-time.md`).
- 낡고 장황한 주석을 `comment-edit`(모으기 · 고친 JSON 적용)로 정리한다(사용자 지시 2027-01-01). 파일 이동 · 이름 개편 뒤에 하고, 다시 낡거나 장황해지는 것을 막는 검사를 함께 둔다(신호가 있는 블록 27,298 개와 권고는 `LT-wt/notes/comment-tool.md`).
- 사용자 결정 2027-01-01(권고대로): include 정리에서 `.cpp` 의 `#include "pch.h"` 줄도 지운다. `Scripts` 개편의 검사 결정 셋(금지 이름 표는 안 합친 갈래가 못 본 줄만, 낱말 활용형 자동 인정, `Client/` · `Server/` · `Headless/` 는 폴더 이름으로 제외)을 모두 한다. 함수 이름은 술어에 `are` 를 더하지 않고 `enqueue` 와 새 동사 줄을 `NamingCpp.md` 에 둔다. 리플렉션의 태그 상태 해시 · 시각 · `atomic_bool` 상태 칸은 지금대로 둔다.
- `convention-audit` 이 낸 위반 1,445 곳을 개편 단계에서 고친다. 위반이 0 이 된 검출기는 린트로 올리고, 오탐이 의심되는 셋(nearest-by-hand · shader-free-function · test-term)은 올리기 전에 예외를 정한다(`LT-wt/notes/convention-tool.md`).
- 이번 묶음은 나누지 않고 한 번에 검증 · push 한다(사용자 결정 2027-01-01).
- 리플렉션 개편에서 값 · 바이트를 바꾸는 여섯을 적용한다(사용자 결정 2027-01-01, `LT-wt/notes/reflection-restructure.md` 5 절): 쿠킹 지문에 단위 · 런타임 메타데이터, 읽은 뒤 처리 일치, `InstancedStructText` 칸 이름 규칙, 소프트 읽기는 그 칸만 버림, `_schemaVersion` 제거(다음 JSON 저장 판에서), 범위 밖 `float32` 거절.
- 함수 이름 표(`LT-wt/notes/function-naming*.tsv`)를 적용할 때 함께 처리한다: `slot-rename.tsv` 두 줄(`tryGetQueryNanos` · `findOrAssignGamepadIndex`)의 새 이름, `…Internal` 꼬리 15 개, `Autoplay` · `CodePoint` 철자, `linearToDb` 와 겹치는 `toDecibel`.
- 주석 정리(`comment-edit`, 파일 이동 · 이름 변경 뒤) 때 날짜 · 사용자 결정 · sha · 옛 이름 주석을 0 으로 만들고 `comment-refs` 검사에 넣는다(`LT-wt/notes/comment-tool.md`).
- `Testing.md` 가 적은 부하 판정(p99 ≤ 33.3 ms · 50 ms 초과 0 회)이 `load_budget.py` 에 없다. 문서대로 구현한다(`LT-wt/notes/convention-audit-5.md`).
- 컨테이너 칸 편집이 되돌리기에 남지 않는 UI 미리보기 패널을 고치고, 에디터 환경설정 저장이 컨테이너 칸의 값을 잃지 않게 한다(`LT-wt/notes/reflect-defects.md`, 에디터 개편과 함께).
- `CppStyle.md` 의 새 결정에 맞춘다(사용자 결정 2027-01-01): 생성자 목록에서 빠진 클래스 형 필드 962 칸을 `{}` 로 적고, 값 하나를 bool + 출력 인자로 주는 곳은 `optional<T>` 로 바꾼다. 큰 배열은 0 채움 비용을 확인한다.
- 셰이더(HLSL)도 개편한다(폴더 · 파일 구성, 이름, 중복 합치기, 공유 헤더, 변형 수). 설계를 먼저 보고한다(`LT-wt/notes/shader-restructure.md`, 사용자 지시 2027-01-01).
- 개편 전 기준값을 뜬다: `output-compare capture` 를 부하 기준선과 함께 두 번 떠 서로 같은지 확인한다(`LT-wt/notes/output-compare.md`). 넷 메시지 · 영속 레코드의 바이트 스냅숏(`WireBytesTest`)은 커밋했다.
- 게임이 머티리얼 파라미터를 바꾸는 창구를 하나로 모으고 파라미터 태그를 둔다: blend time · duration · fade in/out · 지정 가능 여부 · duration 끝에 기본값 복귀, 기본값과 다르면 permutation on · 같으면 off 등. 설계를 먼저 보고한다(`LT-wt/notes/material-parameter-tag.md`, 사용자 지시 2027-01-01). 만료 뒤 유지 · 초기화는 태그가 정하고 요청에서 덮어쓸 수 있으며, 게임이 놓을 때까지 유지하는 hold 는 따로 구분한다(사용자 지시 2027-01-01).
- 머티리얼 마스크 ID 를 둔다: 지금 있는 패스 거르기(`_requiredMaterialDefine` · `_excludedMaterialDefine`, `MATERIAL_TAG_*`)를 define 대신 등록한 ID 로 바꿔 패스 · 파이프라인이 아는 ID 만 받게 한다. ID 는 데이터 표 한 곳에 이름으로 등록한다. 셰이더 개편 설계(`LT-wt/notes/shader-restructure.md`)를 보완할 때 함께 넣는다(사용자 지시 2027-01-01).
- `check-content` 기준선 505 건을 줄인다: 압축 안 한 원본 351, `credits.md` 빠진 칸 136, 출처 줄 없는 에셋 18, `credits.md:11` 의 낡은 파일 이름. 출처 · 라이선스는 추측으로 채우지 않는다(`LT-wt/notes/content-check.md`).
- 리소스(3D · 2D · 픽셀)를 게임과 부하 측정에 쓸 수 있는 품질로 바꾼다. 후보 · 라이선스 목록을 먼저 보고하고(`LT-wt/notes/asset-upgrade.md`), 교체는 코드 개편과 성능 비교 뒤에 하며 부하 기준선을 새로 잰다(사용자 지시 2027-01-01).
- 머티리얼 파라미터 태그 구현과 함께 고친다: `MeshComponent::writeAnimatedValue` 가 tint cache 의 공유 인스턴스를 그대로 고친다(같은 색 메시가 함께 바뀌는 길, 지금 데이터로는 안 일어남) · 전역이 아닌 파라미터 묶음 값 `setValue` 가 전체 머티리얼을 갱신한다(지금 해당 묶음 0 개). 근거 `LT-wt/notes/material-parameter-tag.md` 남긴 것.
- 머티리얼 개편과 함께 고친다(폴백 없음 규칙 위반 둘): 인스턴스 `setParameter` 가 부모에 없는 이름에도 성공을 돌려준다(`MaterialInstance.cpp` `packValueOverride` 가 말없이 건너뜀 → 오류) · 프로퍼티 하나의 크기가 어긋나면 머티리얼 값 전체를 버리고 화면에 표시가 없다(`Material::discardBytesAfterLayoutError` → 눈에 띄는 오류 머티리얼).
- 머티리얼 개편에 표면 종류 칸을 넣는다(언리얼 Physical Material: 발소리 · 발자국 · 데칼 · 타격 이펙트가 읽는다, 사용자 결정 2027-01-01). 병합 뒤로 미룬다: 덧씌우기 머티리얼(언리얼 Overlay Material: 피격 번쩍임 · 빙결) · 에디터 머티리얼 창의 비용 표시(변형 수 · 셰이더 명령 수 · 텍스처 수).
- 파라미터 태그 구현의 범위는 게임 쪽 파라미터 전체를 액터마다 제어하는 관리 체계다(대상은 전신 · 특정 부위)(Rendering.md 머티리얼 절, 사용자 결정 2027-01-01). 설계 보고(`LT-wt/notes/material-parameter-tag.md`)에 custom data · 스프라이트 tint · tint cache · 파라미터 묶음 편입과 출처 · 대상 · 태그 단위 제어를 보충한 뒤 구현한다.
- 외부 요청 제어를 파라미터에 한정하지 않는다(사용자 2027-01-01: decal · 메시 이펙트 · 파티클 등). 새 체계를 만들지 않고 게임플레이 큐(`AbilityCueItemDef` — VFX · 프리팹 · 소리 · 카메라 흔들림 · decal · 라이트 · 포스트 프로세스 · 햅틱 · 히트스톱)를 넓힌다: 머티리얼 파라미터 항목 종류를 더하고, 요청의 수명(핸들 · duration · fade · 우선순위 · 유지 · 취소 · 출처 · 전신/부위)을 한 곳에 두며, 실행은 액터의 각 컴포넌트가 맡는다. 어빌리티 효과 없이도 부를 수 있게 한다. 파라미터 설계 보충이 끝난 뒤 설계를 잇는다.
- 리소스 교체(조사 `LT-wt/notes/asset-upgrade.md`): 화풍은 게임마다 사실풍 · 만화풍 · 픽셀 하나로 맞추고, LFS 는 1 차 묶음(원본 약 1.5 GB · 구운 것 약 2.0 GB)에서 멈춰 돈을 들이지 않으며 2 차는 `.dds` 커밋 제외가 정해진 뒤, 제복 모델은 1 차에서 뺀다(상용 기준 기본값, 2027-01-01). 차례: 부하 재측정 → `w-perf8-rawzip` 확정 → 보고 8 절. 먼저 끝난 워크트리를 지우고 새 코드 워크트리는 `Content` LFS 를 받지 않는다(D 여유 48.4 GB, 1 차 뒤 워크트리 하나 약 4.9 GB). 사람 모델은 Rocketbox(MIT)를 쓴다(초상 동의 미기재를 알고 승인, 사용자 결정 2027-01-01).
- 멤버 · 지역 변수 개명(명사 끝내기는 모두 적용, 스마트 포인터의 `p` 는 떼는 줄을 표에 더한다 — 사용자 결정 2027-01-01. 표 `LT-wt/notes/variable-naming.tsv` 22,714 줄, 규칙 · 차례 `variable-naming.md`): 슬롯 → 에디터 · 폴더 이동 → 함수 이름 다음에 적용한다. `NamingWords.json` `_massPlurals` 를 같은 커밋에서 고치고, 직렬화 멤버 228 쌍은 `rename-symbol`, UI 바인딩 · 측정 스크립트 키 64 곳 · C++ 문자열 58 자리는 손으로 고친다. `…Value` 로 끝나는 얇은 이름 1,322 줄은 적용 전에 뜻이 드러나는 이름으로 다시 고른다. 적용 도구 `variable-naming.apply.py` 는 `rename-symbol` 의 함수 범위 지원으로 옮긴다. `p` 를 떼는 2,371 곳 가운데 손으로 고칠 곳(선언 9 · 멤버 자리 8 · 테스트의 이름 문자열 7 · 백틱 주석 19 · `@param` 12 · `CodePatterns.json` 키 · UI 바인딩 13)은 `variable-naming.md` 에 있고, `_pStream → _stream` 은 `allowExisting` 을 넣고 적용 뒤 `format` 을 돌린다.
- 컷씬 상태를 이번 병합에 넣는다(사용자 2027-01-01): 재생 중 플레이어 무적 · 주변 AI 멈춤 · 플레이어를 정한 자리와 자세로 이동. `SequencePlayerComponent` 의 데이터 칸으로 켜고, 끝 · 건너뛰기 · 중단 · 씬 나감에서 같은 끝내기(`endPlayback`)로 푼다. 멀티플레이는 서버가 판정한다. 외부 요청 체계(게임플레이 큐 확장)의 수명 관리를 쓴다.
- 서브시스템 · 기능 전체를 상용 엔진 · 대표 게임과 비교해 부족한 점을 표로 보고한다(사용자 2027-01-01, 조사 `LT-wt/notes/gap-*.md`).
- 셰이더 개편 설계에서 남은 결함 후보 둘(`LT-wt/notes/shader-restructure.md` 남긴 것): `vfx_simulate.hlsl` 의 커브 구간 고르기가 `FloatCurve::evaluate` 의 손 사본인데 CPU · GPU 비교 테스트가 없다 · `material_feature_wrinkle.hlsli` 를 include 하는 셰이더가 없어 `WrinkleMap` 값이 화면에 안 나온다.
- 컷씬 상태 구현은 설계 `LT-wt/notes/cutscene-state.md` 를 따른다. 정한 것(상용 기준 기본값, 2027-01-01): 자세는 위치 + 방향 · 못 가면 즉시 옮기고 경고 · 걷는 동안 타임라인은 함께 흐름 · 키트 게임 규칙도 멈춤(데이터 칸 `_bHoldGameRules`) · 이미 나간 AI 어빌리티는 끝까지 둠 · 넷 전원 컷씬의 걷기는 거절 · 지금 `Subscription` 손잡이로 만들고 외부 요청 체계가 생기면 옮김. 함께 고칠 결함 후보: 원격 플레이어의 `Confined` 컷씬을 서버가 가두지 않는다(`SequencePlayerComponent.cpp:477`).
- 이번 병합을 push 한 뒤, 상용 대비 부족한 점(`LT-wt/notes/gap-*.md` 여덟 보고의 표 전체. 기능 키트 · 키트 없는 장르는 `gap-kits-feature-missing-genre.md`)을 전부 구현한다(사용자 결정 2027-01-01). 결제 · 계정 · 개인정보 · DLSS · CI 서버 · 서명 인증서처럼 비용 · 법 확인이 드는 것은 그 항목을 시작할 때 묻는다. 레이트레이싱은 제외. 아래 차례로 한다.
  - 먼저: 상호작용 안내 표시 · 3D 점프 보조(유예 · 미리 누르기 · 다단) · 씬 오브젝트에서 프리팹 만들기 UI · 설정 항목(진동 · 밝기 · 출력 장치)과 키 이름 표시 글.
  - 다음(만든 것 잇기): 가림 컬링 · 그림자 캐시 켜기(측정 먼저) · 전략 키트 체력 막대 · 미니맵 · 키트에 큐(효과 · 화면 · 진동 · 음악) 걸기.
  - 그다음: 저장 · 퀘스트 · 대화 · 능력 HUD 화면 · 터치 조작 · 캐릭터 몸과 동작(리소스 교체와 함께) · RTS 등 HUD 없는 키트 · 네트워크 복제와 예측 · 나머지 표의 항목.
  - 추가 기능(같은 차례의 끝, 사용자 2027-01-01): 비주얼 노벨 · 연애 시뮬레이션 키트 · 캐릭터 터치 반응 · 2D 일러스트 뼈대 애니메이션 · 매개변수 메시 변형 자체 개발(Live2D · Spine 해당, 사용자 2027-01-01). 범위는 아래 각 줄.
- 병합 뒤 비주얼 노벨 · 연애 시뮬레이션 키트를 넣는다(사용자 2027-01-01 미연시 · 성인 장르 지원): 인물 그림 · 배경 ADV 화면 · 선택지와 루트 분기 · 분기 흐름도 · 호감도 · 대사 이력 · 자동 / 읽은 글 건너뛰기 · 일러스트 회상 · 저장 칸. 사용자가 말한 것은 장르의 기능이다. 대사 되감기 · 의상 겹 · 표정 · 회상 다시 보기도 넣는다. 성인 타이틀은 나이 확인 · 등급 설정 · 콘텐츠 팩 분리까지 엔진이 받치고, 성적 콘텐츠(그림 · 동작 · 글)는 저장소에 만들지 않는다. 공략 대상은 명시적 성인이다.
- 캐릭터 터치 반응(병합 뒤, 비주얼 노벨 키트와 로비 화면이 함께 쓴다, 사용자 2027-01-01, 니케 로비 참고): 일러스트나 idle 중인 캐릭터의 부위를 터치하면 동작 · 표정 · 음성 · 호감도 반응. 부위 이름은 파라미터 체계의 부위 데이터를 쓰고, 반응 · 우선순위 · 재사용 대기 · 연속 터치는 데이터다. 3D 캐릭터와 2D 일러스트 둘 다 지원한다. 2D 일러스트 움직임은 Live2D · Spine 에 해당하는 둘을 자체 개발한다(사용자 2027-01-01): 우리 데이터 형식 · 런타임 · 에디터 저작 창. 뼈대 애니메이션(본 · 슬롯 없는 부착 교체 · 메시 가중치 · IK)과 매개변수 메시 변형(격자 · 회전 변형 · 키 보간 · 머리카락 흔들림 물리 · 눈 깜빡임 · 입 모양)을 둔다. 공식 런타임은 지금 붙이지 않되 나중에 라이선스를 사서 쓸 수 있게 교체 가능한 인터페이스를 둔다(사용자 2027-01-01): 재생기 하나가 갖는 일(읽기 · 시간 진행 · 애니메이션 / 매개변수 설정 · 그릴 메시 · 마스크 · 섞기 방식 · 터치 부위 · 본 위치 조회)만 인터페이스에 두고, 에셋 종류마다 구현을 등록한다(더할 때 고치는 곳 1). 그리기 · 터치 반응 · 파라미터 체계 · 시퀀서는 인터페이스만 본다. 호출은 액터 단위이고 정점 단위 가상 호출은 두지 않는다. `.moc3` · Spine 내보내기 파일 읽기는 약관 · 법 확인이 필요해 넣지 않는다(사용자 결정 대기).
- 컷씬 상태 구현 때 확인한다: 언리얼 시퀀스 재생 설정의 `Hide Player`(재생 동안 플레이어 숨기기)가 `LT-wt/notes/cutscene-state.md` 설계에 없다. 기존 표시 트랙으로 되면 그대로 두고, 안 되면 재생 설정에 더한다.
- `lint --all` 단축의 남은 후보(2027-01-01 프로파일): `lint.py` `find_read_bound_problems` 가 나머지와 차례로 돈다(`io.open` 을 갈아 끼워 스레드로는 못 겹치고 하위 인터프리터는 된다. 같은 판정의 되풀이를 없애 38 초에서 7 초가 됐다). 스크립트 개편 때 고치고 전후를 잰다.
- 원본 에셋을 압축해 보관한다(사용자 지시 2027-01-01): 임포트가 메모리에서 풀어 굽고, 팩은 지금 압축 방식을 쓴다. 압축은 있는 코덱(Zstd)을 파일마다 쓴다. 원본에서 다시 만들 수 있는 `.dds`(827 MB)는 커밋하지 않는 쪽을 조사 결과로 정한다(갈래 `w-perf8-rawzip`).
- 리소스(대용량 파일)의 옛 버전은 지운다(사용자 승인 2027-01-01: 게임이 완성 전이라 과거 리소스는 사라져도 된다). 커밋 메시지 · 소스 이력은 남기고, 커밋 번호가 바뀌는 것은 알렸다. 차례(사용자 지시 2027-01-01 "다하고 해"): 성능 묶음 · 남은 갈래 · 원본 압축 · 리소스 교체를 모두 끝내 push 한 뒤, 열린 갈래 · 워크트리가 없을 때 한 번에 지운다. 지운 결과를 확인할 때까지 로컬 사본을 둔다. GitHub 쪽 용량을 줄이는 저장소 삭제 · 재생성은 승인 밖이라 그때 따로 묻는다.
- 품질이 낮은 리소스를 `AssetStaging/` 의 고화질 것으로 바꾼다(사용자 지시 2027-01-01): 교체 표(`LT-wt/notes/perf8/assetupgrade.md`)를 만든 뒤, 병합이 끝난 메인 폴더에서 화면에 자주 크게 보이는 것부터 임포트하고 골든을 다시 본다. 부하 측정 · 예산 채우기와 겹치지 않게 그 뒤에 한다.
- 성능을 지금 수준에서 더 줄인다(사용자 지시 2026-12-31). 갈래 `w-perf2-{bake,terrain,vfx,views,edhitch,nav,uihitch}`, 기준 측정은 `LT-wt/notes/perf-par2/budget.log`. 합친 뒤 부하 전체를 다시 잰다.
- 성능 4 차(사용자 지시 2026-12-31: 게임 · 렌더 스레드의 프레임당 시간이 모두 1 ms 이하. 일 자체가 긴 것은 워커 · 여러 프레임으로): 갈래 `w-perf4-{appearance,skin,world,editor,frame}`, 목록 `LT-wt/notes/perf-par3/over1ms.md`. 장면 적용의 남은 몫(`GT.Scene.transitions.apply` · `GT.Scene.apply.defaults` · `GT.Load.sync`)은 `w-perf3-scene` 이 끝난 뒤에 맡긴다. 끝나면 `Appearance.MeshBuild.merge`(UI 화면 67 → 268 ms)와 가장 긴 프레임이 늘어난 시나리오를 다시 잰다.
- 성능 작업자는 자리가 빌 때마다 1 ms 넘는 다음 항목에 띄운다(사용자 지시 2026-12-31, 승인을 다시 묻지 않는다). 검증은 다 끝난 뒤 한 번에 한다(빌드 · 단위 · 에디터 테스트 · 시나리오 · 부하 전체).
- 첫 측정 뒤(2026-12-31 승인): 진 8 건 · 메모리 · 할당 퇴행을 먼저 고치고, 이어서 1 ms 초과 항목을 줄인다. 자리가 빌 때마다 다음 항목에 띄우는 상시 지시가 다시 산다.
- 2차 측정(`e6e982f96c8`, 57 건 중 5 건 실패): `PhysicsAsset.BoneNotSkeleton` 오류 3 건, `panels_play` 의 skeleton 동기 읽기, `townsfolk` 외형 137/200(갈래 `w-perf7-{ragdollbone,appearload}`), `GT.Scene.start.<타입>` 1 ms 초과(갈래 `w-perf7-scenestart`), `GT.Scene.tick.physics.fractureState` 6.8 ms(갈래 `w-perf7-fracturestate`). 뒤이어: `vfx_emitters x128` 프레임 3.05 ms, `character_move` 규모 1.33 제곱, `mixed_scene` `GPUScene.build.collect` 1.86 제곱, `friend_presence` p95 36.5 ms, 오디오 4.4 MB · UI 4.0 MB.
- 부하 재측정(`preflight.sh --from load --until load`)은 셰이더를 굽지 않는다. 먼저 `App --cook-shaders -cook-development-shaders` 를 돌린다(2026-12-31: 안 구워 46 건이 시작에서 졌다).
- 다음 부하 재측정(옛 예산과 견주기)이 끝나면 `py -3 -m Scripts load-budget fill --all` 로 예산을 다시 채운다(`LT-wt/notes/perf-par4/memory.md`. 계측 판은 `ad0f5cb5501` 에서 올렸다).
- 측정 뒤 1 ms 를 넘으면 맡길 남은 몫(보고 `LT-wt/notes/perf-par3/`): 세이브 찍기 약 3.5 ms 예상(`overlap.md`), 씬 뷰 7.1 ms 원인(새 구간 `GT.Editor.sceneView.*`, `sceneview.md`), RTS 유닛 이동 병렬화 뒤 남은 것(`LT-wt/notes/rts-move.md`: 빨라진 양 측정, 좁은 길목에서 빠른 유닛이 느려지는 것 — 공용 `NavAgent` 의 속도 저역 통과), 지형 충돌 걸기의 프레임 예산(`terraincol.md`. 예산은 갈래 `w-terrain-collision`, 남은 것은 첫 짓기가 한 프레임 · 묶음 교체 비용 · 지형마다 따로인 예산).
- 성능 3 차(사용자 결정 2026-12-31: 상용 엔진 방식으로): 갈래 `w-perf3-scene`(장면 전환의 객체 생성을 프레임 상한으로 나눔) · `w-perf3-weld`(용접 번호 표를 임포트 때 부품마다 굽기, 메시 형식 판 올림) · `w-perf3-bloom`(추가 화면의 블룸을 화면별 설정으로). 남은 렌더 · 게임 스레드 몫은 비동기와 워커를 최대로 써서 줄인다(사용자 지시 2026-12-31): 갈래 `w-perf5-renderpar`(상태를 기록 전에 확정하고 패스 병렬 기록, `LT-wt/notes/perf-par3/viewrec.md`) · `w-perf5-tickpar`(객체 틱 병렬).
- 테스트 틀 개편 뒤 `Scripts/verify/Verify.json` 의 `_jobMegabytes`(컴파일 작업 하나의 메모리)를 다시 잰다. 개편 1 ~ 7 단계의 첫 실행 · 시간 측정 · push 는 끝났다(dcd9dc9226c).
- 커밋 남긴 일 50 은 확인만 남았다: RenderDoc 을 붙인 무인 시나리오에서 `renderdoc.capture` 가 `.rdc` 를 만드는지 본다(`reports/w-left13.md`).
- 훅 오탐을 고친 뒤(w-toolfail) 하루 기록으로 거절 수 `no-polling-wait` 를 2026-12-30 값(40)과 견준다. 셸로 소스 읽기는 거절이 아니라 알림(`shell-code-reading`)이 되었다.
- 도구 갈래 push 뒤 이어서(사용자 지시 2027-01-02): Linux(WSL Ubuntu-26.04)는 스킬 `linux-verify`, Android 는 에뮬레이터(AVD `sw_api36`, WHPX)에 개발 APK 를 깔아 기동 · 회전 · 터치를 본다(8 절 Android 두 줄의 차례, NDK · platforms/android-37.2 는 `py -3 -m Scripts setup --platform android` 로 받는다)
- Android 모바일 최적화(사용자 지시 2027-01-02, 대조 `LT-wt/notes/mobile-optimization.md`): 상위 10 가운데 1 ~ 8 은 넣었다. 남은 것은 9 셰이더 상대 정밀도(`min16float`, 지금 0 곳) · 10 big.LITTLE(렌더 · 게임 스레드 우선순위와 성능 힌트 ADPF)과 축별 표의 나머지다. 실장치 없이 판단되는 것부터 하고, 수치 측정은 에뮬레이터 값을 성능 근거로 쓰지 않는다. 실기기에서 프레임 간격이 흔들리면 Swappy · `ANativeWindow_setFrameRate` 를 붙인다(`FramePacer.cpp` 의 `shortcut:`)
- 플랫폼별 리소스 설정(사용자 2027-01-02)의 남은 몫: Android 팩은 ASTC · ETC2 만 담고 블록 크기는 쓰임별로 정한다. 데스크톱 · 웹 팩도 대상이 읽는 변형만 담게 하고(`CookTargets.cmake` 의 `shortcut:`, 웹은 6x6 ASTC 를 읽지 못한다), 최대 해상도와 에셋별 재정의를 데이터로 정한다(Unity 플랫폼 override · Unreal 장치 프로필)
- 플랫폼 전용 에셋의 에디터 쪽(w-content-platform b155e4d408a 뒤에 남은 것): 핫 리로드가 고친 전용 파일을 다시 읽게 하고(`AssetHotReloadSubsystem`), 에디터의 에셋 색인 · 옮기기 · 지우기가 전용 파일을 함께 다루게 한다
- 네트워크 상한 설정화(w-net-settings)의 남은 몫: 리슨 호스트 · 부하 봇이 기본값을 쓴다, 길드 활동 응답이 1 MB 프레임에 묶인다, 점검 창 · 공지 · 서버 목록 수가 코드 상수다(LT-wt/notes/net-settings.md)
- 웹 배포본 확인의 남은 몫: 파이프라인 생성이 첫 프레임을 막지 않게 고친 뒤 소프트웨어 WebGPU 로 다시 돌린다. 이어서 preflight 웹 단계(패치로 둠) · dom_input 과 Dawn 시나리오 · 남은 Edge GPU 프로세스의 까닭 · 실제 GPU 확인(사용자 승인 필요). 커밋 전 변경이 03:26 Release 빌드에 섞여 그 뒤 주기 검증 실패는 다시 돌려 확인한다(LT-wt/notes/verify-web-report.md)
- 훅 · 스킬 정리(w-harness)를 합친 뒤 첫 세션 기록에서 잰다: 구현의 opus 비율(기준 69 %) · 구현 담당 첫 요청의 문맥(38,100 토큰, 목표 30,000 아래) · 스킬 목록 길이 · 표시 안 된 말로 돌려보낸 비율(1/3 을 넘으면 알림으로). 단일화 담당을 플러그인 `code-simplifier` 에서 implementer 로 바꿀지는 사용자 결정 뒤(LT-wt/notes/harness-apply.md)
- 이번 세션의 작업자 상한은 16 이다(사용자 지시 2027-01-02, 이 세션에만). NEXT 의 남은 줄을 병렬로 맡긴다.
- 사용자가 자는 동안에도 계속 진행한다(사용자 지시 2027-01-02): 병합 → 단일화 → 묶음 검증 → push → Android 에뮬레이터 확인, 끝난 작업자 자리에는 조사 결과의 다음 묶음을 띄운다. 사용자 승인이 필요한 것은 남긴다.
- 비주얼 노벨 · 2D 애니메이션 설계는 `LT-wt/notes/visual-novel-2d.md`(갈래 10 개와 차례). 사용자 결정 3 건(Live2D · Spine 라이선스와 파일 읽기, 자체 변형 기법의 특허 확인, 성인 타이틀의 법정 나이 확인 수단)은 남긴다.
- 이번 검증 묶음이 push 되고 대기 갈래를 차례로 합칠 때까지 새 작업자를 띄우지 않는다(2027-01-02, 미병합 완료 갈래 20 개 안팎). 다 합치면 이 줄을 지우고 다시 채운다.
- 다음 작업자를 채울 때 맡긴다: 시나리오 없는 기능 7(`LT-wt/notes/scenario-coverage-20270102.md` 묶음 A~D — 에디터 패널, PrefabOverrides 자동화 태그, Notify · Character, AudioDump · XTest 단위 테스트), TAA 남긴 것 4(`notes/reports/w-taa-velocity.md`), 진영 남긴 것 3(`notes/reports/w-catalog-factions-fix.md`), 셰이더 남긴 것 2(`notes/reports/w-shader-small.md`), `LayoutSchemaGenerator.cpp` 의 위치식 `LayoutSchema::Dependency` 1 곳
- 다음 작업자를 채울 때 맡긴다: 파라미터 체계의 남은 직접 쓰기 87/129 곳 · 색 캐시 7 곳 · 콘텐츠 연결(`LT-wt/notes/reports/w-parameter-system-2.md`, P2 25 곳을 바닥 값으로 둘지는 옮기기 전에 정한다), 스포츠 키트 둘째 사람 참가 · 쪽 고르기 화면 · HUD 분리 · 카메라 값 화면 확인(`notes/reports/w-sports-camera.md`)

## 2. 개명 · 구조 정리

- 엔진 쪽의 `Slot` · "슬롯" 을 없앤다(사용자 결정 2027-01-01: 뜻이 전혀 전해지지 않는다). 대상은 `Source/Core` · `Engine` · `Editor` · `Dev` · `Host` 등 게임이 아닌 곳이고, 게임 용어(`Source/Game` 의 장비 칸 같은 것)는 건드리지 않는다. 외부 API 이름(D3D · Vulkan 의 `…Slot`)처럼 못 바꾸는 것은 둔다. 2027-01-01 수: Core 806 줄/53 파일 · Engine 10,313/763 · Editor 1,257/150(Game 5,909/570 은 대상 밖). 뜻마다 새 이름을 정한 표를 먼저 만든다(핸들 표의 자리 · 바인딩 번호 · 서브시스템 자리 · 스레드/작업 자리 등). 게임이 부르는 엔진 API 이름은 바뀌므로 호출하는 쪽만 따라 고친다. 금지 낱말 검사는 엔진 폴더에만 걸고 고친 커밋에서 같이 넣는다. 닿는 파일이 많아 다른 갈래를 모두 합친 뒤에 한다. 새 이름은 상용 엔진이 그 자리에 쓰는 말을 따른다(사용자 결정 2027-01-01, `Cell` 처럼 지어낸 말 금지): 상용 엔진도 `Slot` 이라 부르는 곳(`MaterialSlot` — 언리얼 · 유니티, UI 의 `WidgetLayoutSlot` — 언리얼 UMG `UPanelSlot`)은 남긴다. 핸들 표는 index · handle(`TSparseArray` · Godot `RID`), GPU 바인딩은 binding · register(Vulkan · D3D), 서브시스템은 형식 키(`FSubsystemCollection`), 프레임 · 워커 · 대기열은 index. 게임 용어(`InventorySlot` · `QuickSlot` · `HandSlot`)는 둔다. 이름 목록: `LT-wt/notes/slot-words.md`.
- 에디터 편의 기능을 보강한다(사용자 지시 2026-12-31): 상용 엔진(언리얼 · 유니티 · Godot)의 편집 흐름과 견줘 빠진 것 · 불편한 것을 가운데 자주 하는 일부터 고친다(표: `reports/editor-usability.md`). 패널마다 따로 짜지 않고 공용 위젯 · 공용 동작 한 곳에 넣어 모든 패널에 함께 붙는다(EditorUI). 범위 · 모양 · 색 · 방향 · 곡선 같은 값은 화면에서 보고 끌어 고친다(사용자 지시 2026-12-31, 데칼은 예 — 조명 · 트리거 · 소리 거리 · AI 시야 · 폭발 반경 · 스폰 영역 등 전부): 속성 선언에 종류를 한 번 적으면 뷰포트 손잡이 · 미리보기 선 · 색 고르기 · 곡선 편집이 자동으로 붙게 하고(기존 `EditorViewportGizmo` · `EditorViewportVisualizer` 를 넓힌다, 컴포넌트마다 따로 그리지 않는다), 단위와 범위를 함께 보인다. 종류를 안 적은 공간 · 색 속성은 테스트가 지게 한다.
  - 모드 · 단축키 · 툴팁(사용자 지시 2026-12-31): 에디터 모드마다 그에 맞는 단축키를 두고, 지금 모드 · 패널에서 쓰는 단축키 표를 화면에서 바로 본다. 메뉴 · 버튼 · 속성 칸 · 도구에 마우스를 올리면 설명과 단축키가 뜬다. 설명 · 단축키는 명령(속성) 선언 한 곳에서 나오고, 설명이 없는 명령 · 속성은 테스트가 지게 한다. 지금 있는 것: 패널별 단축키 층(`EditorShortcutMap`)과 단축키 바꾸기 창(`ShortcutsPanel`, 입력 액션이 있는 명령만 나온다).
  - 기능 보강과 에디터 구조 개편을 함께 한다(사용자 지시 2026-12-31: 항목이 늘어 구조 개편이 필요하다). 먼저 조사(`reports/editor-restructure-plan.md`)에서 모드 · 도구 · 패널 · 명령의 소유와 폴더 구성을 정하고, 기능 갈래는 그 새 자리에 넣는다.
  - 차례(`reports/editor-restructure-plan.md`: 패널 85 · 명령 93 가운데 빈 툴팁 50 · 입력 액션 72 모두 설명 칸 없음 · 모드 형식 0). 차례대로(병행하지 않는다): S1 명령 · 입력을 코드 등록 한 줄로(이름 · 설명 · 기본 키 · 모드, "단축키 · 도움말" 기능을 함께) → S2 패널 등록 → S3 모드 형식과 모드별 단축키 · 표 → 기능 → S4 폴더. 정한 것: 기본값은 코드 선언이 정본이고 사용자가 바꾼 키 · 배치만 데이터로 저장한다(언리얼 `FUICommandInfo` + ini). S1 커밋에서 EditorUI.md 의 표시 값 규칙을 함께 고친다.
  - 차례(조사 `reports/editor-usability.md`, 있음 12 · 모자람 13 · 없음 3): 단축키 · 도움말 보기(액션 72 중 21 만 보인다) → 문제 목록에서 그 자리로 가기(9 곳 따로 구현) → 콘텐츠 브라우저 다중 선택 → 뷰포트 → 실행 중 바꾼 값 남기기 → 행 조작 · 손으로 만든 입력 칸 공용화. 씬 잘라내기도 넣는다.

- Dev 쪽을 단일화로 개편하고 기능을 보강한다(사용자 지시 2026-12-31): 같은 일을 하는 등록 · 명령 · 감시 값 · 도구 창구를 정본 하나로 모으고, 상용 엔진의 개발 기능(콘솔 · 통계 · 시간표 · 캡처 · 치트)과 견줘 빠진 것을 더한다. 조사는 `reports/dev-restructure-plan.md` 다. 사용 편의를 함께 올린다(사용자 지시 2026-12-31): 이름을 외우지 않고 찾아 쓰고, 결과가 화면에 바로 보이며, 값 · 배치는 보면서 고친다(WYSIWYG). 선언 하나에서 패널 위젯 · 콘솔 명령 · 검색 목록이 함께 나오게 하고(더할 때 고치는 곳 1), 실행 중 바꾼 값은 저장하거나 되돌릴 수 있게 한다. 화면이 없는 서버 · 자동화를 위해 글 명령은 남긴다. 게임이 도는 중의 상태 추적을 넣는다(사용자 지시 2026-12-31): 고른 오브젝트의 지금 상태(액션 · AI · 애니메이션 섞임 — 섞이는 클립과 가중치, 상체 · 하체 층)와 변경 이력(머티리얼 파라미터 등 — 프레임, 대상, 이전 → 새 값, 바꾼 곳)을 보고, 지난 프레임으로 되감아 본다. 이력 기록 · 표시 틀은 하나로 두고 계통은 기록만 보낸다. 켰을 때만 기록하고 배포에는 남지 않는다. 기존 `AnimationRewindRecorder` · 감시 값 등록부를 넓혀 쓰는 것을 먼저 본다. Dev 기능은 프로그래머 · 기획자 · 아티스트 · 애니메이터 · 사운드 · QA 모두를 대상으로 하고, 직군마다 필요한 보기를 빠짐없이 둔다. 그 가운데 하나로 흐름도도 더한다(사용자 지시 2026-12-31 — 프로그래머만의 기능이 아니다): 렌더 패스와 첨부, 틱 · 작업 순서와 의존, 이벤트 · 구독이 가는 길, 상태 기계 · 행동 트리 · 애니메이션 그래프의 지금 위치를 실행 중 등록 정보에서 자동으로 그리고(손으로 그린 그림은 낡는다), 노드를 누르면 값 · 걸린 시간 · 정의한 자리로 간다. 기존 그래프 패널(`EditorGraphDocumentPanel`)의 그리기 틀을 함께 쓴다. 렌더 디버그를 보강한다(사용자 지시 2026-12-31): 보기 모드 22 개(`RenderViewMode`)에 없는 것(발광 · 머티리얼 AO · 월드 위치 · 스텐실 · 셰이더 복잡도 · 텍셀 밀도), G버퍼 여러 칸을 한 화면에 나눠 보기, 커서 아래 픽셀 값 읽기, 패스별 중간 텍스처 보기, 두 모드 좌우 비교, Debug Draw 의 분류별 켜고 끄기 · 깊이 가림 · 지속 시간 · 글자를 본다. 모드 하나를 더할 때 고치는 곳은 1 로 유지한다. 키트 71(장르 42 · 기능 29)와 공통 · 엔진 기능 모두에 누락 없이 넣는다(사용자 지시 2026-12-31, 대조표 `reports/dev-coverage.md`): 상태 제공 등록이 없는 키트 · 상태 컴포넌트는 테스트가 지게 해 새로 더할 때 빠지지 않게 한다. 볼 상태가 없는 것은 까닭을 선언한다.
  - 차례(조사 `reports/dev-restructure-plan.md`): (1) ~ (5) 는 끝났다(`object.set` · `scene.open` · `prefab.spawn` · `cheat.noclip` · `screen.message` · `log.level`). 개발 명령이 에디터 빠른 검색 창에 없고(`EditorSearchItem.cpp`), 콘솔 자동완성 · `help` 는 앞글자로만 찾는다(`noclip` 으로 `cheat.noclip` 이 안 나온다). (6) 테스트 틀 개편 뒤 `exec` 문법을 이름 있는 명령으로 합친다(시나리오 59 파일) (7) 대상당 `*DevCommands` · `*Watches` · `*DevEntries` 78 파일을 짝 파일로 합친다. 그 뒤 크래시 보고에 버그 보고 폴더 묶기 · 게임 클라이언트 원격 콘솔(Android · 웹 때).
  - 상태 추적 차례(대조 `reports/dev-coverage.md`): (1) · (2) 는 끝났다(층별 클립 · 가중치 · 섞임, `CustomSave` 칸의 값 보기 — `4621afd9613`). (3) 방문자 · 이력("누가 · 이전 → 이후") · 패널을 하나씩 만든다(키트 코드 0) (4) `MaterialParameterCollection::setValue` 를 변경 추적에 잇는다 (5) 동작 · 블랙보드 이력 (6) 감시 · 명령이 0 인 키트 17 개.
- code-simplifier 의 남은 몫. 연관된 것끼리 나눈 열셋 묶음은 끝나 합쳤다. 새 헤더 · 파일 분리는 하지 않는다. 다시 보지 않는 것과 두기로 한 까닭 · 묶음마다 덮은 범위는 `git log -S'덮은 묶음' -- docs/NEXT.md` 와 묶음의 병합 커밋에서 찾는다.
  - 렌더 데이터 · 셰이더에 남은 같은 묶음(`reports/w-simplpass.md` 남긴 것 1 ~ 4): (1) `forward_pipeline.xml` 과 `deferred_pipeline.xml` 에 같은 패스가 아직 있다(109 · 74 · 51 · 50 줄: 블룸 피라미드, 피사계 심도 ~ 모션 블러, 사본 · 왜곡, 볼륨 안개 근처). 공통 뼈대를 `scene_view.pipelinebase.xml` 에 두고 고유 패스를 `_before` 로 끼우면 고치는 곳이 1 이 된다. 먼저 장면 색 첨부 이름 `LitColor` · `SceneColor` 를 하나로 해야 하고, `LitColor` 는 C++ 5 파일과 셰이더가 안다. 골든을 돌릴 수 있는 갈래에서 한다. (2) 반투명 누적 · 합성 패스 29 줄이 `forward_order_independent_pipeline.xml` 과 `deferred_pipeline_order_independent.xml` 에 있다(부모가 하나뿐이고 renderfeature 는 뷰 패스를 싣지 않는다 — 실을 수 있게 하면 모인다). (3) `lighting.hlsli` 와 `shading_model.hlsli` 의 `SurfaceBRDF` 선언 · 초기화 27 줄. (4) 빛 커서 고리(`hair_shading.hlsli` · `toon.hlsl`) · 에뮬 바인딩 `switch`(`binding_texture.hlsli`) · 머티리얼 칸 구조체 · DBuffer 첨부 3 줄의 반복. (3) · (4)는 셰이더마다 몸통이나 칸 순서가 달라 모을 수 있는지부터 본다.
  - 열셋 묶음이 줄 단위로 보지 않은 곳을 같은 기준(단일화 / 공통화 · 과설계 · 과분할 · 이름 · 컨벤션 · 헤더와 cpp 합치기 · 어긋난 주석)으로 본다:
    - 에셋 참조가 걸리는 `Source` 829 파일의 주석 · 과설계: 대부분을 아직 전문으로 읽지 않았다(읽은 27 개와 세는 스크립트는 `reports/w-simplwatch.md`). `Engine/Data` 에서는 `AssetIO` 와 `Asset/Cook` · `Asset/Image` 가 남았다.
- 핸들 값 형식 전환의 남은 (7): 정리하고 오브젝트 읽기 · 쓰기 벤치를 잰다(핸들 처리기 찾기가 이름으로 바뀌었다). `TagID` 와 정체 표 두 줄은 2 차로 한다(`b6f64b27ed5`).
- `Engine/World/Object` 개편의 (7) 폴더 이동을 한다(사용자 결정 2026-12-30, `reports/plan-object.md`): 폴더 세 단을 두 단으로 줄인다. 다른 갈래가 거의 없을 때 한 번에 하고 핸들 이동과 함께 한다. 저장 · 네트워크 바이트는 바꾸지 않고, 틱 · 조회 벤치는 시작 전 값보다 느려지지 않는다. 이동 대상은 다시 센다(`#include "Engine/World/Object/` 를 가진 파일 1,914 은 옮기지 않는 헤더도 든 수다).
- Engine · Game · Editor 구조 개편의 남은 몫을 한다(사용자 지시 2026-12-30: 파일 정리가 아니라 책임 · 소유 · 형식 관계 · 불필요한 층 · 폴더 구성 개편): Game 2 차(Hub 폴더를 게임 폴더 꼴로), Editor E16 폴더 구성, Engine 의 남은 폴더 이동(`Data/Reflection` · `Serialization/Pack` 상위 합치기, `Renderer/Frame` 은 0 절의 줄).
- 리플렉션 구조 개편의 남은 (0) 기준값과 (7) 을 한다(사용자 결정 2026-12-30, `reports/plan-reflection.md`). (0) 에서 잰 값보다 느려지지 않아야 한다.
  - (0) 직렬화와 상태 해시의 기준값을 잰다(등록 시간은 앱 시작 때 1,268 타입 76 ms, `a0a32f7ba33` Release).
  - (7) `Foundation/Reflection` 의 다섯 폴더(선언 매크로 · 서술자와 정보 · 등록 · 값 · 도구) 나누기를 Object 폴더 이동과 한 번에 한다.
- 리플렉션 파서를 지금보다 2 배 빠르게 한다(사용자 지시 2026-12-30, 계획: `reports/plan-parserperf.md`). ①~④ 뒤 조용한 기계에서 5 회씩 잰 최솟값은 전체 생성 44.8 초 → 22.8 초(1.96 배), GameFramework 헤더 하나 9.7 초 → 4.7 초(2.06 배)다. 생성물은 같다. 판정은 전체 생성과 헤더 수정 둘 다이고(중앙값 23.3 초 > 기준 22.9 초) 전체 생성이 모자라므로, 승인된 기준대로 리플렉션 구조 개편 뒤에 ⑤ 를 한다.
  - ⑤ 큰 타깃의 `.cpp` 가 헤더 AST PCH 를 쓴다. 남은 시간은 거의 Engine 단계(20.8 초)에 있다(`fee50533cb7` 전의 값이라 ⑤ 앞에 다시 잰다).
- 런타임 클래스에 남은 개발 명령 · 테스트 전용 공개 함수 44 개를 정한다(`LT-wt/notes/perf8/devonly-rest.md` 남긴 것): 개발 명령과 테스트가 함께 부르는 상황 만들기 22, 규칙의 비공개 함수를 부르는 개발 명령 10, 개발 명령 · 감시 값 전용 12(옮길 개발 모듈이 없는 것은 `module.json` 을 새로 만든다).
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- `build/LocalState` · `build/DerivedData` 와 옛 팩을 지우고 다시 쿠킹한다(`Ninja-Release-ASan` 은 다시 configure 하면 지워진다).

## 3. 게임

- 월드 전환(`<Transition>`) 남은 일 넷(보고 `LT-wt/notes/game/cat-e.md`): 와이프 골든(전환 포탈을 놓은 씬 · 시나리오부터), 원격 플레이어의 클라이언트 화면에 전환 연출, 다른 팩 월드로 가는 시퀀스 이름을 쿠킹이 검사, 한 카메라를 한 프레임에 두 번 수집하면(에디터 미리보기) 볼륨 블렌드가 바로 끝나는 결함.
- 캐릭터 카탈로그와 관계를 만든다(사용자 지적 2027-01-01): 캐릭터 한 줄에 몸 · 능력치 · 소속 · 역할(펫 · 동료 · 상인 …)을 두고, 소속끼리의 태도(적 · 아군 · 중립 · 연합)와 캐릭터 사이의 관계(친구 · 연인 · 호감도, 실행 중 바뀜), 길드 · 상인 그룹, 스폰 지역을 데이터와 에디터에서 설정한다. 디버깅용 설정(무한 체력 등)은 Dev 에만 둔다. 있는 것(`TeamAttitude` · `SpawnTable` · `CompanionAIControllerComponent` · `NPCGuild` · `MonsterCatalog`)을 넓히고 같은 사실을 두 곳에 적지 않는다. 주인공(조종 대상) 지정, 크기(고정 · 범위에서 무작위), 장비(고정 · 무작위 입히기, 입힐 수 있는 것)도 설정한다. 무작위로 정한 값은 그 개체의 것으로 남아 펫으로 잡은 뒤에도 바뀌지 않고 저장 · 복제된다(사용자 지시 2027-01-01). 설계(`LT-wt/notes/game/charactercatalog.md`)를 먼저 낸다.
- 장르마다 필요한 카탈로그를 설계한다(사용자 지시 2027-01-01): 장르 키트 48 와 기능 키트를 같은 장르의 실제 게임이 데이터로 갖는 항목과 견줘, 지금 카탈로그로 구성할 수 있는 것 · 모자란 것을 표로 내고(`LT-wt/notes/game/catalog-*.md`), 장르 공통 카탈로그와 장르 전용을 갈라 한 설계로 모은 뒤 구현한다. 캐릭터 카탈로그는 그 가운데 하나다. 설계에는 표 사이의 연결도 담는다(사용자 지시 2027-01-01): 장비 · 캐릭터의 렌더 옵션 · 재질 · 장비칸 · 장비 조합 · 파괴(불가 · debris · 절단)와, 퀘스트 · 시퀀서 · 지역 스폰 · 그룹 · 대화 · NPC 일정이 서로 엮이는 방식(참조 방향, 같은 NPC 를 여럿이 부를 때의 우선순위, 빠진 참조를 로드에서 오류로, 쓰는 곳 보기). 동작의 프레임 이벤트(사용자 지시 2027-01-01): 순간 · 구간 이벤트, 조건 분기, 효과의 수명(동작 끝 · 시간 · 다른 동작이 끔 · 주인 소멸), 기믹 · 상호작용 · AI 가 같은 어휘를 쓰는 방식을 설계에 담는다(기존 `AnimationNotifyCatalog` · 시퀀스 · VFX · 상호작용 표를 먼저 쓴다). 버프(지속 · 중첩 · 수치 변경 · 태그) · 스킬(비용 · 재사용 시간 · 조건 · 동작 · 효과) · 표면마다의 데칼 · 발자국(찍을지, 깊이) · 소리 · 입자(표면 × 동작 × 캐릭터)도 같은 방식으로 잇는다(사용자 지시 2027-01-01). 조건에 따른 시퀀서 재생, 퀘스트 상태에 따라 달라지는 UI, 보상 지급도 같은 조건 · 행동 어휘로 잇는다(사용자 지시 2027-01-01). 연결의 뼈대는 상태 값(`GameFlags` 계열) · 조건 · 행동이고, 표끼리는 서로를 직접 부르지 않는다. 장비 착용 때의 본 보정(하이힐 · 인라인스케이트 · 본 변형: 본 오프셋 · 지면 높이 · 충돌 높이 · IK · 걷기 동작 바꾸기)은 장비가 스켈레톤 계열마다 갖고, 캐릭터는 자기 스켈레톤 계열을 적는다. 보정이 없는 계열은 착용 불가로 하거나 로드에서 오류로 한다(사용자 지시 2027-01-01). 사용자가 떠올리지 못한 장르 내용도 상업적으로 성공한 게임의 자료에서 찾아 키트에 이어 설계한다(사용자 지시 2027-01-01, `LT-wt/notes/game/catalog-research.md`). 이펙트는 이름 하나가 여러 연출을 내는 묶음 데이터다(사용자 지시 2027-01-01): 새 `EffectGroup` 형식을 따로 두지 않고 `AbilityCueDef` 를 항목 목록(VFX · 프리팹 · 소리 · 카메라 흔들림 · 데칼 · 빛 · 후처리 · 진동 · 히트 스톱 · 다른 큐)으로 넓힌다. 항목마다 지연 · 소켓 · 붙임 · 수명 · 조건 · 확률 · 표면 · 품질 등급을 갖고, 끄면 묶음 전체가 꺼지며, 큐끼리의 순환은 쿠킹 오류다. 지금의 한 칸짜리 XML 은 목록으로 옮긴다. 설계에 앞서 언리얼 · 유니티의 데이터 연결 방식과 사용자가 레퍼런스로 준 게임들의 방식을 조사한다(사용자 지시 2027-01-01, `LT-wt/notes/game/catalog-reference.md`). 오픈소스 게임(FreeSO 등)의 데이터 구조도 보고 좋은 것은 적용한다(사용자 지시 2027-01-01, `catalog-opensource.md`. 구조만 참고하고 코드 · 데이터는 복사하지 않는다).

- 스포츠 키트 다섯(야구 · 농구 · 축구 · 골프 · 낚시, 허브 입구 68~72)의 남은 일: 종목마다 시나리오(이기는 판 · 지는 판)의 시간과 `GameMode.StepPeakMs` 1.0 ms 이하를 잰다 · 선수와 클럽의 모델 · 모션 · 공을 따라가는 카메라 · 골프 땅을 메시로 · 온라인 대전과 한 화면 2 인. 설계는 `LT-wt/notes/game/sports.md`. 허브 등록 뒤 볼 것(`LT-wt/notes/sportshub.md`): `hub_portals` 의 시한이 입구 넷이 늘어도 넉넉한지 · `hub_moving_floor` 골든에 북쪽 입구가 드는지.
- 씬의 수명 · 배치 · 불러오기를 데이터로 정한다(사용자 지시 2027-01-01. 곳마다 한 줄 · 상태 수명은 `2c659af1145` 에서 넣었다): 갈 수 있는 곳마다 한 줄(씬 · 여는 방식: 전환 · 덧붙임 · 스트리밍 · 데이터 레이어 / 상태 수명: 저장 · 접속 · 판(run) · 즉시 버림 / 함께 쓰는 단위: 혼자 · 파티 사본 · 서버 공용 / 되돌리는 때: 없음 · 게임 날짜 · 다시 들어감 / 입구 이름 · 데려가는 것 · 나올 자리 · 미리 읽을 이웃 · 전환 화면 · 들어갈 조건)을 `*.worlds.xml` 하나에 둔다. 퀘스트 · 대화 · 스폰 · 미니게임 진입은 그 id 를 `CatalogKey` 로 가리키고, 없는 씬 · 입구는 쿠킹 오류다. 지금 있는 것(`SceneSubLevelSubsystem` 의 상태 떠 두기 · 데이터 레이어 · 스트리밍 셀 · `SpawnLifetime` · 플래그 수명)을 먼저 쓴다. 게임마다 다른 값은 데이터다. 위 카탈로그 설계에 함께 넣는다. 씬 이동 · 카메라 · 시퀀서도 데이터로 잇는다(사용자 지시 2027-01-01): 전환 한 줄에 나가기(시퀀스 · 카메라 프리셋 · 페이드) → 읽기(로딩 화면 / 끊김 없음) → 도착(입구 · 카메라 프리셋과 블렌드 · 시퀀스 · 조건 · 한 번만)을 적고, 건너뛰면 끝 상태를 적용하며, 읽기 전에 시퀀스가 쓰는 에셋을 미리 읽는다. 있는 `CameraDirector` · `CameraPresetCatalog` · `SequenceAsset`(`SequenceFinishPolicy`) · `LoadingScreenSubsystem` 을 쓴다. 포탈 · 화면 전환 효과 · 후처리 · 끊김 없는 전환도 같은 줄에 엮는다(사용자 지시 2027-01-01): 포탈은 전환 id 만 가리키고(조건 · 양방향 · 들어갈 때의 속도와 방향 유지 · 너머가 보이는 포탈 여부), 전환 효과(페이드 · 와이프)와 지역 · 전환의 후처리 프로필(블렌드 시간)을 데이터로 적으며, 끊김 없는 전환은 미리 읽기 거리 · 내리는 시점 · 음악과 카메라의 이어짐을 적는다. 있는 `TeleportTriggerComponent` · `MinigamePortalSpawnerComponent` · `ScreenTransitionSubsystem` · `PostProcessVolumeComponent` · `SceneTransitionSettings` 를 먼저 쓴다. 여럿이 하는 게임을 기준으로 엮는다(사용자 지시 2027-01-01): 접속 · 접속 종료 연출(보는 범위: 본인 · 파티 · 주변 · 없음, 늦게 들어온 사람에게는 한 번짜리 연출을 되풀이하지 않고 상태만), 종료 뒤 남는 시간 · 재접속 유예 · 자리를 잃었을 때의 대체 자리, 날씨 · 시각 · NPC 일정 · AI 는 서버가 갖고, 기믹 · 플래그는 범위(개인 · 파티 · 월드)를 선언한다(`FlagRegistry` 에는 지금 수명만 있고 범위가 없다). 있는 `ScheduleCatalog` · `WeatherCatalog` · 회로 · 큐를 먼저 쓴다. 시점 전환을 자유롭게 한다(사용자 지시 2027-01-01): 새 프리셋 형식을 만들지 않고 `CameraPresetCatalog`(방식 9 · 블렌드 표 · 상황 전환)를 넓힌다. 더할 것은 스프링(강성 · 감쇠비, 위치 · 회전 · 암 당김과 복귀를 따로 — 지금 `CameraDampingDef` 는 시간 상수 둘), 곳 · 전환 · 캐릭터 · 탈것이 프리셋을 가리키는 칸과 고를 수 있는 시점 목록(경기 규칙이 제한), 캐릭터 크기에 따른 오프셋 배율이다. 상황에 따라 갈리는 동작을 데이터로 잇는다(사용자 지시 2027-01-01, 예: 차 옆에서 때리면 차체에 머리를 박는다): 입력 하나에 대해 상대 · 주변 지형지물의 접점과 표면 태그 · 장비 태그 · 자세 · 방향 · 상태를 조건으로 가장 맞는 변형(짝 애니메이션 · 자리 맞춤 · 효과 · 피해 · UI 안내)을 우선순위로 고르고, 장비가 바뀌면 동작 모음과 교체 동작이 따라 바뀐다. 있는 `InteractionCatalog`(짝 애니메이션 · 스마트 오브젝트) · `Equipment` · 입력 맵 상황 · `MotionWarp` 알림을 넓힌다.
- 오픈소스 조사에서 채택한 구조를 넣는다(사용자 지시 2027-01-01, `LT-wt/notes/game/catalog-opensource.md`): 틀 전용 항목 · 사물 광고형 자율 행동 · 플래그 짝 검사 · 비슷한 이름 제안은 넣었다. 남은 것은 참고 게임 조사의 적용 차례는 `catalog-reference.md` 다. 상업적으로 성공한 명작 게임의 자료도 더 찾아 설계에 잇는다(사용자 지시 2027-01-01, `catalog-goat.md`). 캐릭터 정의는 공통 캐릭터 카탈로그에 두고 키트 정의가 `CatalogKey` 로 가리킨다(상속하지 않는다).
- 카탈로그 · 씬 · 전환 · 상황 동작 · 멀티플레이는 종합 설계(`LT-wt/notes/game/catalog-plan.md`)의 갈래와 차례로 넣는다: (D · E · F1 · A · B · C · H2 · H4 · J 는 넣었다) F2 · G · H3 → I → K(키트 옮기기). 결정은 그 5 절의 권고값으로 한다. H3 은 병합 전에 독립 검토를 받는다. 함께 고칠 결함 후보: AsymmetricHorror 몸부림 단계(`AsymmetricHorrorMatch.cpp:121` 과 데이터 `stages="2"`), HideSeek `_maxCloneCount` 상한(`w-silent-caps` 가 고쳤는지 병합 뒤 확인). 넣은 갈래의 남은 일: 가방 · 지갑 · 일지 · 평판의 복제와 보관 중인 지급을 보이는 UI(`cat-j.md`) · 데이터 조건으로 켜고 끄는 UI · 켜진 데이터 레이어의 복제(지금은 넷 세션에서 거절, `worlds-table-fix.md`) · 새 알림 속성을 쓰는 콘텐츠(`cat-a.md`) · 체력을 월드 이동에 데려가기.
- 명작 게임에서 채택한 것을 넣는다(`LT-wt/notes/game/catalog-goat.md`): 상황 대사의 조건 · 되쓰기 → 전리품 줄의 조건 → 공격 차례표 → 동행 자리 고르기(캐릭터 카탈로그 뒤) → 플레이 버릇 적응(특허 법무 확인 뒤, 사용자에게 묻는다). 소환 전투의 닌텐도 특허(US12403397B2)도 법무 확인 거리다.
- 병합 뒤 `hub_portals` 로 허브 복귀 시간을 재고, 남으면 문서 내용 짓기 · 등록까지 건너뛴다. `hub.scenario.xml` 에 복귀 한 번의 게임 모드 시작 수 단언(`WesternGameMode.Opened` 1 줄)을 넣는다. 단언은 갈래 `w-mainwork` 의 커밋 `dc259ddacaa` 에 적어 두었고 한 번도 돌리지 않았다.
- 처음 보는 셰이더를 쓰는 맵의 첫 진입 시간을 단독 실행으로 잰다(`Automation.Timeline` 에 느린 프레임의 상위 구간을 싣고, 로딩 화면이 PSO 준비를 기다리게 할지 정한다).
- 미니게임 열하나(지하 등불 · 종루 · 철갑 전선 · 골짜기 · 가라앉은 사원 · 가면 릴레이 · 별길 순례 · 마지막 야영지 · 고철 원정 · 달빛 결투 · 항구 심부름꾼)에 전용 모델 · 그림을 넣는다(메인 폴더의 임포트 작업. 음악은 이었다).
- 사격장 보스에 전용 몸(모델)을 준다(전용 공격은 끝났다. 메인 폴더에서 임포트한다 — 미니게임 전용 모델 줄과 함께).
- 쓰는 곳이 생기면 하는 게임 기능: 방 규칙 값의 클라이언트 복제(클라이언트에 읽는 곳이 없다) · 쥔 물건을 남에게 보이기(복제되는 씬에 집을 것이 없다) · 세력 영역과 여러 지점 순찰의 런타임 부품(쓰는 게임이 없다).
- 승 · 패 시나리오의 남은 판을 채운다: survivalhorde 의 이기는 판(이름 없이 산 감염체를 고르는 수단 먼저) · 넷 매치 셋(`testbed/net_pair/match_floor_*` · `raid_*` · `world_boss_schedule`)의 지는 판. 넷 매치는 서버 둘 · 클라이언트 둘을 실제로 돌려 되살아나는 자리 · 사선 · 시간을 본 뒤 쓴다(`reports/w-coverage.md`).
- 고철 원정: 시나리오 시간을 재고 `LoadBudgets.json` 줄을 채운다.
- 거점 창고: `EstateStock` · `EstateShipment` 키에 품질을 더한다(수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때).
- 임무가 만든 것의 치움 목록을 하나로 모은다(둘째 임무형 미니게임이 생길 때).
- 무료 상용 모델 · 텍스처 · UI 그림을 더 넣는다(소리는 들였다. 메인 폴더에서 임포트한다. 받아 둔 원본과 손으로 받을 목록은 `reports/assets2.md` 남긴 것 1 ~ 3).
- DLC: 스토어 SDK 의 소유 조회를 붙인다.

## 5. 렌더 · 검증 · 도구

- 비동기 컴퓨트 포크 · 조인 비용(147 ~ 335 us/프레임)을 줄인다 — `-gv_asyncCompute=0/1` 을 맞대어 재고, 일이 작은 프레임은 그래픽스 큐에서 돌리는지 본다.
- 전체 검증을 빌드 시간을 빼고 20 분 안으로 줄인다(사용자 결정 2026-12-29, 어림은 `reports/testspeed2.md` 1 절):
  - 가장 긴 줄 `Scenario.hub.onebackend` 를 나눈다. 이번 큰 묶음(847 커밋, 2026-12-31)은 빌드를 빼고 약 24 분이었다: changed 1 분 15 초 · cpu 38 초 · gpu-release 22 분 24 초(실패 4 건이 있던 실행), 그 가운데 이 줄이 13 분 25 초, `Scenario.hub` 11 분 6 초, `Scenario.hub.shooter3d` 8 분 32 초.
  - 게임 인스턴스가 설 때마다 다시 하는 일의 시간을 다시 잰다: `localizationAndInputMap` · `audioAndCharacterData`(`556e3705f41` 에서 언어 두 번 바꾸기 · 피팅 표 다시 읽기 · 오디오 정의 사본을 없앴다).
  - 내비메시 마련을 워커로 옮긴(`a3877eafb25`) 효과를 잰다: `editor.load.net_simulation` 을 두 번 돌려 두 번째의 `GT.Navigation.createNavMesh` 로 본다. 구운 타일은 디스크 캐시(`DerivedDataCache`)에 남는다.
  - 혼자 도는 항목(`RUN_SERIAL`)의 남은 4 곳을 줄인다: `close_window`(전경 · 커서) · `play_reload`(빌드 트리의 모듈을 다시 짓는다) · `device_lost` · `device_recreate`(`RemoveDevice` 가 다른 프로세스에 닿지 않는다는 근거를 공식 문서에서 찾지 못했다).
- 시나리오 실행 시간을 줄인다(`EditorWaitStable` · `WaitUntil` · OpenGL 시작 멈춤 · 작은 시나리오 모으기). 긴 시나리오의 규칙 단언은 단위 테스트로 내렸으니(개편 T7) 병합 검증에서 시나리오별 시간을 다시 재고 긴 것부터 한다.
- `character_surface` 시나리오가 `gv_timeScale` 배속을 직접 거는 것을 옮긴다(골든 `rain` · `snow` 를 다시 기록한다. 다른 시나리오는 시간을 세우는 데만 쓴다).
- OpenGL 시작 멈춤의 원인을 멈춘 자식의 스택으로 가린다(프로그램 읽기 · 재컴파일 안내는 아니다).
- 1 배속과 8 배속의 판정을 대조한다.
- 테스트 틀 · 시나리오 개편의 남은 몫: 흔들리는 시나리오를 없앤다(빠지는 단언 0).
- 기능 목록과 대조해 모든 기능에 결과를 단언하는 시나리오(화면 없는 층은 단위 테스트)를 만들고, 없는 기능은 구현한다.
- 부하 테스트: 누수 한도 실측, 애니메이션 LOD 끄고 다시 재기, 미루는 길 시나리오.
- 빈 캐시 셰이더 굽기 시간을 줄인다(다음 후보: 리플렉션용 레이아웃 변형을 조명 없이 컴파일 — appearance_lit DX11 픽셀 시간의 18 %. 리플렉션 결과가 같은지 실행으로 본다).
- VSCode 확장(`Tools/vscode-extension`)의 셰이더 진단: 변형을 켠 상태의 오진 수를 잰다(서버 확장에 변형을 켜는 명령이 없다 — `d83bed918d9` 본문의 남은 것).
- CMake 구성 시간을 재고 줄인다: `cmake --preset Ninja-Release` 다섯 번과 `--profiling-format=google-trace` 로 소스마다 도는 고리 10 곳 · `Generating done` 을 잰다.
- 예산 50 ms 를 넘는 린트 규칙의 남은 몫을 줄인다(`reports/w-lintfast.md`, 값은 C++ 세 파일 커밋의 최솟값 ~ 중앙값이고 부하가 덜할 때다): `cpp-style` 104 ~ 139 ms(파일마다의 inspect 약 25 ms · include 그래프의 기억된 JSON 약 800 KB · 전방 선언 요약 덩어리 4.7 MB), `layers` 59 ~ 87 ms(첫 규칙이 내는 판 해시 13 ~ 24 ms · 색인 셋), `folder-layout` 84 ~ 123 ms(부하가 있을 때 잰 값, `file_rules.py` 의 `_find_single_folder_problems` · `_find_test_place_problems`). 조용한 기계에서 `ab.py` 로 다시 재어 `naming-words` · `feature-refs` 가 50 ms 아래인지도 본다.
- codegraph 인덱스 반영 시간을 잰다.
- 구간 기록의 남은 것을 채운다(`reports/w-framestats.md`): 구간 전체의 스코프 요약 · 창 전체 보고의 가장 긴 다섯 프레임의 스코프 표 · 구간이 많은 시나리오의 JSON 할당(`toJSON` 의 reserve).
- 여러 GPU 프로세스가 겹칠 때 RHI 종료가 길어지는 원인을 가려 고친다(`reports/w-netexit.md`): 주기 검증의 `net_conditions` 에서 DX12 클라이언트의 RHI 종료가 약 13 초 걸려 15 초 시한에 강제로 끝났다(`NetPlay.DidNotExitWithin`). 같은 때 DX12 에디터 20.8 초 · GL 에디터 54.2 초였고, 겹치지 않으면 0.25 ~ 0.75 초다. 다시 지면 경고의 `last line` 과 자식 로그의 `Shutdown.PhaseEnded`(주인 `RHI <백엔드>`) 시각 차이로 단계(`gpuIdle` · `releases` · `resources` 등)를 고른다. 시한은 늘리지 않는다.
- 보류(사용자 2027-01-02): FSR(MIT) 업스케일러를 `graphics.upscaler` 의 선택지로 더한다. DLSS · XeSS 를 붙일 수 있는 교체 인터페이스로 만든다. 다시 지시받기 전에는 하지 않는다

## 0. 1 ms 측정(전후 값을 커밋에 적는다)

사용자가 2026-12-31 에 성능 최적화를 시작했다.

- 에디터도 게임과 같은 기준으로 고친다(사용자 지시 2026-12-31): 에디터에서만 나는 끊김 · 느린 구간을 뒤로 미루지 않는다.

- 비교 기준(2026-12-31 에 만들었다): `b3759c926be` 의 엔진 코드를 같은 기계 · Release · Windows · DX12 로 세 번 잰 값(원본 `D:/Projects/Personal/LT-wt/notes/perf-baseline-b3759c926be`, 33 ms 넘는 끊김이 세 번 모두 난 항목 12 개, 프레임 평균의 회차 간 폭은 90 % 가 10 % 안). 지금 `LoadBudgets.json` 은 초과 119 건이 있어 기준으로 쓰지 않는다. 목표선은 권장 사양(high) 60 프레임 · 최소 사양(low) 30 프레임 · 33.3 ms 넘는 끊김 0 이고, 고칠 차례는 구간 하나의 1 ms 가 아니라 합으로 정한다(사용자 지적 2026-12-31): 스레드(`GT` · `RT` · `GPU` · `Job`)마다 프레임 시간을 계통별로 묶어 합이 큰 것부터 보고, 묶음의 합이 1 ms 를 넘으면 구간 하나하나가 작아도 대상이다. 보고에 없는 자기 시간(부모에서 자식을 뺀 값)과 어느 구간에도 안 든 나머지를 먼저 더한다. 병렬 작업의 합은 프레임 시간이 아니므로 가장 긴 줄기를 따로 본다. 비용을 줄이는 것과 함께 빈 시간을 쓰는 것도 본다(사용자 지적 2026-12-31): 프레임 시간표에서 게임 · 렌더 스레드의 대기, 워커의 노는 구간, GPU 의 빈 구간을 재고, 가장 긴 줄기 위의 일을 나누거나 겹쳐 그 자리로 옮긴다. 동기화 비용과 입력 지연이 늘면 되돌린다. 메모리도 같은 기준선으로 잰다(사용자 지시 2026-12-31): 태그별 CPU 최고치 · GPU 자원(`RHIMemoryTracker`) · 프레임당 할당 수 · 회차 기울기(누수)를 기기 프로필(최소 8 GB)마다 보고, 큰 것부터 중복 사본 · 형식 압축 · 스트리밍 · 풀 · 칸 순서로 줄인다. 줄인 뒤 프레임 시간이 나빠지면 되돌린다. 배포 빌드에서도 프레임 시간을 잴 수 있는지 확인한다.

- load 초과를 가려 고치거나 예산을 다시 채운다(`bash Scripts/verify/preflight.sh --from load --until load` — 고르면 부하 항목 전부를 재고 초과는 실패로 끝난다. 검증 `0c5f0240298` 에서 초과 119 건 · 재지 않은 항목 37 — 거의 모든 시나리오에 `Audio 최고치 43.1 MB > 예산 0.8 MB` 가 있다. 원인은 보지 않았다. 계측 정의가 바뀐 것인지부터 가린다: 바뀐 것이면 `FrameProfileReport::kInstrumentationVersion` 을 올리고 예산을 다시 채운다. 지금은 보고와 예산이 모두 판 0 이라 119 건이 그대로 나온다).
- 끊김 · 증가율이 있어 `load-budget fill` 이 채우지 않는 시나리오 4 개를 고친다: kit_round_action(구간 안 kit_nightswarm 60.0 ms — p95 32.5 ms 로 고르게 느리다 · kit_ruintrial 62.0 ms. 빌드 뒤 구간 기록의 `worstFrameScopes` 로 스코프를 얻은 뒤 고친다) · fracture_warm(파괴 적용 29 ms — 안쪽 구간 넷 `fractureApply.solve` · `.renderUnits` · `.groupBodies` · `.staticBodies` 로 가른다. `fractureApply.staticBodies` 는 내비메시 알림을 더는 재지 않아 앞 측정과 그대로 견주지 않는다) · cloth x16(`FrameEnd` 천 하나 0.3 ~ 0.4 ms 를 기대한다) · instance_churn(증가율). kit_round 의 kit_voxelcraft 는 구간 최대 32.7 ms 로 문턱까지 0.6 ms 다.
- 새 끊김 판정으로 재지 못한 시나리오를 잰다: ui_screens(구간 없이 창 안에서 연다) · kit_round_story · kit_round_strategy.
- multiplayer 패널의 세션 띄우기 306 ms(약 89 % 가 첫 씬 틱의 동기 내비 굽기)를 내비 타일 디스크 캐시가 든 뒤 다시 잰다.
- `Renderer/Frame` 아래 폴더 여섯을 `Renderer/` 바로 아래로 옮긴다(렌더 구조 계획 7 번). include 194 파일이 바뀌므로 열린 갈래가 없을 때 `move-source` 로 한다.
- 렌더 텍스처 뷰(뷰 하나에 542 us)의 빈 패스를 뺀 뒤 뷰 패스 시간을 load 로 다시 잰다.
- 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- 메모리 태그 예산을 다시 잰다.
- 1 ms 넘는 구간을 줄인다: 내비 군중 · 에디터 그리기 스냅숏 · 패널 · 캐릭터 이동 · 애니메이션 평가 · `submitGraph` · `PrepareDelegate` · 외형 틱 · `updateUI` · GPUScene.
- load 가 밟지 않는 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` · `TickRegistryBench`(게임 스레드 서브틱을 더한 뒤 — 칸 길에 서브틱 항목마다 목록 훑기 하나) · `BodyDataEditBench` · `ui_widgets` 의 `Job.UI.Paint` 를 잰다.
- 컴퓨트로 옮긴 것의 전 · 후를 네 백엔드에서 잰다(사용자 지시 2026-12-31 의 전수 이전은 끝났다. 후보마다의 판정은 `LT-wt/notes/perf8/computemove.md`): 스킨 팔레트의 `Job.Animation.*` CPU 합과 `GPU.SkinPalette`, 피 · 흙이 마르는 캐릭터의 게임 스레드 시간, `surface_stamps`(물결이 이는 동안 창 전체를 걷는 GPU 시간). 이득이 없으면 되돌리고, 값을 커밋과 `LoadBudgets.json` 에 적는다.
- 끊김을 없앤다: 내비메시의 게임 스레드 남은 몫 · `ui_screens` 의 100 ms 급 끊김(원인을 아직 찾지 않았다). 새 차림의 첫 굽기 `Appearance.MeshBuild.assemble`(100 ~ 240 ms)은 워커의 짓는 시간이라 게임 스레드가 멈추지 않는다 — 새 메시가 걸리기까지의 지연을 줄인다.
- 차림 첫 굽기의 남은 것: 원본을 처음 굽는 차림의 용접(없애려면 `MeshAssetFormat` 판 올림과 다시 임포트) · 모프 타깃 용접 · `merge` 합치기. 첫 굽기 커밋 넷(LOD 합류 · 용접 표 · BVH 지연 · 영역 배정)은 `ui_screens` 를 세 번씩, 규모를 키워서도 재서 어느 규모에서도 잡음 안인 것은 되돌린다.
- 물 표면의 남은 것: 지형 청크의 같은 정점 합치기 1 곳 · 머티리얼 첫 로드 비용 측정 · 바다를 옮기면 다시 짓는다.
- 병렬 작업자가 남긴 것: 에디터의 남은 키 글 조회 28 곳과 `findLock` · `AssetIdentityScan` · 사용자가 누른 명령의 동기 트리 훑기(Map Check · 폴더 이동/삭제 · 로컬라이즈 수집 · 모델 임포트) · 읽기 쪽 섹션 사본과 `writeData` 4 곳(`LT-wt/notes/perf-par/serialcopy.md`) · 부팅 열의 태그 없는 45 KB · `crowd_share` x1000 의 게임 스레드 직렬 비용 약 1.5 ms(대기를 뺀 몫부터 잰다) · 부하 보고에 표본 프레임 수를 낸다(호출이 있던 프레임만의 평균이 "프레임당" 으로 읽혔다).
- 병렬 갈래 측정(2026-12-31, 빈 기계 1회)에서 남은 것: `appearance_churn` 의 `phaseAttachment` · 교체 프레임, 메모리 `Unknown` 비율은 따로 보지 않았다. `ui_screens` 는 100 ms 급 끊김이 4 번 남고. 조각을 정적 메시로 굽는 길은 잴 시나리오가 없고, 깨지지 않는 파괴물도 에셋마다 메시 한 벌의 메모리를 쓴다(전용 서버 포함).
- 성능 후보를 잰다: 인스펙터 다중 선택 비교 · 내비 직렬 훑기 · 비동기 컴퓨트 이득 · GPUScene 배치 값 · 메시 수집의 직렬 구간.
- 성능 1차 묶음 측정(2027-01-01, `6b09400a3a0`)에서 남은 것: 남은 갈래를 합친 뒤 조용한 기계에서 `load-budget fill --all`(계측 판이 올라 그 전까지 load 단계는 늘 진다) · DX11 · OpenGL 의 `material_instances` x5000 과 `vfx_emitters` x128 이 DX12 의 2.5~4 배 · OpenGL `GPU.Frame` 값이 프레임 시간과 맞지 않는 시나리오 · `kit_round` p50 1.15 ms(직전 예산 0.95) · 물리 스텝 대기와 렌더 스레드 바닥 약 1 ms · mixed_scene 의 `Task.Jolt.SolveVelocityConstraints` 증가율 1.36(상용 엔진처럼 문턱 1.3 은 두고 원인을 줄인다).
- LightGrid: cloth x16 의 그래픽스 패스와 겹치지 않은 55 us 의 원인을 가린다(instance_churn 몫은 `1f0d4b4b12d` 로 끝났다).
- instance_churn · locomotion_2d · townsfolk 의 GPU 패스 비용을 줄인다. instance_churn x200000 은 보이는 수 = 후보 수 200010 · 삼각형 240 만이라 컬링이 빼는 것이 없다.
- 깊이 · 그림자 패스의 정점 바이트와 프레임 시간을 dx12 에서 잰다.
- Vulkan `GPU.DepthPrepass` 가 DX12 보다 느린 원인을 가린다.
- 캐릭터 8000 을 재고 팔레트 · 스키닝 · 화면 밖 그림자를 줄인다. 래그돌 다시 세우기 시나리오를 만든다.
- `gv_cloudFarBake` 기본값을 정한다.
- NoChecks 빌드에서 `ContainerBenchTest` 로 vector · small_vector 복사를 잰다.
- `FileWriteTarget::open` 과 `allowWrite` 의 비용을 잰다.
- `load/characters` 로 RHI 검증 겹 비용을 잰다.
- 리소스 부분 로딩(사용자 2027-01-02): 팩 블록 범위 읽기 · 텍스처 밉 · 오디오 · 씬 셀 · 내비 타일은 있다. 없는 메시 LOD 스트리밍(거친 LOD 먼저, 가까워지면 세밀한 LOD 를 범위 읽기, 예산 밖은 내림 — `MeshAssetFormat` 판을 올리며 원본 용접과 한 번에)과 긴 애니메이션 클립의 구간 읽기를 더한다. 예산 · 통계는 텍스처 스트리밍과 한 곳에 둔다 애니메이션은 ACL 의 database(중요도 낮은 키프레임을 따로 읽는 기능)를 먼저 검토한다. 스켈레톤은 작아 나눠 읽지 않는다 애니메이션 구간 읽기는 클립이 커질 때(긴 컷씬 · 모션 캡처) 한다(2027-01-02 실측: 클립 합 3.9 MB · 최대 30 KB). 메시 LOD 스트리밍을 먼저 한다 위의 우선순위 내림은 거둔다: 애니메이션 구간 읽기를 메시 LOD 스트리밍과 같은 묶음에서 만든다(사용자 2027-01-02, 앞으로의 필요 기준). 짧은 클립은 통째로 둔다
- 본 LOD 를 실제로 듣게 한다(사용자 2027-01-02): LOD 굽기 두 곳(`ModelImportGeometry::tryMakeLODLevels` · `CharacterLODSettings`)이 거친 단계에서 뺄 본의 가중치를 남는 조상으로 옮긴다. 뺄 본은 LOD 규칙 데이터(`character_lod.xml`)에 적고 핵심 본(소켓 · 판정)은 남긴다(언리얼 LOD 의 Bones to Remove). 전후를 감시 값 `Animation.EvaluatedBones` 로 잰다
- 애니메이션 LOD 판정(유닛 1000 에서 360 us, 모든 유닛을 잰다)과 게임 스레드 직렬인 준비 훅을 줄인다(`LT-wt/notes/perf-animcollect.md`)
- 포워드+ · 깊이 선행 · 디퍼드(데스크톱 기본)를 같은 장면 · 해상도에서 라이트 수 16 / 128 / 1024 로 재어 표로 보고한다(기준은 `docs/agents/Rendering.md` 의 G버퍼 줄, DX12 먼저)

## 1. 통합 빌드에서 할 일(메인 폴더, 시나리오는 `dev/automation` 아래)

- 이 절의 확인은 성능 최적화와 함께 한다(사용자 지시 2026-12-31). 빌드 · 앱을 띄우는 것은 부하 측정과 겹치지 않게 돌린다.
- w-devname 합친 뒤 검증: 투사체(`ProjectileSimulation`) · 상점(`ShopManager`) · 게임 플래그(`GameFlags`)의 저장 칸 10 개가 개발 구성과 배포 구성에서 똑같이 저장되는지 실행으로 확인한다(개발 구성에서만 빠지던 결함을 `0e9091fbfa6` 에서 고쳤고 실행 확인은 안 됨).
- 서식 몸통이 헤더 템플릿에서 `FormatString.cpp` 로 간 뒤 `StringBenchTest` 가 10 % 넘게 느려지지 않았는지 잰다(`reports/w-freefnowner.md`, 성능 작업이라 사용자가 지시할 때만. 빌드 · 링크 · 단위 테스트는 통과했다).
- `-scenario-backends=all -rhi-validation` 으로 시나리오 전체를 돌려 장치 소실 · `RHI.AllocationLeak` 0 을 본다(묶음 검증의 로그에서 `Serialization.*` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed` 는 일부러 틀린 입력을 넣는 테스트의 것뿐이다).
- `shooter_3d_enemy_death` 의 `death_a` 가 dx12 결정성 비교에서 4 화소(x 364 ~ 367 · y 85 ~ 86, 차 1) 다른 원인을 고친다. 그 자리는 먼 적이 아니라 벽에 걸린 CCTV 화면 안이다. 다음 걸음: 사진 앞에 먼지 입자 텍스처(`dirt_01.dds`)를 미리 읽게 한 사본을 돌린다. 같아지면 입자의 첫 읽기, 그대로면 CCTV 뷰(가림 되읽기 · TAA 기록)다(`LT-wt/notes/reports/w-periodic-failures.md`). `auto_exposure` 는 고친 뒤에도 새 프로세스의 첫 실행만 밝기가 1 단계 다르다(2027-01-02 dx12, `exposure_first` 평균 245.0 대 244.3, 둘째부터는 같다): 어두운 벽에 적응한 노출이 허용 오차 0.01 EV 안에서 갈리는지부터 본다. 이번 주기 검증에서 지지 않은 `character_surface` 의 `clean` 은 `py -3 -m Scripts scenario-bisect <체인> <단계> --determinism --backend dx12 --preset Ninja-Release` 로 다시 견준다.
- `shooter_3d_enemy_death` 의 `death_e` 가 가끔 지던 것의 고침(`9fae2933ba5`, LOD 의 뷰를 게임 걸음마다 바꾼다)을 확인한다: `scenario-bisect hub.shooter3d shooter_3d_enemy_death --determinism --backend dx12` → 네 백엔드. 그 전까지 지더라도 골든을 다시 뜨지 않는다.
- 저장소 밖에 둔 서버 설정에 새 필수 칸 넷을 적는다(`reports/w-onlineleft.md`, 없으면 서버가 뜨지 않는다): 경제 `_policy` 의 `_maxPendingReceiptPerAccount` · `_maxPendingReceiptCount`, 라이브 운영의 `_eventReloadPeriod` · `_eventStartGrace`.
- 렌더 스레드를 Debug 앱에서 세우고 풀 때 `ThreadRole` 단언이 나지 않는지 본다(`reports/w-simplserver.md`). 운영 서버의 금칙어 파일이 UTF-8 인지 확인한다 — CP949 면 이제 채팅 서버가 서지 않는다.
- Linux-Fuzz 에서 `Fuzz.SaveHeader.Smoke` 를 돌리고, 빈 `Tools` 에서 `setup --install` 을 돌려 `extracted_archive` 로 모은 압축 풀기를 본다(`reports/w-simpldata.md`).
- 접속한 허브에서 I 가 가방을 열고 L 이 가까운 바닥 아이템을 줍는지 화면으로 본다(`reports/w-bagclient.md`, 단위 테스트는 통과했다. 그 단계가 있는 시나리오가 없다). 앞 빌드의 서버 · 클라이언트와는 접속되지 않는다(둘 다 새로 짓는다).
- 가라앉은 사원의 늑대 몸을 화면으로 본다(`reports/w-temple.md`): 방향(+Z 를 앞으로 보았다) · 크기 · 걷기 섞임. `sunken_shrine_slice` 에는 사진 단계가 없다.
- Blender 애드온을 Blender 안에서 한 번 돌린다(`reports/w-convention.md`): 모듈 파일과 이름이 snake_case 로 바뀐 뒤 bpy 를 쓰지 않는 모듈만 불러 봤다.
- Android · 웹 · Wayland(넷) · AT-SPI(`-DSW_ENABLE_ATSPI=ON`) · XTest · Fuzz(`FuzzJSONDocument.cpp` · `FuzzEngineScope.cpp`)를 처음 컴파일하고(웹은 `Web-Release` 링크까지), 개명 · 구조 개편 뒤 Linux 기본 구성(Release · 서버 Debug)을 한 번 더 짓는다.
- `knight` · `ubc_player_body` 리그에 `LookAt` 눈 오프셋과 `bend_direction` · `soft_ratio` 를 적고 골든을 다시 뜬다. 얼굴 클립 임포트 규칙에 허용 오차(`animationCurveTolerance`)를 주고 다시 임포트한다.
- 하나씩 도는 체인을 본다: 범위 실행에서 건너뜀(13)으로 끝나는 체인 항목의 단계 표시, `scenario-bisect --chain` · `golden-review` 를 `.onebackend` 이름으로 돌려 본다.
- `SW_ENABLE_COMPLEX_TEXT=ON` 으로 한 번 짓는다(기본이 꺼져 있어 `Text/Backend` 의 HarfBuzz · SheenBidi 두 .cpp 와 `SW_TEXT_COMPLEX_SHAPING` 테스트 갈래가 컴파일되지 않는다).
- 전체 tidy 를 끝까지 돌려 결과를 본다: 시작 줄 `[tidy] 진단 N 건 가운데 K 건은 <sha> 뒤 바뀐 파일의 것이라 가린다` 와 `STALE` 결과.
- 장부 고침(`w-left10`)의 남은 확인: 인벤토리 상태 바이트의 칸 차례가 바뀐 옛 세이브(판 0 그대로 — 검증 · 개발 기계의 옛 세이브 · 진행 파일을 지운다), LaneBattle HUD 를 눈으로 본다.
- 게임의 작은 다섯 줄(`w-gamesmall`)의 남은 확인: 서버를 띄운 채널 창구의 거절 줄(`HubKiosk.ChannelRefused`) — 이 로그를 내는 시나리오가 없다.
- 저장소 밖 운영 도구가 제재 조회 글을 읽으면 맞춘다: `mute=` · `match=` 가 `chat_mute=` · `match_ban=` 으로 바뀌었다(`w-switch5`, 저장소 안에서 옛 글을 읽는 곳은 0).
- 게임 기능의 남은 건(`w-gamefeat2`)에 시나리오 판정을 넣는다(`reports/w-gamefeat2.md`, 단위 테스트 · `debug_stats` · `monster_collector_slice` 는 통과): 허브의 방 창구(`LobbyDesk`) · 초원 마을의 육성 판(`SproutBoard`) · 전장의 전투기 총과 파괴.
- 체형 마디 비율(`w-body`)의 남은 확인(단위 테스트 · `shooter_3d_body_shape_hands` · 슈터 골든은 통과): 시나리오가 보지 않는 화면 — `Body.Weight` 양 극값의 몸통 · 넓적다리 · 정강이, 짧은 팔 · 어깨 폭 양 극값의 3인칭 두 손 견착, 3인칭에서 체형을 바꾸고 1인칭으로 돌아온 첫 프레임의 시점 총 자리.
- 감시 글 · 기여 서브시스템의 메모리 용도 · 읽기 지문(`w-misc2`)의 남은 확인(단위 테스트는 통과): 언어를 바꾼 뒤 게임을 다시 시작할 때 현지화 프로젝트 · 입력 맵 · 오디오 이벤트를 다시 읽지 않는지, 에디터 확장을 핫 리로드한 뒤 기여 서브시스템의 할당이 제 메모리 태그에 쌓이는지.
- 저장소 밖 서버 설정을 옮긴다: Trade 의 `_inviteTimeout` · `_idleTimeout` 이 `_session` 아래로, `admin` 이 `_roleLimit` 꼴로 갔다(`Hub.online.json` · `LoadBot.online.json` 은 옮겼다). Matchmaking 의 `_partyLobby` 에 필수 칸 `_inviteSentBurst` · `_inviteSentRefill` · `_inviteReceivedBurst` · `_inviteReceivedRefill` 을 더한다(없으면 기동 오류다).
- 게임 기능(`w-feat7`)의 남은 확인: 적 상태 바이트의 SENM 칸 셋(호환), 에디터 UI PSO 의 다시 만들기 · 되돌리기(`imgui.hlsl` 을 고쳐 Ctrl+F8 한 번).
- 슈터의 엄폐 · 명중 표시 · 때맞춘 장전에 시나리오 판정을 넣는다(`reports/w-gamefeat.md`): 한 번 돌려 값을 얻은 뒤 적는다.
- 자기 몸 예측을 화면으로 본다(단위 테스트만 있고 시나리오 판정이 없다).
- 그림을 본다: camera_shake · mesh_modifiers · rig_debug_panel · kaykit_rig · taa_line_grid · sky_clouds · pixel_town_slice · water_wake · content_thumbnails · wild_west 동물 · TAA 앨리어싱 제외.
- 비어 있는 시나리오 값을 채운다: 화면 분할 둘째 사용자 이탈 · 슈터 엄폐와 근접 · JRPG 살펴보기 · 서부 휘파람 · 날씨.
- 웹 · Android 정적 링크에서 로그 `RHIValidationDevFeature.Attached` 를 본다.
- 서버 개발 콘솔을 돌려 본다.
- `server-image` 를 돌린다.
- `render-doc-inspect --png` 를 돌린다.
- 보류(사용자가 성능 최적화를 지시할 때 — 부하 측정은 그때만 돈다): `load-budget fill --all`(예산 95 건 · panels_documents · panels_play 의 새 구간 31 개 · `editor.load.net_kits` 줄), dx11 `panels` 의 `GPU.ForwardOpaque` 전 · 후(늘면 `2d653601ca7` 을 되돌린다), 뷰 패스 시간(capture_views), `testbed.load.(appearance_churn|character_move|character_parts)`, `GameInstance.StartPhases` 의 `localizationAndInputMap` · `subsystems` · `audioAndCharacterData` · `firstScene` 과 `[CacheStats]` 적중 수(집계 `scratchpad/ts2/phases.py`), 부하 보고의 `GT.Mesh.dynamicWeldSorts`, `testbed.load.ui_widgets` 의 `bodyMicros / 120` · fracture_warm(`reports/w-perftext.md`), 이동 스코프(걸음마다 버튼 이름을 찾는 비용), kit_round_action 의 `worstFrameScopes`(`reports/w-framestats.md` 3 번), `load/locomotion_2d` 가 8 명을 그리는지 · `impostor_forest` 여유.

## 4. 리플레이


## 7. Linux

통과 기준은 빌드와 크래시 없음이다. 판정 실패와 골든은 맞추지 않는다(사용자 결정 2026-12-30).

- `linux-verify` 의 체인 셋(editor · hub · hub.shooter3d)을 끝까지 돌려 크래시가 없는지 보고, `editor.flowterrain` 의 GL 크래시를 재현해 본다. 고친 판의 단위 테스트(Release · 서버 Debug)도 전체를 한 번 더 돌린다.

## 8. 플랫폼 · 실기기

- AMD 내장 GPU 드라이버 리셋(2027-01-02 02:50 · 02:51, LiveKernelEvent 141, 덤프의 책임 모듈 amdkmdag): 시각이 WSL OpenGL 단계(Mesa d3d12 가 내장 GPU 를 고름)와 맞고 Edge 기동보다 앞선다. Linux 검증은 NVIDIA 어댑터를 지정하고, 내장 GPU 에서 GL 프레임이 수 초 멈추는 원인을 찾는다(모바일 · 저사양 GPU 결함일 수 있다). 사용자 결정 2027-01-02: Linux 의 GL 은 지원과 검증을 유지한다(검증은 NVIDIA 지정) NVIDIA 를 지정해도 editor.flow_terrain 이 8분 38초 멈추고 03:42 에 리셋이 한 번 더 났다(내장 GPU 만의 문제가 아니다). 원인을 알기 전에는 실제 GPU 로 돌리지 않고, 필요하면 NVIDIA 로 짧은 시한을 두고 한 번만 돌린다. w-gl-stall 은 w-linux-verify 에 합쳐 확인하므로 따로 합치지 않는다
- Web-Shipping 의 `web-package-check`(기본 소프트웨어 WebGPU)가 첫 프레임까지 가지 못한다: 기동 때 파이프라인을 모두 동기로 만들어 SwiftShader 에서 `mesh_morph.hlsl` 하나가 약 50 초, 그다음 것이 110 초 넘게 GPU 프로세스를 막는다. 첫 프레임 · 전송이 파이프라인 생성을 기다리지 않게 고쳐 통과시킨 뒤 preflight 웹 단계에 넣고, `testbed/web/dom_input.scenario.xml` 시나리오 · Dawn 시나리오 체인을 돌린다.
- 웹에서 물 픽셀 단계의 텍스처 칸 수를 재고 물결을 읽게 한다(지금 웹은 물결을 읽지 않는다).
- `wss://` 세션을 실제 브라우저 · 서버로 돌린다.
- Android 에뮬레이터: 패키지 기동 · 회전 · 터치 · 클립보드 · IME · 소리(AAudio). 이번 범위다. SDK 라이선스는 사용자가 동의했다(2026-12-29). 아래 줄로 만든 개발 APK 를 깐다(배포 APK 는 `-scenario` 를 받지 않는다). `dev/` 팩이 마운트되고 시나리오 종료 코드를 읽을 수 있는지도 처음 본다.
- 메인 폴더가 비면 Android APK 를 처음 만들어 본다. 먼저 `py -3 -m Scripts setup --platform android` 로 `platforms/android-37.2` 를 받는다(없으면 배포 · 개발 APK 모두 `missing Android tools` 로 멈춘다). 이어 `py -3 -m Scripts build-package --platform Android --development` 로 `Android-Release` 의 컴파일 · 링크 · 쿠킹 · 묶기를 본다. 에뮬레이터까지의 명령 차례는 `reports/w-apk.md`.
- 실장치에서 Vulkan AMD 브레드크럼 · 타임스탬프 슬롯을 본다.
- PostgreSQL · RESP 로 `OnlineLoadBot ledger_mix` 를 돌린다.
- Linux ARM64 전용 서버를 실기에서 확인한다.
