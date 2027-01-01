# Gameplay

## 프레임 순서

`Engine/World/Object/GameObject/Tick/SceneFrameStep.h` 의 `SceneFrameStep` 열거형 하나(열거자 순서가 실행 순서, 전체 순서의 정본). 틱을 쓸 때 보는 차례는 `FrameSystems` → `TickPrePhysics`(PrePhysics · DuringPhysics 그룹, 워커 하나가 오브젝트 하나) → `ApplyPrePhysics`(미룬 구조 변경 → 트랜스폼 쓰기 → 틱 뒤 큐 → 병합 → 시작) → `Navigation` → `Animation` → `Physics`(고정 걸음 그룹: `onRegister` 에서 `registerFixedStep<&T::method>( manager, group )`) → `TickPostPhysics`(PostPhysics · PostUpdate 그룹) → `ApplyPostPhysics`. **한 그룹 안의 오브젝트는 순서가 정해져 있지 않다.** `Main` 모드 오브젝트만 게임 스레드에서 오브젝트 id 순으로 돌아 실행마다 같지만(`TickRegistry::getMainEntries`), 뜻 있는 앞뒤는 그래도 틱 선행 조건으로 건다.

리그(`PoseModifierComponent`)는 `Animation` 단계의 몸 자리로 월드 대상(다른 오브젝트의 소켓 · 발 밑의 땅)을 푼다. 그런 몸은 대상과 같은 쪽에서 옮긴다: 대상이 틱에서 움직이면(카메라에 붙은 시점 총) 몸도 `Animation` 앞 그룹에서(`ShooterViewComponent`), 대상이 물리 단계에서 움직이면(탄 배의 갑판) 몸도 그 뒤에서(`SeaVoyageViewComponent`). 엇갈리면 그려진 손 · 발이 몸이나 대상이 한 프레임에 간 만큼 벗어나고, 리그 안의 값(`reach_error`)은 0 이라 드러나지 않는다 — 시나리오는 그려질 때의 자리를 잰 감시 값(`Shooter.BodyPoseDrift` · `SeaVoyage.DeckBodyDrift`)으로 본다.

## 일을 어디에 두나

위에서부터 처음 맞는 것에서 멈춘다.

1. **자기 오브젝트만 읽고 쓴다** → `onTick`(또는 서브틱). 쓸 수 있는 오브젝트는 `TickContext::getSelf()` 하나이고 `getManager()` 는 읽기 전용이다. 남의 것은 `context.deferPostTickOnComponent( *this, []( T& self, GameObjectManager& manager ) { … } )` 로 쓴다. 틱과 그 도우미에서 `getMutableManager()` 를 부르지 않는다.
2. **이번 프레임 다른 오브젝트의 틱 뒤에 돌아야 한다** → 주 틱에 `addTickPrerequisite( Component::kMainTickID, other.getTickHandle(), type )`. 순서를 얻으려고 서브틱을 만들지 않는다. 서브틱은 틱 함수가 하나 더 필요할 때만 쓰고, 그때는 첫 인자가 그 서브틱 id 다. 남이 이번 프레임에 쓴 트랜스폼을 읽으면 `ReadsWrites`, 아니면 `OrderOnly`. 씬마다 하나인 생산자는 핸들을 내놓고 읽는 쪽이 묶는다. 틱 그룹은 물리에 대한 뜻으로만 고르고 동료 뒤에 오려고 고르지 않는다. `TickPhase` 는 오브젝트 하나 안의 항목 순서이고 오브젝트 사이 순서가 아니다.
3. **다른 컴포넌트를 찾는다** → `ComponentRegistry`: 클래스 본문에 `SW_REGISTERED_COMPONENT( T )` 를 적고 `getAll<T>()` 를 읽는다(표시가 없으면 컴파일되지 않는다). 프레임 경로에서 `forEachGameObject` + `getComponent` 나 `forEachComponentOfType` 을 쓰지 않는다.
4. **모드를 고른다** → `REFLECT( TickMode = Batch|Task|Main )`: `Batch`(기본)는 형식마다 비가상 호출을 파도로 돈다, `Task` 는 틱이 적거나 고르지 않을 때(계획 · 풀이 · 게임 모드), `Main` 은 메인 스레드 전용 API(입력 · UI · 렌더 큐).
   - 주기마다만 할 일은 손 타이머 대신 `kTickInterval`(주 틱 전체) 또는 `registerSubTick` 의 `interval`(일부 · 인스턴스별)로 선언한다. 프레임이 주기보다 길면 주 틱은 `context.getIntervalCount( *this )` 만큼 돈다(형식이 `kTickInterval` 을 선언하지 않으면 컴파일되지 않는다). 한 걸음 함수를 그만큼 부르는 반복은 `context.forEachStep( *this, &T::stepOnce )` 로 쓰고 손으로 짜지 않는다. 서브틱은 `getDeltaTime` 을 쓴다. 판의 시작에서 세는 규칙 시간(쿨다운 · 라운드)은 `Countdown` 이다.
5. **프레임마다 씬 전체를 한 번 본다** → `ISceneFrameSystem` 을 처음 쓰는 쪽이 붙이고 마지막 쓰는 쪽이 떼며, 읽기 · 쓰기는 `getFrameAccess` 에 선언한다. 자기 멤버만 만지면 `ISceneParallelFrameSystem`, 아니면 `ISceneMainFrameSystem`. 공간 질의는 주인이 `onRegister` 에서 채우는 `SceneSpatialGridSubsystem` 층이고 프레임 시스템이 아니다.
6. **구조를 바꾸거나 남의 오브젝트에 쓴다**(생성 · 파괴 · 부모 바꾸기 · 붙이기 · 프리미티브 등록 · 남에게 피해) → `executeOrDeferPostTickOnComponent( *this, … )` 또는 `executeOrDeferPostTick`.
   - **삭제는 표시가 먼저이고 해체는 정해진 단계가 한다**(사용자 결정 2026-12-28, 언리얼과 같다). 병렬 틱은 표시도 바로 세우지 않는다(제 오브젝트 · 제 컴포넌트도). 표시는 서는 즉시 조회(`resolveGameObject` · `findGameObjectBy…` · 순회 · `isDestroyed`)에서 빠지므로, 병렬 틱이 세우면 남의 조회가 스레드 순서에 달린다. 지우는 자리는 순서가 정해진 곳이다: 틱 뒤 작업, 게임 스레드 서브틱(`registerSubTick( …, SubTickThread::GameThread )` — 같은 틱 뒤 큐에서 돈다), `Main` 모드 틱, 틱 밖. "보고 지운다"(`isDestroyed` 확인 → 파괴 → 보상)를 그 자리에서 하면 먼저 온 쪽 하나만 지운다. 지우는 함수는 쓰기 가능한 매니저에만 있어(`GameObjectManager::destroyGameObject`, 오브젝트에는 없다) 틱이 받는 const 매니저로는 컴파일되지 않는다. 멤버 · 캡처에 든 매니저로 병렬 틱 · 병렬 프레임 시스템 · 프레임 일(`FrameJob`)에서 부르면 요청만 기록되고 표시는 틱 뒤 큐가 정해진 순서로 세우므로(`StructuralChangeBuffer::isInParallelTick`, 모든 구성), 호출 직후의 `isPendingDestroy` 에 기대지 않는다. 프레임 일은 도는 동안 큐가 비워질 수 있어 어느 프레임에 표시될지 정해지지 않으므로, 지울 것을 결과에 담아 `finish` 한 뒤 지운다. 그 자리에서 해체하는 함수(`processDeferredDestruction` · `clear` · `destroyComponentsOfModule`)는 열쇠 `ObjectDestructionKey` 가 있어야 컴파일되고, 열쇠는 프레임 밖에서 씬을 통째로 다루는 쪽만 낸다. 틱하는 형식에 열쇠를 내지 않는다.
   - 남을 읽고 쓰는 일이 틱마다 있으면 람다 대신 게임 스레드 서브틱으로 선언한다. 그룹 · 단계 · 주기 · 선행 조건이 그대로 차례를 정한다. 대상이 정해져 있고 워커에서 읽기만 하면 선행 조건(`ReadsWrites`)으로 충분하다.
   - **순서를 얻으려고 미루지 않는다.** 큐는 (디스패치 순번, 쓴 오브젝트 id, 넣은 순서) 순으로 돌아 실행마다 같지만, 오브젝트 사이의 뜻 있는 순서는 아니다. 틱 본문 · 병렬 프레임 시스템이 부른 `parallelFor` 안에서 미뤄도 항목 번호 순이다(겹친 `parallelFor` 의 안쪽 본문에서는 단언으로 멈춘다 — 결과를 칸에 적고 바깥에서 미룬다). 뒤 그룹에서 읽거나 틱 선행 조건을 건다.
   - 게임 스레드 전용 일(물리 질의 · 카메라 레지스트리 · 렌더 상태 · 어빌리티 이벤트 전달)은 **사건**일 때만 큐를 지난다. 형식이 매 프레임 틱 전체를 미루면 안 된다. 틱은 자기 오브젝트 일을 두고, 컴포넌트 순회는 `GameObjectManager::forEachActiveRegistered<T>` 로 한 곳에서 한다(Engine 형식은 `SW_SCENE_SUBSYSTEM( Type, 단계, access )`, GameFramework 형식은 `ComponentFrameSystem<System, Component, &Component::pass>` 를 상속하는 프레임 시스템 — 파생은 `kFrameSystemKey` 한 줄이고 `onRegister` 가 `acquireFrameSystem<System>`, `onUnregister` 가 `releaseFrameSystem<System>`). 프레임 시스템의 일은 `ApplyPrePhysics` 큐에서 돌므로 `PostPhysics` · `PostUpdate` 틱의 이번 프레임 결과(포즈 · 겹침)를 읽는 일은 Engine 형식이면 서브시스템 단계를 `ApplyPostPhysics` 로 고르고, GameFramework 형식은 틱이 칸에 재 둔 값을 다음 프레임 시스템이 읽는다(`VehicleSeatSystem`). 사건만 미루는 곳은 호출 자리에 이유 한 줄을 적는다. 다른 형식의 결과를 더 일찍 읽어야 하면 "프레임에 한 번" 호출(`GroundSurfaceComponent::sampleGroundOnce`)로 순서를 드러낸다.
- 병렬 틱이 남을 읽어 단언에 걸리면 `readOther` · 틱 뒤 작업 · 그룹 옮기기로 고친다. 틱 비용 기반 분배는 기본 정책이 아니다.
- 이미 안에서 나눠 도는 서비스(`MeshLODSubsystem` · `TextureStreamingSubsystem` · `SceneAudioSubsystem` · `SceneVFXProviderSubsystem` · `NetObjectTableSubsystem` · `SceneNetContextSubsystem`)는 서비스 파도에 넣지 않는다.
- 근접 장치 · 감지 · 넷 관심 격자는 `SceneSpatialGridSubsystem` 로 옮기지 않는다(다시 볼 조건: 근접 노드 × 태그 후보가 프레임당 1 만 초과 → 노드에 필수 `range` 칸 + 태그 층 격자, 자극 64 개 넘게 모으는 키트 → `PhysicsCharacter3D` 층 질의). 캐릭터 일괄 이동은 유지한다.

## SceneIterationKey

`forEachGameObject` · `forEachComponent` · `forEachComponentOfType` · `getAllGameObjects` 는 컴포넌트 코드가 만들 수 없는 `SceneIterationKey` 를 받는다. 씬 순회를 가진 틀(자동화 감시 값, 열쇠를 받는 `SW_DEV_COMMAND`, 디버그 HUD 구간, 저장)이 열쇠를 넘기고, 엔진 소유자는 이유를 달아 friend 가 되며, 테스트는 `SceneIterationTestAccess` 를 쓴다. 씬을 도는 공개 도우미는 열쇠를 인자로 받는다. 자기 오브젝트 순회(`getOwner().forEachComponentOfType`)는 열쇠가 필요 없다.

## 트리거 · 물리

- 겹침은 오브젝트 쌍(`PhysicsOverlapTracker`), 막는 접촉은 바디 쌍. 한 프레임에 끝 먼저 → 시작. 셀 · 하위 레벨 오름은 "안에서 생성" 진입, 내림 · 파괴 · 비활성은 이탈.
- "안에서 생김" 진입은 물리 표시(`OverlapInfo::_bOtherSpawnedInside`, 상대 첫 바디의 첫 스텝)로 가린다. 겹침 길에 프레임 수 창을 두지 않는다(스텝 없는 프레임이 끼면 틀린다). 새 바디 컴포넌트는 첫 바디를 만든 뒤 `markBodyCreated` 를 부른다.
- 활성자 볼륨 파생은 `GameplayAuthority`(Server · Local)를, 지역 모듈 처리기는 `getAuthority` 를 반드시 고른다.
- 지역 효과(용암 · 늪 · 독가스 …)는 모듈 한 줄(`SW_STATIC_REGISTRATION`)로 더한다. 영역마다 컴포넌트를 늘리지 않는다. 모듈은 서로를 모르고, 반응 컴포넌트는 태그 · 속성만 읽는다.
- 표면 변형 층의 칸은 GPU 에만 있다(`SurfaceDeformLayer` 컴퓨트). 게임 코드는 도장을 넣기만 하고 높이를 되묻지 않는다. 충돌 · 내비 · 높이장은 바꾸지 않는다.
- 탈것 · 관성의 바깥 힘은 `InertiaSettings::computeAlongAcceleration` 한 벌을 함께 쓴다. 배는 새 물리 없이 조합한다.

## 전투 · 게임 규칙

- 탄 효과는 표면 종류 표의 반응 표(`SurfaceTypeDef::findReaction`, 사건 `ProjectileHit`, 탄 태그 조건)가 정한다. 탄에 반응 수치를 베끼지 않는다. 표면 반응(발걸음 · 탄 맞음 · 충돌 · 몸 맞음)은 이 표 하나에 둔다. 무기 호환은 탄 태그 식(`_accepts`).
- 2D 는 평면 제약 3D 다. 차원마다 관통 · 튕김 · 유도를 두 벌 쓰지 않는다. 걸음 안에서 세계를 바꾸지 않는다(사건은 걸음 뒤). 복제가 생기면 시뮬레이션과 짐(`ProjectilePayload`)은 서버 권위.
- 리스폰: `MechArenaSimulation`(비트 동일) · `TrampolineArena` · 카트 관문은 공통 키트로 옮기지 않는다. 목숨 · 시체 · 적 리셋 · 팀 코스트는 장르 규칙, 동료 부활은 `HealthStateMachine`. 클라이언트는 정책 종류 · 지점 id 해시만 보내고 자리 · 비용 · 잔액은 서버가 판정한다.
- `GameActionCall` · `ActionRegistry` 와 GAS 형 `Ability` 는 합치지 않는다.
- 잔상은 품질 단계별 상한을 둔다. 분신은 별도 프리팹 · 애니메이션 인스턴스로 하고(포즈 재생형인지 독립 개체인지 먼저 가른다) 임의 그래프 · 모듈 시스템을 먼저 들이지 않는다.
- 런타임 UI 화면 전환은 화면마다 문서 애니메이션(`Open` · `Close`)이고 스택 공통 전환은 두지 않는다. 결제 상품(`<Product>`)은 `StorePurchaseFlow` 길이라 상점 화면에 싣지 않는다. 인벤토리 명령 하나는 `CharacterEquipmentComponent` 의 반사 함수 하나다(클라이언트가 부를 수 있는 것은 `FUNCTION( Server, Reliable, Validate )` 와 검증 짝). 명령 종류의 열거 · `switch` 를 두지 않고, 가방 · 장비만으로 되는 판정은 `InventoryCommand` · `ItemWorkshop` 의 함수를 부른다.
- 시퀀서에 넘치는 이징(Back · Elastic · Bounce)을 들이지 않는다(블렌드 가중치 계약: 단조 · 0→0 · 1→1). 하우징 저장 정본은 부지 id · 안정 배치 id · 부품 id/판 · 변환(임시 핸들 금지). MMO 는 소유 · 판정 · 저장을 서버 권위로.
- `RTS` 유닛 슬롯은 `SlotHandleTable` 로 옮기지 않는다(순서 · LIFO 빈 칸이 결정적 결과와 저장 바이트에 든다). Meadow 밭 크기 · 사격장 탄착 표면 목록은 코드 상수.

## 로그라이트 콘텐츠

한 판의 선택지 데이터(`*.runupgrades.xml` · `<Rogue>`)를 쓸 때 지킨다. 칸의 뜻은 `RunUpgradeCatalog.h` · `ActionPlatformerCatalog.h` 주석이 정본이다.

- 태그 하나(`<TagSet>`)의 단계(`<Bonus>`)는 4 안팎으로 둔다. 단계의 개수는 그 태그를 다 모은 수(덧수 `tagBonus` 포함) 안이어야 읽힌다.
- 영구 강화(`type="Permanent"`)는 기본 능력치(체력 · 마나 · 피해 · 금화)만 올린다. 새 동작과 태그는 판 안의 선택지가 주고, 영구 강화는 그 선택지를 선행(`requires`)으로 열 수만 있다.
- 음식(`<Food>`)은 회복(`heal`)과 능력치(`upgrade` 의 패시브 강화)를 한 벌로 적는다. 회복만 하는 음식 · 능력치만 주는 음식을 따로 늘리지 않는다.
- 재사용 대기를 줄이는 효과는 대기 시간을 빼는 값이 아니라 속도(배율) 능력치로 적는다. 여러 개가 겹쳐도 대기가 0 이하로 내려가지 않는다.

## 시스템 사이 알림 — 세 길 중 하나

- **필수 일대일 효과**(주는 쪽이 결과를 알아야 하는 것: 부스트 · 아이템 지급 · 피해)는 받는 쪽 리플렉션 인터페이스(`REFLECT( Interface )` + 포트 멤버, `findInterface<I>()`)로 부른다. 받는 쪽이 없거나 거절하면 결과로 돌려주고 경고한다(조용히 사라지지 않는다). 예외: 반경 · 점유자 전체에 거는 지역 피해(폭발 · 용암)는 받는 쪽 없는 대상을 조용히 건너뛴다(언리얼 `ApplyRadialDamage`). 경고는 지정한 한 대상에만.
- **같은 오브젝트 · 아는 상대의 알림**은 컴포넌트 델리게이트(`MulticastDelegate`, `SW_DELEGATE_*`).
- **선택적 일대다 전역 알림**(보내는 쪽이 받는 쪽을 모르고, 받는 쪽이 없어도 정상: 세이브 완료 · 씬 로드 · 상호작용 완료 · 방 클리어 · 쓰러짐 → UI · 퀘스트 · 점수)은 "game" 채널 이벤트 버스(`GameEventUtil::send`). 효과가 필수인 일을 버스에만 싣지 않는다(받는 쪽이 없으면 효과가 빠진다).

## 스트리밍 · 네트워크

- 늘 있어야 하는 서버 스폰은 `_bAlwaysLoaded` 를 켜거나 복제 번호를 매긴다.
- 원점 이동: 트랜스폼 밖에 쥔 씬 자리는 `Component::onWorldOriginShifted` 로 옮기고, 저장 · 데이터 · 시뮬레이션의 절대 자리는 쓸 때 `WorldOrigin` 으로 옮긴다. 디버그 그리기 · MMO 절대 자리를 놓는 게임 코드도 같다.
- 클라이언트 → 서버 셀 상태 보고는 두지 않는다(믿을 수 없는 입력의 공격면). 스트리밍 씬 두 프로세스 짝 시나리오는 그런 게임이 생길 때 만들고, 그때까지 `NetMMOStreamingTest`.
- 로드 큐는 에디터 패널을 두지 않는다(개발 명령 · HUD 자리).
- 길드 창고: 이전 불가 자산은 맡긴 당사자가 허용한 권한 안에서만 다른 계정으로 간다.
- 온라인 키트 테스트 데이터는 합성 fixture 다.

## 리플레이

- 배속은 렌더 프레임당 기록 프레임 수다(시간 배율이 아니다).
- 자유 시점은 해시에서 뺀 재생 카메라다.
- 스트리밍은 Arrival 트랙이 몬다.
- 재생 중 해시가 갈라지면 멈춘다.
- 넷 스냅숏과 네트 판 킬캠 샷캠 연출만 리플레이 밖에 따로 둔다.

## 게임 기능 · 미니게임

- 게임은 Hub 하나다. 엔진 · GameFramework 기능은 빠짐없이 Hub(허브) 장소 · 미니게임 어딘가에서 쓰이고 시나리오로 확인하며, 아직 쓰는 곳이 없는 기능은 "만들 것" 으로 NEXT 에 배치한다. 참조가 0 인 컴포넌트 · 감시 값 · 개발 명령은 린트 `feature-refs` 가 막는다. 게임 이름 · "대형 오픈월드" 키트는 만들지 않고, 장르 키트는 두 번째 사용처에서 같은 계약이 확인될 때 나눈다.
- DLC 는 세이브를 깨지 않는 선택 확장이다. 모드는 쿠킹된 데이터만 받는다(외부 모드는 서명 · 권한 먼저). 하우징 구조 시뮬 · 동시 건축 · 비행 · 코드 에디터 · 마켓 · 클라우드 협업 · 멀티 유저 편집은 범위 밖이다.
- 키트는 모두 링크하고 게임 기능(`GameFeatureSubsystem`)이 등록 · 서비스 바인딩 · 컴포넌트(받는 이름 `GameFeatureReceiverComponent`)만 켜고 끈다(런타임 모듈 로드 · 언로드 금지).
- 새 미니게임은 `hub.minigames.xml` 줄 · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오(이기는 판 · 지는 판) · 허브 입구 자리(`portalSlot`)를 함께 둔다. 입구 드나들기는 `hub_portals` 가 정의를 돌며 본다(시나리오를 고치지 않는다 — 하위 레벨 입구만 제 묶음을 쓴다). 키트에 더하는 규칙은 기본 꺼짐이고, 뽑기는 게임 안 재화만 쓴다.
- 갈 수 있는 곳은 `*.worlds.xml` 한 줄(`WorldDef`)이다. 이동은 행동 `world.travel` 이나 `WorldSubsystem::requestTravel` 로 걸고 게임 코드가 씬을 직접 바꾸지 않는다. 판의 끝은 `WorldSubsystem::endRun`(행동 `run.end`) 하나다(Run 플래그와 Run 월드 기록을 함께 지운다). 방 · 시설 하나를 되돌리는 것은 판의 끝이 아니므로 제 플래그만 지운다. 미니게임(들어갔다 돌아오는 판)만 `MinigameSubsystem` 이 연다.
- 월드로 가는 연출(나가기 · 화면 효과 · 도착 시퀀스 · 조건 · 속도와 음악 이음)은 같은 파일의 `<Transition>` 한 줄(`WorldTransitionDef`)이고, 포탈(`TeleportTriggerComponent::_transition`)과 행동 `world.transition` 은 id 만 가리킨다. 시퀀스를 손으로 튼 뒤 `world.travel` 을 잇지 않는다(건너뛰기 · 미리 읽기 · 저장 잠금이 빠진다). 걸어서 넘어가기(`<Seamless>`)는 링크가 있는 포탈과 `SubLevel` 월드만이다(두 월드를 함께 올린다).
- 미니게임의 글꼴 · 색은 정의의 `uiTheme`(UI 테마 목록의 이름)으로 고르고, 화면 · 자막마다 따로 적지 않는다. 사용자가 고른 고대비 테마가 이긴다. 게임이 더하는 테마 · 글꼴 가족은 덮어쓰기 층(본보기 `game/layers/hub/pixel_fonts`)으로 엔진 목록에 얹고, 테마 시트에 글 크기를 적지 않는다(자막 크기 설정이 듣지 않는다).
- 미니게임 카탈로그는 `ScopedGameFeature::registerCatalog<T>()` 로 받는다. 읽는 종류는 그 켜기 함수 한 곳에만 적고 미니게임 정의에 되적지 않는다(파일은 팩 매니페스트의 `<Data owner>` 줄). 카탈로그만 거는 키트는 켜기 함수를 쓰지 않고 `SW_GAME_FEATURE( Name, &ScopedGameFeature::activateCatalogFeature<A, B> )` 로 등록한다.
- 범용 스크립트 VM 대신 `BehaviorTreeAsset` · `ConditionExpr` · `DialogueGraphAsset` · `AnimationGraphPlayer` 에 노드 · 식을 더한다.
