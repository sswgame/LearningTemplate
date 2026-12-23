# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결

- 서드파티 · 도구를 최신 판으로 올린다(vcpkg 기준선 · overlay 포트 · 벤더링 · `SearchPaths.defaults.json` 도구 · Android SDK/NDK/Gradle, 사용자 지시 2026-12-24). vcpkg 최신 기준선보다 상류 안정 릴리스가 새로우면 overlay 포트로 상류 판까지 올린다(OpenSSL 처럼 기준선이 내려가는 것도 상류 최신으로). 기준선 밖 대상: OpenSSL 4.1.1 · glad 2.0.8 · Tracy 0.15.1(뷰어 포함) · Vulkan 1.4.370 · Dawn 20261222 · HarfBuzz 15.2.0 · mimalloc 3.7.3 · ACL 2.2.0 · RTM 2.4.0 · libpq 19.0 · imgui-node-editor 0.9.4. 판 고정은 그대로 두고 해시를 함께 바꾸며, 성능 갈래의 전 · 후를 잰 뒤에 빌드해 섞이지 않게 한다.

- 프레임 나눠 처리: 이번 프레임에 끝낼 필요가 없는 일을 주기 · 예산으로 나눈다. 에디터 패널(hierarchy · inspector · visualizer · selection_bounds)부터, 그다음 메시 LOD 고르기 · 먼 로컬 라이트의 동적 그림자 갱신(그림이 바뀌므로 골든 확인)을 잰다. 결정적 실행은 지금처럼 매 프레임 모두 한다.

- UI 페인트 잡 분할: ui_widgets 의 `Job.UI.Paint` 2.15 ms(프레임 3.92, 게임 스레드 한계)를 캔버스 · 서브트리 단위로 나눠 병렬로 그린다.
- 패스 기록 비용: material_params 는 GPU 0.41 ms 인데 `RT.Packet.submitGraph` 0.90 ms 다. 일이 작은 패스까지 병렬로 나눈 비용을 재고 줄인다.
- LightGrid: DX12 0.49~0.85 ms 대 Vulkan 0.02 ms 의 원인(타임스탬프에 잡힌 큐 대기인지 실제 비용인지)을 가리고 고친다.
- 장면의 GPU 한계: instance_churn 의 ForwardOpaque 1.11 · DepthPrepass 0.89 ms 를 8000 개의 LOD · 삼각형 수로, locomotion_2d · townsfolk 의 ForwardOpaque · Shadow · MeshSkin 을 패스별로 줄인다.
- 게임 스레드 · 에디터: 애니메이션 평가(locomotion_2d 2.61 · townsfolk 1.33 ms), panels8000 `Editor.updateUI` 0.89 · GPUScene 갱신 0.37 ms.


- 게임 · 렌더 스레드가 겹친 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- Vulkan `GPU.DepthPrepass`: instance_churn 에서 DX12 892 대 Vulkan 1115 µs(`GPU.Frame` 차이 +0.28 ms 의 대부분). `robustBufferAccess` 는 원인이 아니다(끄고 1125). 다음은 깊이 이미지의 전송 usage, 렌더 패스 load · store · 레이아웃 전이 순서로 가린다.
- `Source` 전체를 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화 기준으로 리팩토링한다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다. 동작 설명이 어긋난 주석은 그 파일을 고칠 때 함께 고친다.
- clang-tidy 진단(`0ac0f77891` 의 preflight 비동기 tidy 에서 1234 건, `615899a010` 때 362 건)을 고치고, `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 텍스처 임포트 결정성: 빈 DDC 로 전체 임포트하면 ORM · ARM 텍스처 7개(`barrel_03_arm_2k` · `metal_jerrycan_arm_2k` · `power_box_01_arm_2k` · `propane_tank_arm_2k` · `t_superhero_male_roughness` · `t_trim_props_orm` · `t_enemies_large_orm`)가 커밋본과 달라진다. 같은 원본을 두 번 임포트해 인코더가 비결정적인지 본다(전체 1428 s 중 텍스처 160개가 1417 s).
- 구성(`Configuring done`)은 4.7~4.9 s 다(시작 21.8 s, 목표 5 s 이내 — 사용자 지시 2026-12-23). 더 없앨 수 있는 것(어림 실제 시간): 모듈 해석 · 도구 체인 `setup` 파이썬 실행을 `run-generators` 에 합친다(실행마다 시작 · import 0.1 s. 해석 인자 가운데 RHI 모듈 이름은 `run-generators` 가 내는 CookContract 에서 와서 파이썬이 직접 읽게 해야 한다) · 유니티 묶음 직접 배정 함수 1.0 s 는 층 타깃의 `Source` + `Test/Unit` 혼합을 풀어야(단위 테스트 별도 타깃) 없어진다. `Generating done` 4 s 는 따로 본다.
- 금지 이름 표(`_bannedNames` 9190 줄)를 줄인다(사용자 질문 2026-12-23). 개명 이력 줄은 옛 바탕 갈래를 합칠 때(`rename-symbol --reapply`)만 쓰므로, 병합 안 된 갈래가 없어지는 묶음 끝에 비운다(기록은 git). 다시 만들면 안 되는 모양은 낱말 · 구 규칙으로 올리고, 규칙으로 못 쓰는 것만 손으로 남긴다. `CLAUDE.md` · `NamingCpp.md` · `preflight` 의 해당 문장을 함께 고친다.
- codegraph 1.6.7(설치함)의 인덱스 반영 시간을 다시 잰다. MCP 서버를 다시 띄운 뒤 `%APPDATA%\npm\node_modules\@colbymchenry\.codegraph-*` 남은 폴더를 지운다.
- 캐릭터 8000 의 개수 상한을 푼다(래그돌 바디 약 4096 명 · 내비 1024 · 자기 칸 스킨 약 2000 명). 이어서 "이번 프레임에 할 일이 있는 유닛 목록"으로 서브시스템의 전원 순회를 없앤다(중요도 + 차례 온 유닛만, 래그돌 히트 존은 가까운 유닛만, 보이고 바뀐 유닛만 스키닝 · 팔레트).
- 화면 밖 갱신 주기를 한 곳에서 정한다(사용자 지시 2026-12-24. 언리얼 Significance Manager · Mass LOD 와 같은 자리). Engine 서브시스템이 등록한 오브젝트의 중요도를 한 번 계산해 단계(전체 · 낮은 주기 · 간이 시뮬레이션: 위치와 일정만)를 정하고, 애니메이션 LOD · 틱 주기 · `ScheduleSimulation::setNPCLOD` 가 그 값을 읽는다. 엔진은 등록 · 차례 나누기 · 이력 구간 · 단계 통지만 갖고 정책은 게임 · 키트가 준다(사용자 질문 2026-12-24): 태그마다 점수 함수(`Delegate`, 기본은 거리 · 화면 크기)와 단계 표 데이터(단계 수 · 경계 · 주기 · 단계별 최대 수, `_base` 상속). 게임플레이에 닿는 단계는 카메라가 아닌 게임 입력(플레이어 위치 등, 서버도 같다)으로 정하고, 화면 가시성은 그림에만 쓰는 값(애니메이션 · 스키닝)만 낮춘다 — 섞으면 클라이언트 · 리플레이마다 결과가 갈린다. 지금은 `ScheduleLOD::Far` 를 넣는 곳이 없어 `FarmVillageGameModeComponent` 가 전원을 Near 로 둔다. 조건: 컴포넌트 종류가 opt-in 한 것만 주기를 낮춘다(기본 전체), 차례는 프레임 번호로 정하고 시간 예산으로 정하지 않는다(결정성), 건너뛴 시간은 `TickTurn` 처럼 모아 넘긴다, 다시 보임 · 순간 이동 · 상호작용은 그 프레임에 전체로 올린다, 점수를 낼 입력이 없으면 전체, 그림자를 화면에 드리우는 오브젝트는 보이는 것으로 친다(지금 애니메이션은 카메라만 봐 AlwaysTickPose 그림자가 멈춘다), 단계 경계에는 이력 구간(hysteresis)을 둔다.
- 평행세계 · 포털 · 영역 선포(사용자 지시 2026-12-24): 세계 여럿이 함께 살아 있고 경계 너머로만 보이며 넘나든다. 세계 안에 세계가 또 선다. ① 세계는 공간에 평평하게 떨어뜨려 하위 레벨로 놓고, 중첩은 "부모 세계 + 돌아갈 링크"의 트리로만 둔다(물체는 한 세계에만 속한다. 렌더 비용은 깊이가 아니라 화면에 보이는 경계 수를 따른다). ② 엔진의 링크는 경계(사각형 또는 닫힌 볼륨)와 출구로 가는 변환이고 순간 이동 · 경계 너머 렌더 · 소리 · 시야가 함께 읽는다. 넘어갈 때 원점 리베이스 · 카메라 · 내비 · 물리 보간 이력을 함께 옮긴다. 문에 걸친 몸은 양쪽에 그린다. 경계 너머 뷰는 `LODViewSet` 과 중요도 입력에 넣는다(빠지면 상대 세계 캐릭터의 포즈가 멈춘다). ③ 환경(방향광 · 하늘 · 안개 · 날씨 · 후처리)과 시간 배율은 거리로 갈리지 않으므로 세계마다 갖는다. ④ 참가자가 아닌 것을 숨기거나 충돌을 끊어야 하는 영역은 참가자를 새 세계로 옮기고, 지형을 그대로 두고 효과만 주는 영역은 제자리 볼륨으로 둔다(제자리에서 숨기면 모든 시스템에 세계 필터가 필요해진다). ⑤ 키트 셋(포털: 임의 회전 · 운동량 · 겹쳐 보기 깊이 · 걸친 강체 / 평행세계: 문 없는 전환 · 오브젝트 짝과 인과 규칙 / 영역 선포: 들어오는 규칙 · 나갈 수 있는지 · 겹침 우선순위 · 최대 깊이와 동시 수 · 종료 때 자식부터 접고 유효 위치로 돌려보내기 · 다른 세계를 가리키는 투사체 · 타깃 끊기)은 데이터로 정하고 허브 월드 미니게임으로 검증한다. 소속 판정은 게임 입력으로 한다(카메라 아님). ⑥ 넘어가는 방식은 링크마다 데이터로 고른다(사용자 지시 2026-12-24). 심리스: 미리 불러 두고 양쪽을 함께 돌린다. 준비가 안 됐으면 링크를 닫아 둔다(넘어간 뒤 빈 세계를 보이지 않는다). 로딩: 로딩 화면 뒤에서 앞 세계를 내리고 새로 짓는다(경계 너머는 보이지 않고, 되돌아올 상태는 스냅숏으로 둔다). 미니게임의 `SubLevel` · `SceneSwitch` 진입이 이 둘의 지금 형태라 같은 길로 합친다. ⑦ 프리로드는 있는 것에 엮는다(사용자 지시 2026-12-24): 링크 상태(닫힘 → 읽는 중 → 준비 → 열림)를 `PreloadJob`(에셋 고정 · 동시 요청 · 메모리 예산)과 하위 레벨의 `OnRelease`(읽고 짓기는 미룸)가 채운다. 언제 읽고 놓을지는 링크 데이터(거리 · 시야 · 스킬 장착 같은 게임 신호)이고 중요도 시스템과 같은 점수를 쓰며, 예산을 넘으면 점수가 낮은 링크부터 놓는다. `SceneSubsystem::preloadScene` 은 앞선 씬을 하나만 들어(`_pAheadPreload`) 링크 여럿에는 못 쓰므로 여러 개를 드는 형태로 바꾼다. ⑧ 문이 여럿이면(사용자 질문 2026-12-24) 비용은 세계 수가 아니라 화면에 보이는 문 수를 따른다. 문마다 시야 절두체를 문 사각형으로 좁혀 컬링하고, 문 화면 크기로 LOD 를 고르며, 온전히 그리는 문 수의 상한(데이터)을 넘으면 작거나 먼 문은 낮은 주기의 마지막 그림을 쓴다. 시뮬레이션은 문에 비치는 것만 애니메이션 전체, 나머지는 중요도 단계로 낮춘다. ⑨ 링크 그래프(사용자 질문 2026-12-24): 세계가 점이고 링크가 선이며 링크는 자기가 선 세계를 갖는다. 현재 세계의 링크와 그 건너편만 그리고 · 읽고 · 온전히 돌린다(멀티플레이의 서버는 모든 플레이어의 활성 집합을 합치고, 그리기는 클라이언트마다 자기 것만)(건너편 안의 문은 그리기 깊이 밖이라 닫힌 문으로 보인다). 세계를 넘으면 활성 집합을 다시 계산하고, 벗어난 세계는 이력 구간을 두고 내리며(돌아올 가능성), 상태는 스냅숏과 내린 시각으로 남긴다. 닿지 않는 세계도 게임 시간은 흐른다: 내린 것은 돌아올 때 흐른 시간만큼 따라잡고(일정 · 리스폰 · 생산처럼 시각에서 바로 계산되는 것. `ScheduleSimulation::skipTo` 와 같다), 서로 부딪치는 것(세력 전투 · 인과 규칙)은 오브젝트 없이 상태만 낮은 주기로 돌린다. 멈춤 / 따라잡기 / 계속 돌림은 상태 종류마다 데이터로 고른다. ⑩ 세계 시계(사용자 지시 2026-12-24): 세계마다 시계와 배속을 둔다(0 = 멈춤, 1 = 같이 흐름, 1 보다 크면 가속, 1 보다 작으면 감속). 배속은 부모 세계 시계에 대한 값이고 게임 중에 바뀔 수 있어, 따라잡기는 지난 실제 시간이 아니라 그 세계 시계의 차이로 한다. 가속은 물리 · 애니메이션 델타를 키우지 않고 고정 스텝을 여러 번 돌리며(상한 데이터), 상한을 넘는 배속은 몸을 돌리지 않는 간이 시뮬레이션에만 쓴다. 넘어온 플레이어와 소지품이 어느 시계를 따를지(세계 / 자기 시계: 쿨다운 · 버프 · 노화)는 게임 데이터다. 있는 것: `SceneSubLevelSubsystem`(이름을 달리해 같은 씬을 여러 번 올릴 수 있고 비동기 읽기라 발동 전에 미리 불러 둔다. 스트리밍 · 데이터 레이어를 쓰는 씬은 못 올린다), 원점 리베이스, 스텐실 상태(0x80 은 예약이라 중첩 표시 비트를 따로 잡는다), 화면 밖 캡처, `AudioRoomGraph` 포털. 없는 것: 순간 이동 묶음, 포털 패스 · 경계 자르기, 세계별 환경 · 시간 배율(`GameObjectManager` 하나에 `_timeDilation` 하나). 순서: 링크 + 순간 이동 → 세계 트리와 세계별 환경 → 사각형 포털 패스 → 볼륨 경계 → 키트.
- 시간을 한 구조로 모은다(사용자 지시 2026-12-24. 평행세계 ⑩ 은 쓰는 곳 하나다). 시계를 트리로 둔다: 실제 → 게임 → 세계 → 묶음 · 오브젝트. 노드마다 배속과 정지 요청을 갖고 실효 배속은 조상의 곱이며, 틱 · 타이머 · 쿨다운 · 물리 · 애니메이션 · VFX · 소리 · 시퀀서가 자기 시계를 읽는다(UI · 일시정지 메뉴는 실제 시계). 지금은 `gv_timeScale`(`GameTimeScaleSubsystem`), `GameObjectManager::_timeDilation`, 미리보기 `_timeScale`, 키트의 히트스톱 카운터(액션 플랫포머 · 격투)가 따로다. 오브젝트 단위 배속(시간 정지 스킬에서 나만 움직임. 언리얼 `CustomTimeDilation`)은 없다. 물리는 한 스텝을 나눠 쓰므로 오브젝트 배속이 다른 강체를 어떻게 돌릴지 먼저 정한다. 내렸다가 따라잡기도 세계만이 아니라 스트리밍 셀 · 세이브 불러오기가 같은 길을 쓴다. 역행(사용자 지시 2026-12-24)은 음수 델타가 아니라 기록 되돌리기다: 시뮬레이션은 거꾸로 계산할 수 없으므로, 되감기를 신청한(opt-in) 상태를 고정 스텝 번호의 링 버퍼(키프레임 + 차이, 길이 · 메모리 상한은 데이터)에 적고 음수 배속은 그것을 읽는다(`GameStateSnapshot` · 리플레이 · 롤백과 같은 직렬화를 쓴다). 기록하지 않은 것은 안 돌아가며, 무엇이 남는지(플레이어 · 소지품 · 보상), 파티클 · 소리의 역재생, 일부만 되감을 때의 충돌, 네트워크 권한(서버만 되감는다)을 게임 데이터 · 규칙으로 정한다.
- 카메라 시스템(사용자 지시 2026-12-24): 플레이어 · 씬 · 다중 · 시퀀서 카메라를 "뷰 목록" 하나로 모은다(언리얼 `PlayerCameraManager` + Sequencer 카메라 컷, 유니티 Cinemachine Brain 의 자리). 뷰마다 포즈 · 우선순위 · 화면 사각형 · 가중치를 올리고 LOD · 중요도 · 지형 스트리밍 · 프리로드 · 소리 리스너가 이 목록을 함께 읽는다(지금은 `Scene::update` 가 활성 게임 카메라 하나만 스트리밍 원점 · 소리에 넘긴다). 분할 화면은 플레이어마다 디렉터를 두고(지금 `findViewDirector` 는 하나), 시퀀서는 다음 컷의 포즈를 미리 올려 컷 앞에 프리로드 · 스트리밍하며, 평행세계 ⑦ · ⑨ 의 문 너머 뷰도 같은 목록에 든다. 컷 · 순간 이동은 뷰 목록의 사건이다(사용자 지시 2026-12-24): 그 프레임에 이력과 시간 분할을 가진 소비자(메시 · 지형 · 임포스터 LOD 이력 구간, 텍스처 · 메시 LOD 스트리밍 차례, 가림 판정의 지난 프레임 결과)를 모두 초기화해 최종 단계를 바로 고르고, 읽기가 걸리는 것은 다음 컷의 뷰를 미리 올려 컷 앞에 부른다(지금 컷 표시를 읽는 곳은 렌더러의 시간 누적뿐). 있는 것: `CameraComponent` 출력(주 화면 · 화면 사각형 · 렌더 텍스처 · 갱신 주기 · 뷰 예산), `CameraDirector`(프리셋 · 블렌드 · 흔들림 · 가림 · 포토 모드 · 컷), 시퀀서의 게임 카메라 조작.
- 이펙트 물리 · 군집(사용자 지시 2026-12-24): 새 힘장 체계를 만들지 않고 있는 지역 물리 필드(`PhysicsFieldSample`: 중력 배율 · 가속 · 흐름 · 저항 · 부력 · 마찰, 지금은 강체 · 캐릭터만 받는다)를 넓힌다(언리얼 `RadialForceComponent` · Niagara 힘 모듈, 유니티 `ParticleSystemForceField`, Godot `GPUParticlesAttractor`). 전역 바람(`WindComponent`, 지금 VFX 는 안 읽는다)과 지역 필드, 새 방사형(폭발 · 흡인) 충격을 이펙트 · 천도 읽고, 방출기는 배율로 골라 받는다(계산은 `vfx_module_math.hlsli` 를 CPU · GPU 가 함께 쓴다). 군집(boid: 분리 · 정렬 · 응집 · 회피)은 GPU 격자 이웃 탐색 모듈로 그림용만 만든다(Niagara Neighbor Grid 3D). 판정 · AI 가 있는 무리는 캐릭터 · `FlowField` 쪽이다. 입자가 강체를 미는 것은 넣지 않는다(게임 효과는 같은 힘장이 강체에 충격을 준다). 있는 것: 중력 · 저항 · curl 난류, 충돌(CPU 물리 광선 · GPU 장면 깊이 · 비 가림, 튀기 · 소멸, 입자 크기는 안 봄).
- 차량(사용자 지시 2026-12-24): ① 트래픽 — 차선 그래프(스플라인 · 교차로 · 신호, 언리얼 ZoneGraph + Mass Traffic 의 자리)를 따라 달리고, 가까운 차는 `KinematicVehicleComponent` + 운전 AI, 먼 차 · 화면 밖 차는 차선 위 위치만 진행한다(중요도 시스템 단계를 따른다). ② 부위 파괴 — 부위마다 체력과 단계(온전 → 찌그러짐(메시 교체 · 모프) → 탈락(강체))를 데이터로 두고 바퀴 · 엔진 · 조향 부위는 주행 성능을 깎는다. 유리 · 범퍼는 `FractureComponent` · `DestructibleComponent` 를 쓰고 연속 연체 변형은 넣지 않는다(비용). ③ 램프 — 전조 · 후미 · 제동 · 후진 · 방향 · 비상등 상태를 운전 입력 · 시각 · 날씨가 정하고, 발광 머티리얼 값과 광원(가까운 차만)을 함께 바꾼다. 깨진 램프 부위는 꺼진다. 있는 것: 네 바퀴 물리 차(`WheeledVehicleComponent`), 운동학 차, 좌석 · 탑승, 보트, 카트 AI(`KartAIDriver`), 앞 · 뒤 · 네 바퀴 굴림(`WheelDrive`). ④ 차종 — 바퀴 수 · 차축을 데이터로 받는다(지금 컴포넌트는 넷 고정, 상한 `kPhysicsMaxWheelPoseCount` = 4). 트럭 · 버스의 다축(여섯 바퀴 이상), 트레일러(연결 관절, 분리 가능), 변속 단 · 기어비 노출, 이륜차(Jolt `MotorcycleController`, 기울임 · 균형)를 더한다. ⑤ 항공기 조종 — 고정익(추력 · 양력 · 항력 · 실속, 이착륙)과 헬기(콜렉티브 · 사이클릭 · 요, 제자리 비행 보조)를 강체에 힘을 주는 비행 모델로 두고, 아케이드와 사실 조작은 데이터 값으로 가른다(풀 공력 시뮬레이션은 넣지 않는다). 운전 입력에 피치 · 롤 · 상승 축을 더하고 좌석 · 탑승은 그대로 쓴다. 높이 올라가면 보이는 범위가 넓어지므로 지형 스트리밍 · LOD · 카메라 뷰 목록과 함께 본다. 지금은 배틀로얄의 낙하용 비행기 데이터뿐이고 조종하는 항공기는 없다. ⑥ 활강 · 낙하(행글라이더 · 낙하산 · 윙수트)는 탈것이 아니라 3D 캐릭터의 이동 상태(자유 낙하 → 펴기 → 활강 → 착지)로 두고, 양력 · 항력 계산은 ⑤ 와 함께 쓰며 이펙트 물리 줄의 바람 · 상승 기류 힘장을 읽는다. 있는 것: 배틀로얄의 자유 낙하 → 낙하산(`BattleRoyaleSkydiver`, 수평 조종 · 착지 예측, 키트 전용이고 속도 고정), 2D 액션 플랫포머의 활강, `ActionAdventure` 의 활강 기력 소모. 낙하산은 이것을 `Runtime` 의 공용 이동 상태로 올려 합치고, 행글라이더 · 윙수트(양력 선회)는 없다. ⑦ 로프 이동(거미줄 스윙 · 그래플) — 3D 캐릭터 이동 상태에 고정점 찾기(광선 · 조준 보조), 길이 제한 진자 운동, 감기 · 풀기, 놓을 때 운동량 보존을 두고, 파쿠르 상태(사용자 지시 2026-12-24: 벽 달리기 · 벽 타기 · 벽 점프 · 난간 잡기와 올라서기 · 장애물 넘기 · 슬라이드)는 저작한 구역 없이 광선으로 벽 · 난간을 찾아 들어가며 표면 · 각도 · 기력 조건을 데이터로 두고 서로와 스윙 · 활강으로 이어진다(2D 의 `PlatformerMotor2D` 벽 미끄럼 · 벽 점프와 같은 수치 형식)(키네마틱 컨트롤러라 물리 관절이 아니라 이동 계산에 두고 `CharacterMoveState` 로 예측 · 복제한다. 언리얼 커스텀 이동 모드 + `CableComponent` 자리, 줄 그림은 VFX 띠). 지금은 2D 액션 플랫포머의 그래플과 저작한 구역만 오르는 `ClimbZoneComponent` 뿐이다.
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부.

## 0. 1 ms 측정(큰 것부터, 전후 값을 적는다)

- 1 ms 에 가깝거나 넘는 구간을 줄일 수 있는 만큼 줄인다(Release · D3D12, load 시나리오, 2026-12-23 재측정):
  - `GT.Scene.serviceJob.SceneNavigationSubsystem` 3.2 ms · 그 안의 `GT.Navigation.waitCrowd` 2.8 ms(`nav_crowd`)
  - `GT.Editor.publishDrawSnapshot` 2.5 ms · `GT.Editor.step.panels` 1.1 ms(`panels8000`)
  - `GT.Physics.moveCharacters` 2.3 ms(`character_move`, 개수 비례, 감시)
  - `GT.Animation.evaluate` 1.8 ms(`townsfolk`) · 1.4 ms(`appearance_churn` 50 명)
  - `RT.Packet.submitGraph` 1.4 ~ 1.7 ms(안쪽 스코프로 나눠 본다)
  - `RT.PrepareHook`: 지난 값 1.9 ms. 이번 load 보고에는 없어 어느 실행에서 도는지부터 본다(에디터 실행)
  - `CharacterAppearanceComponent` 틱: 지난 값 6.7 ms CPU 합(400 명)을 같은 조건으로 다시 잰다
- load 시나리오가 밟지 않는 게임플레이 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- 캐시 지역성을 구조로 높인다(8000 개 벤치 `TickDispatchOrderBench` 를 먼저 만들어 흩어진 순서와 정렬 순서를 잰다. 순회 중 GameObject 를 거치는 판정 값은 목록 · 종류별 배열로 내린다): ① 일괄 틱 목록을 풀 칸 번호 순으로 둔다(지금은 `refreshObject` 가 멤버십이 같아도 끝으로 옮긴다) ② 풀이 가장 낮은 빈 칸부터 내주게 한다(지금은 전역 LIFO 라 파괴 · 재생성 뒤 흩어진다) ③ 자기 씬 컴포넌트를 쓰는 틱이 컴포넌트 → 오브젝트 → 씬 컴포넌트를 거치지 않고 `ComponentDataPool` 칸에 바로 쓴다.
- 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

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
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.SceneObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 세 판으로 견준다. (2) 지금(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.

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

## 사용자에게 받을 것

- 에셋(받으면 쓰는 파일만 `Content_Raw/common/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
