# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결

- 게임 요소 줄을 모두 구현한다(사용자 지시 2026-12-24). 기능마다 단위 테스트 · 콘텐츠 연결 · `Expect` 시나리오를 만들고, 마지막에 preflight 를 돌린다. 갈래는 게임이 아니라 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더 …)으로 나눈다. 착수할 때 사용자가 말한 게임들에 그 시스템과 이어지는 특이 요소가 더 있는지 웹에서 검색해 빌릴 것을 함께 넣는다(사용자 지시 2026-12-24).
- 진행 중(2026-12-24, 이 세션만 작업자 15명): 게임 요소 줄을 `w3-*` 갈래에서 구현한다. 끝난 갈래는 통합 갈래에서 main 에 합치고(`git branch --no-merged main` 으로 남은 갈래를 본다), main 이 컴파일되게 맞춘 뒤 묶음 끝에 preflight 를 돌린다. 모든 갈래를 합친 뒤 `SceneObject` 를 `GameObject` 이름으로 통일한다(파일 레코드는 `Node` 접미사, 씬 태그 `<entity>` 포함).

- 서드파티 · 도구를 최신 판으로 올린다(vcpkg 기준선 · overlay 포트 · 벤더링 · `SearchPaths.defaults.json` 도구 · Android SDK/NDK/Gradle, 사용자 지시 2026-12-24). vcpkg 최신 기준선보다 상류 안정 릴리스가 새로우면 overlay 포트로 상류 판까지 올린다(OpenSSL 처럼 기준선이 내려가는 것도 상류 최신으로). 기준선 밖 대상: OpenSSL 4.1.1 · glad 2.0.8 · Tracy 0.15.1(뷰어 포함) · Vulkan 1.4.370 · Dawn 20261222 · HarfBuzz 15.2.0 · mimalloc 3.7.3 · ACL 2.2.0 · RTM 2.4.0 · libpq 19.0 · imgui-node-editor 0.9.4. 판 고정은 그대로 두고 해시를 함께 바꾸며, 성능 갈래의 전 · 후를 잰 뒤에 빌드해 섞이지 않게 한다.

- 프레임 나눠 처리: 이번 프레임에 끝낼 필요가 없는 일을 주기 · 예산으로 나눈다. 에디터 패널(hierarchy · inspector · visualizer · selection_bounds)부터, 그다음 메시 LOD 고르기 · 먼 로컬 라이트의 동적 그림자 갱신(그림이 바뀌므로 골든 확인)을 잰다. 결정적 실행은 지금처럼 매 프레임 모두 한다.

- UI 페인트 잡 분할: ui_widgets 의 `Job.UI.Paint` 2.15 ms(프레임 3.92, 게임 스레드 한계)를 캔버스 · 서브트리 단위로 나눠 병렬로 그린다.
- 패스 기록 비용: material_params 는 GPU 0.41 ms 인데 `RT.Packet.submitGraph` 0.90 ms 다. 일이 작은 패스까지 병렬로 나눈 비용을 재고 줄인다.
- LightGrid: DX12 0.49~0.85 ms 대 Vulkan 0.02 ms 의 원인(타임스탬프에 잡힌 큐 대기인지 실제 비용인지)을 가리고 고친다.
- 장면의 GPU 한계: instance_churn 의 ForwardOpaque 1.11 · DepthPrepass 0.89 ms 를 8000 개의 LOD · 삼각형 수로, locomotion_2d · townsfolk 의 ForwardOpaque · Shadow · MeshSkin 을 패스별로 줄인다.
- 게임 스레드 · 에디터: 애니메이션 평가(locomotion_2d 2.61 · townsfolk 1.33 ms), panels8000 `Editor.updateUI` 0.89 · GPUScene 갱신 0.37 ms.
- 게임 디버거 통계(사용자 질문 2026-12-24, 언리얼 `stat` · `stat levels`, 유니티 Rendering Debugger, Godot Monitors 자리. 디버그 HUD 섹션 + 정렬 · 필터가 되는 개발 창): ① 레벨 · 하위 레벨 목록과 상태(읽는 중 · 준비 · 열림), 레벨별 오브젝트 · 컴포넌트 · 드로우 · 삼각형 · 메모리 · 읽기 시간 · 검증 오류 ② 컴포넌트 종류별 수 · 틱 수 · 틱 시간 상위, 프레임당 생성 · 파괴, 풀 사용량 ③ 캐릭터 수를 중요도 · LOD · 애니메이션 · 래그돌 · 스키닝별로, 기믹을 종류 · 켜짐 · 잠듦별로 ④ 패스별 드로우 · 삼각형, 메시 · 머티리얼 상위, 묶음이 끊긴 이유, 오버드로우 수치(평균 · 최대 겹, N 겹 넘는 화면 비율. 지금은 색 보기만) ⑤ 광원 · 그림자 뷰, 파티클 · 방출기, 소리 보이스, 물리 바디 깨움 · 잠듦, 내비 에이전트, 네트워크 대역 · 복제 수 ⑥ 값마다 예산을 두고 넘으면 경고색, 시간 그래프 · 히치 프레임 기록 · CSV 내보내기 ⑦ 목록에서 눌러 대상 지정(`debug.target`) · 그 자리로 카메라 이동, 위에서 본 레벨 지도. 있는 것: HUD 섹션 `fps` · `timing` · `draw`(드로우 · 묶음 · 인스턴스 · 삼각형 상한 · GPU 메모리) · `memory` · `objects`(활성 씬의 오브젝트 · 컴포넌트 총수뿐) · `occlusion` · `streaming` · `framedebug` 와 게임플레이 섹션, 보기 모드 `Overdraw`.
- 컴퓨트 셰이더 후보(사용자 질문 2026-12-24, 옮기기 전 · 후를 잰다): 먼 · 군중 캐릭터의 애니메이션 평가를 `instance_animation` 길로(소켓 · 루트 모션 · 히트 판정이 없는 것만), 인스턴스 메시 LOD 고르기를 `gpu_cull` 에 합치기. 새 기능은 처음부터 컴퓨트로: 군집 이웃 탐색, 눈 · 모래 도장(도장 수를 잰 뒤), 바다 파도 · 항적 · 물거품, 가닥 머리카락 · meshlet 컬링 · 가상 그림자 맵, 그림용 대량 입자(경험치 보석 등). 게임 판정(내비 군중 · 캐릭터 이동 · 탄도 · 붙잡는 힘장 · 트래픽)은 리플레이 · 서버 결정성 때문에 CPU 에 둔다.


- 게임 · 렌더 스레드가 겹친 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- Vulkan `GPU.DepthPrepass`: instance_churn 에서 DX12 892 대 Vulkan 1115 µs(`GPU.Frame` 차이 +0.28 ms 의 대부분). `robustBufferAccess` 는 원인이 아니다(끄고 1125). 다음은 깊이 이미지의 전송 usage, 렌더 패스 load · store · 레이아웃 전이 순서로 가린다.
- `Source` 전체를 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화 기준으로 리팩토링한다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다. 동작 설명이 어긋난 주석은 그 파일을 고칠 때 함께 고친다.
- clang-tidy 진단(`0ac0f77891` 의 preflight 비동기 tidy 에서 1234 건, `615899a010` 때 362 건)을 고치고, `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 텍스처 임포트 결정성: 빈 DDC 로 전체 임포트하면 ORM · ARM 텍스처 7개(`barrel_03_arm_2k` · `metal_jerrycan_arm_2k` · `power_box_01_arm_2k` · `propane_tank_arm_2k` · `t_superhero_male_roughness` · `t_trim_props_orm` · `t_enemies_large_orm`)가 커밋본과 달라진다. 같은 원본을 두 번 임포트해 인코더가 비결정적인지 본다(전체 1428 s 중 텍스처 160개가 1417 s).
- 구성(`Configuring done`)은 4.7~4.9 s 다(시작 21.8 s, 목표 5 s 이내 — 사용자 지시 2026-12-23). 더 없앨 수 있는 것(어림 실제 시간): 모듈 해석 · 도구 체인 `setup` 파이썬 실행을 `run-generators` 에 합친다(실행마다 시작 · import 0.1 s. 해석 인자 가운데 RHI 모듈 이름은 `run-generators` 가 내는 CookContract 에서 와서 파이썬이 직접 읽게 해야 한다) · 유니티 묶음 직접 배정 함수 1.0 s 는 층 타깃의 `Source` + `Test/Unit` 혼합을 풀어야(단위 테스트 별도 타깃) 없어진다. `Generating done` 4 s 는 따로 본다.
- 금지 이름 표(`_bannedNames` 9190 줄)를 줄인다(사용자 질문 2026-12-23). 개명 이력 줄은 옛 바탕 갈래를 합칠 때(`rename-symbol --reapply`)만 쓰므로, 병합 안 된 갈래가 없어지는 묶음 끝에 비운다(기록은 git). 다시 만들면 안 되는 모양은 낱말 · 구 규칙으로 올리고, 규칙으로 못 쓰는 것만 손으로 남긴다. `CLAUDE.md` · `NamingCpp.md` · `preflight` 의 해당 문장을 함께 고친다.
- codegraph 1.6.7(설치함)의 인덱스 반영 시간을 다시 잰다. MCP 서버를 다시 띄운 뒤 `%APPDATA%\npm\node_modules\@colbymchenry\.codegraph-*` 남은 폴더를 지운다.
- 캐릭터 8000 의 개수 상한을 푼다(래그돌 바디 약 4096 명 · 내비 1024 · 자기 칸 스킨 약 2000 명). 이어서 "이번 프레임에 할 일이 있는 유닛 목록"으로 서브시스템의 전원 순회를 없앤다(중요도 + 차례 온 유닛만, 래그돌 히트 존은 가까운 유닛만, 보이고 바뀐 유닛만 스키닝 · 팔레트).
- 평행세계 · 포털 나머지(갈래 `w3-worlds` cb8eb2d9e3 병합 대기. 일부는 거기 있으니 병합 뒤 남은 것만 한다. 알려진 결함: 세계에서 들고 나온 물건이 그 세계를 다시 읽으면 둘이 된다): 링크 상태 프리로드(여러 링크 · 스트리밍 소스), 로딩 / 심리스 선택, 세계 트리와 세계별 환경 · 시간 배율, 사각형 포털 렌더 패스(문에 걸친 몸), 볼륨 경계, 경계 너머 소리 · 시야, 세계별 셀 격자, 내린 세계의 상태 보존 · 따라잡기, 게임 신호로 앞당겨 읽기, 평행세계 · 포털 키트와 허브 미니게임.
- 시계 소비자 나머지: 타이머 · 쿨다운이 자기 시계를 읽고, 파티클 · 소리 역재생, 부분 되감기 충돌 규칙, 원샷 · 소켓 소리의 객체 배속, 생성 · 파괴 되감기, 스트리밍 셀 · 세이브 불러오기가 함께 쓰는 따라잡기.
- 뷰 목록 후속: 소리 리스너가 뷰 목록을 읽고, 분할 화면에서 게임이 플레이어 번호를 `findViewDirector` 에 넘긴다.
- 힘장 왜곡 그림: 붙잡는 힘장에 화면 굴절(왜곡 · 와류) 효과를 더한다(지금은 `field_motes` 먼지 입자뿐).
- 장비 개체 거래: 강화 · 끼운 어빌리티를 가진 장비 개체를 온라인 원장의 레코드로 두고 거래한다.
- 협력 나머지: 파티 퀘스트 공유 · 전리품 분배를 콘텐츠에서 실행한다(연결마다 폰 · 플레이어 상태를 만들고, 두 사람 시나리오와 `QuestLogComponent` · `PickupComponent` 를 거치는 테스트를 더한다. meadow 에는 `PickupComponent` 도 없다). 동료 · 펫 서버 정본 · 장비 · 성장 · 소환, 연계 공격, 도중 참여 · 이탈은 갈래 `w3-party`(e80c9cd8ea~733a290b42)에 있고 병합 대기다.
- 대전 후속: 공격로 대전의 상점 전용 화면과 원격 자리 2 개 이상, 대전 키트의 스테이지 데이터와 맵 밴, 구역 생존의 네트워크 복제, 격투 롤백 대전의 밴픽.
- 방어 판정의 서버 정본: 온라인에서 가드 · 패링 결과를 서버가 판정한다.
- 말 돌봄 합치기: 서부 키트의 `WesternHorseCare` 를 공용 `RaisingComponent` 로 옮긴다.
- 게임 채널 나머지: 채널 · 서버를 묶는 통합 콘텐츠(통합 레이드 · 서버 간 매칭 · 통합 순위, 매칭 뒤 전용 인스턴스로 옮겼다 돌려보낸다), 채널 선택 화면, 채널별 PK 허용과 이벤트 · 월드 보스 일정(읽는 코드와 함께). 판정 · 일정은 서버가 정본이다. 채널 목록 · 이동, 입장 조건 · 경험치 배율, 범위 제재 · 채널 운영자는 갈래 `w3-channels`(4ad52e533f 까지)에 있고 병합 대기다. 채널 운영자 권한 기본값(사용자 결정 2026-12-24): 자기 채널 안의 추방 · 짧은 채팅 금지만, 입장 금지 · 계정 제재는 GM 이상, 지정은 Super 만, 모두 데이터와 감사 기록.
- 전환 콤보 나머지: 대전 키트에 장비 전환 캔슬을 잇고, 키트마다 따로인 콤보 정의를 하나로 합친다.
- 매크로 후속: 조준 · 자동 사냥이 `GameMacroComponent::setHasTarget` 을 부르게 하고, 자동 사냥의 스킬 우선순위를 매크로 `Priority` 방식 한 벌로 옮긴다.
- 거래소 · 캐시 상점 나머지: 온라인 거래소 · 위탁 판매, 판매처 범위(채널 · 서버 · 통합), 캐시 상점 화면(진열 · 입어 보기 · 선물 · 환불 · 내역 · 미성년 한도). 주기 구매 한도 · 확률 상품과 공시는 갈래 `w3-market`(228dc0e6ee)에 있고 병합 대기다. 사용자 결정 필요: 확률 상품의 연령 검사는 연령 기록이 기기에만 있어 클라이언트에서만 한다. 서버가 거절하려면 연령 정보를 서버에 모아야 한다(개인정보). 실제 결제 연동은 구현 전에 사용자에게 묻는다.
- 서버 롤백 후속: 운영 롤백(계정 · 자산 · 기간을 골라 원장 분개를 거꾸로 적어 되돌리기. 이력은 지우지 않고, 조회 → 미리 보기 → 적용과 감사 기록, 권한은 데이터 표)과 진행 중인 대전 상태의 주기 저장 · 서버 재시작 뒤 복구. 명중 판정 되감기(`LagCompensationHistory`, 지금은 Shooter3D)는 근접 · 투사체 · 다른 키트에도 잇는다.
- 핑 후속: 팀에게만 보이기, 서버 판정, 벽 너머 윤곽, AI 동료의 핑 반응.
- 욕구 수치 합치기: 모험 키트의 `AdventureVitals` · 서부 말 코어 · 타이쿤 손님 수치를 `NeedSet` 으로 옮기고, 은신처 · 모닥불 · 침대 휴식과 채집 · 수색을 생존 콘텐츠에 잇는다.
- 트랙 편집기 후속: 트랙 · 키 편집기에 이징 곡선 미리보기를 그리고 겹침 블렌드 단위 테스트를 더한다.
- 챕터 전환 연결: `StoryRoster` 의 챕터 · 캐릭터 전환을 게임에 잇고, 상성 표를 공용 하나로 합치고, 입장 횟수 제한이 있는 인스턴스 던전을 둔다.
- 피로도 · 직업 트리 연결: 일일 입장 피로도를 두고 `JobTree` 를 JRPG 밖에 잇는다.
- 놀이공원 후속: 직원 · 청소, 시승 카메라 · 사고, 동물 우리(면적 · 지형 · 식생 복지, 번식 · 탈출), 손님 · 시설 모델의 도시 건설 · 식당 공용화, 손님 생각 클릭 화면.
- 산출 보너스 후속: 가공 · 요리 장치 · 조련 · 무역에도 생활 레벨의 산출 보너스를 걸고, 대화 `pickTopic` 단위 테스트와 거점 화면의 줄 선택 검증을 더한다. 생활 · 거점 경영의 본체는 갈래 `w3-lifeskill`(8ebe517698 까지)에 있고 병합 대기다.
- 분대전 일러스트: 임시 깃발 그림을 대기 동작 · 터치 반응이 있는 2D 골격 일러스트로 바꾼다.
- 렌더 후속: 틸트 시프트를 타이쿤 씬에 켜고, 손님 · 유닛 임포스터 아틀라스를 만들어 게임 콘텐츠에 잇는다.
- 서사 · 생활감: 단서 감각 강조, 늦게 돌아오는 결과, 야영지 운영, 야생 생태, NPC 기억 반응, 무기 손질, 강도 계획, 휴대폰, 라디오, 부동산 · 사업 수입, 주인공 전환.
- 외형 · 대화 카메라 나머지: 옷 한 조각 안의 천 · 가죽 · 금속을 따로 염색한다(마스크 텍스처와 셰이더). 뿔 · 꼬리 · 귀, 오드아이, 목소리, 문신 · 흉터 배치, 대화 카메라, 밀치기 · 낙하 · 표면은 갈래 `w3-charcustom`(4640f3d76c~6fd2aa0757)에 있고 병합 대기다.
- 수렵 액션 규칙(갈래 `w3-hunting` 병합 대기. 병합 뒤 남는 몫: MonsterHuntRPG 의 분노 게이지를 `AwakeningGauge` 로 옮기고 저장 형식 판을 올린다): 무기 종류 · 예리도 · 장전, 함정 · 포획, 올라타기, 영역 다툼, 빈사 도주 · 둥지 회복, 방어구 스킬 · 식사, 인원 비례 체력.
- 실시간 턴제 나머지: 패시브 영구 습득을 게임에 잇고, 캐릭터별 전투 자원과 회화풍 렌더(붓 자국 · 색 보정)를 더한다.
- 렌더 · 사냥 추가분: meshlet, 가상 그림자 맵, 가닥 머리카락, 먼 구름 굽기, 상처 부위 집중 모드, 바이옴 계절 주기, 체중에 따른 체형 변화, 야영 요리 버프, 기체 · 무기 도색 · 데칼 꾸미기.
- 저격 나머지: 적이 시체를 발견해 숨길 이유를 만든다(지금은 놓은 시체가 3 초 뒤 사라진다), 옮기는 동안 이동 감속 · 사격 제한, 난입 예고 HUD · 소리, 난입 상태 · 놓은 지뢰의 저장(난입 문턱을 넘으면 리플레이가 갈린다). X선 킬캠 · 지뢰 · 환경 처치 · 쌍안경 · 시체 옮기기 · 난입은 갈래 `w3-sniper`(9 커밋)에 있고 병합 대기다.
- 탐험 공포 나머지(추격 · 연출 즉사 · 레일 카메라 · 정신 조종 · 덩어리 · 실루엣은 갈래 `w3-horror` 24a792d7a8 병합 대기. 남는 몫: 레버 · 그네 퍼즐): 추격 · 즉사 연출, 2.5D 레일 카메라, 정신 조종, 여러 몸이 뭉친 덩어리, 실루엣 · 저채도 화면, 숨는 곳과 추격을 묶은 무대.
- HD-2D 나머지: NPC 필드 커맨드, 주인공별 장 선택과 파티 대화의 게임 연결, 부직업 · 서포트 어빌리티, 도트 스프라이트의 3D 광원 · 그림자 · 틸트 시프트.
- 소울라이크 나머지: 무게에 따른 구르기, 바닥 메시지 · 혈흔 · 소환 · 침입, 마상 전투, 보스 올라타기, 자세 전환, 변신 · 분신 · 상대 정지, 일기토, 공포 도주, 바람 길 안내, 흑백 화면, 3D 소울라이크 무대.
- 패드 후속: 적응형 트리거(SDK 계약이 들면 구현 전에 사용자에게 묻는다), DualShock 4 · Switch 패드와 Android · 웹의 자이로.
- 생존 서사 나머지: 시간이 지나면 끊기는 전기 · 수도, 우울, 보는 방향 밖을 가리는 시야 원뿔, 시간을 멈춘 부위 조준, 특전(퍽), 착용 강화복, 협동 수집 밖의 자물쇠 따기, 즉시 짓고 고치는 전투 건설, 플레이어가 만드는 섬(UGC).
- 도시 · 생활 시뮬 나머지: 주거 · 상업 · 산업 구역 지정과 수요, 마법부여 · 연금, 배워서 외치는 주문, 직업 · 인생 단계와 노화, 전기 · 수도 · 쓰레기망, 재난.
- 전장 슈터 나머지: 지휘관 · 분대 명령 · 붕괴 시작 · 검 가드 · 밀기의 플레이어 조작 화면(지금은 exec 명령만), 추격 장면이 게임 안에서 시작되는 계기, 쓰러진 아군 살리기와 적 발견 표시. 분대 부활 · 병과 · 붕괴 · 연속 처치 · 에너지 검 · 우주선 · 홀로그램은 갈래 `w3-battlefield`(73a8262b32 까지)에 있고 병합 대기다.
- 몰입 슈터 나머지(갈래 `w3-survivalaction` 에 전부 있고 병합 대기. 병합하면 이 줄을 지운다): 동료 일으키기 · 처형, 초능력 + 원소 반응, 해킹 미니게임, 지키는 동행 · 수호자 적, 몸에 붙는 UI, 무중력 구간, 이면 세계.
- 히어로 슈터 나머지: 영웅 교체 · 역할 제한 · 궁극기, 장비 희귀도 · 시즌 · 공동 이벤트 · 레이드, 전술 일시정지, 체간 일격 · 부활 · 갈고리, 낯선 플레이어 동행, 모래 미끄럼, 겹 음악.
- 숨은 역할 · 장르 전환 나머지: 근접 음성의 실제 소리(지금은 사건만)와 여러 사람 플레이. 숨은 역할 · 음성 사건 · 카드판 밖 퍼즐 · 장르 전환은 갈래 `w3-hiddenrole`(f9b7c133dd · f1d8b25604)에 있고 병합 대기다.
- 장면 중간 렌더 전환: 도트 ↔ 3D 처럼 장면 중간에 렌더 방식을 바꾼다.
- 사냥 · 로그라이트 나머지: 영구 강화 · 난이도 조건의 계정 저장, 부위를 떼어 무기 줍기, 탐지 장치, 속성 탄 · 인계선, 방패 활공 · 잠수, 말판 놀이.
- 젤다 나머지: 천장 통과의 높이 이동, 빛 · 어둠 겹세계(평행세계 뒤), 얻은 도구로 막힌 길 열기.
- 칠하기 숨바꼭질 나머지: 표면 붓칠(캐릭터별 색 텍스처)과 네트워크 복제. 스포이트 · 몸 전체 색칠 · 자세 · 자리 공개 · 분신 · 사용자 맵 · 키 입력은 갈래 `w3-hideseek`(6d4a973739)에 있고 병합 대기다.
- 폐품 수집 나머지: 근접 음성 · 무전, 지도 · 카메라 안내 역할, 괴물 종류, 손전등 · 삽 · 소음, 관전, 1인칭 시설.
- 2D 탐험 나머지: 던지는 도구의 비행, 연속 도전 보스 구성, 먹물 입자, 흔들리는 풀 · 천, 지역별 날씨 입자.
- 조준 범위 표시: `AreaIndicator` 를 어빌리티 조준 미리보기에 쓴다.
- 시나리오 전수 점검: 데모 · 키트 기능 가운데 시나리오가 확인하지 않는 것을 전부 찾아 시나리오를 만든다.
- 씬 뷰 경계 그림: 트리거 · 지역 경계 시각화와 컬링 고정(카메라를 떼고 확인)을 더한다.
- 바다 멀티플레이: `SeaVoyage` 의 클라이언트 입력을 호스트로 보내고, 클라이언트 배에 항구 강화(화력 · 누수 · 선원) 값을 싣는다.
- 눈 · 모래 후속: 걸음 애니메이션 · 발 IK 기준면 · 눈가루 · 모래 VFX, 스트리밍 셀별 변형 보관(메모리 예산), 도장 컴퓨트는 잰 뒤 정한다.
- 저장 형식 판을 0 으로 되돌린다(사용자 결정 2026-12-24): 게임 상태 · 세이브 · 서버 레코드의 `FormatDesc` 판 인자와 "N: … 옛 판은 읽지 않는다" 주석을 지운다. `w3-*` 갈래를 모두 합친 뒤 한 번에 하고, 판 인자를 주면 컴파일되지 않는 상태 형식 선언으로 바꾼다(지금 `FormatDesc` 한 형식이 파생 데이터와 함께 쓰여 숫자를 받는다).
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
