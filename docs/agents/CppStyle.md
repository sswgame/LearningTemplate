# CppStyle

C++ 를 쓸 때의 규칙. 이 문서의 서식 · 금지 줄 대부분은 린트 `cpp-style`(`Scripts/lint/rules/cpp_style.py` 머리 설명이 규칙 번호별로 정본)이 판정하고, 그 밖의 린트 · 컴파일 강제는 "강제" 로 표시한다. 틱 · 게임플레이는 [Gameplay](Gameplay.md), 이름은 [NamingCpp](NamingCpp.md), 테스트는 [Testing](Testing.md).

## C++ style

### Layout and branches

- `.clang-format` (`py -3 -m Scripts format`). A function body goes on its own lines unless defined inside a class body.
- **Booleans**: `if ( _bValid == false )`, never negation; compare pointers to `nullptr`. `uint8` flags use `SW_TRUE` / `SW_FALSE`.- **Braces**: none for a single-line `if` body; if one branch of an `if`/`else` chain needs braces, all take them. Loops always take braces.- `switch` over an enum: all enumerators handled → no `default:` (컴파일 `-Werror=switch` · `covered-switch-default` 강제), otherwise `default:`. A `case` with more than one statement takes braces, and then every case with a body does.- No `if` initializers; name an unclear or three-part condition in a local. Range checks read `kMin <= value && value <= kMax`.

### Constructors and fields

- 초기값은 한 곳에: with a constructor, initialize every field there in declaration order, braces, one per line, leading `,`. An iterator pair takes parentheses. A field with a declaration default counts as initialized.
- Header defaults only for a `PROPERTY` constant (린트 `cpp-style` 강제 — the constructor list keeps bit-field flags, values computed from constructor arguments, and a constant that differs from the declaration default in one of several constructors), a `= default` / inline default constructor, a delegating constructor, or a type with no constructor.
- A field default-initialization leaves indeterminate gets a value in every constructor (copy · move included) or a header default; byte buffers are exempt.
- **Bit packing**: order fields to minimize padding; a flag is `uint8 _bX : 1`, kept together per access section (린트 `cpp-style` 강제). An aggregate (built by braces, no constructor) keeps `bool _bX{ false }` — a C++17 bit-field cannot have a default member initializer; any other type with a flag writes the constructor. In a type with a constructor, `bool` + `NOLINT(sw-bool-flag): <reason>` only when its address is taken or it is atomic.
- Declaration order: public fields; constructors; `initialize`/`shutdown`; `process`; getters/setters; private functions; private fields last (린트 `cpp-style` 강제).

### Types, strings, functions

- `auto` only for iterators, structured bindings or similarly complex types. Lambdas only when they buy performance. `const` wherever free.
- **Strings**: `formatstring` and `%#` (no `operator+` — 컴파일 강제). Text used once: `fixed_string<constant::buffer::kMaxN>`; text kept or never cut (path, key, serialized): `StringBuilder::appendFormat`. No helper returns a formatted `string`. Booleans in text: `StringUtil::tryParseBool`.
- No wrapper with one caller; change the existing function's shape.
- **Inheritance: one base** (린트 `cpp-style` 강제). Expose an interface by holding the implementation as a member and registering it (`SubsystemCollection::exposeMember`, `SW_MODULE_PART`); a capability is a separate object holding a reference; a per-build choice is a CMake file choice.
- Split a class only into bundles with their own state and rules; never split a file for size alone.
- Vectors: no erase-in-loop (mark, then `VectorUtil::removeIf` · `removeAtSwap`); dedupe with a set or `VectorUtil::sortUnique`, not `contains` before `push_back`.

### Registries and failure

- Static registration tables are `RegistrationList` · `RegistrationSlot<T>` with `SW_DEFINE_*` / `SW_STATIC_REGISTRATION` registrars, removed at module unload; a cached reader compares `getGeneration()`.
- A name-keyed registry does not check empty or duplicate names with its own `if`: `RegistrationList` (`bRequireName`), `NamedEntryRegistry<T>` (named static entries found across modules) or `NameRegistry`, and the caller reports `add`. Duplicate ids of one kind in XML are errors.
- Subscriptions go through `RegistrationList::addSubscribed`, `SubscriptionList<T*>` or a `MulticastDelegate`; never turn an id back into an address.
- 델리게이트는 `SW_DELEGATE_FUNCTION` · `SW_DELEGATE_METHOD` · `SW_DELEGATE_LAMBDA` 로 붙인다(린트 `cpp-style` 강제). 꺾쇠 안 쉼표가 있으면 `SW_DECLARE_DELEGATE` 별칭.
- Cannot go on: `reportFatalError( "...%#", value )` (below the log layer `SW_LOW_LEVEL_FATAL`), never `std::abort()`.- Never discard a graphics device result: `isVkSuccess` / `isHrSuccess`, `requireVk` / `requireHr`, or `FAILED()` with a comment (SDK types cannot be `[[nodiscard]]` — review keeps this).

## Constants

한 의미는 한 곳에만 둔다. 이름 없는 리터럴은 린트 `magic-literals` 래칫이 막는다.

| Used in | Put it in |
| --- | --- |
| One `.cpp` | That file's `XxxInternal` struct as `static constexpr` (or the function) |
| One module | The owning type (`MeshAssetFormat::kExtension`) or the module namespace in its types header. No per-folder `*Constants.h` |
| A contract between modules or backends | `sw::constant::<category>` in its layer's file (`Constants.h`, `EngineDefines.h`, `RHIConstants.h`, `ReflectionConstants.h`); shader ↔ C++ in `binding_slots.hlsli`. A per-side copy is the bug |

- One home: math constants `MathUtil`; gravity `PhysicsSubsystem::getConfiguredGravity`; hashes `Hash::compute` (one value, no seed) · builder `Hasher` (the only way to chain fields; text adds its length) in `Core/Hash/Hash.h` (FNV-1a 64, `TextCase` required; `HashAlgorithm::FNV1a32` only for 32-bit name hashes, `HashAlgorithm::CRC32` only where a format requires CRC), in-process container · cache keys `Hash::compute<HashAlgorithm::Local>` (never stored; `DefaultHash` calls it), seed mixing `RandomMix`; FourCC `LittleEndianUtil::makeFourCC`; units `constant::time::` · `constant::memory::` (never `1e9`, `1024 * 1024`); buffer sizes `constant::buffer::kMax*`, `constant::file::kMaxPathSize`.
- **Sentinels:** "none" follows [Errors](#errors); a stored or wire "none" is `constant::invalid_index::*` or a domain name from it; "unlimited / default" is a named constant plus a predicate on the owning type. Naming a sentinel never changes saved or replicated bytes.
- No aliases of another constant; a local name only when it adds meaning.
- Tolerances pick a `MathUtil` tier: `kEpsilon` (1e-6) · `kLooseEpsilon` (1e-4) · `kCoarseEpsilon` (1e-3); a local tolerance only for a value outside the tiers.
- **Tuning values are data** (`PROPERTY` defaulted by a default member initializer at its declaration — `float32 _speed{ 3.5f };`, as UE5 · Unity · Godot field defaults; the constructor initializer list only for bit-field flags and values computed from constructor arguments — or the kit's settings · catalog); performance thresholds are named constants next to their use (`gv_*` if they must change without a rebuild); asset paths are data. Format, protocol and math tables stay in code.
- A missing required value stops with an error — no fallback (`*OrDefault`, `fallback` parameters, discarded load results).
- `kPascalCase` with the unit unless the type says it. Byte formats (save, state, cooked asset, cache, store record) declare one `static constexpr FormatDesc kFormat{ "TAGS" };` (state sections `kStateFormat`) and `kExtension` on their owning type: an upgradable format passes its step array (the version is the step count), others raise the number. `FormatDesc` writes, checks and refuses the head — no hand-written magic / version compare.
- Literals stay literal in obvious `0` · `1` · `-1` · `2`, test expectations, table rows, log · assert strings, reflection metadata, all-bits masks.
- **The ratchet** (`Config/Rules/Lint/MagicLiteralsBaseline.json`): grown → name it or move it to data; shrunk → `py -3 -m Scripts lint magic-literals --ratchet`; raise only with `--accept <file…>`; a false positive gets a `--self-check` case.
- 프로세스 종료 코드는 `Config/Engine/ProcessExitCodes.json` 한 곳 + 생성기.
- 시간 형식 경계: 시각은 `UnixMilliseconds`(벽시계) · `MonotonicMilliseconds`(`TimePoint`), 길이 · 상수 · 설정 · 시한 · 일정은 `Duration` 이다. 매 프레임 `deltaTime` 실수 초와 그 누적만 `float` 을 쓴다(언리얼의 `float DeltaSeconds` / `FTimespan` 나눔). 리플렉션 `Duration` 칸은 이름에 단위 꼬리를 둔다. 정수 · 실수 칸에 단위가 섞이면 ms · 초 혼동을 컴파일이 못 잡기 때문이다.
## Errors

값을 못 줄 수 있는 함수는 `sw::expected<T, E>`(`[[nodiscard]]`) 한 벌을 돌려준다(린트 `code-patterns` 강제).

| Fails because … | Return |
| --- | --- |
| the thing is not there (one reason) | `sw::optional<T>` |
| several reasons, or the caller reports why | `sw::expected<T>` (`unexpected( Error{ ErrorKind::…, "message", detail } )`) |
| several reasons, no value | `sw::expected<void>` |
| the reason carries data | `sw::expected<T, DomainError>` |

- Branch on `kind()`, never on text. `message()` is a fixed English literal; log where reported with `SW_LOG_ERROR_ID`; add context with `prependDetail`.
- No output parameter for the reason (`string& outError`); a multi-problem check fills a caller's list or returns a report. A reply that is text on success and reason on failure is `expected<string, E>` too (dev commands `DevCommandResult`, console `DevConsoleReply`, debug channel `DebugChannelReply`), never a bool · enum result with a `string&` output that is also written on the failure path, whatever its name (`outReply` · `outBody` · `outDescription`), or a pointer finder with `outReply` (린트 `code-patterns` out-text-on-failure). A value output written only on success (`readTextFile( …, string& outText )`) stays.
- No sentinel for "none": lookups return `sw::optional<uint32>`; closed slot sets are scoped enums with a none enumerator. Only a stored or wire format keeps `-1`, named and written with `value_or`.
- No `std::optional`; no `value_or` fallback for a required value ([Constants](#constants)).
- Inside `namespace sw` write `unexpected( … )`; with only `using namespace sw;` write `sw::unexpected( … )` (MSVC `<eh.h>`).

## Helpers

먼저 주인 타입을 찾는다. 첫 "예" 에서 멈춘다.

1. **주인 우선 — one type owns it?** A function over one type's data or invariants is its member (`static` / `private` as needed); static-only types or `vector<T>` functions beside a data type belong to it (린트 `cpp-style` 규칙 4 강제); a `.cpp` state struct mutated by static functions becomes a class (린트 `cpp-style` 규칙 10 강제). 첫 인자나 주로 다루는 데이터가 우리 형식이면 그 형식의 멤버 · 정적 함수다. 열거라도 딸린 형식(표 줄 `XxxInfo` · `XxxDesc` · 표 `XxxTable` · 설정 구조체)이 있으면 조회 · 판정은 그 형식의 정적 함수다(`RenderViewModeInfo::find`, `RHIFormatInfoTable::find`). 자유 함수로 두는 것은 넷뿐이다: (1) 딸린 형식이 없는 열거만의 함수(`getKeyName` · `findKeyByName`, Godot `keycode_get_string`. 빈 형식이나 `XxxUtil` 을 새로 만들지 않는다), (2) 고칠 수 없는 형식(std 컨테이너 · 문자열 · 기본형 · 서드파티), (3) ADL · 연산자 맞춤 자리(`operator` · `swap` · `hash` · `begin`/`end` · `toString`), (4) 우리 형식 둘이 대등한 연산(저장소에 주인을 정한 선례가 있으면 그쪽). 주인 헤더가 함수의 의존을 볼 수 없으면(층 · 포함 방향) 옮기지 않고 까닭을 주석에 적는다.
2. **No owner, several TUs** → a `XxxUtil` static struct in a header (never `Internal`).
3. **No owner, one `.cpp`** → that file's anonymous namespace.

- Before adding a struct, search lower layers for the same shape (`Ray`, `HTTPHeader`). No argument-only struct unless there are many arguments.
- No new `.h`/`.cpp` pair until a second user, a registration macro or a test needs a header. A header-less `.cpp` is only a self-registering unit, a platform implementation or a module entry. A reflected type no other file names stays in its `.cpp`, which includes `<name>.cpp.gen.inl` at the end at global scope (the parser stops without it).

### Internal 규칙

- TU-only helpers: constants only → anonymous namespace; one function → a free function there with a file-unique name; more → one `XxxInternal` struct named after the TU (`D3D11RHIDevice.cpp` → `D3D11RHIDeviceInternal`).
- One class definition per named `namespace` block.
- One non-empty anonymous namespace per `.cpp` holding everything TU-local, no free `static` functions (린트 `cpp-style` 규칙 3 강제).

## Includes and layers

- Headers prefer forward declarations (`ObjectFwd.h` · `ReflectionFwd.h`), never include ThirdParty headers. Exception: a backend folder's own headers (`Physics/Jolt`, `Graphics/RHI/<backend>`) that only that folder includes may include its SDK, like Unreal's module `Private/` headers; pimpl there only adds an indirection. Diet headers have a fan-in ceiling (린트 `header-include-limits` 강제); a diet commit adds the ceiling.
- `.cpp` include order (clang-format 강제). Includes are full paths from a root or bare same-folder names.
- Prefer `StdHeaders.h` · `PlatformOSHeaders.h`; heavy rarely-used standard headers are included by their user. Platform includes go in **one** `#if SW_PLATFORM_…` chain after the others.
- **Layers:** a lower layer never includes an upper one (`#error` 가드 · 린트 `layers` 강제). Fix the dependency, not the table; reach up through an interface or function pointer. Below `Log` report with `SW_LOW_LEVEL_*`.
- A kit, editor extension or game sees other modules only through its manifest `_listDependency` closure; kit dependencies live only in `*.module.json`.
- **Dedicated server** sees no `Engine/Renderer` · `UI` · `Audio` and no `Client/` folder: shared code reaches client work through interfaces (`IEngineRenderDriver`, `ISoundPlayer`, `IGameClientPart` …). The client builds no `Server/` folder; an in-process server starts through `IOnlineLocalServerFactory`.
- **Game code** sees no `Engine/Graphics/RHI` · `Shader` header except `RHIEnums.h`; a game-visible GPU constant is its own constant with a `static_assert` in its `.cpp`.
- Platform and compiler only through `SW_PLATFORM_*` · `SW_X64` · `SW_ARM64` · `SW_COMPILER_*`. Build target `sw::build::kWithClientCode` · `kWithServerCode` only in `.cpp` bodies, never in reflection or layout. A client/server feature splits into `GF_<X>`, `GF_Server_<X>`, `GF_Client_<X>`.

### Locks, services, memory

- Locks are `sw::mutex` · `sw::shared_mutex` · `SpinLock` with `ScopedLock.h` guards, never `std::` locks; contracts `SW_GUARDED_BY` · `SW_REQUIRES_LOCK` · `SW_EXCLUDES_LOCK`, "this thread only" is a `ThreadRole`. Leaf locks: never log or call out while holding one.
- `SpinLock` only for a leaf lock taking no other lock. No new lock-free structures. A fixed-capacity queue never stands in for an unbounded list.
- Services: `getSubsystem<T>()` / `findSubsystem<T>()` on `engine::` · `game::` · `editor::`; no named accessors or `getInstance()`. One Engine and one GameInstance per process.
- A new engine service declares `SW_SUBSYSTEM_SLOT` and registers with one `SW_ENGINE_SUBSYSTEM_WITH_SLOT` · `SW_ENGINE_SUBSYSTEM` · `SW_ENGINE_SUBSYSTEM_SLOT` line; a dynamic module uses `SW_MODULE_SUBSYSTEM`. Tests inject through scopes (`game::ScopedGameScope`).
- Online protocols build on `OnlineProtocolService`.
- Placement construction is `sw_placement_new`; heap allocation goes through an owning type.
- **Borrow with a pointer, keep with a handle:** a `GameObject*` / `Component*` you do not own is valid only in the current call; keep `GameObjectHandle` / `ComponentHandle`. Saved state refers to other objects by id, never by name.

## Build configuration switches

모든 구성에서 컴파일되는 가장 작은 꼴을 고른다.

| The difference is ... | Use |
| --- | --- |
| A value only — both branches compile everywhere | `build::kShipping` (or `kWithClientCode` · `kWithServerCode` · `kStaticModules`) with `if` / `if constexpr` |
| A few lines needing a header or module one configuration lacks | `#if defined( SW_SHIPPING )` (or `SW_WITH_DYNAMIC_MODULES`) at that spot |
| A whole feature (automation runner, DevTools, module reload, editor) | Self-registers from its own folder; CMake excludes the folder; startup fails with the reason when the run asked for it |

- **Platform chains** end in `#else` + `#error "Unsupported platform"` (린트 `code-patterns` 강제). Scripts read the host OS only from `host_platform.py`. Platform folders are chosen by CMake; no whole-file `#if`.
- No file-name switches or stub files (`*Shipping.cpp`, `<Name>Off.cpp`); dev code needing headers Shipping lacks goes in a `Dev/` folder listed in `DevFolders.json` (configure 강제).
- Never re-derive the configuration from other macros; no alias macros (컴파일 강제).
- Costly diagnostics compile into every non-Shipping build and are chosen at startup (`-rhi-validation` · `-rhi-dred` · `-deadlock-detection`); cheap checks under `SW_DO_CHECKS`; Debug-only via `build::kDebug` + `if constexpr`.
- **Test and dev hooks stop at Release** (`shipping-check` 강제): per-frame numbers through `SW_PROFILE_SCOPE` · `SW_PROFILE_COUNT`, test-only counts as `DevCounter`, no measurement · watch · test accessor as a public API. Dev substitutes register through `DevOnlineExtension.h`; dev config lives under `Config/Dev`.
- Reflection editor metadata lives in dev-only `.gen.meta.cpp` (a `.cpp` input's `.cpp.gen.inl` drops it under `SW_SHIPPING`); layout is the same in every configuration.

## Existing facilities

새로 짜기 전에 이 장치를 쓴다. 없는 기능은 Core · Engine 에 하나 더한다. 목록 밖은 graphify 로 찾는다.

- Log `SW_LOG_*_ID` (`"Area.Event"`, once `*_ONCE_ID`), command-line output `Process::writeStandardOutput`; assert `SW_ASSERT`. Never `printf` · `assert`.- Time `MonotonicClock` · `Stopwatch` · `Deadline` · `WallClock`; random: simulation takes a seeded `DeterministicRandom32` · `GameRandom` (seed from `WorldSeed`), unique ids take `SecureRandom`; there is no global random. Simulation transcendentals (sin · cos · acos · atan2) go through `DeterministicMathUtil`. Never `std::chrono` clocks · `rand`.- Files only through `FileUtil` (`[[nodiscard]]`, writes pass `isWriteAllowed`) and `AsyncFileIOSubsystem`; disk I/O takes `const AbsolutePath&` (string overloads are private). Path rules: [AssetLoading](AssetLoading.md) "경로 · 리소스 신원".
- Environment `Process::tryReadEnvironment`, child process `Process::execute`, shared library `DynamicLibrary::loadAt`. Never `getenv` · `system` · `dlopen` · Python `subprocess` (Scripts 는 `common/run_process.py`; Python `subprocess` 는 린트 `code-patterns` 가 판정).
- Text `StringUtil` · `HexUtil` · `Base64Util` · `hashed_string`; never `atoi` · `sscanf` · hand split loops (`StringUtil::split` · `forEachToken` · `forEachLine`).- Binary `ByteReader` · `Archive` · `BitReader` return values, no output parameter (the old overloads do not exist); a target outside the function gets a local moved in only after the failure check. Never a hand cursor or `.resize( countFromFile )`.
- Diagnostics: `SW_PROFILE_*` per frame, `DevCounter` cumulative — never a counter field + getter on a runtime class.
- Callbacks `Delegate` · `MulticastDelegate`, events `EventDispatcherSubsystem`, background work `TaskSubsystem`, threads `sw::thread`. Never `std::function` · `std::async`.- Containers `Core/Container/`; handles `SlotHandleTable` · `GameObjectHandle`; identity `IdentityToken::make`; memory `MemoryBlock` · `LinearAllocator` · `PoolAllocator`. Never `std::` containers · `malloc` · raw `new`; a fixed buffer several threads touch at once is a C array (`Core/Container/array.h`).- Settings `ConfigSubsystem::getConfig<T>`, console variables `SW_GLOBAL_VARIABLE`, user text `LocalizationSubsystem`. Player input through `InputSubsystem` actions.
- GPU: `SW_GPU_PRINT` · `SW_GPU_ASSERT`, `GPUPassScope`, `dispatchThreads`, `RHIMeshVertexStreams`, `VertexInput`.
- Lint exceptions through `rule_tables.py` `ExceptionTable` · `Baseline`; App arguments from scripts through `app_arguments.py`.

### 들이지 않는 것

범용 스크립팅 VM(대신 [Gameplay](Gameplay.md) "게임 기능 · 미니게임"), 네이티브 모드 DLL, 원격 명령 서버, 엔진 안 MCP, 런타임 아틀라스, GC, 별도 테스트 프레임워크, taskflow · magic_enum · FidelityFX SDK, 파이버 잡, 범용 할당기 자체 구현, 전면 ECS · Replication Graph, 물리 step 겹침, 컴포넌트 청크 풀, 모션 매칭, 롤백 넷코드, sccache · C++20 모듈 · 분산 빌드, 테스트 자동 재시도, 함수 핫 패치, xxh3(느리면 CRC32C). 해시 표는 Swiss table 로 바꾸지 않는다(넣은 순서 순회 · swap-and-pop 계약). 다시 열려면 조건이 바뀌었는지 먼저 본다.

## Reflection

- 캐시 · 등록 · 언로드를 바꾸면 무효화 순서와 모듈 재등록 테스트를 함께 쓴다.
- 내장 형식은 `ReflectBuiltins.xxx` 한 곳에 적는다. 손 처리기는 Layout 이 none 인 State 형식만.
- 세이브에서 핸들을 빼지 않는다. 집합 · 맵은 RuntimeState 로 쓰지 않는다. 중첩 형식은 public 으로만 반사한다.
- `SW_TRANSIENT` 는 다음 틱이 다시 쓰기 전에 읽지 않는 값(캐시 · 이번 프레임 그릇 · 핸들)이거나, 지운 뒤 상태에서 다시 세우는 곳(디렉터의 `onViewsDespawned` · 읽기 본문)이 있는 값에만 단다. 규칙이 틱 뒤에 적고 다음 틱이 읽는 보기 · 걸음 · 번호표는 리플레이 키 · 되감기가 제자리에서 복원할 때 복원 전 값이 남아 재생이 갈린다. 이런 값은 `SW_CODEC_STATE` 로 적고 손 본문(`serializeGameState`)이 싣는다(Unity Netcode `GhostField`, 언리얼 `UPROPERTY( SaveGame )` 자리).
- FUNCTION: 주인 밖을 바꾸는 함수는 대상을 인자(핸들)로 드러내 편집 명령을 탄다. `callWithText` · `registerEventFunction` 배선은 허용 목록 · 수명 · 핫 리로드 검증과 함께만.
- 복제: `Quantize` 키 · 양자화 형식을 두지 않고, 손 본문 넷 메시지를 고정 배치로 옮기지 않는다.
- 열거값의 보일 글 · 툴팁 · 색 · 단위는 switch 로 고르지 않고 `ENUMERATOR( DisplayName · Tooltip · Color · Unit )` 에 적는다. 글은 `LocalizedText::findEnum`(지금 글) · `makeEnumKey`(그릴 때 풀 키 `Enum.<열거형>.<열거자>`), 색은 `EditorThemeUtil::findEnumColor`, 단위는 `getEnumeratorEditorMetadata`. 한 열거자라도 DisplayName 을 적었으면 숨기지 않은 열거자 모두 적는다(`App --gather-text` 오류).
- Core 층 열거형은 `ENUM()` · `getEnumName` 을 쓸 수 없다(리플렉션은 Engine). 로그 · 진단 이름은 `default:` 없는 손 switch 로 두고 `-Werror=switch` 가 빠진 열거자를 막는다(언리얼 Core 의 `LexToString`, Godot `error_names`). 이름을 되읽어야 하는 Core 열거형이 생기면 열거형과 이름을 한 X-macro 목록에서 낸다. 리플렉션을 Core 로 내리거나 magic_enum 을 들이지 않는다.
- 손으로 두는 이름 표: `DialogBackend`, `ShaderBindingValidatorInternal::RegisterClass` · `GlNamespace`, `TextChoiceKind`, `RichTextParser::TagKind`, `StageReportResult`, `WaterBodyComponent::MaterialNames` · `FoliageComponent::ViewMaterialNames`.

## Parallel and async

Pick by the shape of the work (N 비례 독립 · 사슬 · N²), not today's count. APIs: `TaskSubsystem.h`, `EngineParallel.h`. Never a new thread pool. Anything that may run in parallel shares no mutable place.

| Work | Tool |
| --- | --- |
| N independent items in one step | `engine::parallelFor( count, ParallelSchedule::byCost(), body )` (`serialBelow( n )` when the item cost is known). Body writes only `out[index]`, shared writes afterwards in list order |
| One or several output slots per item | `engine::parallelFor( span<T>( list ), schedule, body )` · `engine::parallelFor( count, schedule, body, span<T0>, … )`. Never capture the output container |
| Sum, min, max, count | `TaskSubsystem::parallelReduce` — same bits for any worker count, not atomics |
| Work outliving its frame | `emplaceTask` + `addToStage( ownerStage )`, owner waits with `waitStage`; never `waitAll` |
| B needs A | `whenAll` / `then`, not polling `isCompleted`; a site needing the result waits on the stage, never `take` + sleep |
| Every N ms | The frame loop submits one task when the interval passed and the previous finished |
| Waiting on the OS (socket, file I/O, child process, render thread …) | Own thread (`sw::thread` / `DedicatedWorker<T>`) with owner in `ThreadCreationKey` (린트 `code-patterns` 강제) |

- **Workers read, the owner writes:** no resizing containers others read, no lock the waiting caller may hold, no dirty transforms. Every parallel body comments what it reads, its one slot, and where the shared write happens.
- Importers are `const` and stateless; cook and import produce the same bytes serially or in parallel (own slot, fixed-order merge).
- **No mutable statics** (린트 `code-patterns` 강제): state goes in its owner; lazy init is a function-local `static const` or `std::call_once`.
- A job-style interface declares reads and writes as pure virtuals (`getPoseAccess`).
- Sleep only for real time. 측정 전에는 결함으로 세지 않는다: 헤더 전파 · 시작 시간 비중 · 배열 복사 · 프레임 경로 intern.

## Thread and GPU resource ownership

Each object has one owning thread; review a change by its ownership map.

- **GPU resources** have one create and one destroy path on the render side: changes after creation → render proxy; never changes → create once; streamed → publish an atomic handle. Never cover two creators with a lock.
- Render work from another thread goes through `RenderThread::executeAndWait`; render-side objects are handed over once in `RenderThread::attach`.
- Load workers construct and deserialize only; component hooks run on the game thread at the end of the batch.
- Offscreen scene renderers: one per scene for its lifetime; only the PSO cache is shared.
- **Frame packets carry full state; one-shot diffs live in `RenderFramePacket::_deltas`** (빌드 크기 검사 강제).
- Worker results: a slot under a lock plus a generation (`SW_GUARDED_BY`); workers produce bytes, the game thread owns the object.
- Scene registries: writes take the lock; a read window (`ComponentRegistry::View`) is valid only while nothing registers.

## 설계

- C++17 만 쓴다(`concept` · `consteval` · 20 모듈 금지). 다중 상속 · 가변 정적(숨은 싱글턴) 금지.
- 결함은 형식 · API · 접근 제어로 막는다(`private` · `= delete` · `static_assert` · 위험한 쪽에 따로 이름). 린트는 형식으로 못 막는 틈에만 둔다. 성능을 떨어뜨리지 않는다.
- 한 층에 규칙 · 모델이 둘이면 범위가 커도 하나로 통일한다. 모양이 틀렸으면 재지 않고 고친다(측정은 조절 값 · 퇴행 확인에만).
- 앞으로의 규모(에셋 수십만 · DLC · 모드)로 고른다. 언리얼 · 유니티 · Godot 을 영역마다 견줘 나은 쪽만 빌린다. "X 와 같다" 는 근거가 아니다.
- 쓰는 곳이 하나면 새 형식 · 래퍼 · 기반 가상을 만들지 않는다(형식 방어 장치는 예외).
- 정책 값은 Config JSON 에 두고 없으면 오류로 멈춘다(폴백 없음). 개발 전용은 `Config/Dev/`. 웹 때문의 제한은 웹 전용 깃발로 가둔다. 외부 라이브러리 수정은 vcpkg overlay 로 한다.
- 사용자가 세운 구조를 뒤집기 전에 이력(`git log -S`)에서 이유를 찾는다. 뒤집을 판단이면 먼저 묻는다.
- 값을 다루는 함수는 그 타입의 멤버다. 열거 옆 자유 함수는 `XxxInfo` 같은 주인의 정적 함수로 둔다. `Util` 은 주인 없는 것만 받는다.
- 정적 전용 클래스는 주인 타입이 있으면 그 멤버로 옮겨 `Util` 을 없앤다. 예외: STL 교체 때문에 멤버를 못 붙이는 컨테이너 · 문자열(`StringUtil` 류), 기본형, 서드파티, 층을 거스르는 의존.
- 밖에서 안 쓰는 private 정적 함수 · 도우미 형식은 `.cpp` 의 `XxxInternal` 에 둔다. 오래 살고 인스턴스가 적은 클래스는 pimpl, 컴포넌트 · 값 형식 · 매 프레임 많은 것 · 템플릿은 헤더에 둔다. 리플렉션은 `.cpp` 의 `REFLECT` 도 받는다(남은 한계: `.cpp` 안 `ENUM(Flags)` 연산자).
- 여러 층에 같은 일이 있으면 의존이 허락하는 한 Engine · Core 로 올려 하나로 만든다(개발 전용 · 위 층 개념은 올리지 않는다).
- 바깥 데이터(시나리오 XML · Config JSON · 명령줄 · 경로)는 읽는 경계에서 한 번 정규화한다. 열거 값은 경계에서 `tryParseEnum` 으로 바꾸고 안쪽은 원문 문자열을 견주지 않는다. 대소문자: XML · JSON 태그 · 속성 · 키 이름은 무시(`XMLNode::isSameName` 한 곳, 쓸 때는 정본 철자로 써서 별칭이 쌓이지 않게), `hashed_string` 도 무시(`FName` 과 같다), 열거 값 글은 철자 그대로(모르면 오류 + 철자 제안), Content 경로 · 에셋 id 는 소문자(`AssetPaths::validateLowercaseAssetName` · `normalizeAssetID`). 경로 구분자 · `.` · `..` 는 형식을 만들 때 정규화한다.
- `Core/Container` 는 `SW_ENABLE_STL_CONTAINER` 로 std 와 바꿔 끼울 수 있어야 한다. 켜면 공개 이름이 std 형식 그 자체(형식 별칭)다. 자체 구현의 검사(레이스 · 범위 밖 자르기)는 std 구성에서 없어도 된다. 같은 이름 감싸기 클래스로 계약을 지키려 하지 않는다.
- 편의 매크로(`BLOCK` · `SW_DELEGATE_*` · `SW_DECLARE_DELEGATE` · `SW_DECLARE_MULTI_CAST_DELEGATE` · `SW_TRUE` · `SW_FALSE` · `SW_COUNT_OF` · `SW_OFFSET_OF` · `SW_EXTERN_GLOBAL_VARIABLE` · `SW_GLOBAL_VARIABLE_*` · `sw_placement_new`)는 표준 기능을 감싼 것이어도 남긴다. `SW_MEMORY_SCOPE` 는 쓰지 않는다.
- 부르는 곳 없는 공개 API 는 지우지 않는다(지우는 것은 중복 · 잔재). 안 쓰는 실행 · ctest · 스크립트 인자는 지우고 옛 이름은 금지 이름 표(`_bannedNames`)에 올린다.
- bool 모드 인자를 `enum class` 로 바꾸면 옛 bool 오버로드는 지운다(`enum class` 는 bool 에서 저절로 바뀌지 않아 옛 호출이 컴파일 오류가 된다). `= delete` 는 같은 이름의 정수 · 실수 오버로드가 `true` 를 삼킬 때만 이유 한 줄과 함께 둔다.
- 에디터는 배포되지 않는 개발 도구다. 에디터 안의 감시 값 · 개발 명령을 별도 Dev 모듈(DLL)로 나누지 않는다(배포에서 덜어 낼 것이 없다). 개발 전용 분리는 배포되는 층(Core · Engine · GameFramework · 키트 · 게임)에만 건다. 분리를 정하기 전에 그 코드가 배포 구성에서 지어지는지 본다.

## 리팩토링 · 성능 판단

- 리팩토링의 기본값은 합친다. 따로 둘 근거는 둘뿐이다: (a) 합치면 성능이 숫자로 떨어진다, (b) 형식이 막던 결함의 검사를 테스트 · static_assert · 로드 검증으로 옮길 수 없다. 차례는 합치기 → 이름 → 최적화.
- 목표 구조는 더 컴팩트하고 단순하면서 모듈로 확장되는 꼴이다. 둘 중 하나를 남길 때는 유지보수가 쉬운 쪽이다: 쓰는 곳이 많고, 도구가 보고, 컴파일 때 잡히는 쪽.
- 고칠 양(파일 · 호출 수)은 남길 근거가 아니다. 기계적이면 스크립트 · `rename-symbol` 로 한다.
- 계약 차이는 정책 템플릿 인자 · 설정으로 흡수한다. 배포 전 데이터 호환 · "합치면 값이 바뀐다" 는 근거가 아니다. 먼저 그 차이가 결함인지 보고, 결함이면 열거로 고르게 하지 말고 옳은 쪽 하나로 합친다.
- 작은 형식 · 열거 · 상수는 주인 헤더에 함께 둔다. 폴더 배치(folder-layout) 위반은 파일을 나누지 말고 주 형식 이름으로 바꾸거나 주인 헤더로 합쳐 푼다.
- 일의 차례는 결함 · 계약 → 구조 장치(형식으로 막기) → 정본과 다른 성능 구조.
- 꼴을 바꾸는 갈래는 옛 꼴을 형식으로 못 짓게 한다(삭제 · `= delete` · 금지 이름 표).
- 게임이 완성되기 전의 측정값은 고칠지를 정하는 기준이 아니다. 성능 구조는 상용 엔진과 구조를 견줘 정한다: 틀린 모양 · 규모에 따라 나빠지는 모양이면 고치고, 이미 정본이거나 상용 엔진도 하지 않으면 할 일을 지운다. 측정은 조절 값(합성 벤치)과 퇴행 확인에만 쓴다.

## Recurring defect shapes

Change the type or API so the shape cannot be written.

1. **Identity from a number, sequence, path or address without a generation.** Use a stable id with a generation, an asset GUID, or `IdentityToken`.
2. **One fact known in two places.** One owner; the other side reads it.
3. **Failure or truncation not returned as a value.** `sw::expected` / `[[nodiscard]]`.
4. **Platform hooks that still compile when left out.** Pure virtual.
5. **Saves and settings with no version upgrade.** `REFLECT( Version = N )` + `SW_TYPE_VERSION_PATCH`, `FormatDesc` steps, `SW_ASSET_FORMAT_UPGRADE` (from release on; before release every version stays 0 — `serialization-compat` only reports); runtime state is `PROPERTY( RuntimeState )` via `StateIO::reflected`.
6. **State changes handled by call-order rules.** Put the state in a value the next step reads.
