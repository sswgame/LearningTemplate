# NamingCpp

이름 규칙 전부 — C++ · 용어 · CMake · Python · HLSL. C++ 타입은 `PascalCase`, 함수와 지역은 `camelCase`, 멤버는 `_camelCase`, 상수는 `kPascalCase`, 전역은 `gv_camelCase`, 컨테이너는 접두어 + 단수(`_listItem`). 함수 첫 단어 · 금지 이름 · 약어 · 모든 낱말과 스크립트 이름 꼴은 린트 `naming-words` 강제(표 `Config/Rules/Lint/NamingWords.json`). 콘텐츠 파일 이름은 [FolderLayout](FolderLayout.md) "콘텐츠".

## Naming

### C++

| Thing | Form |
| --- | --- |
| Namespaces | `sw` and nested (`sw::editor`) |
| Classes, structs, enums | `PascalCase`; interfaces `I` + `PascalCase` |
| Functions, locals, parameters | `camelCase` |
| Members | `_camelCase` |
| Constants | `kPascalCase` |
| Globals | `gv_camelCase` |
| Static variables | `s_camelCase`; private statics `_s_camelCase` |
| Macros | `SW_SCREAMING_CASE` |

- Descriptive names. No opaque abbreviations, no loop counters `i` / `j` / `k` (at least `index`).
- **Global variables** (`Core/GlobalVariable/GlobalVariableManager.h`), type first:
  - `SW_GLOBAL_VARIABLE( type, name, default, desc )`: runtime settings changed in the editor or the shipped game.
  - `SW_TEST_GLOBAL_VARIABLE`: bench, automation and diagnostic switches; folded to a constant in Shipping, declared only in dev-only places (the macro's `static_assert` checks `__FILE__`).
  - `SW_EXTERN_GLOBAL_VARIABLE( type, name )` (`SW_EXTERN_TEST_GLOBAL_VARIABLE`): the `extern`.

#### Pointers and containers

| Kind | Prefix | Example |
| --- | --- | --- |
| Raw pointer | `p` | `pObject`, `_pObject` |
| Double pointer | `pp` | `ppMember` |
| Triple pointer or more | forbidden | |
| Associative container | `map` | `_mapIDToName` |
| Fixed array | `arr` | `_arrBuffer` |
| Variable array / list | `list` (never a `List` suffix) | `_listItem` |
| Set | `unique` | `_uniqueIds` |
| Byte vector named `byte` / `bytes` | no prefix | `_bytes`, `outBytes` |

All container and parameter names are **singular** (`_listActors` is forbidden); the only plurals are the `unique` prefix and byte buffers.

#### Parameters

- Outputs: `out` + PascalCase (`outValue`); a container follows `out` in singular (`outListItem`). Raw pointer outputs: `pOutBuffer`, `ppOutObject`. In/out: `inout` / `pInOut`. A bare `out` is blocked in header declarations.

#### GPU resource verbs (closed vocabulary)

A class that owns RHI resources derives from `RHIRenderResource` and uses only these (no `upload`, `applyToGPU`, `isReady`, `releaseGPU`):

| Verb | Meaning |
| --- | --- |
| `initRHI( pDevice )` | Create GPU resources; idempotent |
| `updateRHI( pDevice )` | Push changed CPU data to existing resources |
| `releaseRHI( pDevice )` | Device **still alive**: hand resources back, clear handles |
| `clearRHI( pDevice )` | Device **already gone**: clear handles only |
| `isRHIValid()` | Are the GPU resources live now? |

Never loop `releaseRHI` / `clearRHI` / `initRHI` from outside: `IRHIDevice` broadcasts them (`releaseAllForDevice` …).

### Class suffixes

| Suffix | Meaning |
| --- | --- |
| `…Manager` | Owns the lifetime of a set of runtime objects and the create / destroy / load policy |
| `…Registry` | Lookup table filled by registration; no lifetime policy |
| `…System` | Runs every frame over many objects with the same logic |
| `…Subsystem` | Unit whose lifetime a `SubsystemCollection` owns (`initializeSubsystem` · `shutdownSubsystem`), found by type in a scope — engine · host · scene · editor · game instance (Unreal `USubsystem`) |
| `…Service` | Online · server network service only (a request endpoint or its client — `IOnlineServerService`, `OnlineClientService`). A unit the engine owns is a `…Subsystem`. `Server` names the whole process (`OnlineServerRuntime`, `ServerRecord`), never an endpoint |
| `…Logic` | Online kit business rules that do not know the transport, called by the kit's `…Service` (`ChatLogic`, `EconomyStoreLogic`) |
| `…Controller` | One flow or state machine (`ScreenTransitionSubsystem`, `LoadingScreenSubsystem`). Not a `…Manager` |
| `…Registration` | A static record linked into a registration list (name, order, create function) |
| `…Registrar` | Static object that adds a registration when built and removes it when destroyed (`StaticRegistrar`) |
| `Subscription` | Move-only handle whose destruction undoes a bind (`DelegateSlot::bind`, `ObserverSlot::bind`, event subscribe) |
| `…Backend` | Platform or library implementation of an interface |
| `…API` | A C function table |

- 끝말의 짝은 린트 `naming-words` 의 suffix 판정이 본다(`_suffixRules`): `…Subsystem` 을 이은 형식은 `…Subsystem`, `…System` 은 `…System`(ISceneFrameSystem) 을 잇고, `…Codec` 은 write/read · encode/decode · compress/decompress 짝을 갖고, `…Def` 는 템플릿 · 코드 상수 표가 아니고, `TUtil` 은 같은 헤더의 `T` 옆에 두지 않는다. 지금 이름은 기준선 `NamingWordsBaseline.json`.
- Spell `Anim` out as `Animation`, except outside terms (`AnimInstance`).
- A boolean variable or member keeps the `b` prefix (`_bOpen`); a function returning a boolean follows [Predicates](#predicates-callbacks-results).
- Name a graphics type as a game programmer would in Unreal or Unity. In graphics code `Slot` is only a shader binding slot or a position in a ring (gameplay inventory · equipment · save slots stay `Slot`); a type owning a buffer is named after the buffer. No bookkeeping metaphors (`Ledger`): `…Tracker`, `…Registry`, `…Allocator`.
- `Scene` owns one scene's data; `GameObjectManager` manages its objects' lifetime; `GameObjectRegistry` creates, names, finds and destroys them.

### 컴포넌트 이름

| 규칙 | 상용 엔진 근거 |
| --- | --- |
| `Component` 파생은 이름이 `…Component` 로 끝나고, 컴포넌트가 아닌 형식은 `Component` 로 끝나지 않는다 — **린트가 강제**(`naming-words` 의 component 판정, `ComponentHandle` 처럼 `Component` 로 시작하는 이름은 해당 없음) | 언리얼 `U…Component` · Godot 노드도 형식 이름이 층을 말한다 |
| 어순은 `[수식어][기전]Component` — 영어 어순(명사 수식어가 앞), 이름은 하는 일(기전)을 말한다(`NPCScheduleComponent` · `InterpToMovementComponent`) | 언리얼 `UCharacterMovementComponent` · `UInterpToMovementComponent` |
| 사건 반응은 `<동사>On<사건>Component`(`DismountOnDeathComponent` · `RemoveStacksOnJumpComponent`) | 유니티 `OnTriggerEnter` · 언리얼 `OnComponentHit` 의 사건 이름 |
| 범용 층(Engine · GameFramework Runtime)의 형식 이름에 장르 · 게임 · 콘텐츠 어휘(Horse · Scare · Gore · Escape)를 쓰지 않는다. 장르 키트 안에서만 쓰는 형식은 키트 접두(`ActionPlatformer…`) | 언리얼 `UDestructibleComponent` · `UPhysicalAnimationComponent` 는 쓰임이 아니라 기전 이름이다 |
| 컴포넌트 이름에 `Manager` · `System` 을 쓰지 않는다 — 여러 오브젝트를 도는 일은 씬 서브시스템 · 프레임 시스템의 몫이다 | 언리얼 `UWorldSubsystem` · 유니티 ECS `System` 은 컴포넌트가 아니다 |
| 층 이름(`SceneComponent` · `PrimitiveComponent` · `PhysicsComponent`)은 그 층의 기반만 가진다 — 트랜스폼 · 모양을 쓰면 `SceneComponent`, 아니면 `Component` 를 잇는다 | 언리얼 `USceneComponent` · `UPrimitiveComponent` 층, Godot `Node3D` |
| 상태 없는 역할 계약은 리플렉션 인터페이스(`REFLECT( Interface )`, 이름 `I…` — **린트가 강제**)로 두고 컴포넌트가 포트 멤버로 내보낸다(`REFLECT_INTERFACE`) | 유니티 `GetComponent<IFoo>()` · 언리얼 `UINTERFACE` |

### Function names

Use a banned verb only when it is the domain's own term (`SurfaceBVH::build`).

#### One verb per concept

| Concept | Verb | Never |
| --- | --- | --- |
| Bring to life / take down | `initialize` / `shutdown` | `setup`, `startup`, `cleanup`, `teardown` |
| Hand out / take back memory or a slot | `allocate` / `free` | `alloc`, `dealloc`, `dispose` |
| Build and return a new value | `create` (owning) · `make` (plain value) | `build`, `construct`, `generate` |
| Refill existing state | `rebuild`(파생 데이터를 처음부터) · `populate` | `build` |
| Re-read from the source | `refresh`(원본 · 서버에서 다시 읽기, 토큰 갱신) | |
| Make two copies match | `sync`(복제 · 편집기 선택 · 시각 맞추기) | |
| Look up | `get` (always there) · `find` (may miss) · `tryGet` (`bool` + out, only when "none" cannot be returned) | `fetch`, `retrieve`, `lookup`, `obtain` |
| Get, loading on a miss, shared | `acquire( path )` | `getOrLoad` |
| Get, creating on a miss | `getOrCreate` | `findOrAdd`, `ensure` that returns something |
| Make sure it exists, return nothing | `ensure*` | |
| Work out a value | `compute`(다시 셀 때도) | `calculate`, `calc`, `recompute` |
| Advance a frame / fixed step / gather input | `update` · `step` · `poll` | `tick` (outside the tick system) |
| Move a clock by an amount | `advance( seconds )` | |
| Put into / take out of an owned container | `add` / `remove` | `push` outside a stack or queue |
| Hand over something called later, ended by the pair | `register` / `unregister` | `add*Handler`, `add*Observer`, `add*Listener` |
| Join to the end of an ordered sequence | `append` | `add` for text |

- `tick` names only the tick system and behavior-tree node ticks.
- A count variable is `xCount`; `countX()` counts by scanning.

#### Acronyms

- Capitals everywhere: `UISubsystem`, `GPUScene`, `updateUI`, `netObjectID`; all lower case only as the first word (`uiSystem`, `_gpuScene`). A shortening (`Nav`, `Anim`, `Info`) is not an acronym; `Ok` is a word (`bOk`, `isOk`).
- Two capital acronyms never touch (`RHIUI…`).
- Lower-case extensions and paths, `gv_` prefixes and third-party names keep their spelling.
- A new acronym goes to `_acronyms` and is rewritten everywhere in one commit; third-party spellings and serialized keys go to `_acronymKeep` with a reason. Lint `naming-words` enforces.

#### Type suffixes

| Suffix | What the data is for |
| --- | --- |
| `Def` | Authored data definition (from a file, shared, immutable); a catalog sub-struct is a `Def`. 코드 상수 표에는 쓰지 않는다(언리얼 DataAsset 행) |
| `Desc` | Creation description handed to `create*` · `initialize` · 등록(`NetEndpointDesc` · `LoginLogicDesc`), 그리고 코드 상수로 적는 서술자 표 · 템플릿(`NetMessageDesc`, `GBufferAttachmentDesc` — D3D12 `_DESC`, protobuf Descriptor) |
| `Info` | 실행 중 읽는 정적 사실 표(`TypeInfo` · `EnumInfo`, 처리기가 선언하는 매개변수 목록 `ZoneParamInfo` — Godot `PropertyInfo`) |
| `Spec` | GAS 뜻만: `Def` 에서 펼친 실행 값(`AbilitySpec` · `AbilityEffectSpec`). 고르는 값(`FontDesc`) · 굽기 입력(`OutfitAtlasDef`) · 캐시 키(`VulkanRenderPassKey`)에는 쓰지 않는다 |
| `Config` | 설정 파일 하나의 뿌리 형식(`IConfig` 파생 · `EngineConfig` · `ParserConfig`), 배포마다 바뀌는 서버 · 키트 구성(`ChatKitConfig` · `ServiceTTLConfig` · 제공자 항목), 임포트 프리셋 파일(`TextureImportConfig`). 코드가 지어 `initialize` · `create` 에 넘기는 값은 `Desc` |
| `Settings` | User or game settings changed at run time; project-wide engine tables (`PhysicsSettings`), 프로젝트 설정 파일 안의 섹션(`RenderSettings` · `DerivedDataSettings` — 언리얼 `URendererSettings`), 컴포넌트 하나의 연출 · 물성 값 묶음(`FogSettings` · `KillcamSettings` — 언리얼 `FPostProcessSettings`) |
| `Rules` | 키트 · 게임 규칙 값 묶음(`MatgoRules` · `MatchRules` · `AutosaveRules`, 카탈로그의 `<Rules …/>` 줄). `initialize` 에 넘겨도 규칙 값이면 `Rules` 이고, 크기 · 자리처럼 만들 때만 쓰는 값은 `Desc`(`InventoryDesc` · `HousingPlotDesc`) |
| `Data` | 파일 내용 · 바이트 · GPU · 그리기 자료 묶음(`MeshAssetData` · `AudioClipData` · `CanvasFrameData`)과 GAS 용어(`AbilityEventData` · `AttributeData`). 저작 정의는 `Def`, 만들기 인자는 `Desc`, 규칙 값은 `Rules` |
| `Preferences` | 에디터 사용자 환경(`EditorPreferences.json` 섹션, `SW_EDITOR_PREFERENCES`). 게임 · 프로젝트 설정은 `Settings`(언리얼 Editor Preferences ↔ Project Settings) |
| `Params` | Call arguments bundled into one value. `Options` 접미는 쓰지 않는다(호출 선택 · 명령줄 인자도 `Params`, 만들기 · 등록 서술은 `Desc`) |
| `Context` | The environment handed to a callee for one call, pass or frame. A per-thing record the owner keeps is a `Record` |
| `Unit` | A game-play unit, an animated skeletal mesh in `AnimationSubsystem`, or a measurement unit |

`RT` means render thread. A render target is spelled `RenderTarget`.

#### Names and strings

- **A name is a `hashed_string`.** Take `const hashed_string&`; literals convert implicitly, `string_view` / `string` stay explicit (`hashed_string( text )`).
- Never declare a `string_view` overload beside the `hashed_string` one. A lookup that must not intern gets its own name (`findStringByText`).
- `hashed_string` follows `FName`: `==` ignores case; no `operator<` — sort with `HashedStringLexicalLess` (output) or `HashedStringFastLess` (lookup).
- An empty name gives empty text through `c_str()` / `view()`; display text comes from `toString()` (`"None"`).
- Enumerators: `EnumInfo::getNameByValue` returns the name (`hashed_string`), `toString` returns display text. Never take text out of a name with `c_str()`.
- String type by content: a per-frame name is `hashed_string` or a `string_view` into existing storage; `fixed_string<N>` only for code-bounded text where the heap is off limits (crash, log, signal paths) or a fixed buffer is required (ImGui); up to 15 characters `string` is heap-free (SSO).

#### Predicates, callbacks, results

- A predicate reads as a question: `is` / `has` / `was` / `can` / `should` or a third-person verb (`supportsX`, `usesX`). `check*` is not a predicate (`bool` → `is*`, asserting `void` → `assert*`). A getter paired with `setX()` is `getX()` / `isX()`.
- `on*` is a notification handler, never the registering call.
- Spell words out unless a repo type abbreviates it (`XMLNode::attribute()`, not `attr()`).
- A `bool` from a fallible verb (`load` · `save` · `read` · `write` · `parse` · `apply` · `remove` · `spawn` · `attach` …) is `[[nodiscard]]`; dropping it is `(void)call(); // why`.

### 용어 — 같은 단어 한 뜻

새 이름이 같은 낱말을 다른 뜻으로 쓰면 이름을 바꾼다. 새 낱말은 `Config/Rules/Lint/NamingWords.json` `_words`(문맥마다 갈리면 `_scopedWords`)에 먼저 올리고, 옛 이름은 `_bannedNames` 에 둔다(린트 `naming-words`).

한 개념에는 낱말 하나다. 개념표 `_concepts`(개념 → 고른 낱말 · 동의어)의 동의어마다 막는 줄이 있어야 한다: 낱말 하나는 `_bannedTerms`, 낱말이 이어 나오는 것(`LiveReload` · `FixedLayout`)은 `_bannedPhrases`, 문맥마다 갈리는 것은 `_scopedWords`(spec 은 Ability · Appearance, resource 는 그래픽 · 렌더러 · 창 · 게임 자원, 에디터의 settings 는 ProjectSettings · UserSettings 만, stamp 는 Environment/Surface · cmake, tier · stub 은 cmake · Scripts 밖). `py -3 -m Scripts naming-census` 의 `concepts.tsv` 가 동의어 수를 내고, 판정을 넓힐 때 남은 이름은 기준선에 두어 새 이름만 멈춘다(`--ratchet` · `--accept`).

대량 일괄 개명은 하지 않는다 — 모호한 이름을 바꿀 때는 리플렉션 · 직렬화 · 에셋 경로 참조까지 함께 바꾼다. 이름 · 경로는 도구로 바꾼다(`py -3 -m Scripts rename-symbol` · `move-source`, 여러 쌍은 `rename-symbol --pairs <표>`) — 코드 · 문서 · 데이터의 직렬화 이름을 함께 고친다. 옛 이름을 일부러 적는 줄에는 `keep-old-name` 표지(Markdown 은 `<!-- keep-old-name -->`).

| 규칙 | 근거 |
|---|---|
| Asset = 콘텐츠(`Engine/Asset`, `Content/`), Resource = GPU · RHI 자원만 | 언리얼 Content · FRenderResource |
| 업계 공용어는 그대로(Cook · Pawn · Possess). 한 엔진 · 게임 고유 이름 · 브랜드는 내용으로(`BugReport`) | 이름은 내용으로 |
| Pack(`.pack`) · Watch(자동화 감시 값 — Probe 는 라이트 · 리플렉션 프로브, 카메라 충돌 프로브, 운영 상태 프로브만. 확인용 컴포넌트는 `…TestComponent`, 자체 테스트 상태는 `…TestState`) · Scene(씬 컨테이너 — World 는 월드 공간 뜻만) | 같은 단어 한 뜻 |
| Module 은 동적으로 올리는 코드 단위만(모듈 문맥의 Image → Library). 렌더러 확장점은 `RenderExtension` | 언리얼 SceneViewExtension |
| Host = 엔진을 돌리는 프로세스와 그 쪽(`HostSubsystem`, 짝 `EngineSubsystems`). 네트워크 끝점 `NetEndpoint*`, 에디터 패널 진입점 `IEditorPanelSubsystem`, 온라인 키트 `IOnlineServerService` · `OnlineClientService` | 같은 단어 한 뜻 |
| Runtime = 모든 호스트에서 도는 것(키트 `Runtime/`). 모듈 C-ABI 계약은 `Source/ModuleAPI` | 언리얼 모듈 형식 |
| Automation = 시나리오 자동 테스트(`Engine/Automation`, 실행기 `DevTools/Client/Automation`). "UI Automation" 은 Windows UIA 만 | 언리얼 Automation System |
| 대상을 인자로 받는 상태 없는 정적 함수 묶음은 도메인 이름 그대로 | 언리얼 FPaths |
| 낮은 층 · 높은 층이 서로 알아야 하면 위가 아래에 건다 | 언리얼 FPlatformFileManager |
| 키트 하나의 에디터 확장은 그 키트의 `Editor/`. `Plugin/Editor` 는 GameFramework 자체와 여러 키트를 잇는 확장만 | 언리얼 플러그인 <X>Editor |
| 폴더 · 파일 이름은 내용으로([FolderLayout](FolderLayout.md)). 에셋 파일 형식은 `*Asset`, XML 정의는 `*Def` | |
| 콘텐츠가 쓰는 형식의 모듈은 그 도메인이 가진다(`game/<팩>` · `common/` · `editor/` · `engine/`) — configure 가 멈춘다(`Scripts/verify/content_modules.py`) | 언리얼 .uproject Plugins |
| 한 판의 규칙 · 상태 컴포넌트는 `GameMode`. `Director` 는 페이싱 · 카메라 연출만. 차지할 슬롯은 `SmartObject`, 장비는 `Equipment` | 언리얼 AGameModeBase, Lyra |
| Def 여러 개를 담은 파일은 `<X>Catalog`. `Table` 은 가중 추첨 · 구간 표와 StringTable 만, `Set` 은 GAS 이름과 이름 → 항목 묶음만, 코드 등록 표는 `Registry` | 한 이름 |
| 막고 끝내기 `flush`, 큐를 꺼내 처리 `poll`, 꺼내 넘기기 `take`. `drain` 은 서버 드레인 · 게임 수치 소모만 | 언리얼 FlushRenderingCommands |
| 기록 `record`, 지우기 `remove` · `clear` · `untrack`(사용자가 보는 영구 삭제 — 계정 · 에셋 · 메일 — 는 `delete`, 캐시 축출은 `evict`. `erase` 는 컨테이너 · 저장소 연산 API 와 에디터 지우개만, `discard` 는 적용하지 않은 보류분 버리기 — 변경 버리기 · GPU discard), 결과 채택 `apply` · `attach`, 허가 `allow` · `accept` | 낱말 한 벌 |
| 형식 끝말: 리플렉션으로 읽는 칸 묶음 `Params`(`Fields` 는 칸 자체를 다루는 도구만), 비동기 일 하나 `Job`, 결과 `Result`, 테스트 조립 `Fixture`(`Rig` 은 애니메이션 리그만) | 낱말 한 벌 |
| `Reply` 는 키트 응답 본문, `OnlineResponse` 는 전송 봉투. `Since` 는 시간을 세는 칸만 | 뜻이 다르다 |
| 저작 정의는 `Def` 하나. 값의 갈래를 고르는 열거형은 `…Kind` — `…Type` 은 C++ · 리플렉션 형식과 외부 API 용어만 | 저장소 다수 |
| 읽기 · 쓰기 동사는 원본 종류를 넣고 짝을 맞춘다: `loadFromAsset` · `loadFromFile`/`saveToFile` · `loadFromDetachedText`(에셋 id 없는 글 — 되돌리기 · 붙여넣기 · 미리 보기)/`saveToString`. `read*`/`write*` 는 바이트 스트림 · Archive, `parse*` 는 글 → 스칼라만. `createGameObject` ↔ `destroyGameObject` | 언리얼 LoadFromFile |
| 에디터 창 하나의 상태 · 명령은 `<창>ViewModel`(폴더 `Model/`), 문서 사본과 편집 연산은 `<문서>EditModel`([EditorUI](EditorUI.md)). 뷰포트 기즈모 · 핸들 · 브러시의 상태 · 명령도 `…ViewModel` 이고 `…Edit` 끝말은 쓰지 않는다. `Document` 는 메모리에 든 파일 내용만 | MVVM |
| 실행 중 바꿔 끼우기는 `HotReload`(모듈 · 셰이더 · 설정 · 에셋 — `Live` 는 `LiveOps` 만). 망 상태 흉내는 `NetEmulation`. 로그 창은 `OutputLog`, 명령 입력은 `DevConsole`. 속성 그리드 위젯 · 행 그리기 확장은 `PropertyGrid*` · `IPropertyDrawer`, 패널만 `Inspector` | 언리얼 Hot Reload · NetEmulation · Output Log, 유니티 PropertyDrawer |
| 알림: 버스의 "바뀌었다" 는 `<X>Changed` · `<X>Revoked`, 플레이어 알림 `<X>Notification`, 운영 공지 `Announcement`. `Notice` 는 영어 관용구만 | Apple · Google 서버 알림 |
| 은유 대신 내용: 셈 `Stats`, 기록 `History`, `InstancedStruct`. 매크로는 낱말마다 `_`(`SW_THEME_COLOR`) | 언리얼 FCookStats |
| Gimmick = 맵 장치 회로(`Gimmick*`, Circuit · Sensor 낱말 없이). 게임 개발 현장에서 널리 쓰는 말은 영어권 업계 용어가 아니어도 두고, 바꾸기 전에 사용자에게 묻는다(사용자 2026-11-28) | 현장 용어 |
| Store = 영속(디스크 · DB · 프로세스 밖) 읽기 · 쓰기 계약만. 메모리 칸 보관은 Pool · Table, 읽어 둔 템플릿은 Library, 쿡 증분 캐시는 Cache, 앱스토어는 AppStore. 오브젝트 생성 · 파괴 소유자는 `GameObjectRegistry` 이고 컴포넌트 풀 · id 표 · beginPlay 대기열(`ComponentBeginPlayQueue`)은 따로 둔다(사용자 2026-11-28) | 한 낱말 한 뜻 |
| 키트 규칙 값 묶음은 `Rules`(옛 `MatgoSettings` 류), 사용자 · 프로젝트 전역 설정은 `Settings`, 초기화 인자는 `Desc`(초기화 인자로 쓰인 Config · Params 포함, 사용자 2026-11-28) <!-- keep-old-name --> | 한 낱말 한 뜻 |
| 흐름 동사: 게임 흐름 `start` / `finish`(정상 끝) / `stop`(중도), `begin`/`end` 는 짝 범위, `open`/`close` 는 자원, `enter`/`exit` 는 상태 기계, `complete` 는 비동기 응답 | 낱말 한 벌 |
| 객체: `GameObject`(엔진) · `Pawn`(조종 대상) · `Agent`(내비 · AI) · `Unit`(RTS · 전술). Entity 는 `NetObject`, Actor 는 `Subject` · `Instigator` 같은 뜻 이름으로 | 언리얼 APawn · Instigator |
| `Window` 는 OS · UI 창만, 시간 구간(격투 hit · cancel window 포함)은 `Interval` · `Span`. `Stage` 는 셰이더 · 틱 단계만, 판 단계는 `Phase` | 한 낱말 한 뜻 |
| 동사 · 명사 한 벌: `require`(멈춤) · `validate`(오류 반환) · `check`(CMake 탐지만), `layer`(tier 금지), `guard` · `allow`(gate · stub · ban · open 금지), `Digest`(Fingerprint 금지), `Schema`(배치 표) · `Codec`(부호화가 있을 때만), `Layout`(Fixed 금지), `Cache`(Ephemeral 금지), `Simulation`(한 판 규칙 — World 는 공간만), `GUID` 하나(UUID 금지, 글 표기는 소문자 16진 32 자) | 낱말 한 벌 |
| 둔 것: `Editor*` · `Automation*` 접두어, App 폴더, `*Info` 정적 사실 표, 폴더 이름과 같은 접두어 묶음, `IWindowTitleTarget`, `GlobalVariable`(사용자 2026-11-27), `GameObjectManager` · `Kit` · `GameFeature`, Engine/Reflection 평평한 폴더, Graphics/RHI 뿌리, Window/Windows, RHI/GL · DX, Graphics/DebugDraw, `Content/` 대 `Asset/` | |

## Scripts and shaders

### CMake

| Thing | Form |
| --- | --- |
| Options, cache and global variables, target properties, compile definitions | `SW_SCREAMING_CASE` (`SW_ENABLE_PCH`) |
| Functions | `sw_snake_case`, acronyms lowercase too (`sw_configure_pch`); private helpers end in `_internal` |
| Function-local and file-temporary variables | lowercase `snake_case`, no `sw` prefix |
| `cmake_parse_arguments` prefix | `ARG` |
| Product targets | `PascalCase`; internal `INTERFACE` flag targets `sw_snake_case` |
| File names | `PascalCase.cmake`; a `cmake -P` test driver is `Run<What>.cmake` |

Lint `naming-words` enforces the function form.

- A function's verb promises its body: `sw_require_*` stops with `FATAL_ERROR`, `sw_check_*` returns its result through `PARENT_SCOPE` and never stops (`_cmakeVerbs`, lint `naming-words`).
- **No `macro()`** — it leaks every local into the caller. Use `function()` + `set(<name> … PARENT_SCOPE)` (we require 3.24, so no `return(PROPAGATE)`). A body that must run in the caller's scope stays a macro with a one-line reason.
- Renames go through a pair table kept outside the repository (scratchpad or a temp file): `py -3 -m Scripts rename-symbol --pairs <scratchpad>/<table>.json` (`"scope": "cmake"` for locals, `"ban": false` to keep them off `_bannedNames`). A table path inside the repository stops the tool. The only thing a rename leaves in the repository is its `_bannedNames` line (old → new advice); after merging a branch cut from an older base, `rename-symbol --reapply` (no table) renames leftover old names from those lines.

### Python

PEP 8. Python names do not mirror C++ names; a JSON key or C++ name read as data stays a string. Lint `naming-words` enforces the shapes below.

| Thing | Form |
| --- | --- |
| Modules, packages (files and folders) | `snake_case`; never a standard-library module name |
| Functions, methods, variables, parameters, attributes | `snake_case`; a flag drops the C++ `b` prefix (`dry_run`) |
| Private helpers | leading `_` — not an `Internal` suffix |
| Classes, exceptions, `TypeVar`s | `PascalCase` |
| Module and class constants, enum members | `UPPER_CASE`; a function-local constant is a `snake_case` local |
| Overrides of an outside API | the outside spelling (`setUp`, `do_POST`), listed in `NamingWords.json` `_keep` |
| CLI subcommands and lint rule ids | `kebab-case`; a command's file stem is its name (`lint.py` → `lint`, `linux_verify.py` → `linux-verify`) — `find_commands` 가 어긋나면 기동 때 멈춘다 |
| Checks | returns problems → `find_<what>_problems`, stops → `require_<what>`, returns its error or verdict → `validate_<what>`, bool → `is_` · `has_`; no `check_` (CMake `CheckXXX`-style probing only). The `_banned` verbs and `_bannedTerms` apply to script names too |
| Exceptions | an error ends in `Error` (`StageFailedError`); a stop signal that is not an error does not (`RunStop`, in `_keep`). Lint `naming-words` checks classes whose base ends in `Error` · `Exception` |
| JSON keys of Python-owned contracts (`CookContract.json`, hand-read import configs) | `snake_case`; keys read through reflection keep the C++ member name (`_width`) |
| Shell scripts and functions | `snake_case` |

Shape (Python 3.11):

- A module docstring, then `from __future__ import annotations`.
- Every function annotated (`__init__` → `-> None`). `X | None` and built-in generics, never `typing.Optional` / `List` / `Dict`.
- Text I/O names `encoding="utf-8"` (bytes: `"rb"` · `read_bytes()`).
- `pathlib.Path`; `os.path` only for `normpath`, `relpath`, `commonpath`, `commonprefix`, `expandvars`, `splitext`.
- `sys.exit(…main())` as the single `__main__` line, never `raise SystemExit(…)` (tests: `unittest.main()`).
- Under `Scripts/`, a command is one `Command` subclass in one file (`common/command.py`): one-line literal `name` · `help`, `run` returns `ExitCode`, a failure raises `CommandError`. Adding or deleting the file adds or removes the command — no list names it. A lint rule is likewise one `LintRule` subclass in one file under `lint/rules/` (`lint/lint_rule.py`): `inspect` sees one file, `evaluate` turns the findings into problem lines. Commands and rules share code only through a library module, never by importing each other; only a file run by path ends with `sys.exit(XCommand.main())`.
- Output is plain `print`. Catch only expected exceptions; `except Exception` only at a boundary that must keep going and reports what it swallowed. A missing required setting stops with `sys.exit`, never `os.environ.get( "X", "<default>" )`.

### HLSL

Shaders follow the C++ rules wherever HLSL can express them.

#### Functions

- `camelCase`, no `sw` prefix. FXC has no namespaces, so a function in a shared header (`.hlsli`) belongs to a struct.
- A function whose first argument was a struct is that struct's member (`instance.computeTint()`); one that makes a struct or needs no instance is a `static` member (`InstanceData::load( slot )`).
- A shared header declares the struct with its members and defines them outside it, repeating `static` (FXC rejects a mismatch). `public` / `private` are reserved; `const` members do not compile.
- A helper used in one `.hlsl` is a free function.
- C++ function-name rules apply (`Bindless::loadRwTexture2D`, not `SW_LoadRWTex2D`). GPU verbs: `load` / `store` for buffer and RW-texture elements, `sample` / `gather` for texture reads.
- Entry points stay `VSMain` / `PSMain` / `CSMain` (named as strings by the compiler and pipeline XML).
- **Branch shapes NVIDIA OpenGL miscompiles** (DXC SPIR-V through ARB_gl_spirv): an early `return` in a function that must stay one expression, and an `else if` repeating a `&&` term of an earlier branch. Nest instead: `if ( a ) { if ( b ) { … } else { … } }`. Lint `shaders` blocks the second.
- **A switch picks a definition, not a branch inside a body.** A step a pass or feature switch changes is a member function with one definition per case, chosen by a file-level `#if` (off = empty definition). A `#if` inside a body only for a backend macro.

#### Types, fields, locals, constants

| Thing | Form |
| --- | --- |
| Types | `PascalCase`, no `_t`, no `Sw` (`InstanceData`); a struct mirroring C++ takes its name |
| Struct fields | `_camelCase`, same name as the mirrored C++ member |
| Locals, parameters | descriptive `camelCase`: no single letters, no `idx` / `inst` / `dtid` |
| `out` / `inout` parameters | start with `out` / `inout` |
| Fixed-size local array | `arr` + singular noun |
| `groupshared` | `s_` (`s_arrKey[]`) |
| Local `const`, file-scope `static const` | `kPascalCase` |
| `#define` | `SW_` + `SCREAMING_CASE`; never aliases a resource, function or type |
| Include guards | `SW_<DOMAIN>_<FILE>_HLSLI` |
| Globals, cbuffer members | `g_` + `PascalCase` (`g_ViewProj`) |

- No opaque abbreviations (`_position`, not `_pos`); never an HLSL keyword as a name (`sample`, `point`, `texture` …). <!-- keep-old-name -->
- Material struct fields (`SW_MATERIAL_BEGIN`) are string-bound: the `.material` property and the C++ parameter are the field name with its `_`.
- `py -3 -m Scripts format` formats shaders. A compute entry takes `SW_NUMTHREADS( x, y, z )`, not `[numthreads(…)]`.

#### String-bound names

- Globals, cbuffer members and names, semantics, external defines (`DX11`, `SW_PASS_*`, `MATERIAL_*`), `binding_slots.hlsli` macros, shader file names and material fields are bound **by name** from C++. Do not rename them for style; container, plural and abbreviation rules do not apply.
- **Renaming one changes C++ in the same commit** — `ShaderBindingValidator::validate` skips an unknown reflected name, so the miss is silent.
- **Engine texture indices come from one table**: add a `g_<Name>Index` only to `shaderslot::emulated::kEngineTextureNames` (`ShaderBindingSlots.h`). Never hand-write a PassCB index field — a second list drifts and emulated backends draw magenta.
