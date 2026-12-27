# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 000. 다음 세션이 먼저 할 일(이 절이 아래의 차례 줄보다 앞선다)

- 사용자 지시(2026-12-27 밤): 계속 진행하고 리팩토링 · code-simplifier · 이름 변경까지 모두 마무리한다. 차례: 남은 갈래 병합 → 메인 폴더 빌드(Ninja-Release · Debug 오류 · 경고 0) → 이름 일괄 개명 · 폴더 이동(아래 「개명 · 폴더 이동 준비」 줄) → 폴더별 code-simplifier → preflight → push.
- 멈춘 묶음 검증을 잇고 push 한다. `35a7575be40` 까지 `changed` 가 통과했다(진 것 0 · 통과 12, 앞 실행의 통과를 이어 ctest 항목 66 · 체인 단계 995). 남은 것은 build 의 `shipping-check` 하나와 cpu · gpu-release · load 다. push 는 하나도 하지 않았다. 차례: 아래 두 결함을 고쳐 커밋 → `bash Scripts/verify/preflight.sh --no-linux`(통과한 항목은 건너뛴다) → 끝 줄 `WINDOWS_OK=<sha>` 의 sha 만 push(스킬 `preflight` 4 단계) → 「00-1」 의 갈래를 합친다.
- 차례(사용자 질문 2026-12-26): ① push 뒤 시나리오 · 골든을 돌려 기준선을 만든다 → ② 시험 틀 개편 → ③ 지우기 · 합치기(기능 갈래를 띄우지 않는다) → ④ 미니게임 공통 부품 → ⑤ 성능 측정 · 최적화 → ⑥ 미니게임을 하나씩.
- ⑤ 성능 측정에서 Verify.json `_loadBlocksPush` 를 1 로 되돌린다(사용자 지시 2026-12-27). 2026-12-27 `fe77d50d2be` load 는 92 건 초과다(`build/Verify/loadbudget.log`: 시간 지표는 작업자와 함께 재서 다시 재고, UI 메모리 0 → 2.4 MB · 편집기 시작 할당 83 → 172 회 같은 메모리 · 할당은 원인을 가려 고치거나 그 줄만 다시 채운다).
- 폴더를 가로지르는 조사: 확장 지점(enum · 등록 표 · 메시지 · 패스 · 설정)마다 하나를 더할 때 고치는 곳을 세어 1 로 줄인다(case 줄 4,961 · enum 523 · if 비교 2,952 줄은 후보이고 분류 전이다). `CommonStructures.md` 가 실제와 맞는지도 본다.
  - 2 로 남은 것(2026-12-27 `w-shaderlang`): `WatchRule` · `TamerComponent::Action`(목록 + PROPERTY 칸)은 `Scripts/source_edit/reflection_schema.py` 의 `_read_members` 가 목록 매크로로 낸 칸을 펴고 리플렉션 파서가 매크로 안 `PROPERTY` 를 읽어야 1 이 된다. 플랫폼을 값만 고르려고 `#elif` 로 나열한 3 곳(`RHIBackendInfo.h`)은 툴체인이 따옴표 없는 플랫폼 토큰을 줘야 한 줄이 된다. `PawnComponent::findOwnerButton` 호출 33 곳(30 파일)은 버튼 이름과 찾은 번호를 함께 든 반사 값 형식이 필요하다. `MaterialPacking.cpp` 의 크기 → 셰이더 타입 갈래는 목록의 크기 칸과 같은 사실을 다시 적는다.
  - 같은 구조로 남은 표(2026-12-27 `w-extpoints2`): 열거와 표를 따로 적고 `EnumArray::makeKeyed` · `isEnumKeyedTableOrdered` 로 맞추는 곳이 191 곳 104 파일이다(RHI 백엔드에 많다: `GPUCullShader.h` 18 · `ICacheStore.cpp` 14 · `WebGPURHIUtil.h` 8 · `VulkanRHIUtil.h` 7 · `OpenGLRHICommandContext.cpp` 7). 1 로 줄이지 않은 넷(CMake 명단 · 띠 구조 버퍼 · `WatchRule` · `TamerComponent::Action`)과 손 표 단언 7 곳이 남는다. 끝 쉼표 일괄 커밋 `eac96a22a6b`(590 파일)는 컴파일된 적이 없어 병합 빌드에서 본다.
- 렌더 패스를 XML 정의로 끝낸다(사용자 지시 2026-11-26 · 12-26): C++ 에는 실행 원형(지오메트리 · 풀스크린 · 컴퓨트 · 복사)만 둔다. 종류 열거는 지웠고(종류 표의 줄 이름이 열쇠) 표 87 줄은 `default.passkinds.xml` 로 갔으며 종류 이름 비교 41 줄 가운데 39 줄은 표의 칸으로 옮겼다. 남은 몫: 새 원형 = 새 파일 하나 · 중앙 수정 0, 이름 비교 2 줄(쿠커의 디퍼드 타일 변형 `ShaderCookRequestCollector.cpp` · 컴퓨트 구현의 엔진 상수 고르기 `FrameRecorder.cpp`), 4 백엔드 골든 동일.
- 빌드 스크립트(CMake)를 `Scripts` 처럼 단순화한다(고칠 곳 1, Debug · Release · Shipping 통과). 조사한 중복 · 과분할은 main 에서 대부분 합쳤다. 남은 몫: `cmake/Modules/Build` 의 평평한 29 파일을 하는 일별로 나눌지 정하기, `Generating done` 4 초를 옵션을 하나씩 바꿔 가며 재기, 키트 DLL 배포(POST_BUILD)가 줄 서는 비용.
- `Scripts/<폴더>/tests` 를 `Test/Scripts/<폴더>` 로 옮긴다.
- 시나리오 시간이 늘었는지 확인한다(사용자 지적 2026-12-27): 2026-12-26 통과 실행은 과거 중앙값 대비 백엔드별 중앙 배율 0.95~1.04 · 합계 +20%, 2 배 이상 168 건. 큰 것 가운데 `screen_adapt` · `wild_west_arrival_cut` 은 체인 첫 단계라 앱 시작 시간이 붙은 값이고(보고 `timeline.startMilliseconds`), `hub_portals`(23 → 91 초)는 시나리오가 451 → 748 줄로 늘었으며 91 초 중 60 초가 시계를 세운 시간(그중 `Assets.Pending` 이 2,358 프레임 중 1,474)이다. 남은 결함 후보는 OpenGL 앱 시작이다(중앙 2.4 초 · p90 7.2 초 · 최대 83 초, DX11 은 1.6 · 2.9 · 8 초. `screen_adapt` OpenGL 로그에 9.6 초 · 4.6 초 빈 구간). 로그 집계: 시작 구간의 2 초 넘는 멈춤이 GL 92 번 · 376 초, DX12 · Vulkan 2 번씩, DX11 0 번. 멈춤 직전 줄은 `OpenGL.GLDebugPerformance` 이고, 프로그램 새 빌드(185 개 · 246 초)는 멈춤 수를 가르지 못했다. push 뒤 검증 층(GL 디버그 콘텍스트)을 끄고 켜며 잰다. `verify-history report` 의 `app_suspend` · `material_library` 추세는 12-22~23 기록이다. 시나리오 실행은 검증 층 · DRED · GPU 빵부스러기를 켜고 돈다(로그). `changed` 단계의 `load_check` 48 분도 본다.
- 전체 검증을 20 분 안으로(사용자 결정 2026-12-27). 아직 못 맞췄다. 2026-12-27 실측: build 9 분 42 초(다 이어 받으면 3 분 35 초), changed 약 24 분(그중 새 시나리오의 결정성 확인 약 16 분을 하나씩 돈다, 진 5 개만 다시 돌면 3 분 57 초), cpu · gpu-release · load 는 이 묶음에서 재지 못했다. 단계마다 시간을 적고 병렬(구성별 빌드 · 시나리오 프로세스 · 백엔드), 증분, 통과 건너뛰기, 층 나누기(모든 백엔드 × 검증 레이어를 상시에서 빼기)로 줄인다.
  - 검증 입력 가르기의 남은 것(2026-12-27 `w-verifyinput`): 테스트 파일을 함께 고친 커밋은 build · cpu 는 건너뛰지만 gpu-release 가 돌고, 그때 시나리오 없는 항목 전부(C++ 단위 포함)를 돈다 — `stage_scope.read_gpu_plan` 이 바뀐 입력이 자체 테스트뿐이면 명령줄에 그 파일이 든 `Scripts.*` 항목만 고르게 한다(지운 파일도 보게 `list_changed_between` 으로 판정). 자체 테스트가 import 하는 모듈만 고친 커밋의 자체 테스트는 그 묶음이 아니라 다음 gpu-release 실행에서 돈다.
- 셰이더 IntelliSense(사용자 요청 2026-12-27): 언어 분석은 직접 만들지 않고 기존 HLSL 언어 서버를 쓴다(clangd + `compile_commands` 와 같은 구조). `shader-assist` 가 쿠커의 컴파일 계획에서 include 폴더 · define 을 뽑아 서버 설정을 만든다. 서버는 shader-validator(MIT, DXC 진단, 변형별 `defines` · `includes`)로 고른다 — Slang 확장은 define 이 전역(`slang.predefinedMacros`)뿐이라 퍼뮤테이션을 못 담는다. 도입 때 확인할 것: 변형 JSON 을 워크스페이스에서 자동으로 읽는지(README 에 없다), 우리 셰이더의 오진 수, FXC 전용 문법. `shader-assist` 의 이동 · 호버는 서버가 덮으면 지운다.
  - 남은 확인(2026-12-27 `w-shaderls`): 서버를 실제로 띄워 오진 수를 잰다(지금 수는 같은 인자로 dxc 를 돌린 대용 측정이다). 변형 올리기 · 서버 다시 띄우기(`Tools/shader-assist/Source/Extension.js`)는 어떤 테스트도 지나지 않는다. `Tools/launch-args/Tests/CatalogScannerTest.js` 의 같은 모양 2 곳은 RHI 백엔드를 더하면 진다.
- 태그 없는 메모리(`Unknown`): 태그를 빠뜨릴 수 없는 구조와 외부 라이브러리 연결은 main 에 있다. `Scenario.engine.editor.load.hierarchy`(규모 20)(지난 값 56 MB · 17.5 % · 110,387 블록)을 다시 재서 남은 출처를 고치고, `Unknown` 비율 상한을 부하 예산에 더한다.
- 메모리 태그 예산 다시 재기: 캐시 · 풀 · RHI 장치의 안쪽 표가 제 태그를 가져 태그별 분포가 바뀌었다(Scene · UI · Physics · RenderCPU 가 늘고 Game · Editor · Texture · Mesh · Material 이 준다). `_memoryBudget`(UI 64 MB · Physics 128 MB · Scene 512 MB)과 부하 예산의 태그 값을 통합에서 다시 잰다. 기록 경로의 구간 쓰기마다 드는 태그 읽기 1 · 쓰기 2 가 부하 측정에서 보이면 `writeConstantBufferSlice` 를 열쇠에서 뗀다.
- 시험 틀 · 시나리오 전면 개편(단위 테스트 2,145 파일 · 시나리오 1,124 개): 시간 · 흔들림 · 중복을 재고 층을 나눈다. 빠지는 단언 0. Net 두 프로세스 항목은 전용 서버가 있으면 프레임 장벽이 실제 속도로 묶는다(`paced=True`) — 시작 · 대기 비중을 재고, 서버 만료 · 저장소 · 해시를 장벽 시계에 태워 배속한다(사용자 질문 2026-12-27).
- 천 부하(cloth x16)의 물리 비용(18.9 ms, 48 fps)을 줄인 뒤 기준 층의 최소 fps 를 30 에서 60 으로 올린다(2026-12-27 `w-loadbudget`).
- 지난 작업자 보고에서 옮긴 작은 남은 몫(코드로 남은 것을 확인했다):
  - `gv_timeScale` 을 4 로 직접 거는 시나리오의 남은 4 곳(`rendering/auto_exposure` 2 · `avatar/character_surface` 2)을 실행기 배속으로 옮긴다. `auto_exposure` 는 GPU 가 되읽은 노출 적응을 그리며 기다려 실행기가 그린 프레임에 배속을 걸어야 하고, `character_surface` 는 놓이는 걸음이 골든(rain · snow) 포즈를 정해 골든을 다시 찍어야 한다.
- 재서 정할 성능 후보(지난 작업자 보고): 인스펙터의 여러 개 고르기가 결정적 실행에서 프레임마다 모든 값을 견준다(어림 49 ms). 내비 8000 명의 직렬 훑기(Detour 안 5 곳과 `syncAgentsIntoCrowds`). 비동기 컴퓨트로 나눈 이득(`-gv_asyncCompute=0` 과 비교). GPUScene 의 배치 값을 매 프레임 다시 계산하는 비용. `collectActiveMeshes` · `updateLOD` · `updateCrowd` · 팔레트 수집의 직렬 구간.

## 00. 진행 중인 물결

- 이 세션 한정(사용자 지시 2026-12-27): 작업자는 모두 fable, 상한 16. 세션이 끝나면 이 줄과 `HookRules.json` `_agentPrompt.kinds` 의 fable 등급을 지운다.
- 2026-12-27 18시 Fable 한도로 멈췄던 작업자는 한도가 풀려 같은 날 모두 다시 깨웠다. 멈춘 동안의 갈래는 안전 검토 없이 끝난 것이라 병합 전에 diff 를 읽는다.
- push 와 별개로 밀린 일도 함께 진행한다(사용자 지시 2026-12-27). 작업자는 워크트리에 커밋만 하고, 병합은 push 뒤에 한다.
- 도는 갈래(2026-12-27): `w-replaydiverge` · `w-passxml` · `w-editortables` · `w-enumtables` · `w-cookpacks` · `w-leftovers` · `w-memtags` · `w-scriptsphase2` · `w-cmakesimplify` · `w-freeassets` · `w-dlcrest` · `w-crowdcap` · `w-gamelayout` · `w-gunhands` · `w-netlaunch`(Net 세션 참가자를 함께 띄운다) · `w-nettimeout`(net_pair 시나리오의 벽시계 시한 대기를 프레임 · 게임 초 시한으로).
- 끝나 병합을 기다리는 갈래(push 뒤): `w-docrules` · `w-gamehost` · `w-platformfolders` · `w-shaderserver`(서버 실행 확인 안 됨, 병합 뒤 편집기에 shader-validator 를 설치해 본다) · `w-preflightskip`.
- 조사 보고(세션 scratchpad `reports/`): 시나리오 누락(`survey-scenarios.md`) · 시험 틀 개편 10 작업(`survey-testframe.md`) · 게임 요소(`research-games.md`, 던그리드 출처를 못 읽었다).
- 이름 일괄 개명 · 폴더 이동 · 컨벤션 위반 · code-simplifier 는 위 갈래를 합친 뒤에 한다(거의 모든 파일이 겹친다). 미니게임은 위 차례 줄의 ⑥ 이다.

- 게임 추가(사용자 지시 2026-12-26): 이 세션에서 말한 게임을 모두 허브 월드 미니게임으로 넣는다 — 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight 시리즈 · SD건담 G 제네레이션 이터널 스타일. 조사 → 키트 대조 → 게임별 설계 → 구현. 이름 · 캐릭터 · 기체 · 그림 · 맵 · 음악은 새로 만든다.
- 남은 미니게임(공통 선행 · 지하 등불 · 종루는 main). 차례: 철갑 전선 → 골짜기 → 가라앉은 사원 → 가면 릴레이 → 별길 순례 → 마지막 야영지 → 고철 원정 → 달빛 결투 → 항구 심부름꾼. 지하 등불의 새 모델 · 그림 · 음악은 임포트 몫이다.
  - 모든 게임 공통: `hub.minigames.xml` 한 줄 · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오(이기는 판 · 지는 판) · `hub_portals` 자리 확인. 새 규칙은 기본 꺼짐, 배포 전 저장 판은 0 그대로다(CppStyle "Constants"). 뽑기는 게임 안 재화만 쓴다.
  - 종루 `belfryrun` 의 남은 몫: 음식 · 축복 이름과 컷신 글의 현지화(규칙에 `.actionplatformer.xml` · `.runupgrades.xml` 이 없다. 키트의 다른 판도 같다), 전용 음악 · 모델.
  - 골짜기 `valleyrestore`(스타듀밸리, Farming, 자리 67): `harvest_valley/farm.scene.xml` 을 물려받는다. 첫 계절 안에 복구 셋(다리 · 물뿌리개 · 곡괭이)이면 이긴다. 새로: 품질 등급과 가공 · 선물의 품질 조건, 과수, 편지함(`DelayedResultComponent`), 축제 장면. 첫 조각은 맵과 조건 데이터.
  - 별길 순례 `starroad`(악튜러스, ClassicJRPG, 자리 52): 턴제(`JRPGBattle`). 새로: 카메라 각도로 클립을 고르는 방향 스프라이트 컴포넌트, 3D 마을 · 던전 맵, 걸은 거리로 정하는 3D 필드 조우, 세계 지도에서 골라 가기.
- 게임 대조에서 미니게임에 배정하지 않은 것: 가공 품질을 수확마다 다르게 하려면 품질을 아이템 정의에서 인벤토리 칸으로 올린다(골짜기의 품질 등급이 쓴다). 세력 영역과 여러 지점 순찰은 항구 심부름꾼에 필요할 때 런타임에 둔다.
  - 아이템 품질의 남은 것(2026-12-27 `w-slotleft`): 거점 창고의 품질별 재고 · 운송 · 값은 수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때 `EstateStock` · `EstateShipment` 의 키에 품질을 더한다. `EconomyBalanceSyncUtil::applyToInventory` 는 운영 호출이 0 곳이라(테스트만 부른다) 지우거나 잇는다.
- 게임 요소 줄을 모두 구현한다(사용자 지시 2026-12-24). 기능마다 단위 테스트 · 콘텐츠 연결 · `Expect` 시나리오를 만들고, 마지막에 preflight 를 돌린다. 갈래는 게임이 아니라 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더 …)으로 나눈다. 착수할 때 사용자가 말한 게임들에 그 시스템과 이어지는 특이 요소가 더 있는지 웹에서 검색해 빌릴 것을 함께 넣는다(사용자 지시 2026-12-24).
- 게임 조사에서 나온 줄(2026-12-27 디컴파일 저장소 넷 · 던그리드 · 스컬 대조, 새 규칙은 기본 꺼짐). 앞 넷은 한 묶음이다(`RunUpgradeCatalog` · `ActionRogueDef`):
  - 아이템에서 오지 않는 태그 수(각인 고정 · 개조): `RunBuild` 에 태그별 덧수 한 벌, `countTag` 가 더하고 `validateTags` 의 상한이 덧수 한도를 본다. 쓰는 게임은 가면 릴레이.
  - 깬 열기의 보상: `_heatCleared` 가 오를 때 한 번 주는 보상 줄(영구 강화 재화 · 새 선택지 열기). 지금 `_heatCleared` 는 저장만 되고 읽는 규칙이 없다.
  - 풀 열기: 판의 선택지가 영구 강화를 선행으로 걸 수 있게 `roll` 에 영구 벌을 함께 넘긴다.
  - 귀환 금화 상한: `ActionRogueDef` 에 상한 칸, `captureProgress` 가 자른다. 상한은 영구 강화 능력치로 올린다.
  - 로그라이트 콘텐츠 규칙 넷을 `docs/agents/Gameplay.md` 한 곳에 적는다: 태그 단계는 4 개 안팎에서 끝낸다 · 영구 강화는 기본 능력치 위주로 두고 필수 유틸은 처음부터 준다 · 음식은 회복과 능력치를 한 벌로 · 재사용 대기 보정은 속도로 적는다.
  - 버린 가면이 남은 가면을 올린다(가면 릴레이가 main 에 들어간 뒤): `ActionMaskDef` 에 랭크와 `<PerRank>`.
  - 채우다 만 태그를 미는 뽑기: `roll` 에 이미 가진 태그의 선택지 가중치 배율 칸 하나.
  - 깃발의 수명 범위: `*.flags.xml` 선언에 수명(영구 · 판 · 방) 칸. 미니게임이 끝날 때 손으로 지우는 깃발이 있는지 먼저 센다.
  - 임무가 만든 것의 치움 목록: 항구 심부름꾼의 단계 걸기 · 실패 처리에서 손으로 치우는 것을 목록 하나로. 둘째 임무형 미니게임이 생길 때 한다.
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
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 평평한 옛 `generated` · `Lib` · `Bin/Packs`, `ActiveGame.txt` · `ResolvedModules.txt`, 옛 `LocalState` · `DerivedData`, 아무도 읽지 않는 쿠킹 장부 `Intermediate/Cook/Cooked/CookedPacks.txt`)을 지우고 다시 쿠킹해 새 배치를 확인한다(preflight 뒤).
- 코딩 컨벤션 검사 결과를 고친다(사용자 지시 2026-12-25): C++ 확정 위반 2006 · 후보 3881(이름 접두사 · `ENUM()` 빠진 열거 · Internal 이름), `TargetMacroCheck.h` 오류 글의 옛 cmake 경로. 이름은 개명 일괄 뒤 남은 것을 다시 세고, 고친 규칙은 린트로 올린다. 셰이더의 낱말(고유 549) · 약어(58) · 꼴 3 곳은 콘텐츠를 옮긴 뒤 고친다. `Scripts/` 의 죽은 코드 · 중복 · 큰 파일 분해와 `Tools/DCC` 파이썬 4 파일도 함께 한다.
  - 많은 것부터(2026-12-27 `w-convres` 가 규칙 문서의 글로 다시 셌다. 정규식 어림이고 12-25 의 수와는 세는 방법이 다르다): 이미 해시된 이름을 값으로 받기 359 · `ENUM()` 빠진 열거 359(헤더) + 31(`.cpp`) · 목록 접두사 161 · 복수형 이름 104(647 곳) · 생성자 괄호 초기화 104 · Internal 이름 85 · 포인터 접두사 35 · 지역 epsilon 29 · 소유자 도우미를 풀어 쓴 호출 22(반복자 비교 후보 159) · bool 접두사 20 · `Locked` 함수의 잠금 표시 0 · 이유 없이 버린 읽기 결과 0.
  - 남은 것(2026-12-27 `w-convres`): `LoopbackNetworkState` · `StreamMessageEndpoint::Connection` 의 칸에 `SW_GUARDED_BY` 가 없다. `relayTo` 는 문맥 전체의 오류 유무로 봐서, 파일마다의 오류 수 차이로 판정하는 읽기는 막지 못한다(읽기 앞의 오류 수를 넘겨야 한다). 병합 빌드에서 `LoopbackStreamNetwork.cpp` · `StreamMessageEndpoint.cpp` 의 `-Wthread-safety` 와 로그 id `Xml.ElementReadFailed` 를 본다.


- 프레임 나눠 처리: 이번 프레임에 끝낼 필요가 없는 일을 주기 · 예산으로 나눈다. 에디터 hierarchy 패널 · visualizer, 그다음 메시 LOD 고르기 · 먼 로컬 라이트의 동적 그림자 갱신(그림이 바뀌므로 골든 확인)을 잰다. 결정적 실행은 지금처럼 매 프레임 모두 한다.

- 패스 기록 비용: material_params 는 GPU 0.41 ms 인데 `RT.Packet.submitGraph` 0.90 ms 다. 일이 작은 패스까지 병렬로 나눈 비용을 재고 줄인다.
- LightGrid: DX12 0.49~0.85 ms 대 Vulkan 0.02 ms 의 원인(타임스탬프에 잡힌 큐 대기인지 실제 비용인지)을 가리고 고친다.
- 장면의 GPU 한계: instance_churn 의 ForwardOpaque 1.11 · DepthPrepass 0.89 ms 를 8000 개의 LOD · 삼각형 수로, locomotion_2d · townsfolk 의 ForwardOpaque · Shadow · MeshSkin 을 패스별로 줄인다.
- 게임 스레드 · 에디터: 애니메이션 평가(locomotion_2d 2.61 · townsfolk 1.33 ms), panels(규모 20 = 큐브 8000) `Editor.updateUI` 0.89 · GPUScene 갱신 0.37 ms.
- 깊이 · 그림자 패스의 읽는 정점 바이트와 프레임 시간을 dx12 에서 전 · 후로 잰다(스트림과 텍스처 채널 · 밉 보기는 main 에 있다. 남은 틈은 그림자를 끈 풀 36 → 12 B).
- 텍스처 칸 확인(역할 목록 · 넓힌 폭은 main 에 있다): DX11 · GL 가상 그림자 첫 실행, DX11 `outdoor/water_wake` 의 `RHI.ValidationHazard`, 웹 비 가림 첫 실행. 웹은 16 장 제한이라 머티리얼 텍스처가 많은 표면은 일부 기능을 읽지 않는다(쿠킹 로그 `ShaderCooker.WebTextureLoss`, 표는 Platform).
- 컴퓨트 셰이더 후보(사용자 질문 2026-12-24, 옮기기 전 · 후를 잰다): 먼 · 군중 캐릭터의 애니메이션 평가를 `instance_animation` 길로(소켓 · 루트 모션 · 히트 판정이 없는 것만), 인스턴스 메시 LOD 고르기를 `gpu_cull` 에 합치기. 새 기능은 처음부터 컴퓨트로: 군집 이웃 탐색, 눈 · 모래 도장(도장 수를 잰 뒤), 바다 파도 · 항적 · 물거품, 가닥 머리카락 · meshlet 컬링 · 가상 그림자 맵, 그림용 대량 입자(경험치 보석 등). 게임 판정(내비 군중 · 캐릭터 이동 · 탄도 · 붙잡는 힘장 · 트래픽)은 리플레이 · 서버 결정성 때문에 CPU 에 둔다.


- 게임 · 렌더 스레드가 겹친 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
  - load 초과 분류(2026-12-27): UI · Animation 메모리 최고치 증가는 메모리 태그 이동(`456f15ab4ed`)이라 결함이 아니다. 예산 42 시나리오 전체를 지우고 다시 채운다. 채우기 전에 `-memory-tracking -memory-export` 한 번으로 lights 의 +3 · star_skirmish 의 +73 · kit_round 의 Scene 최고치 출처를 확인하고, 시한으로 미룬 22 시나리오도 돌린다.
- Vulkan `GPU.DepthPrepass`: instance_churn 에서 DX12 892 대 Vulkan 1115 µs(`GPU.Frame` 차이 +0.28 ms 의 대부분). `robustBufferAccess` 는 원인이 아니다(끄고 1125). 다음은 깊이 이미지의 전송 usage, 렌더 패스 load · store · 레이아웃 전이 순서로 가린다.
- `Source` 전체를 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화 기준으로 리팩토링한다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다. 동작 설명이 어긋난 주석은 그 파일을 고칠 때 함께 고친다.
- clang-tidy 진단(`0ac0f77891` 의 preflight 비동기 tidy 에서 1234 건, `615899a010` 때 362 건)을 고치고, `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 구성(`Configuring done`)은 4.7~4.9 s 다(시작 21.8 s, 목표 5 s 이내 — 사용자 지시 2026-12-23). 더 없앨 수 있는 것(어림 실제 시간): 모듈 해석 · 도구 체인 `setup` 파이썬 실행을 `run-generators` 에 합친다(실행마다 시작 · import 0.1 s. 해석 인자 가운데 RHI 모듈 이름은 `run-generators` 가 내는 CookContract 에서 와서 파이썬이 직접 읽게 해야 한다) · 유니티 묶음 직접 배정 함수 1.0 s 는 층 타깃의 `Source` + `Test/Unit` 혼합을 풀어야(단위 테스트 별도 타깃) 없어진다. `Generating done` 4 s 는 따로 본다.
- 금지 이름 표(`_bannedNames` 9190 줄)를 줄인다(사용자 질문 2026-12-23). 개명 이력 줄은 옛 바탕 갈래를 합칠 때(`rename-symbol --reapply`)만 쓰므로, 병합 안 된 갈래가 없어지는 묶음 끝에 비운다(기록은 git). 다시 만들면 안 되는 모양은 낱말 · 구 규칙으로 올리고, 규칙으로 못 쓰는 것만 손으로 남긴다. `CLAUDE.md` · `NamingCpp.md` · `preflight` 의 해당 문장을 함께 고친다.
- codegraph 1.6.7(설치함)의 인덱스 반영 시간을 다시 잰다. MCP 서버를 다시 띄운 뒤 `%APPDATA%\npm\node_modules\@colbymchenry\.codegraph-*` 남은 폴더를 지운다.
- 캐릭터 8000: 개수 상한은 `w-crowdcap` 이 풀었다(병합 빌드 뒤 `RagdollHitZoneTest` · `GPUSpanPoolUploadTest.SkinInstance*` · `MeshLODSystemTest.OutOfViewPickMarksTheSkinResultOptional`, 래그돌이 바디를 놓고 다시 세우는 시나리오). 남은 몫: 8000 장면을 재고, 보이고 바뀐 유닛만 스키닝 · 팔레트(그 프레임의 뷰로 판정, 칸별 고정 구간과 지난 벌 유효 여부가 먼저), `GPUSkinPaletteCollector::collect` · 내비 `syncAgentsIntoCrowds` 의 전원 순회, 풀이 모자랄 때 화면 밖 캐릭터 그림자(애니메이션 LOD 의 그림자 닿음 판정을 메시 LOD 사본에 싣는다). 애니메이션 시간 단계는 매 프레임 그대로 둔다(루트 모션 · 알림의 결정성, `AnimationLODState.h`).
- 먼 구름 굽기 기본값(`gv_cloudFarBake`)을 통합 측정으로 정한다. 
- 게임 여러 개 구조의 남은 몫(사용자 결정 2026-12-25. 게임 · DLC 폴더, 파이썬 도구의 게임별 배치, 같은 모양을 보는 린트는 main 에 있다): 게임 프리셋의 `_packRoot`(값이 늘 `game` 하나)를 그대로 둘지, 칸을 지우고 `constant::path::kGamePack` 으로 읽을지 통합 빌드에서 정한다(C++ 읽는 곳 22 곳 남짓 · 파이썬 3 곳). 두 번째 게임을 받을 때 고칠 곳: configure 의 FATAL 두 곳(`cmake/Modules/Config/GenerateConfigConstants.cmake`), id 로 색인하는 린트 갈래 · `move-asset` · `import-assets` 를 게임마다 돌리기(`asset_rules.py` 의 `_find_game_list_problems` 문제 줄을 지운다), `PackCooker::mergeGameCookRules` 가 고른 게임의 프리셋만 읽기.
- DLC 남은 몫: 스토어 SDK 의 소유 조회(그전까지 배포본은 DLC 를 붙이지 않는다, 견본 AppID 는 자리표시. 전용 서버가 접속한 플레이어마다 소유를 보는 것도 이 조회와 함께 한다).
- Linux ARM64 서버 실기 확인(사용자 결정 2026-12-24, 전용 서버만. 트리플릿 · LLVM 도구 · 서버 프리셋은 main 에 있다): x64 에서 팩 · 리플레이를 만들고 → 장비에서 빌드 · 단위 테스트 → 리플레이 대조 → 패키지 서버 기동 → 클라이언트 접속.
- automation 배속(실행기 배속은 main 에 있다): 1 배속과 8 배속의 판정을 대조한다.
- 검증 전체를 20분 안으로 줄인다. 남은 느린 곳(2026-12-27 changed 보고서, 백엔드 합): 허브는 모의 진행 1044 초 · 시나리오 시작 751 초(570 항목, 편당 1.3 초) · 사진 대기 231 초, 에디터는 EditorWaitStable 837 초 · 단계 실행 626 초 · EditorSelfTest 265 초, 긴 프레임의 텍스처 올리기 80 초 · PSO 생성 64 초. 셰이더 · 배속을 고친 뒤 다시 재서 큰 것부터 줄인다. 클라이언트 배포 쿠킹은 씬 322 개를 모두 캐시에서 되쓴다(씬 단계 14.8 초, 2026-12-27).
- 빈 캐시 셰이더 전체 굽기 약 13 분(2026-12-27, 3,548 건 · 컴파일 합 9,687 초 중 appearance_lit 3,961 초): 읽지 않는 define 이 가르던 요청 · PSO 는 줄였지만 컴파일 수는 그대로다(바이트코드가 같아 DDC 가 한 번만 컴파일했다). 남은 축(DX12 엔진 PS 414 개 기준)은 등장 디더 269 쌍 · 포워드 속도 131 쌍 · 리플렉션 전용 레이아웃 9 개다. 디더는 지금처럼 변형으로 두고 FXC 변형 하나의 시간(그림자 PCF 반복)부터 줄인다.
  - 셰이더가 읽지 않는 머티리얼 표지 define 여섯(`MATERIAL_OUTLINE` · `MATERIAL_SHADOW_CAST_OFF` · `MATERIAL_MESHLET_CULLING` · `MATERIAL_ORDER_INDEPENDENT` · `MATERIAL_BENCH_CHURN` · `SW_PSO_FALLBACK_PROBE`)이 엔진 도메인에서 VS 77 · PS 75 쌍을 가른다. 머티리얼 define 목록 하나가 패스 거르기와 셰이더 컴파일에 함께 쓰여 둘을 가르는 형식 변경이 필요하다.
  - 런타임이 파이프라인에 없는 뷰 패스 종류의 PSO 를 표만으로 만들고 머티리얼 변형을 올린다(포워드 파이프라인의 G버퍼 변형). 표만으로 만든 PSO 를 실제로 그리는 곳(`FrameRainOcclusion.cpp` 의 그림자 PSO, `FrameRecorder.cpp` 의 깊이 프리패스 뒤 슬롯)을 가려 런타임 PSO 생성과 쿠킹 요청을 함께 줄인다.
  - 빌드 뒤 그림자 · 깊이 프리패스 · 강조 · 디퍼드 골든을 확인한다(2026-12-27 `w-shadervar`).
- 시나리오 실행 시간을 줄인다(사용자 지시 2026-12-24): 단계별 시간을 재서 느린 것부터 고치고, 긴 고정 진행은 조건 대기로 바꾸고 작은 시나리오는 모은다. 게임 걸음(프레임 시간)은 그대로 둔다. 2026-12-27 에디터 체인 564 항목 실측(4 백엔드 합 2,074 초): 대기(`held`) 45 % · 단계 실행 33 % · 시작 14 % · 배속되는 모의 전용 프레임 7 %. 가장 긴 대기는 `EditorWaitStable`(몇 프레임에 10 초 넘게 — 긴 프레임이 무엇인지 먼저 잰다)과 `WaitUntil`(넷 · 독립 실행 플레이 수백 프레임)이다. 모을 후보는 `<Launch>` 가 같고 골든이 없는 작은 시나리오 12 묶음 · 44 편이다(`shooter_3d` · `cloud_step` · `star_skirmish` 부터. 앞 단계가 씬을 바꿔 뒤 판정에 닿는지 돌려 본다).
- 시나리오 전수 점검(사용자 지시 2026-12-25): 코드의 기능(키트 · 런타임 · 엔진 · 에디터 · 온라인)과 사용자가 요청한 기능 목록을 대조해, 누락됐다가 넣은 기능까지 결과를 `Expect` 로 단언하는 시나리오가 있게 한다. 파일만 있고 단언이 없으면 없는 것으로 친다. 구현이 없는 요청 기능은 구현한다. `Source/Core` · `Source/Foundation`(리플렉션) · `Source/Dev` · `Source/Host/App` · `Source/Programs` 도 대조한다(사용자 지적 2026-12-25). 화면이 없는 층은 시나리오 대신 결과를 단언하는 단위 테스트 · 벤치로 본다.
- 부하 테스트 개편(사용자 지시 2026-12-25, 성능 최적화와 결함 찾기 겸용): 공통 틀 하나로 규모 두 단계 이상(N · 4N)의 증가율, 도중 생성 · 삭제 반복, 여러 시스템을 겹친 장면, 로그 오류 · 메모리 증가 · 종료 누수 판정을 둔다. 검증 층 · 교착 탐지는 시간 측정과 다른 실행으로 돌린다. 대조에서 비용이 개체 수에 따라 느는 기능을 모두 담고, 잰 값으로 고친 뒤 다시 잰다. 틀과 시나리오는 main 에 있다. 남은 몫: `load-budget fill`, 누수 한도 실측, `characters` · `locomotion_2d` · `townsfolk` · `appearance_churn` 의 애니메이션 LOD 를 끄고 다시 재기.
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부.

- 병합 빌드 뒤 돌려 보며 값을 정해 채울 시나리오 단언(`w-scengaps` 가 못 채운 것): 미니게임의 정해진 승 · 패(mecharena · klondike · kitdemo_hook · kitdemo_respawn · kitdemo_platformercombat · bombmission · cardrun · hiddenrole · monstercollector · kitdemo_tactics · kartreef · kartsplit · shooter3d_raid · world_boss · floormatch), survivalhorde 이기는 판, courtcase 전용 시나리오.


- 개명 · 폴더 이동 준비(2026-12-27 조사, 기준 w-integ `73cf93adf9a`): `SceneObject` → `GameObject` 와 `ModuleManager` → `GameHost` 는 끝났다. 남은 이름은 `naming-words` 기준선의 RestaurantSim 3 줄이고 키트 폴더 이동과 함께 간다. 폴더 이동은 Source 파일 548 개 + `Editor/Panels` · `Editor/Common` 폴더 단위 표가 세션 보고 `reports/rename-plan.md` 에 있다(파일 배정은 이름만 본 제안). 먼저 풀 것: `Engine/Data/Compression` 이동은 CMake 의 압축 라이브러리 연결을 먼저 옮긴다, `Editor/Common` 분리는 `layer_rules.py` · `EditorLayers.toml` 변경이다, `RestaurantSim` → `RestaurantSimulation` 은 기존 이름과 겹친다, `eraseAt` · `erasePrefix` 는 전체 치환 불가.

## 00-1. 병합 대기 갈래(main 에 들어가면 그 줄을 지운다)

- `w-scriptsphase2`(`b9e604855a0`)는 통합 갈래와 28 곳이 부딪쳐 되돌렸다. 그 갈래의 워크트리에서 `w-integ` 를 먼저 합쳐 푼 뒤 다시 넘긴다(합친 파일 13 개에 통합 갈래의 변경을 손으로 옮기고, `Scripts/verify` 는 폴더로 나뉘었다).
- 병합 빌드 뒤 `App --gather-text -loc-project=all` 로 현지화 표를 다시 쓰고 `--check-text` 를 본다(가면 릴레이 카탈로그 원문 21 개 · 고철 원정 이름 다섯 줄이 새로 모인다). 그 전에 `rewrite-localization` 을 돌리면 허브 ko 번역에서 원문 줄이 아직 없는 번역이 지워진다.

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
- 몸 데이터 편집 한 번의 직렬화 시간은 벤치 `BodyDataEditBench` 로 잰다(감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 는 계측만 한다). 새 카운터 셋이 `load-budget` 의 호출 수 증가율 판정에 드는지 첫 load 실행에서 본다.
- `ui_widgets` 의 `Job.UI.Paint`(분할 전 2.15 ms)를 다시 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더)

- 병합 빌드 뒤 전체 테스트 · 시나리오 로그에서 `Serialization.UnknownEnumerator` · `Serialization.RestoreFailed` · `XMLFields.DefaultUnrestored` 를 본다(2026-12-27 `w-enumcount` · `w-enumbinary`: 글 · 바이너리 읽기가 열거의 끝 표식을 거절한다. 칸이 끝 표식을 들고 있으면 글 쓰기는 `Count` 를 적고 읽기는 거절하며, 바이너리로 쓰고 되읽는 값 복사 `PropertySerializer::copyPropertyValue` 는 false 다).
- 끝 표식을 "적지 않음" 값으로 쓰는 칸(`ActionTrigger::Count`, `ENUM( Invalid = Count )`)을 `optional` 이나 실제 열거자로 바꾼다 — 그래야 위 거절과 왕복이 부딪치지 않는다.
- 진행 파일 이름 칸의 남은 것(2026-12-27 `w-scenexpect`): 시작 검사의 디렉터 테스트는 JRPG · MonsterHunt 둘뿐이다(BossRaid · Survivors · BeastHunt · MechArena · ActionPlatformer · ExtractionRaid 는 디렉터를 세우는 픽스처가 없다, 남은 6 / 8). 플랫폼을 받는 생성자는 테스트만 부른다 — 저장소 열기를 `GameInstance` 로 올려 운영 코드도 쓰게 하거나 지운다. 깨진 진행 파일(봉투는 맞고 상태 머리가 다른 바이트)을 읽는 왕복 테스트가 없다. 공통 구조 표(CommonStructures)의 진행 파일 이름 줄에 저장하는 디렉터는 `startGame` 에서 `findProgressFileName` 이 비면 열지 않는다는 것을 적는다.
시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 2026-12-26 에 합친 갈래의 확인(병합 때는 컴파일만 했다): 배틀로얄 시나리오 전부와 상태 줄 BREATH 가 HUD 600 px 칸에 드는지, `testbed/water_wake` 를 모든 백엔드로(항적 모양은 옛 그림과 견준다), `harvest_valley_gather` · `sea_voyage/deck`, 대시 시나리오의 거리 문턱, `content_thumbnails` 시간과 썸네일 그림, 글꼴 교체 뒤 골든 재기록. 채우지 못한 시나리오는 실행 값을 재서 채운다(화면 분할 둘째 사용자 이탈 · 클론다이크 이기는 씨앗 · 슈터 과열 · 엄폐와 근접 · 망토 · 병동 수확, JRPG 의 도망 · 패배 · 부활 · 살펴보기, 사냥 흥정 결렬, 서부의 휘파람 · 날씨 · 명예 가격 · 상점, 서식지 상실, 틸트 시프트). 렌더 기법 넷은 셰이더를 다시 굽고 새 골든을 뜨며, `forward_multisample` 시나리오를 Vulkan 검증 레이어 · D3D12 디버그 레이어로 돌린다. 자기 몸 예측은 라우터 · `TestHubServerLink` 테스트와 세 게임의 클라이언트 시나리오, 마을 규칙은 `DataCatalogReferencesTest.FieldTableMatchesReflection` · `kit_demo_rogue` · `harvest_valley_family`, `imported` 제거는 재임포트로 스탬프 말고 바뀌는 파일 · 팩 쿠킹, 리눅스는 다시 지어 단위 테스트(`shader_authoring_graph` 골든 없음, Debug 긴 테스트의 30 초 시한이 남았다).
- 고철 원정(갈래 w-scraprun `eb1e4a766ef`)의 남은 것: 전용 모델 · 그림 · 음악, 시나리오 시간과 `LoadBudgets.json` 줄.
  - 장비 상태를 따로 싣는 곳 둘(2026-12-27 `w-scrapgear`): `JRPGParty::serializeState` 는 멤버의 장비를 칸 순서대로 이름 없이 손으로 싣는다(`Equipment::serializeWorn` 으로 옮기면 그 상태의 바이트가 바뀐다). `BattleRoyaleLoadout` 은 공용 `Equipment` 없이 헬멧 · 조끼 칸과 상태 형식을 따로 가진다(내구도 · 감소율 모델) — 합칠지 구조 점검에서 정한다.
  - 자동 플레이로 야드를 돌려 본다(`-gv_firstMinigame=scraprun -gv_hubAutoPlay=1`). 보이는 봇을 모두 쏘므로 용접공(등급 2)에게 질 수 있다 — 값은 돌려 보며 정한다.
  - 벽을 값으로 보는 단계를 `scrap_run_slice` 에 더한다(새 시나리오 파일은 필요 없다).
  - HUD 가 프레임마다 메시지 셋을 만들어 푼다. load 보고에서 걸리면 `WesternRiderViewComponent` 처럼 입력이 바뀔 때만 다시 만든다.
  - `XMLCatalog` 키트는 카탈로그 원소 하나를 더할 때 고치는 곳이 3 이다(멤버 · 생성자 목록 · 원소 표 줄). 모든 키트의 공통 꼴이다.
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
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 본다.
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
  - 남은 것(2026-12-27 `w-linuxguard`): 유니티 값을 묶음 검증에 잇고 비용을 잰다 — `StageContext.build`(`Scripts/verify/stage_context.py`)의 구성 명령에 `-DSW_UNITY_VERIFIED_COMMIT=<build 범위 기준>` 을 더하고 `test_preflight.py` 의 `cmake --preset …` 기대 9 줄을 고친다. 잇기 전에는 빠진 include 가 Windows 에서 멈추지 않고, 남은 수는 이은 첫 빌드나 다음 `linux-verify` 가 낸다. 바뀌지 않은 소스가 고쳐진 헤더 탓에 include 를 잃는 경우는 유니티 값으로 잡히지 않아 tidy 와 Linux 빌드의 몫이다. Linux 에서만 컴파일되는 소스의 오류와 Windows 갈래에서만 쓰는 상수의 Linux 경고는 Windows 에서 볼 길이 없다.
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

- 가면 릴레이의 한국어 번역 21 줄은 작업자가 지은 글이다. 한 번 훑어본다(`Content/game/hub/resource/localization/hub/ko.translation.xml` 의 가면 릴레이 카탈로그 줄).
- 에셋(받으면 쓰는 파일만 `Content/common/raw/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/resource/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 확률 상품의 연령 검사: 연령 기록이 기기에만 있어 클라이언트에서만 한다. 서버가 거절하려면 연령 정보를 서버에 모아야 한다(개인정보) — 모을지 정해 주면 구현한다.
- 캐시 상점의 실제 결제 연동: 구현 전에 사용자에게 묻는다(지금은 개발 다리 "dev").
