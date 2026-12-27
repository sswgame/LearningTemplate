# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 000. 다음 세션이 먼저 할 일(이 절이 아래의 차례 줄보다 앞선다)

- 멈춘 묶음 검증을 잇고 push 한다. `35a7575be40` 까지 `changed` 가 통과했다(진 것 0 · 통과 12, 앞 실행의 통과를 이어 ctest 항목 66 · 체인 단계 995). 남은 것은 build 의 `shipping-check` 하나와 cpu · gpu-release · load 다. push 는 하나도 하지 않았다. 차례: 아래 두 결함을 고쳐 커밋 → `bash Scripts/verify/preflight.sh --no-linux`(통과한 항목은 건너뛴다) → 끝 줄 `WINDOWS_OK=<sha>` 의 sha 만 push(스킬 `preflight` 4 단계) → 「00-1」 의 갈래를 합친다.
  - `shipping-check` 의 리플레이 재생이 갈린다(`Replay.Diverged`, 녹화를 시작한 다음 틱). 렌더 프레임이 물리 고정 스텝보다 짧을 때 난다. 진 녹화의 프레임은 평균 1.7 ms, 통과한 녹화는 34 ms 였다. 검증이 창을 보이게 하면서(`_showWindows`) 30 fps 묶임이 풀려 드러났고, 60 fps 를 넘는 실제 플레이에서도 나는 결함이다. 재현: `SW_SHOW_WINDOWS=1` 을 걸고 배포 `App.exe -unattended -replayRecord=<파일> -replayRecordTicks=180`, 이어서 `-unattended -replay=<파일> -replayExit`(배포 5 번 중 3 번, 개발 App 8 번 중 3 번). 개발 App 이 짚은 오브젝트는 `John` · `Player`(캐릭터)다. 유력한 원인: 키에 `CharacterControllerComponent` 의 `_previousPosition` 과 보간 전 자리(`_state._position`)가 없어, 되돌리면 그린 자리(두 스텝 사이)에서 캐릭터를 다시 세운다. 강체의 `RigidBodyMotion::restoreFromBody` 도 앞 스텝 자세를 잃는다. 고쳐서 확인하지는 않았다. 고친 뒤 스텝이 없는 프레임에서 키를 찍는 단위 테스트를 더한다. 녹화: `D:/Projects/Personal/LT-wt/replay-diverge-205`(`bad.swreplay` 205 틱 · `bad_tick235.swreplay` 배포, `bad_dev_named_tick151.swreplay` 개발, `good.swreplay`, 덩이를 견주는 `rdiff.py`).
  - cpu 단계의 확장 테스트 하나가 진다: `Tools/shader-assist/Tests/ShaderIndexTest.js` 74 줄의 매크로 이름 목록이 지금 셰이더 메시지 헤더와 다르다(`SW_GPU_ASSERT_ARGS` · `SW_GPU_MESSAGE_PIXEL` · `SW_GPU_MESSAGE_THREAD` · `SW_GPU_PRINT` 가 없고 `SW_GPU_PRINT_TEXT` · `SW_GPU_WARN` 이 있다). cpu 는 여기서 멈춰 나머지는 돌지 않았다.
- 차례(사용자 질문 2026-12-26): ① push 뒤 시나리오 · 골든을 돌려 기준선을 만든다 → ② 시험 틀 개편 → ③ 지우기 · 합치기(기능 갈래를 띄우지 않는다) → ④ 미니게임 공통 부품 → ⑤ 성능 측정 · 최적화 → ⑥ 미니게임을 하나씩.
- 폴더를 가로지르는 조사: 확장 지점(enum · 등록 표 · 메시지 · 패스 · 설정)마다 하나를 더할 때 고치는 곳을 세어 1 로 줄인다(case 줄 4,961 · enum 523 · if 비교 2,952 줄은 후보이고 분류 전이다). `CommonStructures.md` 가 실제와 맞는지도 본다.
  - 하나를 더할 때 둘 이상을 고치는 표: 에디터 아이콘(글리프 XML + `EditorIconName.h`) · 테마 색(`EditorThemeColorKey.h`) · 셰이더 엔진 상수(hlsli + `shaderslot::kEngineConstants`) · 렌더 패스 칸과 종류(`RenderPassKindTable.inl` · `FrameRecorder` · `FrameViewResources.cpp`) · 게임 설정의 필수 원소(`GameSettings` + `PackDependencySet.cpp`) · 산출물 폴더 이름(`Constants.h`) · Engine 분류 폴더(JSON + FolderLayout 표) · CMake 라이브러리 명단(`ModuleOutputs.cmake`) · enum 옆의 손 표(`static_assert( SW_COUNT_OF …`, 20 곳 남짓).
  - case 줄이 많은 enum 부터 본다: `RawInputEventKind` 96 · `BindingKind` 69 · `PlatformInputKind` 63 · `CommerceOp` 62 · `WesternInteractionKind` 60 · `MaterialPropertyKind` 58 · `BehaviorNodeKind` 52. CodeGraph 는 case 참조를 기록하지 않으므로 `case <enum>::` 을 Grep 한다.
- 렌더 패스를 XML 정의로 끝낸다(사용자 지시 2026-11-26 · 12-26): C++ 에는 실행 원형(지오메트리 · 풀스크린 · 컴퓨트 · 복사)만, 종류마다 XML 로 옮길지 새 원형이 필요한지 먼저 가르고 새 원형은 새 파일 하나 · 중앙 수정 0, 분기 · 표 삭제, 4 백엔드 골든 동일. `RenderPassKind` 열거는 `w-passxml` 이 지웠다(종류 표의 줄 이름이 열쇠). 남은 몫: 표 87 줄의 XML 이전(C++ 주소 칸 넷의 이름 등록부가 먼저), 새 원형 = 새 파일 하나, 종류 이름 비교 41 줄.
- 빌드 스크립트(CMake)를 `Scripts` 처럼 단순화한다(고칠 곳 1, Debug · Release · Shipping 통과). 조사한 중복 · 과분할은 main 에서 대부분 합쳤다. 남은 몫: `cmake/Modules/Build` 의 평평한 29 파일을 하는 일별로 나눌지 정하기, `Generating done` 4 초를 옵션을 하나씩 바꿔 가며 재기, 키트 DLL 배포(POST_BUILD)가 줄 서는 비용.
- `Scripts/<폴더>/tests` 를 `Test/Scripts/<폴더>` 로 옮긴다.
- `Source/Host/ModuleManager` 폴더 · 타깃 · `SW_MODULEMANAGER_API` 를 `GameHost` 로 개명한다(`HostLaunch` 하위 폴더는 펴서 그 바로 아래로).
- 시나리오 시간이 늘었는지 확인한다(사용자 지적 2026-12-27): 2026-12-26 통과 실행은 과거 중앙값 대비 백엔드별 중앙 배율 0.95~1.04 · 합계 +20%, 2 배 이상 168 건. 큰 것 가운데 `screen_adapt` · `wild_west_arrival_cut` 은 체인 첫 단계라 앱 시작 시간이 붙은 값이고(보고 `timeline.startMilliseconds`), `hub_portals`(23 → 91 초)는 시나리오가 451 → 748 줄로 늘었으며 91 초 중 60 초가 시계를 세운 시간(그중 `Assets.Pending` 이 2,358 프레임 중 1,474)이다. 남은 결함 후보는 OpenGL 앱 시작이다(중앙 2.4 초 · p90 7.2 초 · 최대 83 초, DX11 은 1.6 · 2.9 · 8 초. `screen_adapt` OpenGL 로그에 9.6 초 · 4.6 초 빈 구간). 로그 집계: 시작 구간의 2 초 넘는 멈춤이 GL 92 번 · 376 초, DX12 · Vulkan 2 번씩, DX11 0 번. 멈춤 직전 줄은 `OpenGL.GLDebugPerformance` 이고, 프로그램 새 빌드(185 개 · 246 초)는 멈춤 수를 가르지 못했다. push 뒤 검증 층(GL 디버그 콘텍스트)을 끄고 켜며 잰다. `verify-history report` 의 `app_suspend` · `material_library` 추세는 12-22~23 기록이다. 시나리오 실행은 검증 층 · DRED · GPU 빵부스러기를 켜고 돈다(로그). `changed` 단계의 `load_check` 48 분도 본다.
- 병합 담당이 갈래 몇 개마다 빌드하고 그 갈래의 새 · 바뀐 시나리오를 바로 돌리게 `integrator` 에 규칙을 넣는다(2026-12-27 검증 실패 140 건 가운데 약 55 건이 한 번도 안 돌린 시나리오였다). 묶음 크기 상한도 정한다.
- 전체 검증을 20 분 안으로(사용자 결정 2026-12-27). 아직 못 맞췄다. 2026-12-27 실측: build 9 분 42 초(다 이어 받으면 3 분 35 초), changed 약 24 분(그중 새 시나리오의 결정성 확인 약 16 분을 하나씩 돈다, 진 5 개만 다시 돌면 3 분 57 초), cpu · gpu-release · load 는 이 묶음에서 재지 못했다. 단계마다 시간을 적고 병렬(구성별 빌드 · 시나리오 프로세스 · 백엔드), 증분, 통과 건너뛰기, 층 나누기(모든 백엔드 × 검증 레이어를 상시에서 빼기)로 줄인다.
- preflight 의 바뀐 곳 단계는 끊기면 통과한 항목까지 다시 돈다(2026-12-27: 136/169 에서 끊긴 뒤 남은 몫이 파일 21,458 개로 잡혀 처음부터 돌았다). 통과를 항목 · 입력 해시 단위로 남겨, 다시 돌릴 때 입력이 같은 통과 항목을 건너뛴다.
- 셰이더 IntelliSense(사용자 요청 2026-12-27): 언어 분석은 직접 만들지 않고 기존 HLSL 언어 서버를 쓴다(clangd + `compile_commands` 와 같은 구조). `shader-assist` 가 쿠커의 컴파일 계획에서 include 폴더 · define 을 뽑아 서버 설정을 만든다. 서버는 shader-validator(MIT, DXC 진단, 변형별 `defines` · `includes`)로 고른다 — Slang 확장은 define 이 전역(`slang.predefinedMacros`)뿐이라 퍼뮤테이션을 못 담는다. 도입 때 확인할 것: 변형 JSON 을 워크스페이스에서 자동으로 읽는지(README 에 없다), 우리 셰이더의 오진 수, FXC 전용 문법. `shader-assist` 의 이동 · 호버는 서버가 덮으면 지운다.
- 태그 없는 메모리(`Unknown`): 태그를 빠뜨릴 수 없는 구조와 외부 라이브러리 연결은 main 에 있다. `Scenario.engine.editor.load.hierarchy.x20`(지난 값 56 MB · 17.5 % · 110,387 블록)을 다시 재서 남은 출처를 고치고, `Unknown` 비율 상한을 부하 예산에 더한다.
- 메모리 태그: 여럿이 같이 쓰는 캐시 · 풀은 먼저 부른 쪽 태그로 잡히므로 자기 태그를 갖게 한다(2026-12-27, push 뒤).
- Vulkan 의 `VULKAN_SDK` 레이어 폴백을 지운다(`VulkanRHIDevice.cpp` 1 곳. ThirdParty 것만, 없으면 오류).
- `Testing.md` 의 private 접근 문단(한 줄에 몰려 있고 `CppStyle.md` "Reflection" 과 겹친다)을 항목으로 나누고 겹침을 지운다.
- 시험 틀 · 시나리오 전면 개편(단위 테스트 2,145 파일 · 시나리오 1,124 개): 시간 · 흔들림 · 중복을 재고 층을 나눈다. 빠지는 단언 0. Net 두 프로세스 항목은 전용 서버가 있으면 프레임 장벽이 실제 속도로 묶는다(`paced=True`) — 시작 · 대기 비중을 재고, 서버 만료 · 저장소 · 해시를 장벽 시계에 태워 배속한다(사용자 질문 2026-12-27).
- 천 부하(cloth x16)의 물리 비용(18.9 ms, 48 fps)을 줄인 뒤 기준 층의 최소 fps 를 30 에서 60 으로 올린다(2026-12-27 `w-loadbudget`).
- 제목 없는 편집기 등록은 등록 때 멈추게 한다(지금은 창을 여는 시나리오에서야 걸린다).
- 지난 작업자 보고에서 옮긴 작은 남은 몫(코드로 남은 것을 확인했다):
  - 벨모라 패드 바인딩 다섯(`velmora.input.xml` 의 GadgetSwap · Gadget · GadgetHold · Craft · Listen)이 키보드뿐이다.
  - `AbilityCatalogEditModel` 이 `CatalogFileSession` 의 파일 상태를 따로 든다. 세션 하나로 합친다.
  - 파일 전체를 `#if` 로 감싼 플랫폼 구현(`RHI/GL/Platform` · `Editor/Common/Backend/Platform` · `Backend/Model/Platform`)을 `Windows/` · `Linux/` 폴더로 옮겨 폴더 규칙이 거르게 한다.
  - `Linux-Shipping` 클라이언트 프리셋이 없다(서버 프리셋만 있다).
  - `gv_timeScale` 을 4 로 직접 거는 시나리오(값 줄 9 곳)를 실행기 배속으로 옮긴다.
- 재서 정할 성능 후보(지난 작업자 보고): 인스펙터의 여러 개 고르기가 결정적 실행에서 프레임마다 모든 값을 견준다(어림 49 ms). 내비 8000 명의 직렬 훑기(Detour 안 5 곳과 `syncAgentsIntoCrowds`). 비동기 컴퓨트로 나눈 이득(`-gv_asyncCompute=0` 과 비교). GPUScene 의 배치 값을 매 프레임 다시 계산하는 비용. `collectActiveMeshes` · `updateLOD` · `updateCrowd` · 팔레트 수집의 직렬 구간.

## 00. 진행 중인 물결

- 이 세션 한정(사용자 지시 2026-12-27): 작업자는 모두 fable, 상한 16. 세션이 끝나면 이 줄과 `HookRules.json` `_agentPrompt.kinds` 의 fable 등급을 지운다.
- 2026-12-27 18시 Fable 사용 한도(12-29 02시에 풀림)로 작업자가 모두 멈췄다. 커밋 전 변경이 남은 워크트리: LT-wt 의 cmakesimplify(w-timeslice) · docrules(w-tidy, 587 파일) · gamehost(셰이더 컴파일 시간) · harbor · lastcamp(w-slowgame) · maskrelay(w-itemrules) · scriptsphase2(w-enums2) · integ(병합 중간, MERGE_HEAD 있음). 같은 작업자를 SendMessage 로 깨우거나, 사용자가 다른 모델을 허락하면 새로 띄운다. 남은 손 표(w-tables)도 같은 까닭으로 멈췄다. `검토 안 된 작업`이라 병합 전에 diff 를 읽는다.
- `Net.loginConnect.room` 이 18:10 preflight 에서 한 번 졌다: 방 시작이 NoServer(MatchQueueResult 2). 추정: 프레임 장벽에 매치 서버가 멈춘 사이 디렉터리 하트비트가 `_stale` 15 초를 넘었다(확인 안 됨). 로그 사본 scratchpad `room-logs/`. 또 지면 하트비트와 장벽 시계를 먼저 본다.
- push 와 별개로 밀린 일도 함께 진행한다(사용자 지시 2026-12-27). 작업자는 워크트리에 커밋만 하고, 병합은 push 뒤에 한다.
- 도는 갈래(2026-12-27): `w-replaydiverge` · `w-passxml` · `w-editortables` · `w-enumtables` · `w-cookpacks` · `w-leftovers` · `w-memtags` · `w-scriptsphase2` · `w-cmakesimplify` · `w-freeassets` · `w-dlcrest` · `w-crowdcap` · `w-gamelayout` · `w-gunhands` · `w-netlaunch`(Net 세션 참가자를 함께 띄운다) · `w-nettimeout`(net_pair 시나리오의 벽시계 시한 대기를 프레임 · 게임 초 시한으로).
- 끝나 병합을 기다리는 갈래(push 뒤): `w-docrules` · `w-gamehost` · `w-platformfolders` · `w-shaderserver`(서버 실행 확인 안 됨, 병합 뒤 편집기에 shader-validator 를 설치해 본다) · `w-preflightskip`.
- 총을 쏠 때 손이 총과 함께 움직이게 한다(사용자 지적 2026-12-27, `w-gunhands`).
- 조사 보고(세션 scratchpad `reports/`): 시나리오 누락(`survey-scenarios.md`) · 시험 틀 개편 10 작업(`survey-testframe.md`) · 게임 요소(`research-games.md`, 던그리드 출처를 못 읽었다).
- 이름 일괄 개명 · 폴더 이동 · 컨벤션 위반 · code-simplifier 는 위 갈래를 합친 뒤에 한다(거의 모든 파일이 겹친다). 미니게임은 위 차례 줄의 ⑥ 이다.

- 디컴파일 저장소 넷(`zeldaret/tp` · `VideogameSources/gta3-decomp-alt` · `creativewild/rdr2-scripts-decompiled` · `Dannode36/StardewValleyDecompiled`)에서 가져올 게임 시스템 · 기술을 확인한다(사용자 지시 2026-12-26). 설계 생각만 참고하고 코드 · 데이터 · 에셋은 옮기지 않는다(닌텐도 · Take-Two · Rockstar · ConcernedApe 저작물).
  - 2026-12-27 폴더 · README 수준까지 봤다(파일 안 코드는 안 열었다). 대조할 것: 과제의 목표와 보상을 다른 종류로 두고 조합(스타듀), 저장 판올림을 따로 관리, 조건 · 행동의 데이터화. 남은 것: 시스템별 파일 수준 대조.
- 던그리드 · 스컬의 게임 요소 조사(사용자 지시 2026-12-26, 스컬은 영어 위키만 읽었고 각인 · 영구 성장은 못 봤다. 던그리드는 출처를 아직 못 읽었다): 공개 소개 · 위키에서 뽑아 우리 키트 · 미니게임과 대조한다. 규칙만 참고하고 그림 · 이름 · 수치 표는 옮기지 않는다.
- 게임 추가(사용자 지시 2026-12-26): 이 세션에서 말한 게임을 모두 허브 월드 미니게임으로 넣는다 — 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight 시리즈 · SD건담 G 제네레이션 이터널 스타일. 조사 → 키트 대조 → 게임별 설계 → 구현. 이름 · 캐릭터 · 기체 · 그림 · 맵 · 음악은 새로 만든다.
- 남은 미니게임(공통 선행 · 지하 등불 · 종루는 main). 차례: 철갑 전선 → 골짜기 → 가라앉은 사원 → 가면 릴레이 → 별길 순례 → 마지막 야영지 → 고철 원정 → 달빛 결투 → 항구 심부름꾼. 지하 등불의 새 모델 · 그림 · 음악은 임포트 몫이다.
  - 모든 게임 공통: `hub.minigames.xml` 한 줄 · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오(이기는 판 · 지는 판) · `hub_portals` 자리 확인. 새 규칙은 기본 꺼짐, 배포 전 저장 판은 0 그대로다(CppStyle "Constants"). 뽑기는 게임 안 재화만 쓴다.
  - 종루 `belfryrun` 의 남은 몫: 음식 · 축복 이름과 컷신 글의 현지화(규칙에 `.actionplatformer.xml` · `.runupgrades.xml` 이 없다. 키트의 다른 판도 같다), 전용 음악 · 모델.
  - 철갑 전선 `ironfront`(G 제네레이션, TacticsSRPG, 자리 49): 작전 셋. 적 지휘관 격파로 이기고 아군 지휘관을 잃으면 진다. 새로: 격파 뒤 추가 행동(`SRPGBattlefield::applyDamage`)과 사기 단계, 지원 유닛, 노획 · 도전 조건, 자동 · 배속 · 건너뛰기, 계통도와 뽑기 화면. 첫 조각은 자동 · 배속 · 추가 행동. `SRPGRules` 칸은 모두 필수라 기존 `*.srpg.xml` 을 함께 고친다.
  - 골짜기 `valleyrestore`(스타듀밸리, Farming, 자리 67): `harvest_valley/farm.scene.xml` 을 물려받는다. 첫 계절 안에 복구 셋(다리 · 물뿌리개 · 곡괭이)이면 이긴다. 새로: 품질 등급과 가공 · 선물의 품질 조건, 과수, 편지함(`DelayedResultComponent`), 축제 장면. 첫 조각은 맵과 조건 데이터.
  - 가라앉은 사원 `sunkenshrine`(황혼의 공주, ActionAdventure + ActionCombat, 자리 51): 유적에서 도구 하나를 얻어 장치를 풀고 우두머리를 이긴다. 새로: 맵 · 카탈로그, 도구와 장치, 우두머리 패턴 데이터.
  - 가면 릴레이 `maskrelay`(스컬, ActionPlatformer, 자리 66): 가면 두 칸을 바꿔 쓰고 바꿀 때 기술이 나간다(재사용 대기). 셋째를 얻으면 하나를 버린다. 새로: 가면 정의(능력치 · 콤보 · 주문 · 교대 기술)와 두 칸 상태(세이브 · 상태 해시), 보상 고르기 · HUD. 종루와 같은 파일을 고치므로 그 병합 뒤에 한다.
  - 별길 순례 `starroad`(악튜러스, ClassicJRPG, 자리 52): 턴제(`JRPGBattle`). 새로: 카메라 각도로 클립을 고르는 방향 스프라이트 컴포넌트, 3D 마을 · 던전 맵, 걸은 거리로 정하는 3D 필드 조우, 세계 지도에서 골라 가기.
  - 마지막 야영지 `lastcamp`(RDR2, OpenWorldWestern, 자리 64): `prairie.scene.xml` 을 물려받는다. 정해진 날 안에 돈을 모으고 수배를 0 으로 만든다. 새로: 수배 조건, 사체 들기와 말에 싣기(`GrabberComponent`), 매복 구성 데이터(`SpawnDirector`), 카드 탁자(`MinigameTriggerComponent`). 가축 몰이는 넣지 않는다.
  - 고철 원정 `scraprun`(Escape From Duckov, 새 키트 ExtractionRaid, 자리 54): 탈출하면 가방이 보관함으로 가고, 쓰러지거나 시간이 다하면 잃는다. 새로: 보관함과 출격 가방의 경계 · 정산, 관통 등급, 출혈, 플레이어 시야 원뿔, 봇 · 맵. 판 안 저장은 끄고 출격 시작 · 끝에만 저장한다. 기지는 같은 맵의 안전 구역이다.
  - 달빛 결투 `moonduel`(멜티블러드, Fighting, 자리 57): 두 라운드 선취. 새로: 평면 2D 규칙 스위치(지금은 `sidestep` 필수), 2단 점프 · 공중 대시, 실드, 연쇄 1 회 제한, 투사체, 훈련 모드, 캐릭터 둘. 새 상태는 롤백이 싣게 `PROPERTY` 로 둔다. 다른 게임과 파일이 겹치지 않아 언제든 나란히 한다.
  - 항구 심부름꾼 `harborrunner`(GTA3, 런타임의 Law · Vehicle · Quest · Respawn, 자리 59): 제한 시간 안의 심부름 셋(배달 · 미행 · 도주). 디렉터는 `Samples/Hub` 에 두고 새 오픈월드 키트는 만들지 않는다.
- 게임 대조에서 미니게임에 배정하지 않은 것: 장신구 · 각인의 개수 단계 효과를 세트 효과(`EquipmentSetCatalog`)와 한 규칙으로 만든다. 가공 품질을 수확마다 다르게 하려면 품질을 아이템 정의에서 인벤토리 칸으로 올린다(골짜기의 품질 등급이 쓴다). 세력 영역과 여러 지점 순찰은 항구 심부름꾼에 필요할 때 런타임에 둔다.
- 게임 요소 줄을 모두 구현한다(사용자 지시 2026-12-24). 기능마다 단위 테스트 · 콘텐츠 연결 · `Expect` 시나리오를 만들고, 마지막에 preflight 를 돌린다. 갈래는 게임이 아니라 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더 …)으로 나눈다. 착수할 때 사용자가 말한 게임들에 그 시스템과 이어지는 특이 요소가 더 있는지 웹에서 검색해 빌릴 것을 함께 넣는다(사용자 지시 2026-12-24).
- ③ 의 범위(사용자 지시 2026-12-25): 폴더별 code-simplifier 는 `Source` 전체를 돌고 `new-api-names` 이름 검토, 컨벤션 위반 · 헤더 하나와 cpp 합치기 · 에셋 참조 guid · `module.json` · `clangd` 잔여를 함께 끝낸다. 문서의 나머지 줄도 "사용자에게 받을 것" · 보류 · 장비 없는 확인을 빼고 한다.
- `Scripts` · CMake 개편(사용자 지시 2026-12-25): 실행 · configure · 빌드 시간을 줄이고, 명령 · 린트 · 생성기 · 모듈 · 타깃 · 플랫폼을 더하고 빼고 바꿀 때 고칠 곳이 한 곳이다.
- `Scripts` 개편 2 단계(사용자 지시 2026-12-25 · 26. 1 단계인 폴더 · 데이터 · common 은 main 에 있다): 파일 하나에 명령 · 규칙 하나 제약 없이 주제별 파일과 공용 함수로 합친다. 테스트도 주제별 700 줄 안팎(25 파일 안팎)으로 모으고, 사본 · 죽은 코드를 지워 줄 수부터 줄인다. 함께 린트 · 훅 시간을 재고 줄인다(규칙 예산 50 ms. 훅은 대부분 프로세스를 띄우는 시간이다).
  - 폴더 의존 차례: common → network_sessions → generators → environment_setup → assets → lint → packaging → source_edit → verify. 네 갈래(generators · environment_setup · assets · packaging / lint · source_edit / verify / network_sessions)는 나란히 한다.
  - 목표 파일 수: network_sessions 4 · generators 7 · environment_setup 5 · assets 7 · packaging 5 · source_edit 6 · verify 15. lint 는 뼈대 4 와 `rules/` 8(cpp_types · cpp_statements · literal_rules · code_patterns · naming_rules · layers · file_rules · reference_rules).
  - 합치지 않는 것: `comment_refs` · `python_style`(캐시 판이 모듈 해시다), 린트와 `commit_message`.
  - 완료 조건: `lint --all` 결과 · 생성물(머리말 밖) · `Net.*` 항목 · 명령 이름이 그대로이고, CMake 의 `DEPENDS` · `ARG_SCRIPT` 경로가 맞다.
- 무료 상용 이용 가능 리소스를 웹에서 더 찾아 넣는다(사용자 지시 2026-12-25 "지금 너무 적어"). 라이선스는 FolderLayout "5 콘텐츠". 받은 것은 저장소 루트의 `AssetStaging/`(git 제외)에 두고, 쓰는 파일만 새 콘텐츠 배치에 들인다.
- 함수 · 형식 이름을 한 번에 바꾼다(사용자 지시 2026-12-25). 정한 이름 전부와 `SceneObject` → `GameObject`(파일 레코드는 `Node` 접미사, 씬 태그 `<entity>` 포함)를 code-simplifier 앞에 끝내, 같은 파일을 이름 때문에 다시 고치지 않는다.
- `Source` · `Test` 폴더 이동(2026-12-25 조사, 개명 뒤 `move-source`): 파일만 모인 큰 폴더를 기능별로 나눈다(`Engine/Audio` · `RHI` · `System/Config` · `Editor/Panels` 를 `Asset`/`Diagnostics`/`Level`/`Session`/`Settings` 로, `Dev` 를 영역별로), `Editor/Common` 을 `Editor/Base` · `Shell` 로 풀고 규칙(FolderLayout · EditorLayers · editor_layers.py)을 함께 고친다, `Engine/Net/Network` 를 `Net/HTTP` · `Net/Session` 으로(include 방향을 먼저 잰다), `Foundation/File` 을 `Foundation/AsyncFile` 로. 키트의 `Component/` 하위 폴더는 그대로 둔다.
  - 나눌 곳: `Audio` → Mix · Voice · Spatial · Asset, `Base` → Subsystem · Frame, `System/Config` → Pack · Net, `Scene` → Streaming, `RHI` → Resource · Command · Pipeline, 게임의 `Appearance` → Catalog · Component, `Inventory` → Shop · Currency · Item, `Progression` → Collection · Growth · Reputation, `Match` → HideSeek · BombMission, `Samples/Hub` → Net · Simulation · CardTable · Shooter3D · Component.
  - 합칠 작은 폴더: `Data/Compression` → `Foundation/Compression`, `Foundation/Object` → Base, 글꼴 백엔드 넷(FreeType · HarfBuzz · MSDF · SheenBidi) → `Text/Backend`, `Physics/Wind` → Field, `QuickSlot` → Inventory, `Frame/Screen` → PostProcess. `Stealth` · `Survival` 의 `Component/` 는 편다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 평평한 옛 `generated` · `Lib` · `Bin/Packs`, `ActiveGame.txt` · `ResolvedModules.txt`, 옛 `LocalState` · `DerivedData`)을 지우고 다시 쿠킹해 새 배치를 확인한다(preflight 뒤).
- 코딩 컨벤션 검사 결과를 고친다(사용자 지시 2026-12-25): C++ 확정 위반 2006 · 후보 3881(이름 접두사 · `ENUM()` 빠진 열거 · Internal 이름), `TargetMacroCheck.h` 오류 글의 옛 cmake 경로. 이름은 개명 일괄 뒤 남은 것을 다시 세고, 고친 규칙은 린트로 올린다. 셰이더의 낱말(고유 549) · 약어(58) · 꼴 3 곳은 콘텐츠를 옮긴 뒤 고친다. `Scripts/` 의 죽은 코드 · 중복 · 큰 파일 분해와 `Tools/DCC` 파이썬 4 파일도 함께 한다.
  - 많은 것부터(2026-12-25, 개명 전 수라 다시 센다): 이미 해시된 이름을 값으로 받기 375 · `ENUM()` 빠진 열거 327 · 목록 접두사 190 · Internal 이름 170 · 소유자 도우미를 풀어 쓴 호출 105 · 생성자 괄호 초기화 95 · 복수형 이름 92 · 포인터 접두사 81 · bool 접두사 73 · `Locked` 함수의 잠금 표시 73 · 버린 읽기 결과 49 · 지역 epsilon 47.
  - 고치기 전에 문서가 정할 것: `CppStyle.md` 의 상수뿐인 파일의 도우미 자리가 두 줄에서 다르다. 자유 `static` 금지는 "강제" 인데 린트가 보지 않는다. `outb` · `kb` · `t_` · 문자열 포인터 · 수학 상수의 접두사 예외가 없다.


- 프레임 나눠 처리: 이번 프레임에 끝낼 필요가 없는 일을 주기 · 예산으로 나눈다. 에디터 hierarchy 패널 · visualizer, 그다음 메시 LOD 고르기 · 먼 로컬 라이트의 동적 그림자 갱신(그림이 바뀌므로 골든 확인)을 잰다. 결정적 실행은 지금처럼 매 프레임 모두 한다.

- 패스 기록 비용: material_params 는 GPU 0.41 ms 인데 `RT.Packet.submitGraph` 0.90 ms 다. 일이 작은 패스까지 병렬로 나눈 비용을 재고 줄인다.
- LightGrid: DX12 0.49~0.85 ms 대 Vulkan 0.02 ms 의 원인(타임스탬프에 잡힌 큐 대기인지 실제 비용인지)을 가리고 고친다.
- 장면의 GPU 한계: instance_churn 의 ForwardOpaque 1.11 · DepthPrepass 0.89 ms 를 8000 개의 LOD · 삼각형 수로, locomotion_2d · townsfolk 의 ForwardOpaque · Shadow · MeshSkin 을 패스별로 줄인다.
- 게임 스레드 · 에디터: 애니메이션 평가(locomotion_2d 2.61 · townsfolk 1.33 ms), panels(규모 20 = 큐브 8000) `Editor.updateUI` 0.89 · GPUScene 갱신 0.37 ms.
- 깊이 · 그림자 패스의 읽는 정점 바이트와 프레임 시간을 dx12 에서 전 · 후로 잰다(스트림과 텍스처 채널 · 밉 보기는 main 에 있다. 남은 틈은 그림자를 끈 풀 36 → 12 B).
- 텍스처 칸 확인(역할 목록 · 넓힌 폭은 main 에 있다): DX11 · GL 가상 그림자 첫 실행, DX11 `outdoor/water_wake` 의 `RHI.ValidationHazard`, 웹 비 가림 첫 실행. 웹은 16 장 제한이라 머티리얼 텍스처가 많은 표면은 일부 기능을 읽지 않는다(쿠킹 로그 `ShaderCooker.WebTextureLoss`, 표는 Platform).
- 컴퓨트 셰이더 후보(사용자 질문 2026-12-24, 옮기기 전 · 후를 잰다): 먼 · 군중 캐릭터의 애니메이션 평가를 `instance_animation` 길로(소켓 · 루트 모션 · 히트 판정이 없는 것만), 인스턴스 메시 LOD 고르기를 `gpu_cull` 에 합치기. 새 기능은 처음부터 컴퓨트로: 군집 이웃 탐색, 눈 · 모래 도장(도장 수를 잰 뒤), 바다 파도 · 항적 · 물거품, 가닥 머리카락 · meshlet 컬링 · 가상 그림자 맵, 그림용 대량 입자(경험치 보석 등). 게임 판정(내비 군중 · 캐릭터 이동 · 탄도 · 붙잡는 힘장 · 트래픽)은 리플레이 · 서버 결정성 때문에 CPU 에 둔다.


- 게임 · 렌더 스레드가 겹친 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- Vulkan `GPU.DepthPrepass`: instance_churn 에서 DX12 892 대 Vulkan 1115 µs(`GPU.Frame` 차이 +0.28 ms 의 대부분). `robustBufferAccess` 는 원인이 아니다(끄고 1125). 다음은 깊이 이미지의 전송 usage, 렌더 패스 load · store · 레이아웃 전이 순서로 가린다.
- `Source` 전체를 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화 기준으로 리팩토링한다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다. 동작 설명이 어긋난 주석은 그 파일을 고칠 때 함께 고친다.
- clang-tidy 진단(`0ac0f77891` 의 preflight 비동기 tidy 에서 1234 건, `615899a010` 때 362 건)을 고치고, `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 구성(`Configuring done`)은 4.7~4.9 s 다(시작 21.8 s, 목표 5 s 이내 — 사용자 지시 2026-12-23). 더 없앨 수 있는 것(어림 실제 시간): 모듈 해석 · 도구 체인 `setup` 파이썬 실행을 `run-generators` 에 합친다(실행마다 시작 · import 0.1 s. 해석 인자 가운데 RHI 모듈 이름은 `run-generators` 가 내는 CookContract 에서 와서 파이썬이 직접 읽게 해야 한다) · 유니티 묶음 직접 배정 함수 1.0 s 는 층 타깃의 `Source` + `Test/Unit` 혼합을 풀어야(단위 테스트 별도 타깃) 없어진다. `Generating done` 4 s 는 따로 본다.
- 금지 이름 표(`_bannedNames` 9190 줄)를 줄인다(사용자 질문 2026-12-23). 개명 이력 줄은 옛 바탕 갈래를 합칠 때(`rename-symbol --reapply`)만 쓰므로, 병합 안 된 갈래가 없어지는 묶음 끝에 비운다(기록은 git). 다시 만들면 안 되는 모양은 낱말 · 구 규칙으로 올리고, 규칙으로 못 쓰는 것만 손으로 남긴다. `CLAUDE.md` · `NamingCpp.md` · `preflight` 의 해당 문장을 함께 고친다.
- codegraph 1.6.7(설치함)의 인덱스 반영 시간을 다시 잰다. MCP 서버를 다시 띄운 뒤 `%APPDATA%\npm\node_modules\@colbymchenry\.codegraph-*` 남은 폴더를 지운다.
- 캐릭터 8000: 개수 상한은 `w-crowdcap` 이 풀었다(병합 빌드 뒤 `RagdollHitZoneTest` · `GPUSpanPoolUploadTest.SkinInstance*` · `MeshLODSystemTest.OutOfViewPickMarksTheSkinResultOptional`, 래그돌이 바디를 놓고 다시 세우는 시나리오). 남은 몫: 8000 장면을 재고, 보이고 바뀐 유닛만 스키닝 · 팔레트(그 프레임의 뷰로 판정, 칸별 고정 구간과 지난 벌 유효 여부가 먼저), `GPUSkinPaletteCollector::collect` · 내비 `syncAgentsIntoCrowds` 의 전원 순회, 풀이 모자랄 때 화면 밖 캐릭터 그림자(애니메이션 LOD 의 그림자 닿음 판정을 메시 LOD 사본에 싣는다). 애니메이션 시간 단계는 매 프레임 그대로 둔다(루트 모션 · 알림의 결정성, `AnimationLODState.h`).
- 먼 구름 굽기 기본값(`gv_cloudFarBake`)을 통합 측정으로 정한다. 
- 게임 여러 개 구조(사용자 결정 2026-12-25): game 아래에 게임마다 폴더를 두고(지금 것은 hub) 그것을 인식한다. DLC 는 게임 폴더의 dlc 아래 이름별 폴더다. engine · common · editor · 게임 · DLC 뿌리는 모두 형식 · 묶음 · 파일의 같은 상대 경로를 쓴다(형식 · 묶음 이름이 서로 같다). 콘텐츠 뿌리 묶기와 함께 옮기고, 도메인 수집 · 게임 이름 상수 · 게임 프리셋의 팩 루트를 목록으로 바꾸고, 린트가 같은 모양을 지킨다.
- DLC 남은 몫: 스토어 SDK 의 소유 조회(그전까지 배포본은 DLC 를 붙이지 않는다, 견본 AppID 는 자리표시), 본편에 없는 셰이더 변형을 쓰는 DLC, 씬을 싣는 DLC 의 항상 담기 규칙 · 청크 나누기, 전용 서버의 DLC 마운트, 출시한 본편 빌드 기록과의 비교.
- Linux ARM64 서버 실기 확인(사용자 결정 2026-12-24, 전용 서버만. 트리플릿 · LLVM 도구 · 서버 프리셋은 main 에 있다): x64 에서 팩 · 리플레이를 만들고 → 장비에서 빌드 · 단위 테스트 → 리플레이 대조 → 패키지 서버 기동 → 클라이언트 접속.
- automation 배속(실행기 배속은 main 에 있다): 1 배속과 8 배속의 판정을 대조한다.
- 검증 전체를 20분 안으로 줄인다. 남은 느린 곳(2026-12-27 changed 보고서, 백엔드 합): 허브는 모의 진행 1044 초 · 시나리오 시작 751 초(570 항목, 편당 1.3 초) · 사진 대기 231 초, 에디터는 EditorWaitStable 837 초 · 단계 실행 626 초 · EditorSelfTest 265 초, 긴 프레임의 텍스처 올리기 80 초 · PSO 생성 64 초. 셰이더 · 배속을 고친 뒤 다시 재서 큰 것부터 줄인다. 클라이언트 배포 쿠킹은 씬 322 개를 모두 캐시에서 되쓴다(씬 단계 14.8 초, 2026-12-27).
- 서버 배포 쿠킹은 씬 322 · 프리팹 232 · 내비메시 17 · 현지화 67 을 모두 새로 굽는다(재사용 0, 전체 78 초, 2026-12-27) — 캐시가 안 맞는 까닭을 찾는다.
- 배포 팩 폴더: 쿠커가 옛 배치의 팩을 지우지 않는다(2026-12-27 `Packs` 바로 아래 40 개 638 MB 가 남아 있었다) — 출력 폴더에서 장부 밖 팩을 지우게 고친다. 같은 묶음에서 빈 폴더도 없앤다.
  - 배포 빌드에도 `Bin/Modules/<성격>` 빈 폴더가 생긴다(`cmake/Modules/Build/OutputLayout.cmake:178-180` 이 모든 구성에서 만든다) — 정적 배포에서는 만들지 않는다.
  - 배포 구성에서는 `Bin/ThirdParty` 도 만들지 않는다(클라이언트 · 서버 DLL 0 개) — Windows 부트스트랩의 폴더 등록과 쿠킹 지문(`--binaries`)이 폴더가 없는 경우를 받게 함께 고친다(`OutputLayout.cmake:176-177`).
- 빈 캐시 셰이더 전체 굽기 약 13 분(2026-12-27, 3,548 건 · 컴파일 합 9,687 초 중 appearance_lit 3,961 초) — push 뒤 변형 수부터 줄인다.
- 시나리오 실행 시간을 줄인다(사용자 지시 2026-12-24): 단계별 시간을 재서 느린 것부터 고치고, 긴 고정 진행은 조건 대기로 바꾸고 작은 시나리오는 모은다. 게임 걸음(프레임 시간)은 그대로 둔다. 2026-12-27 에디터 체인 564 항목 실측(4 백엔드 합 2,074 초): 대기(`held`) 45 % · 단계 실행 33 % · 시작 14 % · 배속되는 모의 전용 프레임 7 %. 가장 긴 대기는 `EditorWaitStable`(몇 프레임에 10 초 넘게 — 긴 프레임이 무엇인지 먼저 잰다)과 `WaitUntil`(넷 · 독립 실행 플레이 수백 프레임)이다. 모을 후보는 `<Launch>` 가 같고 골든이 없는 작은 시나리오 12 묶음 · 44 편이다(`shooter_3d` · `cloud_step` · `star_skirmish` 부터. 앞 단계가 씬을 바꿔 뒤 판정에 닿는지 돌려 본다).
- 시나리오 전수 점검(사용자 지시 2026-12-25): 코드의 기능(키트 · 런타임 · 엔진 · 에디터 · 온라인)과 사용자가 요청한 기능 목록을 대조해, 누락됐다가 넣은 기능까지 결과를 `Expect` 로 단언하는 시나리오가 있게 한다. 파일만 있고 단언이 없으면 없는 것으로 친다. 구현이 없는 요청 기능은 구현한다. `Source/Core` · `Source/Foundation`(리플렉션) · `Source/Dev` · `Source/Host/App` · `Source/Programs` 도 대조한다(사용자 지적 2026-12-25). 화면이 없는 층은 시나리오 대신 결과를 단언하는 단위 테스트 · 벤치로 본다.
- 부하 테스트 개편(사용자 지시 2026-12-25, 성능 최적화와 결함 찾기 겸용): 공통 틀 하나로 규모 두 단계 이상(N · 4N)의 증가율, 도중 생성 · 삭제 반복, 여러 시스템을 겹친 장면, 로그 오류 · 메모리 증가 · 종료 누수 판정을 둔다. 검증 층 · 교착 탐지는 시간 측정과 다른 실행으로 돌린다. 대조에서 비용이 개체 수에 따라 느는 기능을 모두 담고, 잰 값으로 고친 뒤 다시 잰다. 틀과 시나리오는 main 에 있다. 남은 몫: `load-budget fill`, 누수 한도 실측, `characters` · `locomotion_2d` · `townsfolk` · `appearance_churn` 의 애니메이션 LOD 를 끄고 다시 재기.
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부.

- 병합 빌드 뒤 돌려 보며 값을 정해 채울 시나리오 단언(`w-scengaps` 가 못 채운 것): 미니게임의 정해진 승 · 패(mecharena · klondike · kitdemo_hook · kitdemo_respawn · kitdemo_platformercombat · bombmission · cardrun · hiddenrole · monstercollector · kitdemo_tactics · kartreef · kartsplit · shooter3d_raid · world_boss · floormatch), survivalhorde 이기는 판, courtcase 전용 시나리오.
- 장비에 낀 아이템의 태그 수로 거는 단계 효과(`IEquipmentSetLookup` 을 넓힌다).

- 평원 씬의 주인공 id `arthur` · `john` 은 참고한 게임의 인물 이름이다. 새 이름으로 바꾼다(이름 일괄 개명과 함께).

- 개명 · 폴더 이동 준비(2026-12-27 조사, 기준 w-integ `73cf93adf9a`): `SceneObject` → `GameObject` 와 `ModuleManager` → `GameHost` 는 끝났다(잔여 `resetSceneObjects` · 테스트 케이스 1). 남은 이름은 `naming-words` 기준선 57 개 · 46 파일. 폴더 이동은 Source 파일 548 개 + `Editor/Panels` · `Editor/Common` 폴더 단위 표가 세션 보고 `reports/rename-plan.md` 에 있다(파일 배정은 이름만 본 제안). 먼저 풀 것: `Engine/Data/Compression` 이동은 CMake 의 압축 라이브러리 연결을 먼저 옮긴다, `Editor/Common` 분리는 `layer_rules.py` · `EditorLayers.toml` 변경이다, `RestaurantSim` → `RestaurantSimulation` 은 기존 이름과 겹친다, `eraseAt` · `erasePrefix` 는 전체 치환 불가.

## 00-1. 병합 대기 갈래(main 에 들어가면 그 줄을 지운다)

- `w-linuxrsync`(`8130e523db4`): 리눅스 검증 클론을 rsync 로 맞춰 커밋 전 수정도 짓고, 깨끗한 트리의 결과만 커밋 통과로 기록한다(사용자 지시 2026-12-27, push 뒤 병합).
- `w-gpuvertex`(`c395d081ed9`, 컴파일 전이다): 셰이더 메시지를 정점 · 헐 · 도메인 · 지오메트리 단계에서도 찍는다(main 을 합쳐 두었다, push 뒤 병합. `gpu_message_stages` 시나리오와 DX11 골든을 본다).
- `w-chainmerge`(`0ded1fedcbd`): 시나리오 앱 항목 89 개를 57 개로 합친다(push 뒤 병합. 부하 항목 이름에서 `.x<규모>` 가 빠져 첫 검증은 `--full`, 이 문서의 `hierarchy.x20` 표기도 함께 고친다).
- `w-fix-prefabpanel`(`792f2901555`): 패널 모두 초기화가 시작 때 열린 패널을 다시 연다(단위 테스트 있음, 컴파일 전이다. 합친 뒤 에디터 체인을 돈다).
- `w-sharedlock`(`8c48eabec0e`): 공유 파일 잠금 파일을 256 개로 묶는다(임시 폴더에 31 만 개 쌓임, push 뒤 병합).

## 0. 1 ms 측정(큰 것부터, 전후 값을 적는다)

- 1 ms 에 가깝거나 넘는 구간을 줄일 수 있는 만큼 줄인다(Release · D3D12, load 시나리오, 2026-12-23 재측정):
  - `GT.Scene.serviceJob.SceneNavigationSubsystem` 3.2 ms · 그 안의 `GT.Navigation.waitCrowd` 2.8 ms(`nav_crowd`)
  - `GT.Editor.publishDrawSnapshot` 2.5 ms · `GT.Editor.step.panels` 1.1 ms(`panels`, 규모 20)
  - `GT.Physics.moveCharacters` 2.3 ms(`character_move`, 개수 비례, 감시)
  - `GT.Animation.evaluate` 1.8 ms(`townsfolk`) · 1.4 ms(`appearance_churn` 50 명)
  - `RT.Packet.submitGraph` 1.4 ~ 1.7 ms(안쪽 스코프로 나눠 본다)
  - `RT.PrepareHook`: 지난 값 1.9 ms. 이번 load 보고에는 없어 어느 실행에서 도는지부터 본다(에디터 실행)
  - `CharacterAppearanceComponent` 틱: 지난 값 6.7 ms CPU 합(400 명)을 같은 조건으로 다시 잰다
- load 시나리오가 밟지 않는 게임플레이 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` 를 벤치를 더한 커밋과 풀 칸 순서를 바꾼 뒤에서 돌려 전 · 후를 잰다.
- 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.
- `ui_widgets` 의 `Job.UI.Paint`(분할 전 2.15 ms)를 다시 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 2026-12-26 에 합친 갈래의 확인(병합 때는 컴파일만 했다): 배틀로얄 시나리오 전부와 상태 줄 BREATH 가 HUD 600 px 칸에 드는지, `testbed/water_wake` 를 모든 백엔드로(항적 모양은 옛 그림과 견준다), `harvest_valley_gather` · `sea_voyage/deck`, 대시 시나리오의 거리 문턱, `content_thumbnails` 시간과 썸네일 그림, 글꼴 교체 뒤 골든 재기록. 채우지 못한 시나리오는 실행 값을 재서 채운다(화면 분할 둘째 사용자 이탈 · 클론다이크 이기는 씨앗 · 슈터 과열 · 엄폐와 근접 · 망토 · 병동 수확, JRPG 의 도망 · 패배 · 부활 · 살펴보기, 사냥 흥정 결렬, 서부의 휘파람 · 날씨 · 명예 가격 · 상점, 서식지 상실, 틸트 시프트). `StatBlock` 을 변수에 담아 읽는 이름(JRPGParty · TrampolineArena)을 상수로 옮긴다. 렌더 기법 넷은 셰이더를 다시 굽고 새 골든을 뜨며, `forward_multisample` 시나리오를 Vulkan 검증 레이어 · D3D12 디버그 레이어로 돌린다. 자기 몸 예측은 라우터 · `TestHubServerLink` 테스트와 세 게임의 클라이언트 시나리오, 마을 규칙은 `DataCatalogReferencesTest.FieldTableMatchesReflection` · `kit_demo_rogue` · `harvest_valley_family`, `imported` 제거는 재임포트로 스탬프 말고 바뀌는 파일 · 팩 쿠킹, 리눅스는 다시 지어 단위 테스트(`shader_authoring_graph` 골든 없음, Debug 긴 테스트의 30 초 시한이 남았다).
- 진행 파일 이름 칸(`_progressFile`, 갈래 w-starroad `d492da6ccb9`): 파일까지 쓰는 저장 · 읽기 왕복 테스트를 더하고, 빈 칸이 오류 로그만 남기는 디렉터는 JRPG 처럼 판을 열지 않게 한다.
- 고철 원정(갈래 w-scraprun `eb1e4a766ef`)의 남은 것: 벽 · 엄폐물이 시야와 탄을 막기, 방어구 장비 칸, 자동 플레이 명령 생성기, 전용 모델 · 그림 · 음악, 시나리오 시간과 `LoadBudgets.json` 줄.
- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. `engine/automation/editor/flowterrain` 의 카메라가 바뀌었는지 본다.
- 처음 확인할 것: `linux-verify` 의 TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`. `cmake --build --preset Android-Release` 의 Android 전용 TU. `passvisibility` · `vfxgpumeshslots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사. `load/locomotion2d` 가 8 명을 그리는지.
- 그림을 본다: `camerashake`, 메시 모디파이어 노이즈(`engine/automation/editor/meshmodifiers`), RigIK 방향 -q(`engine/automation/editor/rigdebugpanel` · `kaykitrig`), TAA(`taalinegrid`) · 구름 기록 칸(`skyclouds`), 픽셀 마을 `walk_Down`(`pixeltown_slice`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 웹 · Android 링크를 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다.
- 네 백엔드 체인을 `-scenario-backends=all -rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-package-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다. 그룹 0 을 명시 레이아웃 · 동적 오프셋으로 바꿨다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1`(되돌림 끔, mimalloc 3.5.3 기본 1000 ms)을 주고 다시 잰다. 그래서 빨라지면 해제 뒤 새 블록의 첫 쓰기 페이지 폴트가 원인이니 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳, 빌드하며).
- 쓰기 입구 비용을 잰다: `App -scenario=engine/automation/editor/saveroundtripcatalog.scenario.xml -EnableEditor -unattended` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`canReach` · `isUnder` 의 `resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다(쓰기 문 서명을 상태를 쥐는 델리게이트로).
- `py -3 -m Scripts server-image` 를 돌린다.
- `App -renderdoc` 로 뜬 dx12 · vk 캡처(`<DevCommand line="renderdoc.capture"/>`, `-unattended` 없이)에 `py -3 -m Scripts render-doc-inspect --png` 를 돌려 패스 트리 · 마지막 드로우 그림이 나오는지 본다(처음 띄울 때 qrenderdoc 분석 동의 창에 한 번 답한다).
- 임포트 산출물을 Content 로 옮긴 뒤(커밋 05a813673e) 남은 확인: 에디터 콘텐츠 브라우저 시나리오(`contentbrowser` · `savedsearch` · `placement` · `flowedit` · `selectionsync` — `content.open game/testbed/models`)를 돌린다. 이어서 `App --gather-text` 결과를 커밋한다.
- 슈터 적 풀링: `shooter3d_enemydeath` · `shooter3d_dismemberment` · `shooter3d_effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 넣는다(`impostor.hlsl` 은 깊이를 내지 않는다).
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.GameObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 세 판으로 견준다. (2) 지금(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.
- `py -3 -m Scripts import-assets --textures` · `--models` 로 산출물(`pixel_gallery` 텍스처, 놀이공원 손님 메시 · 손님 · RTS 임포스터 아틀라스, 사슴 · 늑대)을 만들어 커밋한다.
- `wild_west_heist` · `wild_west_ecology` · `wild_west_wildlife` · `voxel_craft_island` 시나리오를 돌리고 사슴 · 늑대의 방향 · 크기 · 색을 본다.
- 후처리 머티리얼 없는 씬 · 대신/뒤 머티리얼 · HDR(FSR 유무) · `screen_rotation` 캡처 · 렌더 텍스처 뷰를 돌린다.
- 포워드 계열 · `lane_battle` ridge · `meadow_village_housing` 의 house 4 개 골든을 다시 뜬다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- 리눅스에서만 드러나는 빌드 결함을 Windows 에서 먼저 막는다(사용자 지적 2026-12-26, 같은 모양이 되풀이된다): `FUNCTION` · `PROPERTY` 앞뒤의 `[[nodiscard]]` 순서는 커밋 린트로, 유니티 빌드가 가리는 빠진 include 는 유니티를 끈 컴파일을 통합에 넣는 비용을 재서 정한다. `w-linuxbuild` 병합 뒤.
- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-package-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 사용자에게 받을 것

- 에셋(받으면 쓰는 파일만 `Content/common/raw/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/resource/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 확률 상품의 연령 검사: 연령 기록이 기기에만 있어 클라이언트에서만 한다. 서버가 거절하려면 연령 정보를 서버에 모아야 한다(개인정보) — 모을지 정해 주면 구현한다.
- 캐시 상점의 실제 결제 연동: 구현 전에 사용자에게 묻는다(지금은 개발 다리 "dev").
