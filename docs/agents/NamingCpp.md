# NamingCpp

이 컨벤션이 업계 기준보다 앞선다. 업계 기준은 이 문서가 정하지 않은 것에만 쓴다. 이 문서의 규칙(표 · 접두어 · 단복수 · 동사 · 꼬리)은 사용자 승인 없이 바꾸지 않는다(사용자 결정 2026-12-29). 개명 작업이 규칙과 어긋나 보이면 규칙을 고치지 말고 보고한다.

이름 규칙 전부(C++ · 용어 · CMake · Python · HLSL). 함수 첫 단어 · 금지 이름 · 약어 · 모든 낱말과 스크립트 이름 꼴은 린트 `naming-words` 강제(표 `Scripts/lint/tables/NamingWords.json`). 콘텐츠 파일 이름은 [FolderLayout](FolderLayout.md) "콘텐츠".

- 저장 · 네트워크에 이름이 실리는 칸의 이름 바꾸기: 출시 전에는 별칭 없이 바꾸고 옛 개발 데이터를 버린다(기대 바이트 스냅숏은 다시 뜬다). 출시한 뒤부터는 옛 이름을 별칭으로 남긴다(사용자 결정 2027-01-01).

## Naming

### C++

| 대상 | 꼴 |
| --- | --- |
| 네임스페이스 | `sw` 와 그 안(`sw::editor`) |
| 클래스 · 구조체 · 열거 | `PascalCase`, 인터페이스는 `I` + `PascalCase` |
| 함수 · 지역 · 매개변수 | `camelCase` |
| 멤버 | `_camelCase` |
| 상수 | `kPascalCase` |
| 전역 | `gv_camelCase` |
| 정적 변수 | `s_camelCase`, private 정적은 `_s_camelCase` |
| 스레드 지역 변수(`thread_local`) | `t_camelCase`, private 정적 멤버는 `_t_camelCase`(`s_` 를 쓰지 않는다 — 스레드마다 다른 칸임을 이름이 말한다) |
| 매크로 | `SW_SCREAMING_CASE` |

- 이름은 뜻을 말한다. 뜻이 안 보이는 약어를 쓰지 않고 반복 변수 `i` / `j` / `k` 도 쓰지 않는다(최소 `index`).
- 접두어는 범위(`_` · `s_` · `t_` · `gv_` · `out`) 다음에 형식(`b` · `p` · `list` …) 차례로 붙인다: `t_bInListener` · `t_pInnerScope` · `_listItem` · `outbChanged`.
- 상수는 `k` 뒤에 컨테이너 접두어만 받는다(`kArrCommandLineArgumentRange`). bool · 포인터 상수는 `b` · `p` 없이 뜻만 적는다(`kShipping`, `kbShipping` 금지) — 상수는 값이 바뀌지 않아 이름이 조건문에서 그대로 읽히고, 구글 `kName` · 언리얼 빌드 상수도 형식을 붙이지 않는다. 수학 상수도 예외 없이 `kPascalCase` 이고(`MathUtil::kPi` · `kTwoPi`, `PI` · `M_PI` 금지) 정밀도가 다른 사본만 비트 수 꼬리를 단다(`kPi64`).
- **전역 변수**(`Core/GlobalVariable/GlobalVariableManager.h`)는 형식을 앞에 둔다.
  - `SW_GLOBAL_VARIABLE( type, name, default, desc )`: 에디터나 배포 게임에서 바꾸는 런타임 설정. `Dev/` 소스(배포가 짓지 않는 개발 도구)에서는 컴파일 오류다(`SourcePathUtil::isDevFolderSourcePath`). 개발 도구의 스위치는 테스트용이다.
  - `SW_TEST_GLOBAL_VARIABLE`: 벤치 · 자동화 · 진단 스위치. Shipping 에서 상수로 접히고 개발 전용 자리에서만 선언한다(매크로의 `static_assert` 가 부른 파일 경로를 본다).
  - `SW_GLOBAL_VARIABLE_RANGE( type, name, default, desc, min, max )`(`SW_TEST_GLOBAL_VARIABLE_RANGE`): 받는 값의 범위가 있는 int32 · float32 변수. 범위 밖 값은 입구가 거절하므로 읽는 쪽은 자르지 않는다. 형식은 `GlobalRangedValue<type>` 이라 대입 대신 `trySet` 으로 쓴다.
  - `SW_EXTERN_GLOBAL_VARIABLE( type, name )`(`SW_EXTERN_TEST_GLOBAL_VARIABLE`): `extern` 선언. 범위 변수는 `SW_EXTERN_GLOBAL_VARIABLE_RANGE`(`SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE`).

#### Pointers and containers

| 종류 | 접두어 | 예 |
| --- | --- | --- |
| 원시 포인터 | `p` | `pObject`, `_pObject` |
| 스마트 포인터(`unique_ptr` · `shared_ptr` · `weak_ptr`) | 접두어 없음(`p` 를 붙이지 않는다, 사용자 결정 2027-01-01) | `material`, `_device` |
| C 문자열 포인터(`const char*`) | `p`(`sz` · `psz` · `str` 없음). 바깥 API 경계 밖의 글 인자는 `string_view` | `pText`, `_pTypeToken` |
| 이중 포인터 | `pp` | `ppMember` |
| 삼중 이상 포인터 | 금지 | |
| 연관 컨테이너 | `map` | `_mapIDToName` |
| 고정 배열 | `arr` | `_arrBuffer` |
| 가변 배열 · 목록 | `list`(`List` 꼬리 금지) | `_listItem` |
| 집합 | `unique` | `_uniqueOutputID` |
| 바이트 버퍼(이름이 `bytes` · `buffer` · `payload` 등) | 접두어 없음 | `_bytes`, `outBytes` |

컨테이너 · 매개변수 이름은 모두 **단수**다(`_listActors` 금지). 복수는 `unique` 접두어와 바이트 버퍼뿐이다.

#### Parameters

- 출력은 `out` + PascalCase(`outValue`), 컨테이너는 `out` 뒤에 단수(`outListItem`), bool 은 `outb` + PascalCase(`outbChanged`, 입출력은 `inoutbChanged`. 형식마다 겹쳐 실은 읽기 함수의 `outValue` 는 bool 판에서도 그대로 둔다 — `XMLFields::readValueText`). 원시 포인터 출력은 `pOutBuffer` · `ppOutObject`, 입출력은 `inout` / `pInOut`. 헤더 선언에서 맨 `out` 은 막는다.

#### GPU resource verbs (closed vocabulary)

RHI 자원을 소유하는 클래스는 `RHIRenderResource` 를 잇고 아래 동사만 쓴다(`upload` · `applyToGPU` · `isReady` · `releaseGPU` 금지).

| 동사 | 뜻 |
| --- | --- |
| `initRHI( pDevice )` | GPU 자원을 만든다(멱등) |
| `prepareRHI()` | 장치 없이 할 수 있는 준비(파일 읽기 · 해석)를 `initRHI` 앞에 워커에서 한다(기본은 빈 함수) |
| `updateRHI( pDevice )` | 바뀐 CPU 데이터를 기존 자원에 올린다 |
| `releaseRHI( pDevice )` | 장치가 **살아 있다**: 자원을 돌려주고 핸들을 비운다 |
| `clearRHI( pDevice )` | 장치가 **이미 없다**: 핸들만 비운다 |
| `isRHIValid()` | GPU 자원이 지금 살아 있는가 |

`releaseRHI` / `clearRHI` / `initRHI` 를 밖에서 반복 호출하지 않는다. `IRHIDevice` 가 퍼뜨린다(`releaseAllForDevice` …).

### Class suffixes

| 꼬리 | 뜻 |
| --- | --- |
| `…Manager` | 런타임 객체 묶음의 수명과 생성 · 파괴 · 로드 정책을 소유한다 |
| `…Registry` | 등록으로 채우는 조회 표. 수명 정책은 없다 |
| `…System` | 같은 논리로 매 프레임 많은 객체를 도는 것 |
| `…Subsystem` | `SubsystemCollection` 이 수명을 소유하는 단위(`initializeSubsystem` · `shutdownSubsystem`). 엔진 · 호스트 · 씬 · 에디터 · 게임 인스턴스 범위에서 형식으로 찾는다 |
| `…Service` | 온라인 · 서버 네트워크 서비스만(요청 끝점이나 그 클라이언트: `IOnlineServerService`, `OnlineClientService`). 엔진이 소유하는 단위는 `…Subsystem`, 프로세스 안 일(파일 감시 · 쿡)은 `…Watcher` · `…Cooker` 다. `Server` 는 프로세스 전체를 가리킨다(`OnlineServerRuntime` · `ServerRecord`) |
| `…Logic` | 전송을 모르는 온라인 키트 업무 규칙. 키트의 `…Service` 가 부른다(`ChatLogic`) |
| `…Controller` | 흐름 · 상태 기계 하나(`ModuleHotReloadController`). `…Manager` 가 아니다 |
| `…Registration` | 등록 목록에 이어 붙는 정적 레코드(이름 · 순서 · 생성 함수) |
| `…AutoRegister` | 등록을 더하고(모듈 이미지 안이면 모듈 등록이 붙일 때, 밖이면 만들 때) 떼거나 파괴될 때 지우는 정적 객체(`StaticAutoRegister` · `ModuleObjectAutoRegister`) |
| `Subscription` | 파괴가 바인딩을 되돌리는 이동 전용 핸들(`Subscription::Target::bind` · 이벤트 구독) |
| `Scoped…` | 만들 때 걸고 파괴될 때 푸는 RAII 객체(`ScopedMemoryTag`). 꼬리 `…Scope` 는 적용 범위 개념(`PackRuleScope`)만, `…Guard` 는 검증 보초만 |
| `I…Listener` · `I…Sink` | 알림을 받는 인터페이스. 상태 변화 알림은 `…Listener`, 값을 흘려 넣는 출력은 `…Sink`, 동작이나 결과를 바꾸는 확장점은 하는 일로 부른다(`…Remapper` · `…Merger` · `…Validator`). `Hook` 은 쓰지 않는다(사용자 결정 2026-12-30). 받는 능력의 계약은 `I…able` · `I…Collector`(`IHittable` · `IItemCollector`). `Observer` · `Receiver` · `Callback` 은 인터페이스 꼬리로 쓰지 않는다(델리게이트 형식은 `…Delegate`) |
| `…Backend` | 인터페이스의 플랫폼 · 라이브러리 구현 |
| `…API` | C 함수 표 |

- 끝말의 짝(`…Subsystem` · `…System` · `…Codec` · `…Def` · `TUtil`)은 `NamingWords.json` `_suffixRules` 가 판정한다.
- `Anim` 은 `Animation` 으로 풀어 쓴다(바깥 용어 `AnimInstance` 는 예외).
- bool 이 아닌 변수 · 멤버 · 매개변수 이름은 명사로 끝낸다(`writtenArchive` · `foundIndex`, 과거분사 `written` · `found` 만 쓰지 않는다). 실패를 담은 결과는 동사 + `Result`(`writeResult`)다(사용자 결정 2027-01-01).
- bool 변수 · 멤버는 `b` 접두어(`_bOpen`). bool 을 돌려주는 함수는 [Predicates](#predicates-callbacks-results) 를 따른다.
- 그래픽스 형식은 언리얼 · 유니티의 게임 프로그래머가 부를 이름으로 짓는다. 엔진 쪽 이름에는 `Slot` · "슬롯" 을 쓰지 않는다(사용자 결정 2027-01-01): 셰이더 바인딩은 `Register` · `Binding`, 핸들 표는 `Index` · `Entry`, 링의 위치는 `Index` · `Block`. 상용 엔진 · API 가 `Slot` 이라 부르는 것(`MaterialSlot` · UMG 배치 슬롯 · D3D `InputSlot`)과 게임 용어(인벤토리 · 장비 · 세이브 슬롯)는 그대로다. 버퍼를 소유하는 형식은 버퍼 이름을 딴다. 장부 은유(`Ledger`) 대신 `…Tracker` · `…Registry` · `…Allocator`.
- `Scene` 은 한 씬의 데이터를 소유하고, `GameObjectManager` 는 그 오브젝트의 수명을 관리하며 오브젝트를 만들고 · 이름 붙이고 · 찾고 · 파괴한다.

### 컴포넌트 이름

| 규칙 |
| --- |
| `Component` 파생은 이름이 `…Component` 로 끝나고, 컴포넌트가 아닌 형식은 `Component` 로 끝나지 않는다(강제: `naming-words` 의 component 판정, `ComponentHandle` 처럼 `Component` 로 시작하는 이름은 해당 없음) |
| 어순은 `[수식어][기전]Component` — 이름은 하는 일(기전)을 말한다(`NPCScheduleComponent` · `InterpToMovementComponent`) |
| 사건 반응은 `<동사>On<사건>Component`(`DismountOnDeathComponent`) |
| 범용 층(Engine · GameFramework Runtime)의 형식 이름에 장르 · 게임 · 콘텐츠 어휘(Horse · Scare · Gore · Escape)를 쓰지 않는다. 장르 키트 안에서만 쓰는 형식은 키트 접두(`ActionPlatformer…`) |
| 컴포넌트 이름에 `Manager` · `System` 을 쓰지 않는다 — 여러 오브젝트를 도는 일은 씬 서브시스템 · 프레임 시스템의 몫 |
| 층 이름(`SceneComponent` · `PrimitiveComponent` · `PhysicsComponent`)은 그 층의 기반만 가진다 — 트랜스폼 · 모양을 쓰면 `SceneComponent`, 아니면 `Component` 를 잇는다 |
| 상태 없는 역할 계약은 리플렉션 인터페이스(`REFLECT( Interface )`, 이름 `I…`, 강제)로 두고 컴포넌트가 포트 멤버로 내보낸다(`PROPERTY( Interface = I )`) |

### Function names

동사 하나는 뜻 하나이고 표의 한 줄에만 있다. 표의 낱말을 그 줄의 뜻이 아닌 일에 쓰지 않는다(사용자 결정 2026-12-28). 게임 속 행동을 부르는 이름(놀이기구 건설 `buildRide`, 블록 밀기 `PushBlockComponent::push`)은 게임 낱말이라 이 표가 가르지 않는다.

#### One verb per concept

| 개념 | 동사 | 쓰지 않는 것 |
| --- | --- | --- |
| 살리기 / 내리기 | `initialize` / `shutdown` | `startup`, `cleanup`, `teardown` |
| 개발 도구를 찾고 없으면 설치해 갖추기 | `setup` | |
| 메모리 · 칸 · 블록 내주기 / 돌려받기 | `allocate` / `free` | `alloc`, `dealloc`, `dispose` |
| 새 값을 만들어 돌려주기 | `create`(소유 · GPU 객체) · `make`(단순 값) | |
| 받은 메모리 자리에 객체 생성(placement new) | `construct` | |
| 규칙 · 씨앗에서 코드나 내용을 절차 생성 | `generate` | |
| 원본에서 파생 데이터 짓기 / 처음부터 다시 짓기(BVH · 내비메시 · 메시렛 · 밉 · 팩) | `build` / `rebuild` | |
| 이미 있는 그릇의 칸 채우기 | `populate` | |
| 원본에서 다시 읽기 | `refresh`(원본 · 서버에서 다시 읽기, 토큰 갱신) | |
| 두 사본 맞추기 | `sync`(복제 · 편집기 선택 · 시각 맞추기) | |
| 조회 | `get`(늘 있다) · `find`(없을 수 있다) · `tryGet`(`bool` + out, "없음" 을 돌려줄 수 없을 때만) | `fetch`, `retrieve`, `lookup`, `obtain` |
| 원본(파일 · 에셋)에서 읽어 오기(이미 읽어 둔 것이면 그것) | `load` | `getOrLoad` |
| 빌리기 / 돌려주기(늘 짝이 있다. 없을 때 읽거나 만드는 것은 구현이다) | `acquire` / `release` | |
| 얻기, 없으면 메모리에서 만들기(지연 캐시 조회 포함) | `getOrCreate` | `findOrAdd`, 값을 돌려주는 `ensure` |
| 있게 만들되 돌려주는 것 없음 | `ensure*` | |
| 값 계산 | `compute`(다시 셀 때도) | `calculate`, `calc`, `recompute` |
| 이름 · id · 경로 · 참조를 실제 대상으로 바꾸기, 게임의 타격 판정 확정(`resolveHit`) | `resolve` | 아래 네 뜻에 `resolve` |
| 승패 · 결과 정하기 | `determine` | `decide`, `judge` |
| 설정 · 기본값 · 후보 가운데 쓸 것 고르기 | `select` | `choose`, 규칙으로 고르는 `pick` |
| 프레임마다 진행 | `update` | |
| 고정 스텝 하나 진행 | `step` | |
| 쌓인 입력 · 끝난 일 꺼내 처리 | `poll` | |
| 틱 시스템 · 행동 트리가 등록된 것을 부르기 | `tick` | |
| 시계를 일정량 옮기기 | `advance( seconds )` | |
| 소유 컨테이너에 넣기 / 빼기 | `add` / `remove` | |
| 스택 · 큐에 넣기 / 꺼내기(차례대로 꺼내거나 오래된 것부터 버리는 기록 포함) | `push` / `pop` | |
| 나중에 불릴 것을 넘기기(짝으로 끝낸다) | `register` / `unregister` | `add*Handler`, `add*Observer`, `add*Listener` |
| 순서 있는 열 끝에 잇기 | `append` | 글에 `add` |
| 깃발 · 누적값을 읽고 내리기, 자원을 쓰기 | `consume` | 깃발에 `take` |
| 큐 · 상자 · 표에서 꺼내 소유를 넘기기(비었으면 빈 값) | `take` | |
| 나중에 다른 쪽이 처리할 일 맡기기(거절할 수 있으면 `tryEnqueue`) | `enqueue` | 동사 `queue` |
| 광선 · 커서로 집기, 무작위 추첨, 장르 말(영웅 픽) | `pick` | |
| 상태를 바꾸지 않고 판정하기 | `evaluate` | `decide`, `judge` |
| 받은 요청에 프로토콜 답 보내기 | `respond` | `reply`, `answer` |
| 기다리던 비동기 요청을 끝내고 완료 함수 부르기 | `complete` | `answer` |
| 나중에 읽으려고 적어 두기 | `record` | `remember`, `note` |
| 조건에 맞는 것을 목록에 모으기 | `collect` | 목록을 채우는 `find` · `gather` |
| 에디터 패널 뷰 상태 한 벌, 현지화 글 수집, 채집 | `gather` | 목록 모으기 |
| 적용하지 않은 보류분 버리기 | `discard` | `drop` |
| 진행 중인 요청을 그만두고 알리기 | `cancel` | `drop` |
| 바깥 API 가 만든 객체 없애기 | `destroy` | `drop` |
| 상태를 쥔 채 내리기 / 되살리기 | `suspend` / `restore` | `stash` |
| GPU · 다른 스레드가 다 쓴 뒤에 놓기 | `retire` | |

- 개수 변수는 `xCount`, `countX()` 는 훑어서 세는 함수다.
- 꼬리 `…Locked` 는 호출자가 잠금을 쥔 채 부르는 함수이고 선언에 `SW_REQUIRES_LOCK` 를 단다. 같은 계약에 `…Unlocked` 는 쓰지 않는다.

#### Acronyms

- 약어는 어디서나 대문자다: `UISubsystem` · `GPUScene` · `updateUI` · `netObjectID`. 첫 낱말일 때만 모두 소문자(`uiSystem` · `_gpuScene`). 줄임(`Nav` · `Anim` · `Info`)은 약어가 아니고, `Ok` 는 낱말이다(`bOk` · `isOk`).
- 대문자 약어 둘이 붙지 않는다(`RHIUI…`). 소문자 확장자 · 경로, `gv_` 접두어, 서드파티 이름은 철자를 지킨다.
- 새 약어는 `_acronyms` 에 올리고 한 커밋에서 모두 다시 쓴다. 서드파티 철자 · 직렬화 키는 이유와 함께 `_acronymKeep` 에 올린다.

#### Type suffixes

| 꼬리 | 데이터의 쓰임 |
| --- | --- |
| `Def` | 저작 데이터 정의(파일에서 오고 공유되고 불변). 카탈로그의 하위 구조체도 `Def`. 코드 상수 표에는 쓰지 않는다 |
| `Desc` | `create*` · `initialize` · 등록에 넘기는 생성 서술(`NetEndpointDesc`), 코드 상수로 적는 서술자 표 · 템플릿(`NetMessageBodyDesc`, `GBufferLayout::AttachmentDesc`) |
| `Info` | 실행 중 읽는 정적 사실 표(`TypeInfo` · `EnumInfo`, 처리기가 선언하는 매개변수 목록 `IZoneBehavior::ParamInfo`) |
| `Spec` | GAS 뜻만: `Def` 에서 펼친 실행 값(`AbilitySpec`). 고르는 값(`FontDesc`) · 굽기 입력(`OutfitAtlasDef`) · 캐시 키(`VulkanRenderPassKey`)에는 쓰지 않는다 |
| `Config` | 설정 파일 하나의 뿌리 형식(`EngineConfig`), 배포마다 바뀌는 서버 · 키트 구성(`ChatKitConfig`), 임포트 프리셋 파일(`TextureImportConfig`). 코드가 지어 `initialize` · `create` 에 넘기는 값은 `Desc` |
| `Settings` | 실행 중 바꾸는 사용자 · 게임 설정, 프로젝트 전역 엔진 표(`PhysicsSettings`), 프로젝트 설정 파일 안의 섹션(`RenderSettings`), 컴포넌트 하나의 연출 · 물성 값 묶음(`FogSettings` — 언리얼 `FPostProcessSettings`) |
| `Rules` | 키트 · 게임 규칙 값 묶음(`MatgoRules` · `AutosaveRules`, 카탈로그의 `<Rules …/>` 줄). `initialize` 에 넘겨도 규칙 값이면 `Rules`, 크기 · 자리처럼 만들 때만 쓰는 값은 `Desc`(`InventoryDesc`) |
| `Data` | 파일 내용 · 바이트 · GPU · 그리기 자료 묶음(`MeshAssetData` · `CanvasFrameData`)과 GAS 용어(`AbilityEventData`). 저작 정의는 `Def`, 만들기 인자는 `Desc`, 규칙 값은 `Rules` |
| `Preferences` | 에디터 사용자 환경(`EditorPreferences.json` 섹션, `EditorPreferencesAutoRegister`). 게임 · 프로젝트 설정은 `Settings` |
| `Params` | 호출 인자를 한 값으로 묶은 것. `Options` 꼬리 금지(호출 선택 · 명령줄 인자도 `Params`, 만들기 · 등록 서술은 `Desc`) |
| `Context` | 호출 · 패스 · 프레임 하나 동안 피호출자에게 넘기는 환경. 주인이 보관하는 대상별 기록은 `Record` |
| `Unit` | 게임플레이 단위, `AnimationSubsystem` 의 애니메이션 스켈레탈 메시, 또는 측정 단위 |

`RT` 는 렌더 스레드다. 렌더 타깃은 `RenderTarget` 으로 쓴다.

#### Names and strings

- **이름은 `hashed_string` 이다.** `const hashed_string&` 로 받는다. 리터럴은 암시적으로, `string_view` / `string` 은 명시적으로 바뀐다(`hashed_string( text )`).
- `hashed_string` 오버로드 옆에 `string_view` 오버로드를 두지 않는다. intern 하면 안 되는 조회는 따로 이름을 준다(`findStringByText`).
- `hashed_string` 은 `FName` 을 따른다: `==` 는 대소문자를 무시하고 `operator<` 는 없다. 정렬은 `HashedStringLexicalLess`(출력) · `fastLess`(조회).
- 빈 이름은 `c_str()` / `view()` 로 빈 글을 준다. 보일 글은 `toString()`(`"None"`)에서 얻는다.
- 열거자: `EnumInfo::getNameByValue` 는 이름(`hashed_string`)을, `toString` 은 보일 글을 돌려준다. 이름에서 `c_str()` 로 글을 꺼내지 않는다.
- 문자열 형식은 내용으로 고른다: 프레임마다 쓰는 이름은 `hashed_string` 이나 기존 저장소를 가리키는 `string_view`. `fixed_string<N>` 은 코드가 한도를 정한 글에서 힙을 쓸 수 없을 때(크래시 · 로그 · 시그널 경로)나 고정 버퍼가 필요할 때(ImGui)만. 15 자 이하 `string` 은 힙을 쓰지 않는다(SSO).

#### Predicates, callbacks, results

- 술어는 질문으로 읽힌다: `is` / `has` / `was` / `can` / `should` 나 3 인칭 동사(`supportsX` · `usesX`). `check*` 는 술어가 아니다(`bool` 이면 `is*`, 단언하는 `void` 면 `assert*`). `setX()` 와 짝인 getter 는 `getX()` / `isX()`. `requires*` 는 쓰지 않고 `needs*` 로 쓴다(`require` 는 멈춤 동사다).
- `on*` 은 알림 처리기이고 등록하는 호출이 아니다.
- 낱말은 풀어 쓴다(저장소 형식이 줄인 경우 예외: `XMLNode::attribute()`).
- 동사의 약속과 선언이 어긋나면(bool + 출력 인자인 `get` · `find` · `make` · `compute` · `resolve` · `sample`, 비 const 조회, `expected` · bool 을 돌려주는 `require`, `…OrAdd` · `…AndCache`) 린트 `naming-contracts` 가 막는다(지금 이름은 기준선, 줄면 `--ratchet`).
- 실패할 수 있는 동사(`load` · `save` · `read` · `write` · `parse` · `apply` · `remove` · `spawn` · `attach` …)가 돌려주는 `bool` 은 `[[nodiscard]]`. 버릴 때는 `(void)call(); // 이유`.

### 용어 — 같은 단어 한 뜻

새 이름이 같은 낱말을 다른 뜻으로 쓰면 이름을 바꾼다. 새 낱말은 `Scripts/lint/tables/NamingWords.json` `_words`(문맥마다 갈리면 `_scopedWords`)에 먼저 올리고, 옛 이름은 `NamingWordsBannedNames.json` 의 `_bannedNames` 에 둔다(린트 `naming-words`).

한 개념에는 낱말 하나다. 개념표 `_concepts`(개념 → 고른 낱말 · 동의어)의 동의어마다 막는 줄이 있어야 한다: 낱말 하나는 `_bannedTerms`, 이어 나오는 것은 `_bannedPhrases`, 문맥마다 갈리는 것은 `_scopedWords`(문맥별 뜻은 그 표가 정본). `py -3 -m Scripts naming-census` 의 `concepts.tsv` 가 동의어 수를 내고, 판정을 넓힐 때 남은 이름은 기준선에 두어 새 이름만 멈춘다(`--ratchet` · `--accept`).

감사 후보 목록만 보고 한꺼번에 개명하지 않는다. 모호하거나 틀렸다고 확인한 이름은 수가 많아도 바꾸고(갈래를 가르는 때는 [Integration](Integration.md)), 리플렉션 · 직렬화 · 에셋 경로 참조까지 함께 바꾼다. 이름 · 경로는 도구로 바꾼다(`py -3 -m Scripts rename-symbol` · `move-source`, 여러 쌍과 형식 · 파일 · 폴더를 함께 바꾸는 개편은 `rename-symbol --pairs <표>` 하나 — 옛 이름이 `Source/…` 경로인 줄이 파일 · 폴더다, 전수 개편은 `naming-census --audit --out <저장소 밖 폴더>` 가 낸 표(`violations-*` 는 기계가 판정한 위반, `candidates-*` 는 사람이 정할 후보)의 `new` 칸을 채워 같은 명령에 `--dry-run` 으로 먼저 넘긴다. 그대로 둘 이름은 `=`): 코드 · 문서 · 데이터의 직렬화 이름을 함께 고치고, 데이터 이름이 선언과 어긋나면 아무것도 바꾸지 않는다. 다른 형식도 쓰는 이름은 `형식._칸=_새칸` · `열거형.값=새값` 으로 하나만 바꾼다. 선언을 손으로 고쳤으면 `rename-symbol --verify`(CTest `Scripts.RenameSymbol`)로 본다. 옛 이름을 일부러 적는 줄에는 `keep-old-name` 표지(Markdown 은 `<!-- keep-old-name -->`).

| 규칙 |
| --- |
| Asset = 콘텐츠(`Engine/Data/Asset`, `Content/`), Resource = GPU · RHI 자원만 |
| 업계 공용어는 그대로(Cook · Pawn · Possess). 한 엔진 · 게임 고유 이름 · 브랜드는 내용으로(`BugReport`) |
| Pack(`.pack`) · Watch(자동화 감시 값 — Probe 는 라이트 · 리플렉션 프로브, 카메라 충돌 프로브, 운영 상태 프로브만. 확인용 컴포넌트는 `…TestComponent`, 자체 테스트 상태는 `…TestState`) · Scene(씬 컨테이너 — World 는 월드 공간 뜻만) |
| Module 은 동적으로 올리는 코드 단위만(모듈 문맥의 Image → Library). 렌더러 확장점은 `RenderExtension` |
| Host = 엔진을 돌리는 프로세스와 그 쪽(호스트 범위 서브시스템 `HostLaunch::addHostSubsystem`, 짝 `EngineSubsystems`). 네트워크 끝점 `NetEndpoint*`, 에디터 패널 진입점 `IEditorPanelSubsystem`, 온라인 키트 `IOnlineServerService` · `OnlineClientService` |
| Runtime = 모든 호스트에서 도는 것(키트 `Runtime/`, [FolderLayout](FolderLayout.md) "층 격자" 의 종류). 정의 하나의 실행 중 상태에는 꼬리 `…Runtime` 대신 `…State` 를 쓴다. 모듈 C-ABI 계약은 `Engine/Base/Module` |
| 층 낱말: 층 이름(Core · Foundation · Engine · Game · Editor · Dev · Host)은 최상위 폴더 이름과 같다. 층을 내보내는 매크로는 `SW_<층>_API` 이고 층 이름을 줄이지 않는다(DLL 하나에 매크로 하나, Dev 층은 `SW_DEV_<칸>_API`). 형식이 놓인 층과 다른 층 이름을 접두로 붙이지 않는다(Engine 의 `GameNet…`, Core 의 `Dev…`). `GameObject` · `GameMode` · `GameInstance` 같은 업계 합성어는 층 낱말이 아니다 |
| `Foundation` 은 최상위 층 이름으로만 쓴다. 층 안 폴더 이름이나 주석의 "바닥 층" 뜻으로 쓰지 않는다. 층 · 모듈 바닥 폴더는 `Base` 다(폴더는 린트 `folder-layout` 의 `_layerOnlyFolderNames` 가 막는다) |
| Automation = 시나리오 자동 테스트(`Dev/Tools/Automation`, 실행기 `Dev/Tools/Client/Automation`). "UI Automation" 은 Windows UIA 만 |
| 대상을 인자로 받는 상태 없는 정적 함수 묶음의 이름은 [CppStyle](CppStyle.md) "Helpers" 2(`XxxUtil`) |
| 낮은 층 · 높은 층이 서로 알아야 하면 위가 아래에 건다 |
| 키트 하나의 에디터 확장은 그 키트의 `Editor/`. `Plugin/Editor` 는 GameFramework 자체와 여러 키트를 잇는 확장만 |
| 폴더 · 파일 이름은 내용으로([FolderLayout](FolderLayout.md)). 에셋 파일 형식은 `*Asset`, XML 정의는 `*Def` |
| 콘텐츠가 쓰는 형식의 모듈은 그 도메인이 가진다(`game/` · `common/` · `editor/` · `engine/`) — configure 가 멈춘다(`Scripts/assets/pack_files.py`) |
| 한 판의 규칙 · 상태 컴포넌트는 `GameMode`. `Director` 는 페이싱 · 카메라 연출만. 차지할 슬롯은 `SmartObject`, 장비는 `Equipment` |
| Def 여러 개를 담은 파일은 `<X>Catalog`. `Table` 은 가중 추첨 · 구간 표와 StringTable 만, `Set` 은 GAS 이름과 이름 → 항목 묶음만, 코드 등록 표는 `Registry` |
| 기록 `record`, 지우기 `remove` · `clear` · `untrack`(사용자가 보는 영구 삭제 — 계정 · 에셋 · 메일 — 는 `delete`, 캐시 축출은 `evict`. `erase` 는 컨테이너 · 저장소 연산 API 와 에디터 지우개만, `discard` 는 적용하지 않은 보류분 버리기), 결과 채택 `apply` · `attach`, 허가 `allow` · `accept` |
| 형식 끝말: 리플렉션으로 읽는 칸 묶음 `Params`(`Fields` 는 칸 자체를 다루는 도구만), 비동기 일 하나 `Job`, 결과 `Result`, 테스트 조립 `Fixture`(`Rig` 은 애니메이션 리그만) |
| `Reply` 는 키트 응답 본문, `OnlineServiceClient::Response` 는 전송 봉투. `Since` 는 시간을 세는 칸만 |
| 저작 정의는 `Def` 하나. 값의 갈래(무엇인가)를 고르는 열거형과 그 값을 든 멤버 · 인자 · 지역 · 데이터 속성은 `…Type`(`LightType` · `_type` · `getType` · `type=`), 동작 방식(어떻게 하는가)은 `…Mode`(`PackPatchMode`)다 — 언리얼 `ELightComponentType` · `EBlendMode`, 유니티 `LightType` · `ForceMode`, Godot `Variant::Type`. `Kind` 는 쓰지 않는다(강제: `_scopedWords` 의 `kind`. Source · Test 에 이어 Scripts · cmake · Tools 의 식별자까지 막는다 — 사용자 결정 2026-12-30, 린트를 넓히는 일은 NEXT 2 절. 문자열은 넣지 않는다: VS Code API · clang AST 의 철자가 있다). `Type` 이 C++ · 리플렉션 형식 뜻과 부딪히는 자리는 `…Category`(`ContainerCategory` 옆에 형식 이름 `_containerType` 이 있다). 바깥 API 철자(libclang `CXCursorKind` 와 필드 `kind`, 그것을 든 지역 `cursorKind` · `typeKind`)와 포커 족보(`FourOfAKind`)만 남긴다 |
| 읽기 · 쓰기 동사는 원본 종류를 넣고 짝을 맞춘다: `loadFromAsset` · `loadFromFile`/`saveToFile` · `loadFromDetachedText`(에셋 id 없는 글 — 되돌리기 · 붙여넣기 · 미리 보기)/`saveToString`. `read*`/`write*` 는 바이트 스트림 · Archive, `parse*` 는 글 → 스칼라만. `createGameObject` ↔ `destroyGameObject` |
| 에디터 창 하나의 상태 · 명령은 `<창>ViewModel`(폴더 `Model/`), 문서 사본과 편집 연산은 `<문서>EditModel`([EditorUI](EditorUI.md)). 뷰포트 기즈모 · 핸들 · 브러시의 상태 · 명령도 `…ViewModel` 이고 `…Edit` 끝말은 쓰지 않는다. `Document` 는 메모리에 든 파일 내용만 |
| 실행 중 바꿔 끼우기는 `HotReload`(모듈 · 셰이더 · 설정 · 에셋 — `Live` 는 `LiveOps` 만). 망 상태 흉내는 `NetEmulation`. 로그 창은 `OutputLog`, 명령 입력은 `DevConsole`. 속성 그리드 위젯 · 행 그리기 확장은 `PropertyGrid*` · `IPropertyDrawer`, 패널만 `Inspector` |
| 알림: 버스의 "바뀌었다" 는 `<X>Changed` · `<X>Revoked`, 플레이어 알림 `<X>Notification`, 운영 공지 `Announcement`. `Notice` 는 영어 관용구만 |
| 은유 대신 내용: 셈 `Stats`, 기록 `History`, `InstancedStruct`. 매크로는 낱말마다 `_`(`SW_THEME_COLOR`) |
| Gimmick = 맵 장치 회로(`Gimmick*`, Circuit · Sensor 낱말 없이). 게임 개발 현장에서 널리 쓰는 말은 영어권 업계 용어가 아니어도 둔다 |
| Store = 영속(디스크 · DB · 프로세스 밖) 읽기 · 쓰기 계약만. 메모리 칸 보관은 Pool · Table, 읽어 둔 템플릿은 Library, 쿡 증분 캐시는 Cache, 앱스토어는 AppStore. 오브젝트 생성 · 파괴 소유자는 `GameObjectManager` 이고 이름 표(`GameObjectNameTable`) · 컴포넌트 풀 · id 표 · beginPlay 대기열(`ComponentBeginPlayQueue`)은 따로 둔다 |
| 흐름 동사: 게임 흐름 `start` / `finish`(정상 끝) / `stop`(중도), `begin`/`end` 는 짝 범위, `open`/`close` 는 자원, `enter`/`exit` 는 상태 기계, `complete` 는 비동기 응답 |
| 객체: `GameObject`(엔진) · `Pawn`(조종 대상) · `Agent`(내비 · AI) · `Unit`(RTS · 전술). Entity 는 `NetObject`, Actor 는 `Subject` · `Instigator` 같은 뜻 이름으로 |
| `Window` 는 OS · UI 창만, 시간 구간은 `Interval` · `Span`. 예외는 업계가 window 라 부르는 판정 구간(`TimingWindow` · `MotionWarpingComponent::WarpWindow` · `MoveCancelWindow` · `RhythmJudgeWindow` · 알림 `HitWindow`)이다. 순번 · 흐름 제어 창(재전송 방지 · 송신 · 샘플 버퍼), 서버 사이 요청 한도의 셈(`SharedWindowCounter`), 게임 속 창문은 시간 구간이 아니라 `Window` 그대로다. `Stage` 는 셰이더 · 틱 단계만, 판 단계는 `Phase` |
| 동사 · 명사 한 벌: `require`(멈춤) · `validate`(오류 반환) · `check`(CMake 탐지만), `Schema`(배치 표) · `Codec`(부호화가 있을 때만), `Simulation`(한 판 규칙 — World 는 공간만), `GUID` 하나(글 표기는 소문자 16진 32 자). 금지어와 고른 낱말은 `_bannedTerms` |
| 에디터 뿌리 이름에 Engine 낱말을 쓰지 않고, `EditorContext` 는 이름 전에 구조부터 본다 |
| 모든 낱말을 업계 용어와 대조한다(형식 이름은 기전을 말하고 장르 어휘를 쓰지 않는다). 갈래마다 합치기 전에 `new-api-names` 로 새 이름을 판정한다(에이전트 `integrator`) |
| `Lease` 는 만료가 있는 임대(분산 잠금 · 서버 예약)만. 만료 없이 쥐는 것은 `…Handle` · `…Token` · `…Subscription` · `Scoped…` |
| `Ledger` 는 온라인 재화 원장만(복식 부기의 업계 용어). `Footprint` 는 차지하는 영역 · 샘플 범위만이고 경로 키는 `…Key` · `…Stem` |
| 함수 형식 별칭의 꼬리는 `…Function` 하나(`Fn` · `Func` 금지), 델리게이트는 `…Delegate` |
| `Source/Game` 의 형식은 `…Stage` 로 끝나지 않는다(판 단계 `…Phase`, 차례 한 칸 `…Step`). 줄임 `Sim` 은 쓰지 않고 `Simulation` 으로 쓴다 |
| 없으면 만드는 조회는 `getOrCreate`, 원본에서 읽어 오면 `load` 다. `find…OrCreate` · `OrMake` · `OrInsert` · `OrLoad` 는 쓰지 않는다 |
| 둔 것: `Editor*` · `Automation*` 접두어, App 폴더, `*Info` 정적 사실 표, 폴더 이름과 같은 접두어 묶음, `GlobalVariable`, `GameObjectManager` · `Kit` · `GameFeature`, Foundation/Reflection 평평한 폴더, Graphics/RHI 뿌리, Window/Windows, RHI/GL · DX, Graphics/DebugDraw, `Content/` 대 `Asset/` |

## Scripts and shaders

### CMake

| 대상 | 꼴 |
| --- | --- |
| 옵션 · 캐시 · 전역 변수 · 타깃 속성 · 컴파일 정의 | `SW_SCREAMING_CASE`(`SW_ENABLE_PCH`) |
| 함수 | `sw_snake_case`, 약어도 소문자(`sw_configure_pch`). 정의한 파일만 부르는 함수는 `_internal` 로 끝내고 다른 파일이 부르면 떼기(강제: 린트 `cmake-function-visibility`) |
| 함수 지역 · 파일 임시 변수 | 소문자 `snake_case`, `sw` 접두어 없음 |
| `cmake_parse_arguments` 접두어 | `ARG` |
| 제품 타깃 | `PascalCase`, 내부 `INTERFACE` 깃발 타깃은 `sw_snake_case` |
| 파일 이름 | `PascalCase.cmake`, `cmake -P` 테스트 드라이버는 `Run<What>.cmake` |

- 함수의 동사는 본문이 한 약속을 지킨다: `sw_require_*` 는 `FATAL_ERROR` 로 멈추고, `sw_check_*` 는 결과를 `PARENT_SCOPE` 로 돌려주며 멈추지 않는다(`_cmakeVerbs`).
- 로그는 `sw_log(<단계> <모드> <글>)`(cmake/Modules/Config/Log.cmake)로 찍는다. `[SW-<단계>] ` 가 붙어 CMake · 외부 라이브러리 출력과 갈린다. 단계는 파일 자리가 정한다(강제: 린트 `cmake-log-prefix`).
- **`macro()` 금지**(린트 `conventions` 강제) — 지역이 모두 호출자로 샌다. `function()` + `set(<name> … PARENT_SCOPE)` 를 쓴다(3.24 를 요구하므로 `return(PROPAGATE)` 는 없다). 호출자 범위에서 돌아야 하는 본문만 이유 한 줄과 함께 macro.
- 개명은 저장소 밖(스크래치패드)의 쌍 표로 `py -3 -m Scripts rename-symbol --pairs <표>.json` 을 돌린다(저장소 안 표는 도구가 거절한다. 지역은 `"scope": "cmake"`, `_bannedNames` 에 올리지 않으려면 `"ban": false`). 저장소에는 `NamingWordsBannedNames.json` 의 `_bannedNames` 줄(옛 → 새 안내)만 남는다. 옛 바닥에서 갈라진 갈래를 합친 뒤에는 `rename-symbol --reapply`(표 없음)로 남은 옛 이름을 바꾼다.

### Python

PEP 8 을 따른다. Python 이름은 C++ 이름을 따라가지 않는다. 데이터로 읽는 JSON 키 · C++ 이름은 문자열 그대로 둔다.

| 대상 | 꼴 |
| --- | --- |
| 모듈 · 패키지(파일 · 폴더) | `snake_case`, 표준 라이브러리 모듈 이름은 쓰지 않는다 |
| 함수 · 메서드 · 변수 · 매개변수 · 속성 | `snake_case`, 깃발은 C++ `b` 접두어를 뗀다(`dry_run`) |
| 정의한 파일만 쓰는 최상위 함수, private 메서드 | 앞 `_` — `Internal` 꼬리가 아니다. 테스트라도 다른 파일이 쓰는 함수는 `_` 를 뗀다(최상위 함수는 린트 `python-style` 강제. `main` 과 unittest 가 이름으로 부르는 함수는 뺀다) |
| 클래스 · 예외 · `TypeVar` | `PascalCase` |
| 모듈 · 클래스 상수, 열거 멤버 | `UPPER_CASE`, 함수 지역 상수는 `snake_case` 지역 |
| 바깥 API 재정의 | 바깥 철자(`setUp` · `do_POST`), `NamingWords.json` `_keep` 에 올린다 |
| CLI 하위 명령 · 린트 규칙 id | `kebab-case`, 명령 이름은 명령 표(`common/script_command.py` 의 `COMMANDS`)에 한 줄로 적는다(테스트 `Scripts.ScriptCommand` 가 표와 클래스를 맞춘다) |
| 검사 | 문제를 돌려주면 `find_<what>_problems`, 멈추면 `require_<what>`, 오류나 판정을 돌려주면 `validate_<what>`, bool 은 `is_` · `has_`. `check_` 는 쓰지 않는다(린트 `conventions` 강제. CMake `CheckXXX` 류 탐지만). `_banned` 동사 · `_bannedTerms` 는 스크립트 이름에도 적용된다 |
| 예외 | 오류는 `Error` 로 끝낸다(`StageFailedError`). 오류가 아닌 멈춤 신호는 안 붙인다(`RunStop`, `_keep`) |
| Python 이 주인인 계약의 JSON 키(`CookContract.json` · 손으로 읽는 임포트 설정) | `snake_case`. 리플렉션으로 읽는 키는 C++ 멤버 이름을 지킨다(`_width`) |
| 셸 스크립트 · 함수 | `snake_case` |

꼴(Python 3.14). docstring · 형식 주석 · encoding · `os.path` · `raise SystemExit` · 뒤 폴더를 쓰는 import 는 린트 `python-style` 강제:

- 모듈 docstring, 그다음 `from __future__ import annotations`.
- 모든 함수에 주석을 단다(`__init__` 은 `-> None`). `X | None` 과 내장 제네릭을 쓰고 `typing.Optional` / `List` / `Dict` 는 쓰지 않는다.
- 텍스트 I/O 는 `encoding="utf-8"`(바이트는 `"rb"` · `read_bytes()`).
- `pathlib.Path` 를 쓴다. `os.path` 는 `normpath` · `relpath` · `commonpath` · `commonprefix` · `expandvars` · `splitext` · `normcase`(pathlib 에 짝이 없다)에만. 그 밖은 재 보고 느린 핫 루프에서만 이유와 수치를 주석에 적고 쓴다.
- `__main__` 한 줄은 `sys.exit(…main())`, `raise SystemExit(…)` 금지(테스트는 `unittest.main()`).
- `Scripts/` 의 명령은 `Command` 하위 클래스(한 줄 리터럴 `name`)이고, 이름 · 모듈 · 도움말은 `common/script_command.py` 의 표 `COMMANDS` 에 한 줄로 적는다. `run` 은 `ExitCode` 를 돌려주고 실패는 `CommandError` 를 던진다. 같은 일의 명령 여럿은 파일 하나에 둔다. 린트 규칙은 `lint/rules/` 모듈(주제별 파일 하나에 규칙 여럿)의 `LintRule` 하위 클래스다(`lint/lint_rule.py`): `inspect` 는 파일 하나를 보고 `evaluate` 는 찾은 것을 문제 줄로 바꾼다. 폴더는 제 폴더와 앞 폴더만 import 한다(차례는 [FolderLayout](FolderLayout.md) 3 절). 경로로 실행하는 파일만 `sys.exit(XCommand.main())` 으로 끝낸다.
- 명령의 출력은 `print` 가 아니라 `common/command_output.py` 의 `output` 이다. 화면에는 고칠 것과 진행률만 나오고 나머지는 `build/Logs/<명령>.log` 에 있다: 고칠 것은 `problem`(또는 `CommandError( 글, 경로, 줄 )`), 진행률은 `progress`, 단계의 끝은 `step`, 끝 요약에 붙일 글은 `add_summary`, 그 밖의 글은 `detail`, 다른 프로그램이 읽는 끝 줄은 `result`, 명령의 산출물(목록 · 표 · 미리보기)은 `data`, 자식 프로세스는 `run_child`.
- 예상한 예외만 잡는다. `except Exception` 은 계속 가야 하는 경계에서 삼킨 것을 보고할 때만. 필수 설정이 없으면 `sys.exit` 로 멈추고 `os.environ.get( "X", "<기본값>" )` 은 쓰지 않는다.

### HLSL

셰이더는 HLSL 이 표현할 수 있는 한 C++ 규칙을 따른다. 형식 · 구조체 필드 · 함수 · include 가드의 꼴은 린트 `shaders` 강제.

#### Functions

- `camelCase` 에 `sw` 접두어 없음. FXC 에는 네임스페이스가 없어 공유 헤더(`.h` · `.hlsli`)의 함수는 구조체에 속한다.
- 첫 인자가 구조체였던 함수는 그 구조체의 멤버(`instance.computeTint()`), 구조체를 만들거나 인스턴스가 필요 없는 것은 `static` 멤버(`InstanceData::load( slot )`).
- 공유 헤더는 구조체를 멤버와 함께 선언하고 밖에서 정의하며 `static` 을 되풀이한다(FXC 는 어긋남을 거절한다). `public` / `private` 는 예약어이고 `const` 멤버는 컴파일되지 않는다.
- `.hlsl` 하나에서만 쓰는 도우미는 자유 함수.
- C++ 함수 이름 규칙을 따른다(`Bindless::loadRwTexture2D`, `SW_LoadRWTex2D` 아님). GPU 동사: 버퍼 · RW 텍스처 원소는 `load` / `store`, 텍스처 읽기는 `sample` / `gather`.
- 진입점은 `VSMain` / `PSMain` / `CSMain` 을 유지한다(컴파일러와 파이프라인 XML 이 문자열로 부른다).
- **NVIDIA OpenGL 이 잘못 컴파일하는 분기 꼴**(DXC SPIR-V → ARB_gl_spirv): 한 식으로 남아야 하는 함수의 조기 `return`, 앞 분기의 `&&` 항을 되풀이하는 `else if`. 대신 중첩한다: `if ( a ) { if ( b ) { … } else { … } }`. 둘째는 린트 `shaders` 가 막는다.
- **스위치는 정의를 고르고 본문 안 분기를 고르지 않는다.** 패스 · 기능 스위치가 바꾸는 단계는 경우마다 정의가 하나인 멤버 함수로 두고 파일 수준 `#if` 로 고른다(꺼짐 = 빈 정의). 본문 안 `#if` 는 백엔드 매크로에만.

#### Types, fields, locals, constants

| 대상 | 꼴 |
| --- | --- |
| 형식 | `PascalCase`, `_t` · `Sw` 없음(`InstanceData`). C++ 를 비추는 구조체는 그 이름을 따른다 |
| 구조체 필드 | `_camelCase`, 비추는 C++ 멤버와 같은 이름 |
| 지역 · 매개변수 | 뜻 있는 `camelCase`: 한 글자 · `idx` / `inst` / `dtid` 금지 |
| `out` / `inout` 매개변수 | `out` / `inout` 으로 시작 |
| 고정 크기 지역 배열 | `arr` + 단수 명사 |
| `groupshared` | `s_`(`s_arrKey[]`) |
| 지역 `const`, 파일 범위 `static const` | `kPascalCase` |
| `#define` | `SW_` + `SCREAMING_CASE`, 자원 · 함수 · 형식의 별칭으로 쓰지 않는다 |
| include 가드 | `SW_<DOMAIN>_<FILE>_HLSLI`, 선언 헤더(`shared/` 의 `.h`)는 `SW_<DOMAIN>_<FILE>_H` |
| 전역 · cbuffer 멤버 | `g_` + `PascalCase`(`g_ViewProj`) |

- 뜻이 안 보이는 약어를 쓰지 않고(`_position`, `_pos` 아님) HLSL 예약어(`sample` · `point` · `texture` …)를 이름으로 쓰지 않는다. <!-- keep-old-name -->
- 머티리얼 구조체 필드(`SW_MATERIAL_BEGIN`)는 문자열로 묶인다: `.material` 속성과 C++ 매개변수가 `_` 를 포함한 필드 이름이다. 채움 칸은 이름을 짓지 않고 `SW_MATERIAL_PADDING( n );` 로만 적는다(앞말은 엔진이 define 으로 내려주고 머티리얼은 그 선언으로 채움 칸을 가린다).
- `py -3 -m Scripts format` 이 셰이더를 서식화한다. 컴퓨트 진입점은 `[numthreads(…)]` 가 아니라 `SW_NUMTHREADS( x, y, z )`(린트 `conventions` 강제).

#### String-bound names

- 전역 · cbuffer 멤버와 이름 · 시맨틱 · 외부 정의(`DX11` · `SW_PASS_*` · `MATERIAL_*`) · `binding_slots.h` 매크로 · 셰이더 파일 이름 · 머티리얼 필드는 C++ 에서 **이름으로** 묶인다. 서식 때문에 바꾸지 않고, 컨테이너 · 복수 · 약어 규칙도 적용되지 않는다.
- **하나를 개명하면 같은 커밋에서 C++ 도 바꾼다.** `ShaderBindingValidator::validate` 는 모르는 반사 이름을 예약 텍스처 · 샘플러 자리와 엔진 상수 버퍼 필드(둘 다 DX 만) 밖에서는 건너뛰어 놓침이 조용하다.
- **엔진 텍스처 인덱스는 한 표에서 나온다**: 역할은 `shared/binding/engine_texture_roles.h` 의 끝에 한 줄로만 더한다. C++ 열거 `EngineTextureRole` · PassCB `g_<Name>Index` · 에뮬 칸 선언이 거기서 나온다. PassCB 인덱스 필드를 손으로 쓰지 않는다 — 둘째 목록은 어긋나 에뮬레이션 백엔드가 마젠타로 그린다.
- **엔진 상수 칸도 한 표에서 나온다**: `shared/binding/engine_constants.h` 의 버퍼 목록(Frame · View · Pass)에 `X( 형식, 이름 )` 한 줄로만 더한다. 셰이더 필드는 `g_<이름>` 이고 이름은 C++ 열거자(`EngineConstant::<이름>`) 그대로라 C++ 낱말 규칙을 따른다(`Prev` 가 아니라 `Previous`).
