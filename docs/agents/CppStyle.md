# CppStyle

C++ 규칙. 서식 · 금지 대부분은 린트 `cpp-style` 이 판정한다(번호별 정본은 `Scripts/lint/rules/cpp_statements.py`). 그 밖의 린트 · 컴파일 강제는 "강제" 로 표시한다. 틱 · 게임플레이는 [Gameplay](Gameplay.md), 이름은 [NamingCpp](NamingCpp.md), 테스트는 [Testing](Testing.md).

**늘 읽는 절은 앞의 넷**(설계 · C++ style · Errors · Helpers)**이고 `## Constants` 앞에서 끝난다.** 나머지는 그 일을 할 때 `## ` 제목을 Grep 해 그 절만 연다.

| 이럴 때 | 절 |
| --- | --- |
| 상수 · 조절 값 · 단위 · 판(버전)을 적는다 | Constants |
| include · 층 · 모듈 의존 / 잠금 · 서비스 찾기 · 메모리 태그 | Includes and layers |
| 개발 명령 · 감시 값 · `#if` · Shipping 차이 | 개발 기능의 자리 · Build configuration switches |
| 로그 · 시간 · 난수 · 파일 · 프로세스 · 정렬 · 컨테이너처럼 이미 있는 장치 | Existing facilities(새로 짜기 전에 본다) |
| `REFLECT` · `PROPERTY` · `ENUM` · 저장 · 복제 | Reflection |
| 병렬 · 비동기 · 스레드 · GPU 자원 | Parallel and async · Thread and GPU resource ownership |
| DLL 밖으로 내보낸다 | DLL 내보내기 매크로 |
| 합치기 · 나누기 · 최적화를 정한다 | 리팩토링 · 성능 판단 |
| 같은 결함이 되풀이된다 | Recurring defect shapes |

## 설계

- `Component` · `SceneComponent` 의 가상 함수에는 장르 · 기믹 · 키트 전용 개념(전투 · 장비 · 생존 · 카드 등)을 넣지 않는다(이름 · 인자 · 반환 형식 모두). 수명 · 틱 · 로드 · 트랜스폼처럼 장르와 무관한 계약만 두고, 장르 동작은 인터페이스 포트(`PROPERTY( Interface = I )`) · 이벤트 구독(`GameObjectEvents`) · 그 기능의 컴포넌트에 둔다(사용자 결정).
- C++17 만(`concept` · `consteval` · 20 모듈 금지). 다중 상속 · 가변 정적(숨은 싱글턴) 금지(사용자 결정). `enable_shared_from_this` 도 기반으로 센다(자기 참조는 `weak_ptr` 멤버, 빈 객체 압축은 `SW_NO_UNIQUE_ADDRESS` 멤버). 기반이 둘 필요해 보이면 조합으로 푼다(멤버 객체가 인터페이스 하나를 구현한다, 예: `*Port`). 데이터 없는 인터페이스도 같다. 예외는 Windows COM 구현 하나다: `QueryInterface` 때문에 인터페이스 다중 구현을 피할 수 없다(`UIAAccessibilityBridge.cpp` 의 `Element`, 린트 표 `_multipleBase`).
- 숨은 싱글턴에는 정적 접근자(`static get()` · `find()` · `getEditorState()`)도 든다. 주인(서브시스템 · 호출자)이 참조를 넘긴다. 린트가 새 접근자를 막는다(남의 형식을 돌려주는 것 · 이름이 다른 const 참조 포함). 서비스 찾기 창구의 정의 자리는 `code_patterns.py` 의 `SERVICE_LOOKUP_DEFINITIONS` 가 안다. 예외 표 `_staticAccessors` 에는 엔진 범위보다 먼저 돌거나 문맥 인자가 없는 세 줄만 까닭과 함께 두고 새 줄을 더하지 않는다(사용자 결정).
- 결함은 형식 · API · 접근 제어(`private` · `= delete` · `static_assert`)로 막고, 린트는 형식으로 못 막는 틈에만 둔다. 성능을 떨어뜨리지 않는다.
- 한 층에 규칙 · 모델이 둘이면 범위가 커도 하나로 통일한다. 측정을 쓰는 자리는 "리팩토링 · 성능 판단" 을 본다.
- 앞으로의 규모(에셋 수십만 · DLC · 모드)로 고른다. 언리얼 · 유니티 · Godot 을 영역마다 견줘 나은 쪽만 빌린다. "X 와 같다" 는 근거가 아니다.
- 쓰는 곳이 하나면 새 형식 · 래퍼 · 기반 가상을 만들지 않는다(형식 방어 장치는 예외). 호출자가 하나인 래퍼는 기존 함수의 꼴을 바꾼다.
- 정책 값은 Config JSON 에 둔다(없으면 오류, "Constants" 의 폴백 금지). 개발 전용은 `Config/Dev/`, 웹 제한은 웹 전용 깃발, 외부 라이브러리 수정은 vcpkg overlay.
- 사용자가 세운 구조를 뒤집기 전에 `git log -S` 로 이유를 찾는다. 뒤집을지는 CLAUDE.md 원칙 3 대로 상용 엔진과 견줘 정하고 이유를 남긴다.
- 값을 다루는 함수는 그 타입의 멤버다([Helpers](#helpers)). `Util` 은 주인 없는 것만 받고, 정적 전용 클래스는 주인 타입 멤버로 옮겨 없앤다(예외: STL 교체 대상 컨테이너 · 문자열 `StringUtil` 류, 기본형, 서드파티, 층을 거스르는 의존). 서식 함수는 자유 함수 `formatstring` 하나이고 `fixed_string` 멤버로 감싸지 않는다. 잘림 · 쓴 길이는 반환값 `FormatResult` 로 받는다(사용자 결정).
- 밖에서 안 쓰는 private 정적 함수 · 도우미 형식은 `.cpp` 에 둔다([Internal 규칙](#internal-규칙)). 오래 살고 인스턴스가 적은 클래스는 pimpl(헤더를 `.cpp` 하나만 include 하면 숨길 것이 없어 두지 않는다). `Impl` 은 데이터와 공개 함수 여럿이 쓰는 도움 함수만 갖고, 공개 함수 몸통은 바깥 클래스에 한 번 적는다(`Impl` 의 같은 이름 함수로 넘기기만 하지 않는다). 컴포넌트 · 값 형식 · 매 프레임 많은 것 · 템플릿은 헤더에 둔다.
- **직렬화 · 리플렉션은 형식을 헤더에 둘 까닭이 아니다**(사용자 지적 2026-12-29). 우리 직렬화는 `.cpp` 의 형식에서도 된다: 그 `.cpp` 에 `REFLECT` 로 선언하고 끝에서 `<name>.cpp.gen.inl` 을 include 한다("Internal 규칙"). 남길 까닭은 다른 파일이 그 형식 이름을 부르는 것이다. `Foundation` 의 `.cpp` 도 같다(Engine 직렬화의 고정 배치 · 복제 스키마만 없다). `.cpp` 의 `ENUM(Flags)` 연산자는 이름 있는 이름공간 범위의 열거에만 생긴다(클래스 안 · 이름 없는 이름공간은 밖에서 다시 선언할 수 없다).
- 여러 층에 같은 일이 있으면 의존이 허락하는 한 Engine · Core 로 올려 하나로 만든다(개발 전용 · 위 층 개념은 제외).
- 바깥 데이터(시나리오 XML · Config JSON · 명령줄 · 경로)는 읽는 경계에서 한 번 정규화하고 안쪽은 원문 문자열을 견주지 않는다. 열거 값은 경계에서 `tryParseEnum`. 대소문자: XML · JSON 태그 · 속성 · 키와 `hashed_string` 은 무시(`XMLNode::isSameName` 한 곳, 쓸 때는 정본 철자), 열거 값 글은 철자 그대로(모르면 오류 + 철자 제안), Content 경로 · 에셋 id 는 소문자(`AssetPaths::validateLowercaseAssetName` · `normalizeAssetID`). 경로 구분자 · `.` · `..` 는 형식을 만들 때 정규화한다.
- `sw::source_location` 은 `SW_ENABLE_STL_SOURCE_LOCATION` 으로 `std::source_location` 별칭이 된다. std 에 없는 멤버 · 생성자를 더하지 않는다. 이 옵션을 켠 구성만 C++20 으로 짓는다.
- 컨테이너 종류는 있는 것(`Core/Container`)으로 푼다. 새 종류를 더하려면 먼저 보고하고 승인을 받는다(사용자 결정 2026-12-31).
- `Core/Container` 는 `SW_ENABLE_STL_CONTAINER` 로 std 와 바꿔 끼울 수 있어야 한다(켜면 공개 이름이 std 형식 별칭). 자체 구현의 검사(레이스 · 범위 밖 자르기)는 std 구성에 없어도 되고, 같은 이름 감싸기 클래스로 계약을 지키려 하지 않는다. `Core/Memory/Memory.h` 의 `unique_ptr` · `shared_ptr` · `weak_ptr` · `enable_shared_from_this` 도 같은 스위치를 따르며, `std::` 판 대신 이 이름과 `sw::static_pointer_cast` · `const_pointer_cast` 를 쓴다. std 짝에 없는 연산은 컨테이너 멤버가 아니라 `ContainerUtil` · `VectorUtil` 에 둔다(`cpp-style` 규칙 31, 사용자 결정).
- 편의 매크로(`BLOCK` · `SW_DELEGATE_*` · `SW_DECLARE_DELEGATE` · `SW_TRUE` · `SW_FALSE` · `SW_COUNT_OF` · `SW_OFFSET_OF` · `SW_GLOBAL_VARIABLE_*` · `sw_placement_new` 등)는 표준 기능을 감싼 것이어도 남긴다. `SW_MEMORY_SCOPE` 는 쓰지 않는다.
- 운영 코드가 부르지 않고 제 테스트만 부르는 접근자 · 래퍼 · 테스트 도우미와, 같은 일을 하는 다른 함수가 있는 기능은 지운다. 게임이나 서버가 쓸 만한 기능(예: 요청 취소, 왕복 시간 표시)은 지금 부르는 곳이 테스트뿐이어도 둔다(사용자 결정 2026-12-30). 안 쓰는 실행 · ctest · 스크립트 인자도 지우고 옛 이름은 `_bannedNames` 에 올린다.
  - 남기는 것: DLL · 층 경계의 이음새, `docs/NEXT.md` 에 쓸 곳이 적힌 것, 게임 · 에디터 · 콘텐츠가 쓸 API(HUD 값 · 상태 조회 · 규칙 설정. 게임이 아직 없어 호출처가 없는 것은 지울 근거가 아니다, 사용자 결정), 상용 엔진(언리얼 · 유니티 · Godot)이 갖춘 기능(예: 햅틱, 오디오 룸 그래프).
  - 남기는 것이라도 같은 일을 하는 구현이 둘이면 하나로 합친다(사용자 결정).
  - 키트의 규칙 코드(`WesternHorse` · `LawState` 류)는 지우지 않고 게임 모드 · 콘텐츠 · 허브 월드 미니게임에 이어 운영 호출처를 만든다(지우면 다시 짜야 하고, 키트는 허브 미니게임으로 시험한다. 사용자 결정). 이어 만든 접근자 · 래퍼에는 이 항목이 그대로 적용된다.
- bool 모드 인자를 `enum class` 로 바꾸면 옛 bool 오버로드는 지운다(옛 호출이 컴파일 오류가 된다). `= delete` 는 정수 · 실수 오버로드가 `true` 를 삼킬 때만 이유 한 줄과 함께.

## C++ style

### Layout and branches

- 서식은 `.clang-format`(`py -3 -m Scripts format`). 함수 본문은 클래스 본문 안에서 정의할 때만 한 줄에 두고 그 밖은 줄을 바꾼다.
- `cpp-style` 이 강제하는 꼴(괄호는 규칙 번호): **Booleans** `x == false` · `p == nullptr`(15), **Braces** 한 줄 `if` 본문은 없이 · 사슬은 한 갈래가 쓰면 모두 · 반복문은 늘(17 · 21), 문장 둘 이상인 `case` 는 모든 `case` 가 중괄호(22), `if` 초기식 금지(19), 범위 검사 `kMin <= v && v <= kMax`(18), 세 부분 이상 조건은 지역 변수로(29). `uint8` 깃발은 `SW_TRUE` / `SW_FALSE`.
- 열거 `switch` 는 열거자를 모두 처리하면 `default:` 를 두지 않는다(`-Werror=switch` · `covered-switch-default` 강제). 불분명한 조건도 지역 변수로 이름을 붙인다.
- 열거자를 하나 더할 때 고치는 곳은 한 줄이다(CLAUDE.md 원칙 1). 종류가 표의 줄을 고르는 데만 쓰이면 열거 대신 줄 구조체(`StructRows`)를 먼저 본다(CommonStructures). 외부 API(RHI 백엔드 · 플랫폼 OS)와 서드파티 라이브러리(ImGui 커서 · Box2D · Jolt)의 값에 대응시키는 표는 예외다 — 그 백엔드 · 플랫폼 · 라이브러리를 쓰는 쪽에 표를 두고 빠진 줄은 컴파일이 잡게 둔다(사용자 결정 2026-12-28). 열거자에 딸린 값(분류 · 이름 · 크기 · 칸 구조체 · 처리 함수)은 `switch` 로 고르지 않고 열거자 옆에 적는다: 값은 `ENUMERATOR( Data = { … } )`, 이름 · 글은 `getEnumName` · `ENUMERATOR( Text = … )`. 그렇게 못 하는 자리(엔진 서비스 없음 · 컴파일 때 읽음 · `.cpp` 비공개 함수 · 다른 층의 열거)만 끝 표식 `Count` 와 열거를 열쇠로 든 표(`EnumArray::makeKeyed`)를 둔다. 매크로 명단(`SW_<이름>_LIST( X )`)은 새로 만들지 않는다(사용자 지적: `SW_CASE_VIEW_COMMAND_LIST`). 남은 명단은 그렇게 못 하는 것이다(`SW_AUTOMATION_WATCH_RULE_LIST` 는 줄이 구조체 칸도 내고, `SW_MEMORY_TAG_LIST` · `SW_COOKER_ID_TABLE` 은 엔진 서비스가 서기 전에 이름을 읽는다). 열거자의 일부만 맡는 쪽(에디터 위젯 · 녹화 · 한 장치의 표기)은 맡는 것만 적고 나머지는 `default:` 다 — 맡지 않는 열거자를 나열하지 않는다. `default:` 없이 열거자를 모두 적는 `switch` 는 종류마다의 동작 몸통을 든 곳(`tickNode` · `dispatchRawEvent`)에만 둔다.

### Constructors and fields

- 초기값은 한 곳에. 생성자가 있으면 모든 필드를 거기서 선언 순서대로, 중괄호로, 한 줄에 하나, 앞 쉼표로 초기화한다(반복자 쌍은 소괄호). 컨테이너 · 뮤텍스처럼 기본 생성되는 클래스 형 필드도 `{}` 로 적는다. 선언 기본값이 있는 필드는 초기화된 것으로 본다.
- 헤더 기본값은 `PROPERTY` 상수, `= default` · inline 기본 생성자, 위임 생성자, 생성자 없는 형식에만(`cpp-style` 강제). 비트 필드 깃발 · 생성자 인자로 계산한 값 · 여러 생성자 중 하나에서 선언 기본값과 다른 상수는 생성자 목록에 둔다. 값을 정하지 않는 필드는 모든 생성자(복사 · 이동 포함)에서 값을 주거나 헤더 기본값을 준다(바이트 버퍼 제외).
- **Bit packing**: 패딩이 최소가 되게 놓고(`py -3 -m Scripts struct-padding --folders <폴더>` 가 잰다) 깃발은 `uint8 _bX : 1` 로 접근 구역마다 모은다(규칙 2 · 6). 집합체는 `bool _bX{ false }`, 주소를 쓰거나 atomic 인 칸은 `NOLINT(sw-bool-flag): <이유>`.
- 선언 순서: public 필드, 생성자, `initialize`/`shutdown`, `process`, getter/setter, private 함수, private 필드(규칙 1).

### Types, strings, functions

- `auto` 는 반복자 · 구조적 바인딩 · 비슷하게 복잡한 형식에만. 람다는 성능 이득이 있거나 한 함수 안의 되풀이를 줄일 때만(`optional::transform` 에 넘기는 짧은 람다와 `ScopeExit` 의 되돌림 람다는 예외, [CommonStructures](CommonStructures.md) 감시 값 줄). `const` 는 공짜인 곳 어디든.
- **Strings**: 서식은 `%#`(`operator+` 는 컴파일 강제로 막힘). 길이를 아는 글 · 잘려도 되는 표시 글 · 잘리면 안 되는 키 글에 쓸 함수와 나누기 · 잇기는 [CommonStructures](CommonStructures.md) "글" 절이 정본이다. 서식 글을 `string` 으로 돌려주는 도우미 금지. 글 안의 bool 은 `StringUtil::tryParseBool`.
- 내부(중첩) 클래스를 바깥 클래스의 `friend` 로 선언하지 않는다(사용자 결정 2026-12-29). 중첩 클래스는 그대로도 바깥의 비공개 칸을 본다.
- **상속은 하나만**("설계", `cpp-style` 강제). 인터페이스는 구현을 멤버로 들고 등록해 내놓는다(`SubsystemCollection::exposeMember`, `SW_MODULE_PROVIDER`). 능력은 참조를 든 별도 객체로, 빌드별 선택은 CMake 파일 선택으로.
- 클래스는 제 상태 · 규칙이 있는 묶음으로만 나눈다. 같은 일을 한 주인으로 모으는 것이 먼저이고, 모은 주인이 비대해 관리가 어려우면 주인은 하나로 둔 채 내부 클래스로 다시 나눈다. 나누느라 다시 흩지 않는다(사용자 설명 2026-12-29). 크기만으로 파일을 나누지 않는다. 형식마다 파일을 만들지 않고, 함께 바뀌는 것은 한 파일 묶음(.h · .cpp · .inl)에 둔다(사용자 지시 2026-12-29).
- **범위 형식**(`Scoped…`, 소멸자가 되돌리는 지역 구조체)은 쓰는 파일이 둘 이상이거나, 한 파일의 여러 함수가 되돌리는 까닭째 되풀이하거나, 능력 주석(`SW_SCOPED_CAPABILITY`) · 제 상태(조건 · 조회 함수 · 겹침 깊이)가 있을 때만 만든다. 한 자리에서 값 하나를 되돌리면 `ScopedRollback{ 값, 새 값 }`, 문장을 되돌리면 `ScopeExit`(`Core/Base/ScopedRollback.h`)를 쓰고, 이미 RAII 인 멤버 하나만 감싼 형식은 그 멤버의 형식을 바로 쓴다.
- 벡터를 반복 중 `erase` 하지 않는다(표시 후 `VectorUtil::removeIf` · `removeAtSwap`). 중복 제거는 집합이나 `VectorUtil::sortUnique`, `push_back` 앞의 `contains` 금지.

### Registries and failure

- 정적 등록 표는 `RegistrationList`, 하나만 받는 창구는 `Subscription::Target<T, Subscription::Capacity::Single>` 이고 `SW_DEFINE_*` / `SW_STATIC_REGISTRATION` 으로 두고 모듈 언로드 때 지운다. 캐시한 읽기는 `getGeneration()` 을 견준다.
- 이름 키 레지스트리는 빈 이름 · 중복 이름을 제 `if` 로 검사하지 않고 `RegistrationList`(순서를 받는 생성자는 이름 필수, 값을 보관하면 `addOwnedLogged` · 덮기는 `addOverride`) · `NamedEntryRegistry<T>` 에 맡기며 호출자가 `add` 결과를 보고한다. XML 의 같은 종류 id 중복은 오류.
- 구독은 `RegistrationList::subscribe` · `Subscription::Target<T>` · `MulticastDelegate`. id 를 다시 주소로 바꾸지 않는다. 델리게이트는 `SW_DELEGATE_FUNCTION` · `SW_DELEGATE_METHOD` · `SW_DELEGATE_LAMBDA` 로 붙이고(`cpp-style` 강제) 꺾쇠 안에 쉼표가 있으면 `SW_DECLARE_DELEGATE` 별칭을 쓴다.
- 이어 갈 수 없으면 `FatalFormat::reportFatalError( "...%#", value )`(로그 층 아래는 `SW_LOW_LEVEL_FATAL`). `std::abort()` 금지.
- 그래픽스 장치 결과는 버리지 않는다: `VulkanRHIUtil::isVkSuccess` · `requireVk`, `D3DInfoQueueUtil::isHrSuccess` · `requireHr`, 주석을 붙인 `FAILED()`(SDK 형식은 `[[nodiscard]]` 를 못 붙이므로 검토가 지킨다).

## Errors

값을 못 줄 수 있는 함수는 `sw::expected<T, E>`(`[[nodiscard]]`) 한 벌을 돌려준다(`code-patterns` 강제).

| 실패 까닭 | 돌려주는 것 |
| --- | --- |
| 없다(이유 하나) | `sw::optional<T>` |
| 이유가 여럿이거나 호출자가 이유를 보고한다 | `sw::expected<T>`(`unexpected( Error{ Error::Type::…, "message", detail } )`) |
| 이유가 여럿이고 값이 없다 | `sw::expected<void>` |
| 이유가 데이터를 싣는다 | `sw::expected<T, DomainError>` |

- 분기는 `type()` 로 하고 글로 하지 않는다. `message()` 는 고정 리터럴이고 새로 쓰는 것은 한국어다. 보고하는 자리에서 `SW_LOG_ERROR_ID` 로 남기고 맥락은 `prependDetail`.
- 오류를 글로 쓰기 · 감싸기는 [CommonStructures](CommonStructures.md) "글" 절의 `Error` 줄을 따른다(`code-patterns` `_errorText` 강제).
- 이유를 출력 인자(`string& outError`)로 받지 않는다. 문제가 여럿인 검사는 호출자의 목록을 채우거나 보고서를 돌려준다. 성공 땐 글이고 실패 땐 이유인 응답도 `expected<string, E>`(`DevConsole::Reply` · `DebugChannelReply`). 시나리오가 성공 여부로 판정하는 개발 명령은 성공을 `DevCommandReply::ok` 로만 만든다(`DevCommandResult`). 실패 경로에서도 쓰는 `string&` 출력을 가진 bool · 열거 결과와 `outReply` 를 받는 포인터 찾기는 이름과 무관하게 금지(`code-patterns` out-text-on-failure). 값 하나를 돌려주면 `optional<T>` 이고, 호출자의 그릇(목록 · 버퍼 · 글)을 채우는 것만 출력 인자로 둔다(`readTextFile( …, string& outText )`).
- "없음" 센티널 금지. 조회는 `sw::optional<uint32>`, 닫힌 슬롯 집합은 none 열거자가 있는 scoped enum. 저장 · 전송 형식만 `-1` 을 이름 붙여 `value_or`. 센티널에 이름을 붙여도 저장 · 복제 바이트는 바뀌지 않는다.
- 열거의 끝 표식(`Count`)은 칸 수라 "적지 않음" 값으로 쓰지 않는다. 글 · 바이너리 읽기가 거절해 그 칸은 쓴 값을 되읽지 못한다. "적지 않음" 이 뜻인 `PROPERTY` 는 `optional<E>` 이고 그 밖의 칸은 실제 열거자를 초기값으로 둔다(초기값이 끝 표식이면 파서 오류 `ERRORPROPERTYEndMarkerDefault`). 리플렉션 칸이 아닌 멤버 · 조회 반환값도 같다: "없음" 은 `optional<E>`, 값 복사 · 상수식이어야 하는 자리(잠금 없는 큐의 원소)는 `None` 열거자다([CommonStructures](CommonStructures.md) "기본 · 컨테이너 · 수학").
- `std::optional` 금지. 필수 값에 `value_or` 폴백 금지([Constants](#constants)).
- `namespace sw` 안에서는 `unexpected( … )`, `using namespace sw;` 만 있으면 `sw::unexpected( … )`(MSVC `<eh.h>` 충돌).

## Helpers

먼저 주인 타입을 찾는다. 첫 "예" 에서 멈춘다.

1. **주인 우선**: 한 형식의 데이터나 불변식을 다루는 함수는 그 형식의 멤버(필요하면 `static` / `private`)다. 데이터 형식 옆의 정적 전용 형식이나 `vector<T>` 함수도 그 형식에 속한다(`cpp-style` 규칙 4). 정적 함수가 바꾸는 `.cpp` 상태 구조체는 클래스로(규칙 10). 열거라도 딸린 형식(`XxxInfo` · `XxxDesc` · `XxxTable` · 설정 구조체)이 있으면 조회 · 판정은 그 형식의 정적 함수(`RenderViewModeInfo::find`).
   - 헤더에 남는 자유 함수는 넷뿐이다(사용자 결정 2026-12-29): 연산자, std 와 바꿔 끼우는 이름(`swap` · `begin`/`end` · `to_string` · `make_shared` 류), 셰이더와 같이 읽는 이름(`ShaderInterop.h`), `formatstring`. 열거만 다루는 조회 · `toString`, 고칠 수 없는 형식(std · 기본형 · SDK)을 받는 함수, 언어 시설(`castTo` 류)도 이미 있는 가장 가까운 형식의 static 멤버로 둔다. 그러려고 새 `XxxUtil` 을 만들지 않는다.
   - 그 밖은 `cpp-style` 규칙 33 이 막는다. 서비스 창구와 모듈 진입점은 예외 `_freeFunction` 에 까닭을 적는다(`extern "C"` 함수는 멤버가 될 수 없어 보지 않는다). 주인 헤더가 의존을 볼 수 없으면(층 · 포함 방향) 옮기지 않고 까닭을 주석에 적는다.
2. **주인 없음, TU 여럿**: 헤더의 `XxxUtil` 정적 구조체(`Internal` 이 아니다). 이름의 정본은 이 줄이다. 도메인 명사 하나로 된 기존 묶음(`Memory` · `AssetPaths`)은 두되 새로 만들지 않는다.
3. **주인 없음, `.cpp` 하나**: 그 파일의 익명 네임스페이스(안의 꼴은 [Internal 규칙](#internal-규칙)).

- 구조체를 더하기 전에 낮은 층에 같은 꼴이 있는지 찾는다(`Ray`, `HTTPHeader`). 인자가 많지 않으면 인자만 담는 구조체를 만들지 않는다.
- 둘째 사용자 · 등록 매크로 · 테스트가 헤더를 요구하기 전에는 `.h`/`.cpp` 쌍을 새로 만들지 않는다. 헤더 없는 `.cpp` 는 스스로 등록하는 단위 · 플랫폼 구현 · 모듈 진입점뿐. 다른 파일이 이름을 부르지 않는 반사 형식은 `.cpp` 에 두고 끝에서 전역 범위로 `<name>.cpp.gen.inl` 을 include 한다(없으면 파서가 멈춘다).

### Internal 규칙

- TU 전용 도우미는 익명 네임스페이스 안에 두고 꼴은 함수 수로 고른다: 상수뿐이면 맨 `constexpr`, 함수 하나면 자유 함수(파일에서 유일한 이름, 상수는 그 옆에 맨 `constexpr`), 함수가 둘 이상이면 TU 이름을 딴 `XxxInternal` 구조체 하나(`D3D11RHIDevice.cpp` → `D3D11RHIDeviceInternal`, 테스트 파일의 꼴은 [NamingCpp](NamingCpp.md) "C++")에 함수와 상수를 함께 둔다. 상태(변수)를 든 `XxxInternal` 은 함수가 하나여도 그대로 둔다(사용자 결정 2026-12-30). 상수만 담은 `XxxInternal` 은 만들지 않는다(언리얼도 TU 상수는 익명 · `Private` 네임스페이스에 두고 상수용 구조체를 세우지 않는다). 도우미를 쓰는 클래스가 같은 `.cpp` 에 선언돼 있으면 그 클래스의 private 정적 멤버로 둔다(사용자 결정).
- 파일마다 `namespace sw` 블록 하나(사용자 결정, `cpp-style` 규칙 32): 클래스 여럿을 한 블록에 두고 구역을 나누려고 다시 열지 않는다(`sw::editor` 같은 이름의 블록, 안쪽 `namespace internal` 도 한 번). `#if` 갈래는 블록 안에 두고, include · 전역 매크로 · `std` 특수화 · 앞 선언만 든 블록은 순서를 바꿔 합친다. 못 합치는 자리는 같은 `.cpp` 의 생성 코드(`.gen.inl`) 특수화를 뒤 블록이 쓰는 곳뿐이고 예외 `_splitNamespace` 에 까닭을 적는다. 순서를 바꾸지 않아도 되는 틈은 `py -3 -m Scripts merge-namespaces` 가 합친다.
- `.cpp` 마다 비어 있지 않은 익명 네임스페이스 하나에 TU 지역 항목을 모두 두고(`#if` 갈래가 갈리면 갈래마다 하나) 자유 `static` 함수는 쓰지 않는다. `cpp-style` 규칙 3 이 강제하는 것은 빈 블록뿐이고, 블록 수와 자유 `static` 은 검토가 본다(clang-tidy `misc-use-anonymous-namespace` 는 등록 매크로가 펼친 `static` 때문에 껐다, `.clang-tidy`).

## Constants

한 의미는 한 곳에만 둔다. 이름 없는 리터럴은 린트 `magic-literals` 가 막는다(기준선 없이 0 을 지킨다 — 사용자 결정 2026-12-28).

| 쓰는 곳 | 둘 곳 |
| --- | --- |
| `.cpp` 하나 | 그 파일의 TU 전용 자리(꼴은 [Internal 규칙](#internal-규칙) 하나가 정한다): 도우미가 상수뿐이면 익명 네임스페이스의 `constexpr`, `XxxInternal` 구조체가 있으면 그 `static constexpr`. 쓰는 클래스가 그 `.cpp` 에 선언돼 있으면 그 클래스의 private `static constexpr` |
| 모듈 하나 | 주인 형식(`MeshAssetFormat::kExtension`) 또는 형식 헤더의 모듈 네임스페이스. 폴더별 `*Constants.h` 는 두지 않는다 |
| 모듈 · 백엔드 사이 계약 | 그 층 파일(`Constants.h` · `RHIConstants.h` · `ReflectionConstants.h`)의 `sw::constant::<분류>`. 셰이더 ↔ C++ 는 `binding_slots.h`. 쪽마다 사본을 두면 결함 |

- 한 곳씩: 수학 상수 `MathUtil`, 중력 `PhysicsSubsystem::getConfiguredGravity`, 씨앗 섞기 `RandomMix`, FourCC `ByteOrderCodec::makeFourCC`, 단위 `constant::time::` · `constant::memory::`(`1e9` · `1024 * 1024` 금지), 버퍼 크기 `constant::buffer::kMax*` · `constant::file::kMaxPathSize`. 해시는 `Core/Hash/Hash.h`: `Hash::compute`(값 하나 · 씨앗 없음, `TextCase` 필수), 필드를 잇는 유일한 길 `Hasher`(글 필드는 길이를 더한다), `FNV1a32` 는 32 비트 이름 해시에만, `CRC32` 는 형식이 CRC 를 요구할 때만, 프로세스 안 컨테이너 · 캐시 키는 `HashAlgorithm::Local` 이고 저장하지 않는다(`DefaultHash` 가 이를 부른다).
- **상수만 담은 형식은 만들지 않는다**(사용자 결정 2026-12-30): 값은 그 값을 쓰는 형식의 `static constexpr`(그 `.cpp` 에서만 쓰면 위 표의 TU 자리)이고, 값 하나를 고르려는 태그 형식 대신 템플릿 값 인자를 받는다. 남는 것은 주인 없이 여럿이 읽는 상수 묶음(`constant::` 분류 · 키트의 상한 표), 특수화 · traits, 리플렉션 · `AssetRef` 가 요구하는 형식뿐이다.
- **Sentinels**: "없음" 은 [Errors](#errors) 를 따른다. 저장 · 전송되는 "없음" 은 `constant::InvalidIndex::k*` 나 거기서 딴 도메인 이름. "무제한 / 기본" 은 이름 있는 상수와 주인 형식의 판정 함수.
- 다른 상수의 별칭을 만들지 않는다. 지역 이름은 뜻을 더할 때만.
- 상수 하나를 들려고 형식을 만들지 않는다. 그 값과 관련된 형식의 `static constexpr` 로 둔다(사용자 결정 2026-12-30).
- 허용 오차는 `MathUtil` 단계에서 고른다: `kEpsilon`(1e-6) · `kLooseEpsilon`(1e-4) · `kCoarseEpsilon`(1e-3). 단계 밖 값에만 지역 허용 오차.
- **조절 값은 데이터다**: `PROPERTY` 의 선언 자리 기본 멤버 초기값(`float32 _speed{ 3.5f };`)이나 키트의 설정 · 카탈로그에 둔다. 성능 문턱은 쓰는 곳 옆의 이름 있는 상수(리빌드 없이 바꿔야 하면 `gv_*`). 에셋 경로는 데이터, 형식 · 프로토콜 · 수학 표는 코드.
- 필수 값이 없으면 오류로 멈춘다. 폴백(`*OrDefault`, `fallback` 인자, 버린 읽기 결과) 금지.
- 상수는 `kPascalCase` 에 형식이 말하지 않는 단위를 붙인다. 바이트 형식은 주인 형식에 선언과 `kExtension` 을 하나씩 둔다. 게임이 남기는 바이트(세이브 · 상태 · 리플레이 · 세션 스냅샷 · 저장소 레코드)는 `static constexpr StateFormatDesc kFormat{ "TAGS" };`(상태 절은 `kStateFormat`)이고 판은 올리기 단계 배열의 길이다(숫자 판은 컴파일 오류, `StateIO` 는 이 형식만 받는다). 다시 만드는 바이트(쿠킹 에셋 · 캐시 · 도구 상태)는 `FormatDesc` 이고 숫자를 올린다. 머리 쓰기 · 검사 · 거절은 `FormatDesc` 가 맡고, 손으로 짠 매직 · 버전 비교는 금지.
- 판의 첫 값은 0 이다. 배포 전에는 옛 판을 읽는 이전 경로(판 분기 · 올리기 단계 · `FormatUpgradeStep::makeTypePatch` · `FormatUpgradeStep::makeAssetXML`)를 두지 않고 옛 파일은 오류로 멈춘다. 판은 정하는 방식으로 가른다.
  - 게임이 남기는 형식(`StateFormatDesc`)과 리플렉션 타입의 판(`REFLECT( Version )`)은 배포 전 0 이고 바이트가 바뀌어도 올리지 않는다(보관하는 옛 파일이 없다). 0 이 아닌 값은 판 올림 · 이전 경로를 테스트하는 테스트 안 상수만(사용자 결정).
  - 다시 만들 수 있는 파생 데이터의 판은 바이트나 읽는 뜻이 바뀌면 올리고 저장소 데이터를 같은 커밋에서 다시 쓴다: 쿠킹본 · 캐시 · 도구 상태의 `FormatDesc{ "XXXX", n }`, 값 인코딩 `kCurrentBinaryWireVersion`, 저작 XML `AssetTypeDesc::_formatVersion`, `kBakeVersion` · `kImporterVersion` · `SW_GBUFFER_LAYOUT_VERSION` · 스탬프 머리 글 숫자. 옛 바이트를 거절하고 쿠킹 지문(`CookReflectionDigest` 가 와이어 · XML · 쿠킹본 판을 접는다)을 바꾸는 무효화 키다.
- 뻔한 `0` · `1` · `-1` · `2`, 테스트 기대값, 표의 행, 로그 · 단언 글, 리플렉션 메타데이터, 모든 비트 마스크는 리터럴로 둔다.
- **린트 `magic-literals`**: 기준선이 없다 — 일반 코드의 이름 없는 리터럴은 하나도 통과하지 못한다. 이름을 붙이거나 데이터로 옮긴다. 잘못 세는 꼴은 규칙의 판정을 고치고 `--self-check` 사례를 더한다.
- 프로세스 종료 코드는 `Config/Build/ProcessExitCodes.json` 한 곳 + 생성기.
- 시각은 `UnixMilliseconds`(벽시계) · `MonotonicMilliseconds`(`TimePoint`), 길이 · 상수 · 설정 · 시한 · 일정은 `Duration`. 매 프레임 시간은 `GameSeconds` · `RealSeconds` · `StepSeconds`(`Core/Time/TimeSeconds.h`). 리플렉션 `Duration` 칸(값 · 컨테이너 원소)은 `PROPERTY( Units = ns | us | ms | s | min | h )` 로 데이터 · 인스펙터의 수가 무슨 단위인지 적는다(없으면 파서 오류, 언리얼 `ForceUnits`). 칸 이름 · 데이터 키에는 단위 낱말(`Seconds` · `Ms` …)을 붙이지 않는다(파서 오류 `ERRORPROPERTYDurationNameUnit`). 같은 클래스의 다른 칸과 겹치면 뜻으로 가른다(`_holdTime` · `_attackCooldownDuration`).

## Includes and layers

- 헤더는 전방 선언(`ObjectFwd.h` · `ReflectionFwd.h`, 공용 값 형식은 [CommonStructures](CommonStructures.md) "기본" 절의 Fwd 헤더)을 우선하고 ThirdParty 헤더를 include 하지 않는다. 예외: 그 폴더만 include 하는 백엔드 폴더(`World/Physics/Jolt`, `Rendering/Graphics/RHI/<백엔드>`)의 헤더(언리얼 `Private/`). 헤더의 클래스를 포인터 · 참조 · 함수 선언의 인자 · 반환으로만 쓰면 `class X;` 로 바꾸고 include 는 `.cpp` 로 옮긴다(`cpp-style` 규칙 28, 예외는 `CppStyle.json` 의 `_forwardDeclaration`). include 한 헤더의 이름을 하나도 안 쓰면 지우고 쓰는 쪽이 직접 include 한다(같은 규칙 28, 예외는 `_unusedInclude`). 다이어트한 헤더에는 fan-in 상한이 있고(`header-include-limits` 강제) 다이어트 커밋이 상한을 함께 둔다.
- `.cpp` include 순서는 clang-format 이 강제한다. include 는 뿌리부터의 전체 경로이거나 같은 폴더의 이름만.
- `StdHeaders.h` · `PlatformOSHeaders.h` 를 우선한다. 무겁고 드물게 쓰는 표준 헤더는 쓰는 곳에서 include. 플랫폼 include 는 나머지 뒤의 `#if SW_PLATFORM_…` 사슬 **하나**에 둔다.
- **Layers**: include 순환을 만들지 않는다(파일 단위, `layers` 강제). Engine · GameFramework · Foundation · Editor 는 폴더 층도 있어 낮은 층이 위 층을 include 하지 않는다. Core 는 폴더 층으로 막지 않는다 — `CoreLayers.toml` 은 CMake 의 층별 pch 를 가를 뿐이다(사용자 결정 2026-12-31). 걸리면 표가 아니라 의존을 고치고, 위로 닿아야 하면 인터페이스나 함수 포인터로. `Log` 아래는 `SW_LOW_LEVEL_*` 로 보고한다.
- 키트 · 에디터 확장 · 게임은 매니페스트 `_listDependency` 폐포로만 다른 모듈을 본다. 키트 의존은 `*.module.json` 에만. 게임은 키트 공유 모듈(`Game_<키트>`)을 적지 않아도 모두 본다([FolderLayout](FolderLayout.md) 4 절의 매니페스트 줄).
- **전용 서버**는 `Engine/Rendering/Renderer` · `UI` · `Audio` 와 `Client/` 폴더를 보지 않는다. 공용 코드는 인터페이스(`IEngineRenderer` · `ISoundPlayer` · `IGameClientSubsystem` …)로 클라이언트 일에 닿는다. 클라이언트는 `Server/` 폴더를 짓지 않고, 프로세스 안 서버는 `IOnlineLocalServerFactory` 로 띄운다.
- **게임 코드**는 `RHIEnums.h` 말고 `Engine/Rendering/Graphics/RHI` · `Shader` 헤더를 보지 않는다. 게임이 보는 GPU 상수는 자기 상수로 두고 `.cpp` 에 `static_assert`.
- 플랫폼 · 컴파일러는 `SW_PLATFORM_*` · `SW_X64` · `SW_ARM64` · `SW_WASM32` · `SW_COMPILER_*` 로만 가른다. `sw::build::kWithClientCode` · `kWithServerCode` 는 `.cpp` 본문에서만 쓰고 리플렉션 · 레이아웃에는 쓰지 않는다. 클라이언트 / 서버 기능은 `Game_<X>` · `Game_Server_<X>` · `Game_Client_<X>`.

### Locks, services, memory

- 잠금은 `sw::mutex` · `sw::spin_lock`(읽는 쪽이 여럿이면 공유 모드 `sw::shared_lock`)과 `sw::scoped_lock`(여럿이면 `std::lock`) · `sw::unique_lock` · `sw::shared_lock`(`scoped_lock.h`), `std::` 잠금 금지. 조건 변수는 `sw::condition_variable`(`mutex` 만) · `sw::condition_variable_any`(다른 잠금)이고 `wait_for` 시한은 `Duration::toWaitChrono()` 로 넘긴다. 구성 스위치 `SW_ENABLE_STL_MUTEX` 는 `mutex` · `unique_lock` · 두 조건 변수를 std 별칭으로 바꾼다(그래서 `mutex` 에 std 에 없는 멤버를 더하지 않는다. 잠금 진단 창구는 `LockDiagnostics`). 원자 값은 층과 상관없이 `sw::atomic`(`Core/Base/atomic.h`)이고 `std::atomic` 칸은 쓰지 않는다(`cpp-style` 규칙 23, 형질 조회 · 펜스는 std). 계약은 `SW_GUARDED_BY` · `SW_REQUIRES_LOCK` · `SW_EXCLUDES_LOCK`, "이 스레드 전용" 은 `ThreadRole`. 이름이 `Locked` 로 끝나는 함수는 선언에 `SW_REQUIRES_LOCK`(읽기만 하면 `SW_REQUIRES_SHARED_LOCK`)을 붙인다(붙여야 clang `-Wthread-safety` 가 잠그지 않은 호출을 경고한다. 이름만으로는 검사되지 않는다). 잠금이 인자의 칸이면 `SW_REQUIRES_LOCK( connection._mutex )`, 접근자로 내주면 접근자에 `SW_RETURNS_LOCK( _mutex )`, 잠금 안에서 불리는 람다는 인자의 잠금을 적는다(`[]( T& x ) SW_REQUIRES_LOCK( x.getMutex() )`). 계약은 정의가 아니라 선언에 붙인다(정의에만 붙이면 본문만 분석되고 호출 자리는 검사되지 않는다). 선언에서 잠금의 이름을 댈 수 없으면(잠금이 `.cpp` 에 정의한 형식의 칸이다 · 여러 객체가 잠금 하나를 나눠 쓴다) `Locked` 함수를 잠금 주인의 멤버로 옮긴다(`StreamMessageEndpoint::Connection` · `LoopbackNetworkState`). 잎 잠금을 쥔 채 로그를 남기거나 바깥을 부르지 않는다. 둘 다 약 2 us 돌고 futex 로 잠들어 오래 쥐어도 기다리는 쪽이 코어를 쓰지 않는다. 검사 구성은 둘 다(독점 · 공유) 쥔 채 로그 · 남의 풀기를 잡는다. 독점만 쓰면 `mutex` 가 기본이고, 공유 모드가 없는 `spin_lock` 은 다른 잠금을 잡지 않는 짧은 잎 구간에만 쓴다(사용자 결정 2026-12-30). 새 락프리 구조를 만들지 않고, 고정 용량 큐를 무한 목록 대신 쓰지 않는다.
- 서비스는 범위마다 정적 창구 `engine::EngineScopeUtil` · `GameInstanceSubsystem` · `editor::EditorSubsystem` 의 `getSubsystem<T>()` / `findSubsystem<T>()`. 이름 붙은 접근자 · `getInstance()` 금지(뒤의 것은 린트 `conventions` 강제). `EditorSubsystem` 의 둘은 에디터 스레드에서만 부르고, 워커가 읽는 호스트 서비스는 `ISubsystemLocator::getSubsystemFrom<T>( editor::EditorSubsystem::findHostSubsystems() )` 로 찾는다. 프로세스마다 Engine 하나 · GameInstance 하나.
- 새 엔진 서비스는 형식에 `SW_SUBSYSTEM_SLOT( T, 필수, 보임 )` 을 선언하고 .cpp 에 등록 한 줄 `SW_ENGINE_SUBSYSTEM( T, 단계, 공장 )` 을 둔다(다른 공장이 범위에 거는 값 · 안의 객체 · 창구만 `SW_ENGINE_SUBSYSTEM_SLOT( T )`). 보임(`SubsystemVisibility`) · 서는 호스트(`kSubsystemHost`)는 형식이 말하고, 공장이 받은 서브시스템(`scope.get<T>()`)이 만드는 순서와 수명 의존이다 — 같은 의존을 `getSubsystemDependencies` 에 또 적지 않는다. 동적 모듈은 `SW_MODULE_SUBSYSTEM`(게임의 클라이언트 전용 · 개발 전용 부분은 `GameInstance` 범위에 `IGameClientSubsystem` · `IGameDevSubsystem` 으로), 에디터는 `SW_EDITOR_SUBSYSTEM( T )`(인자가 있어야 만들어지면 둘째 인자에 공장) 한 줄이고 순서 번호 · 중앙 목록은 없다. 테스트는 스코프(`game::ScopedGameScope`)로 주입.
- 메모리 태그는 함수 인자로 넘기지 않는다(사용자 지적, 언리얼 `LLM_SCOPE` 와 같다). 일을 하는 함수가 몸통에서 `ScopedMemoryTag{ kSubsystemMemoryTag }` 로 열고, 프레임 루프의 단계는 `FrameStep` 표에 `of<MemoryTag::…>` 줄로만 더한다(강제: 컴파일). 주 스레드의 바탕 태그는 `HostLaunch` 가 걸어 호스트 함수에는 열지 않는다. 태그 없는 몫(`Unknown`)의 비율 상한은 `LoadBudgets.json` 의 `_maxUnknownMemoryRatio` 다.
- 여럿이 같이 쓰는 캐시 · 풀은 제 태그로 센다(처음 놓친 호출자의 태그로 세지 않는다). 틀이 태그를 받아 스스로 구간을 연다(강제: 컴파일 — 태그 없이는 지을 수 없다): 정책 칸 `kMemoryTag`(`AssetCache<정책>` · `ComponentDataPool` 페이지), 생성자 인자(`PoolAllocator` · `WeakInternTable` · `AssetLoadTable`), 로드 작업(`AssetLoadOperation`). 틀을 쓰지 않는 캐시는 형식에 `kMemoryTag` 를 두고 넣는 함수 몸통에서 연다. RHI 장치 안쪽 표는 `IRHIDevice` 의 입구가 연다(`ScopedRHIDeviceMemoryTag` — 생성은 열쇠 `RHIResourceCreateKey`, 등록 · 해제는 `requireRegistryMutable` 의 반환값, 그 밖에 표가 남는 입구는 몸통의 지역 값). 백엔드(`…Native`)에는 구간을 적지 않는다.
- 온라인 프로토콜은 `OnlineProtocolService` 위에. 배치 생성은 `sw_placement_new`, 힙 할당은 주인 형식을 거친다.
- **빌리면 포인터, 들면 핸들**: 소유하지 않은 `GameObject*` / `Component*` 는 현재 호출 안에서만 유효하다. 오래 들려면 `GameObjectHandle` / `ComponentHandle`. 저장 상태는 다른 객체를 이름이 아니라 id 로 가리킨다.

## 개발 기능의 자리

- 개발 기능(개발 명령 · 감시 값 · 디버그 HUD · 검증 · 캡처 · 핫 리로드)은 배포에 들지 않는 Dev DLL 에 두고 런타임에 붙인다(목표 층은 [FolderLayout](FolderLayout.md) "층 격자"). 런타임(Core · Foundation · Engine · Game)은 확장점(`Subscription::Target` · 등록 목록 · 서브시스템 바꿔 걸기)만 내고 Dev 를 모른다. Dev 기반 DLL(DevTools — 등록부 · 모듈 리로드 · 파일 감시)은 리로드하지 않고 Dev 기능 DLL(매니페스트 종류 DevFeature — GameFrameworkDev · `DevFeature_*`)은 핫 리로드한다. Dev 기능 DLL 은 형식을 내보내지 않고 다른 모듈이 링크 · 의존하지 않는다(리로드가 그 모듈까지 내린다). 남이 부르는 개발 코드는 DevTools 의 `Interface/` 에 두거나 런타임 창구에 정적 등록한다(`IScheduleDebugText`). Web 은 정적 링크다. 매크로로 남기는 자리는 "Build configuration switches" 표 하나다.
- 개발 도구만 쓰는 감시 값과 개발 명령은 런타임 형식이 아니라 Dev 쪽 짝 클래스(`DevEntryExtension`, 언리얼 `UCheatManagerExtension`)에 적는다(사용자 결정 2026-12-30). 게임 · 서버도 부르는 함수는 런타임 형식의 `FUNCTION( Watch = "…" )` · `FUNCTION( DevCommand = "…" )` 그대로 둔다. 실행 중 그 자리에서 일해야 하는 개발 기능은, 프레임에 패스 · 서브시스템 단위로만 불리면 런타임의 구조체 하나(`DevCallTable`)에 기존 `Subscription::Target<T, Subscription::Capacity::Single>` 를 한 줄씩 두고 Dev 가 구현을 건다(`DevCallRegistration<&DevCallTable::_…>::AutoRegister`). 부르는 곳은 `SW_DEV_CALL( 자리, 함수( 인자 ) )` 다 — 배포에서는 문장이 사라지고, 등록이 없으면 인자도 계산하지 않는다(널 검사는 매크로에만). `SW_DEV_CALL` 은 반환값을 받지 않는다. Dev 가 런타임 동작을 바꿔야 하면 런타임이 기본값을 넣은 지역 변수를 out 인자로 넘긴다(앞뒤를 견주면 시작 · 끝 두 번 부르고 앞 값은 Dev 가 든다). 불변식 검사의 등록은 `#if defined( SW_DO_CHECKS )` 안에 둔다(벤치 구성에서 검사가 되살아나지 않는다). 객체에는 멤버를 늘리지 않는다(사용자 결정 2026-12-30). 원소 · 잠금마다 도는 검사는 컴파일에서 빠지는 매크로로 남긴다.
  - 필드 하나를 돌려주는 감시 값은 getter 없이 그 필드에 `PROPERTY( Watch = "…" )`(수 · bool, 저장하지 않는 칸은 `NoSave, ReadOnly` 와 함께). 도구가 private 멤버의 값만 읽으면 `PrivateField`, `PropertyInfo`(메타데이터 · 글 변환)가 필요하면 `TypeInfo::requireCodeProperty` 를 쓴다.
  - 짝 클래스는 대상 형식마다 `Dev/Features/<키트>/<X>DevEntries.cpp` 하나이고(헤더 · 등록 줄 없음) 대상의 헤더를 include 한다. 상태를 바꾸는 개발 명령은 `PrivateField::edit` 를 쓴다. 필드에 단 `PROPERTY( Watch )` 는 런타임 형식에 둔다(짝 객체는 부를 때마다 새로 만든다).
  - 런타임 형식에 남은 항목은 Dev 가 형식 이름으로 찾아 부르고 그 헤더를 include 하지 않는다(`ReflectedDevEntrySubsystem`). 서브시스템은 `kSubsystemName` 이 형식 이름과 같아야 하고(리플렉션 파서가 본다), 반사 호출은 기반을 `void*` 로 넘기므로 기반은 하나다(`SubsystemCollection::add` · `GameObject::addComponent` 가 멈춘다).
  - Dev 파일에 남는 것: 벽시계 감시 값, 호스트 프레임마다 바뀌는 감시 값(`HostFrame`, 반사 감시 값의 원천은 `Simulation` 하나), 여러 단계를 잇는 명령, HUD 그리기.

## Build configuration switches

모든 구성에서 컴파일되는 가장 작은 꼴을 고른다. 유니티 빌드는 Release · Shipping 만 쓰고 Debug 는 파일마다 컴파일한다(include 누락이 Debug 에서 드러난다).

| 차이 | 쓸 것 |
| --- | --- |
| 값뿐(두 갈래가 어디서든 컴파일됨) | `build::kShipping`(또는 `kWithClientCode` · `kWithServerCode` · `kStaticModules`)과 `if` / `if constexpr` |
| 호출당 비용이 가상 호출 하나보다 작아야 하는 핫 경로(단언 · 프로파일 구간 · 계수기 · 경합 검출), 감쌀 경계가 없는 형식 내부 배치 | 그 자리의 `#if defined( SW_SHIPPING )`(또는 `SW_WITH_DYNAMIC_MODULES`). 매크로는 이 두 자리에만 남긴다 |
| 그 밖의 개발 기능(자동화 실행기 · 개발 명령 · 감시 값 · 모듈 리로드 · 에디터) | Dev DLL(에디터는 Editor)에서 런타임 확장점에 스스로 등록하고, 배포 구성은 그 타깃을 짓지 않는다. 실행이 요청했는데 없으면 이유와 함께 시작이 실패한다 |

- **개발 도구만 거는 확장점**은 원소 형식을 `build::PresentInDev<T>` 로 씌운다(`Subscription::Target` · `RegistrationList` · `Delegate` · `MulticastDelegate`, 서브시스템 창구는 `SW_SUBSYSTEM_SLOT_WITH( T, T, build::PresentInDev<SubsystemSlot>, Optional, 보임 )`, 개발 온라인 확장점은 `SW_DECLARE_DEV_ONLINE_EXTENSION`). 배포는 저장이 없고 `get` · `isBound` · 조회가 컴파일 때 빈 값이라 호출처에 조건 갈래를 두지 않는다. 런타임(배포가 짓는 코드)이 거는 확장점에는 씌우지 않는다 — 씌우면 배포에서 오류 없이 걸리지 않는다.
- **배포에서 비는 형식의 멤버**(`DevCounter` · `ThreadRole` · `TaskDebugName` · `build::PresentInDev` 를 씌운 값 · 대리자)는 `SW_DEV_MEMBER( 형식 ) _x;` 로 선언한다. 배포는 static 칸이라 객체 크기에 들지 않는다. 직접 둔 멤버는 배포 컴파일에서 지고, 생성자 초기화 목록 · 멤버 포인터는 쓰지 않는다(초기값은 선언의 `{}`). 배포에서 비는 형식을 새로 만들면 몸통에 `SW_DEV_MEMBER_GUARD( 형식 )` 한 줄을 적는다.
- **플랫폼 사슬**은 `#else` + `#error "Unsupported platform"` 으로 끝낸다(`code-patterns` 강제). 스크립트는 호스트 OS 를 `host_platform.py` 로만 읽는다. 플랫폼 폴더는 CMake 가 고르고 파일 전체를 `#if` 로 가르지 않는다.
- 파일 이름 스위치나 빈 구현 파일(`*Shipping.cpp` · `<Name>Off.cpp`)을 두지 않는다. 새 개발 코드는 Dev DLL 에 둔다. `DevFolders.json` 에 올린 런타임 트리의 `Dev/` 폴더는 Dev DLL 로 옮기기 전까지만 두고 목록에 새로 더하지 않는다(목록 밖 `Dev/` 는 린트 `folder-layout` 이 멈춘다).
- 다른 매크로로 구성을 다시 유도하지 않는다. 별칭 매크로는 없다(컴파일 강제).
- 비싼 진단은 Shipping 이 아닌 모든 빌드에 컴파일하고 시작 때 고른다(`-rhi-validation` · `-rhi-dred` · `-deadlock-detection`). 싼 검사는 `SW_DO_CHECKS`, Debug 전용은 `build::kDebug` + `if constexpr`.
- **테스트 · 개발 훅은 Release 에서 끝난다**(`shipping-check` 강제): 프레임별 수치는 `SW_PROFILE_SCOPE` · `SW_PROFILE_COUNT`, 테스트 전용 개수는 `DevCounter` 다. 측정 · 감시 · 테스트 접근자를 공개 API 로 두지 않는다. 개발 대체물은 `DevOnlineExtension.h` 로 등록하고 개발 설정은 `Config/Dev`.
- 리플렉션 에디터 메타데이터는 개발 전용 `.gen.meta.cpp` 에 둔다(`.cpp` 입력의 `.cpp.gen.inl` 은 `SW_SHIPPING` 에서 이를 뺀다). 레이아웃은 모든 구성에서 같다.

## DLL 내보내기 매크로

| 매크로 | 내보내는 것 | 값을 정하는 곳 |
| --- | --- | --- |
| `SW_API` | `Engine.dll` | `Core/Base/Macros.h` 가 `SW_EXPORTS` · `SW_IMPORTS` 로 고른다 |
| `SW_MODULE_API` | 동적으로 읽는 모든 모듈의 C-ABI 진입점 | `Core/Base/Macros.h` 가 `SW_MODULE_EXPORTS` 로 고른다 |
| `SW_GAME_API` | `GameFramework.dll`(Base, 게임 서비스 연결 함수 `GameInstanceSubsystem::linkGameSubsystems` 포함) | CMake `sw_configure_dll_exports` GAME |
| `SW_KIT_API` | 키트 DLL 클래스(`Game/Framework/Kits`) | CMake `sw_configure_kit_module_compile_internal` |
| `SW_KIT_SERVER_API` / `SW_KIT_CLIENT_API` | `Game_Server_<X>` / `Game_Client_<X>` | 같음 |
| `SW_KIT_BASE_API` / `SW_KIT_BASE_CLIENT_API` | 장르 바탕 키트 `Game_<장르>Base` / `Game_Client_<장르>Base`(같은 장르의 키트가 링크) | 같음 |
| `SW_ONLINE_CORE_SERVER_API` | `Game_Server_OnlineCore`(다른 서버 키트가 링크) | 같음 |
| `SW_EDITOR_API` | `EditorModule.dll` | CMake `sw_configure_dll_exports` EDITOR |
| `SW_GAMEHOST_API` | `GameHost.dll`(배포는 정적) | CMake `sw_configure_dll_exports` GAMEHOST |
| `SW_DEV_TOOLS_API` | `DevTools.dll`(Shipping 에는 짓지 않는다) | CMake `sw_configure_dll_exports` DEV_TOOLS |

- 라이브러리 매크로의 값은 CMake 만 준다(언리얼 `<MODULE>_API`). 매크로만 담는 헤더는 두지 않고, 매크로를 쓰는 헤더는 원시 값이 든 `Core/Base/Macros.h` 를 include 한다. 링크하지 않은 타깃은 매크로가 없어 그 선언에서 컴파일이 멈추고, 런타임 타깃(엔진 · GameFramework · 키트)의 `Dev/` include 는 린트 `layers`(TargetLayers)가 막는다. 소스를 직접 컴파일해 기본값을 받는 타깃은 두지 않고 그 라이브러리를 링크하거나 그 DLL 의 OBJECT 부분(`sw_configure_dll_exports( … OBJECT … )`)으로 짓는다.
- 배포 호스트가 개발 DLL 함수를 부르는 자리(`createDevToolsModule`)는 `if constexpr ( build::kShipping == false )` 갈래에서만 부른다. 그 DLL 을 링크하지 않는 타깃은 내보내기 속성 없는 선언을 보고(`#if defined( SW_DEV_TOOLS_API )` … `#else`), 버려지는 갈래의 사용이라 정의가 없어도 링크된다.
- 키트 헤더에서 `SW_GAME_API` 를 쓰지 않는다. 키트 TU 의 `SW_GAME_API` 는 가져오기라 클래스가 import 로 잡힌다.
- 같은 종류의 다른 키트가 include 하는 키트 헤더는 제 매크로가 필요하다: 공유 매크로는 include 하는 키트의 TU 에서도 dllexport 로 풀린다.
- 키트 TU 는 내보내기 매크로를 손으로 정의하지 않는다(키트마다 자기 몫 하나를 매니페스트 `_listTarget` 으로 CMake 가 고른다). 순수 인터페이스(순수 가상 · `= default` 만)에는 내보내기 매크로를 붙이지 않는다(`cpp-style` 규칙 30 강제).

## Existing facilities

새로 짜기 전에 이 장치를 쓰고, 없는 기능은 Core · Engine 에 하나 더한다. 목록 밖은 CodeGraph 로 찾는다.

장치가 감싼 원시 함수를 직접 부르면 구조적 결함이다(사용자 결정). 장치를 만들거나 함수를 더할 때는 감싼 원시 함수를 모두(읽기 · 쓰기 · 지우기 짝, 플랫폼마다) 오른쪽 칸과 `cpp-style` 규칙 23 ~ 26(`cpp_statements.py`)에 함께 올린다. 오른쪽 칸에는 대표와 린트가 못 보는 것만 적는다(이름 전부는 `cpp_statements.py` 의 23 · 24).

| 용도 | 쓸 것 | 쓰지 않는 것 |
| --- | --- | --- |
| 로그 · 출력 · 단언 | `SW_LOG_*_ID`(`"Area.Event"`, 한 번만 `*_ONCE_ID`) · `Process::writeStandardOutput` · 로거를 거칠 수 없는 자리는 `internal::LowLevelReportUtil::writeStandardError` · `SW_ASSERT` | `printf` · `stderr` / `stdout` 직접 쓰기 · `assert` |
| 부른 자리(파일 · 줄 · 함수) | `source_location location = source_location::current()` 기본 인자(`Core/Base/source_location.h`). 자리를 넘기는 함수는 이 값을 그대로 넘기고, 모르는 자리는 `line() == 0` 이다 | `std::source_location` · `__FILE__` · `__func__` · `__FUNCTION__` · `__builtin_FILE` 류. `__LINE__` 은 매크로가 이름을 이어 붙일 때만. 지금 함수의 리플렉션 이름은 `SW_CURRENT_FUNCTION_NAME`(`Foundation/Reflection/ReflectionMacros.h`) |
| 시간 · 난수 | `MonotonicClock` · `Stopwatch` · `Deadline` · `WallClock`. 시뮬레이션은 `DeterministicRandom32`(씨앗 `WorldSeed`) · `MathUtil` 삼각함수(float32 판이 결정적 구현), 고유 id 는 `SecureRandom` | `std::chrono` · OS 시계 · `rand` · 전역 난수 · libm 삼각함수 |
| 파일 | `FileUtil`(`[[nodiscard]]`, 쓰기 허가는 `FileWritePolicy::validateWriteAllowed`) · `AsyncFileIOSubsystem`. 디스크 I/O 는 `const AbsolutePath&`([AssetLoading](AssetLoading.md) "경로 · 에셋 신원") | 문자열 경로 오버로드(private) |
| 환경 · 프로세스 · 라이브러리 | `Process::tryReadEnvironment` · `Process::trySetEnvironment` · `Process::tryUnsetEnvironment` · `Process::execute` · `DynamicLibrary::loadAt` · `DynamicLibraryView::findSymbol` · `DynamicLibrary::findLibraryBaseContaining`(Scripts 는 `common/run_process.py`) | `getenv` · `system` · `dlopen` 류 · Python `subprocess`(`code-patterns`) |
| 글 | `string_view` · `StringUtil` · `HexUtil` · `Base64Util` · `hashed_string`(`split` · `forEachToken` · `forEachLine`) | `std::string_view` · `atoi` · `sscanf` 류 · 손으로 쪼개는 루프 |
| 수학 · 정렬 · 찾기 | `MathUtil` · `VectorUtil`(`sort` · `sortRange` · `findIf` · `allOf` · `removeIf`) · `ContainerUtil`(`containsIf` · `countIf`). 일부 구간만 돌거나 반복자가 필요하면 표준 알고리즘 | `MathUtil` 에 있는 `std::` 함수 · `std::sort` · 목록 전체를 도는 `std::` 알고리즘 |
| 바이너리 | `ByteReader` · `Archive` · `BitReader`(값을 돌려주고, 함수 밖 대상은 실패 검사 뒤에만 옮긴다) | 출력 인자 · 손 커서 · `.resize( countFromFile )` |
| 콜백 · 이벤트 · 일 · 스레드 | `Delegate` · `MulticastDelegate` · `EventDispatcherSubsystem` · `TaskSubsystem` · `sw::thread`(id 는 `thread::id`) · `ThreadUtil`(`getCurrentThreadID` · `yield`) · 재우기 `MonotonicClock::sleep` · `sw::condition_variable`(`unique_lock` · `Duration`) | `std::function` · `std::thread` · `std::async` 류 |
| 컨테이너 · 핸들 · 메모리 | `Core/Container/`(`pair` 포함) · `unique_ptr` · `shared_ptr` · `weak_ptr` · 바이트는 `Memory::copy` · `move` · `set` · `compare` · `SlotHandleTable` · `GameObjectHandle` · `IdentityToken::make` · `MemoryBlock` · `LinearAllocator` · `PoolAllocator`. 여러 스레드가 동시에 만지는 고정 버퍼는 C 배열(`Core/Container/array.h`) | `std::` 컨테이너 · `std::pair` · `std::` 스마트 포인터 · `memcpy` · `malloc` 류 · 맨 `new` |
| 진단 · 설정 · 입력 · GPU | 프레임별 `SW_PROFILE_*`, 누적 `DevCounter`(런타임 클래스에 카운터 필드 + getter 금지) · 설정 파일 읽기 `ConfigReader` · `SW_GLOBAL_VARIABLE` · `LocalizationSubsystem` · `InputSubsystem` 액션 · `SW_GPU_PRINT_TEXT` · `SW_GPU_ASSERT` · `ScopedGPUPass` · `dispatchThreads` · `RHIMeshVertexStreams` · `VertexInput` | |

린트 예외는 `lint_rule.py` 의 `ExceptionTable` · `Baseline`, 스크립트의 App 인자는 `app_run.py` 에 둔다.

### 들이지 않는 것

범용 스크립팅 VM(대신 [Gameplay](Gameplay.md) "게임 기능 · 미니게임"), 네이티브 모드 DLL, 원격 명령 서버, 엔진 안 MCP, 런타임 아틀라스, GC, 별도 테스트 프레임워크, taskflow · magic_enum · FidelityFX SDK, 파이버 잡, 범용 할당기 자체 구현, 전면 ECS · Replication Graph, 컴포넌트 청크 풀, 모션 매칭, 롤백 넷코드, sccache · C++20 모듈 · 분산 빌드, 테스트 자동 재시도, 함수 핫 패치, xxh3(느리면 CRC32C), 해시 표의 Swiss table 교체(넣은 순서 순회 · swap-and-pop 계약). 다시 열려면 조건이 바뀌었는지 먼저 본다.

## Reflection

- 캐시 · 등록 · 언로드를 바꾸면 무효화 순서와 모듈 재등록 테스트를 함께 쓴다.
- 내장 형식은 `ReflectBuiltins.xxx` 한 곳에. 손 처리기는 Layout 이 none 인 State 형식만.
- 칸을 드러내지 않고 값 하나로 싣는 형식은 `REFLECT( Value )` 로 등록하고 `toText` · `assign` · `toString` 을 낸다(상태 칸에 둘 형식은 `hashState` 도, `ReflectValueOps.h`). 보통의 `REFLECT` 로 올리면 칸 0 개인 구조체라 저장이 비고 상태 해시에서 빠진다. PROPERTY 칸 · 기반 · `Version` 은 함께 쓰지 못한다(파서 오류).
- 세이브에서 핸들을 빼지 않는다. 집합 · 맵은 RuntimeState 로 쓰지 않는다. private · protected 중첩 구조체 · 클래스는 바깥 형식이 `REFLECT` 일 때만 반사한다(컴포넌트는 public 만, 바깥이 `REFLECT( DevReflect )` 면 배포에 friend 가 없어 반사하지 않는다).
- 리플렉션의 새 뜻은 새 매크로가 아니라 지정자로 한다. 매크로는 `REFLECT` · `ENUM` · `ENUMERATOR` · `PROPERTY` · `FUNCTION` · `REFLECT_BODY` 이고, 옵션은 괄호 안에 적는다(`REFLECT_BODY( DevReflect )` · `REFLECT_BODY( Override )` · `PROPERTY( Interface = I )`). 선언 앞 어노테이션(`REFLECT` · `PROPERTY` · `FUNCTION` · `ENUM`)은 제 줄에 두고 선언은 다음 줄이다(강제: `.clang-format` 의 `StatementMacros`. `[[nodiscard]]` 는 `FUNCTION` 앞 같은 줄).
- 값 멤버의 표지는 `PROPERTY( … )` 하나다. 새 뜻은 새 표지 매크로가 아니라 `PROPERTY` 의 키(`PredefinedAnnotationField.xxx`)로 더한다(파서가 표 하나를 읽어 키 오타 · 겹침을 한 곳에서 막는다). 컴포넌트와 상태 칸(`RuntimeState` · `SaveGame`)을 가진 형식의 값 멤버는 모두 `PROPERTY` 를 적는다(없으면 생성 오류).
- **`NoSave` · `CustomSave` 하나뿐인 `PROPERTY`** 는 배포 구성에 리플렉션 칸이 없는 상태 선언이다(반사 표에 없는 형식 · 여러 비트 필드에도 적는다). 개발 구성에만 칸(`TypeInfo::_listDevProperty`)이 생겨 테스트 · 개발 코드가 `requireCodeProperty` 로 읽는다(읽고 쓰는 법은 [Testing](Testing.md), 사용자 결정).
  - 평범한 값(bool · 수 · `ENUM()` 열거 · 글 · 그 `vector`, 1 비트 비트 필드)은 값 칸이다. 그 밖(포인터 · `unique_ptr` · `DevCounter` · 원자 · 반사 안 된 구조체 · 맵)은 이름 · 형식 글 · 자리만 든 칸이라 `getValuePointer<T>` 로만 읽는다(형식 검사가 없으니 `T` 는 선언 형식 그대로).
  - 참조 · `const` · C 배열 · 2 비트 이상 비트 필드 · 기반 멤버 이름은 칸이 없다. 개발 칸은 병합 목록(`getProperties`)에 들지 않아 직렬화 · 되돌리기는 배포와 같고, 값은 `object.dump` 와 인스펙터의 읽기 전용 "Dev State" 에만 보인다(`DevStateText`).
  - 컴포넌트도 상태 칸 형식도 아닌 반사 형식에서는 칸이 되는 멤버의 `NoSave` 하나만 받는다(칸이 될 수 없는 멤버의 `NoSave` 하나 · `CustomSave` 하나는 파서 오류).
  - 배포 분기는 생성 코드에만 있고 런타임은 빈 목록을 든다(`dev-macros`).
  - 배포 구성에도 칸이 필요한 `NoSave` 값만 쓰임을 적은 키(`ReadOnly` · `Watch` · `Interp` · `Inspector`)를 함께 적고, 테스트 · 개발 코드만 읽는 값은 `NoSave` 하나로 둔다. `CustomSave` 는 다른 키와 함께 적지 못한다(파서 오류).
- 저장 키 · 상태 바이트를 바꾸지 않고 칸을 안쪽 형식으로 모을 때는 같은 형식 안에 선언한 `REFLECT()` 구조체 멤버에 `PROPERTY( Flatten )` 하나만 적는다. 안쪽 칸이 같은 이름으로 바깥 칸 목록의 그 자리에 선다. 상태 칸의 순서는 배치 해시에 들므로 흩어져 있던 칸은 `FlattenAfter = "_칸"` 으로 옛 자리를 지킨다. 안쪽 구조체는 컴포넌트가 아니라 `Watch` 를 달지 못한다 — 짝 클래스의 `FUNCTION( Watch )` 로 둔다.
- 반사 안 된 형식(서브시스템 · 도우미 · 패널)의 비공개 칸은 `REFLECT( DevReflect )` 와 공개 구역 첫 줄 `REFLECT_BODY( DevReflect );` 를 달아 읽는다(등록기 · 형식 정보 · friend 가 모두 배포에 없다). `REFLECT_BODY()` 는 배포 등록이 생기니 쓰지 않는다. 컴포넌트에는 쓸 수 없다(사용자 결정). 개발 구성의 런타임도 이 형식을 모른다: `StaticType()` · `swReflectSelf()` 가 없고 `findType` · `forEachType` · 칸 형식 풀이가 답하지 않는다(`TypeDescFlag::DevReflect`) — 달아도 저장 · 데이터 형식이 배포와 갈리지 않는다. 이 형식은 선언 없는 멤버도 개발 구성 칸이 되니 멤버마다 `PROPERTY( NoSave )` 를 적지 않는다. 테스트만 `swDevStaticType()` 으로 닿는다(`test::ReflectedFieldRead` · `test::ReflectedMethod`). 개발 도구 · 에디터만 읽는 멤버에는 표지를 달지 않고 `PrivateField` 상수로 읽는다(이름이 어긋나면 컴파일 오류이고 값 형식은 선언에서 받는다. 주소가 없는 비트 필드만 표지를 달고 이름으로 읽는다). 저장 · 데이터에 실을 형식은 `REFLECT()` 다.
- 운영 코드도 부르는 비공개 · 보호 함수를 테스트가 직접 불러야 하면 `FUNCTION( TestCallable )` 하나만 단다(정적 · 가상 · 인자가 반사 안 된 형식이어도 된다. 테스트만 부르는 함수는 "설계" 대로 지운다). 개발 구성에서 `TypeInfo::requireDevMethod` 로 이름 · 서명으로 부른다(테스트는 `test::ReflectedMethod<R( P... )>`, 서명이 다르면 치명 오류). 콘솔 · 이벤트 · RPC 함수 표에 들지 않고 배포에는 표가 없다. 오버로드는 파서 오류.
- 파생 형식의 칸은 기반 형식의 칸과 이름이 같으면 안 된다(등록 오류 `Reflection.PropertyHidesBase`). 상속 목록에서 파생이 기반을 가려 기반 값이 저장되지 않고 파일의 값이 파생 칸으로 읽힌다. 컴포넌트에서 `_bActive` · `_tickInterval` 같은 기반 이름을 다시 쓰지 않는다.
- 두 칸의 속성 이름(`_` · 불리언 `b` 를 뗀 것: `_glide` 와 `_bGlide`)도 같으면 안 된다. 속성으로 읽는 문서(`XMLFields`)에서 한 속성이 두 칸에 걸린다. 한 형식 안은 파서가, 기반 칸과는 등록(`Reflection.PropertySharesDataName`)이 막는다. 불리언 칸은 상태를 말하는 이름(`_bHoldingFlashlight`)을 쓴다.
- `PROPERTY( NoSave )` 는 다음 틱이 다시 쓰기 전에 읽지 않는 값(캐시 · 이번 프레임 그릇 · 핸들)이거나 지운 뒤 상태에서 다시 세우는 곳(`onViewsDespawned` · 읽기 본문)이 있는 값에만. 규칙이 틱 뒤에 적고 다음 틱이 읽는 값(보기 · 걸음 · 번호표)은 되감기 복원 때 복원 전 값이 남아 재생이 갈리므로 싣는다. 값 코덱이 있는 형식(`Countdown` · `FixedTimestep` · `DeterministicRandom32` · `IDAllocator` 등)과 반사 구조체 목록은 `PROPERTY( RuntimeState )` 로 `io.reflected` 가 싣는다. 반사로 실을 수 있으면 RuntimeState 가 먼저다.
- `PROPERTY( CustomSave )` 는 주인의 손 직렬화(`serializeState` · `serializeGameState`)가 싣겠다는 선언이다(사용자 결정). 칸이 없으니 그 값이 실리는지는 손 본문을 쓴 사람이 책임진다. 값의 형식(컨테이너 · `optional` · `unique_ptr` 면 담은 형식)은 `REFLECT( DevReflect )` 를, 열거는 `ENUM()` 을 달아 개발 화면이 읽게 한다(강제: 파서 오류 `CustomSaveTypeNotReflected`. 표지를 쓸 수 없는 Core 형식은 `ParserConfig.json` 의 `dev_state_exempt_paths` 로 뺀다). 반사로 못 싣는 값에만 쓴다: 정의 포인터 ↔ id, 주인이 다시 초기화한 뒤 읽는 칸(`initialize…` · `valueInitialized` 가 지우는 지갑 · 깃발), 격자 크기 맞춤(`GridTopologyIO`), 월드 원점 변환, 사본에 받아 검사한 뒤 옮기는 컴포넌트, 열기 전에 받은 바이트(`DeferredStateRestore`), `resetRuntimeState` 가 되돌리면 안 되는 칸, 뒤 바이트의 유무를 가르는 깃발. 칸 하나를 RuntimeState 로 옮기면 손 본문에서 그 줄을 지운다(두 길이 같은 값을 실으면 읽는 순서에 따라 덮인다). 손 직렬화는 "코덱" 이라 이르지 않는다(그 말은 값 형식 코덱 `StateIO::findStateValue` 만 가리킨다).
- FUNCTION: 주인 밖을 바꾸는 함수는 대상을 인자(핸들)로 드러내 편집 명령을 탄다. `callWithText` · `registerEventFunction` 배선은 허용 목록 · 수명 · 핫 리로드 검증과 함께만.
- 복제: `Quantize` 키 · 양자화 형식을 두지 않는다. 넷 메시지 본문은 `REFLECT` 구조체 하나(`NetMessageBodyDesc`)로 선언하고 `BitWriter` 로 손으로 쓰지 않는다(판이 스키마 해시라 배치를 바꾸면 저절로 갈린다). 개수 · 글 · 바이트 칸은 `MaxCount` 가 없으면 등록되지 않고, 테스트는 `test::NetBodyTestUtil` 로 왕복 · 잘림 · 남는 바이트 · 상한 초과를 본다. 예외: 매 틱 보내는 입력 의도 코덱(`ReplicationIntentCodec`)은 손 `BitWriter` 와 양자화를 쓴다.
- 열거자 이름과 철자가 다른 고정 글(와이어 · 데이터 · 표준 철자)은 손 이름 표 대신 `ENUMERATOR( Text = "…" )` 에 적고 `getEnumText` · `tryParseEnumText` 로 읽는다(배포에도 실린다, 쓰지 못하는 자리는 [CommonStructures](CommonStructures.md) "기본 · 컨테이너 · 수학").
- 열거자마다 드는 값(깃발 · 수 · 구조체)은 손 표 대신 `ENUM( Data = "형식" )` 과 `ENUMERATOR( Data = { … } )` 에 C++ 초기값 그대로 적고 `EnumNameCache::getEnumData<형식>` 으로 읽는다(배포에도 실린다, 조건과 쓰지 못하는 자리는 같은 절).
- 열거값의 보일 글 · 툴팁 · 색 · 단위는 switch 로 고르지 않고 `ENUMERATOR( DisplayName · Tooltip · Color · Unit )` 에 적는다. 글은 `LocalizedText::findEnum` · `makeEnumKey`(키 `Enum.<열거형>.<열거자>`), 색은 `EditorThemeUtil::findEnumColor`, 단위는 `EnumNameCache::getEnumeratorEditorMetadata`. 한 열거자라도 DisplayName 을 적었으면 숨기지 않은 열거자 모두(`App --gather-text` 오류).
- 반사 몸통은 Foundation 층에 두고, Foundation 과 그 위 모든 층(Engine · Game · Editor · Dev · Host)의 열거형은 `ENUM()` · `getEnumName` 을 쓴다. 클래스 안(private · protected 포함) 열거에도 붙인다: 등록 이름과 형식 글이 `바깥::Type` 라 잎 이름이 겹쳐도 되고, 생성 코드가 friend 없이 받으므로 `ENUM` 때문에 public 으로 옮기거나 `REFLECT` 를 달지 않는다(클래스 템플릿 안은 파서 오류, 사용자 결정).
  - 붙이지 않는 것: 파일 전체를 플랫폼 `#if` 로 가른 파일의 열거(파서가 `#if` 안 매크로를 거절한다), 이름 붙은 값 집합이 아닌 불투명 id(`NavPolyRef` · `DebrisOwnerID`), `Foundation/Reflection` 몸통 헤더의 열거.
  - Core 는 생성기(ReflectionParser)가 링크하므로 반사를 쓰지 않는다. 생성기와 반사 몸통이 함께 지키는 스키마 값(열거 · 상수 · 이름 규칙)은 `Core/ReflectionSchema` 의 헤더 전용 값으로 두고, 생성기는 Foundation 헤더를 include 하지 않는다(가드 `reflectionparser`). Core 열거의 로그 · 진단 이름은 `default:` 없는 손 switch(`-Werror=switch`). magic_enum 은 들이지 않는다.
- 손으로 두는 이름 표(허용 목록): `DialogBackend`, `TextChoiceType`, `RichTextParser::TagType`, `WaterBodyComponent::MaterialNames` · `FoliageComponent::ViewMaterialNames`.

## Parallel and async

일의 모양(N 에 비례하는 독립 · 사슬 · N²)으로 고르고 오늘의 개수로 고르지 않는다. API 는 `TaskSubsystem.h` · `EngineThreadAccess.h`(`EngineThreadAccess::parallelFor`). `EngineThreadAccess.h` 는 엔진 · 호스트 · DevTools · 도구만 읽고 게임 · 키트 · 에디터 · 개발 기능은 `TaskSubsystem::parallelFor` 에 자기 범위 창구로 찾은 `TaskSubsystem` 을 넘긴다(`EngineSubsystems.h` 의 `#error`, 린트 `layers` 강제). 새 스레드 풀 금지. 병렬로 돌 수 있는 것은 바꿀 수 있는 자리를 공유하지 않는다.

| 일 | 도구 |
| --- | --- |
| 한 단계의 독립 항목 N 개 | `EngineThreadAccess::parallelFor( count, ParallelSchedule::byCost(), body )`(항목 비용을 알면 `serialBelow( n )`). 본문은 `out[index]` 에만 쓰고 공유 쓰기는 끝난 뒤 목록 순서로 |
| 항목마다 출력 슬롯 하나 이상 | `EngineThreadAccess::parallelFor( span<T>( list ), schedule, body )` · `EngineThreadAccess::parallelFor( count, schedule, body, span<T0>, … )`. 출력 컨테이너를 캡처하지 않는다 |
| 합 · 최소 · 최대 · 개수 | `TaskSubsystem::parallelReduce`(작업자 수가 달라도 같은 비트, atomic 아님) |
| 골라 모으기(항목마다 0 개 이상, 뒤에 차례로 처리) | `TaskSubsystem::parallelCollect`(번호 순서로 이어 붙인다) |
| 정렬(비교가 동점을 남기지 않는다) | `TaskSubsystem::parallelSort`(구간을 나눠 정렬하고 병합한다. 직렬 정렬과 같은 순서) |
| 프레임을 넘는 일(파일 읽기 · 굽기 · 디코드 · 해시) | `TaskSubsystem::launchBackground( ownerTaskGroup, name, body )`, 주인이 `waitTaskGroup`(`joinTaskGroup` · `waitAll` 금지). Low 줄이라 프레임의 태스크가 그 뒤에 서지 않는다(게임 · 렌더 스레드의 태스크 그룹 대기는 제 그룹의 일만 대신 돈다). 에셋 결과는 `AssetManager::LoadJobGroup::launchLoadJob`(결정적 실행은 그 자리에서 끝낸다) |
| 병렬 · 비동기 구간에서 워커가 논다 | 재서(워커별 바쁜 시간) 노는 구간에 겹칠 수 있는 일을 앞당겨 넣거나 직렬 구간을 나눈다(사용자 결정 2026-12-31) |
| 정해진 시점까지만 끝나면 되는 일(그사이 다른 일이 있다) | 태스크 그룹에 넣은 태스크로 일찍 내고 결과를 쓰는 곳 바로 앞에서 `waitTaskGroup`(`parallelFor` 는 부른 자리에서 기다려 겹치지 않는다). 태스크 그룹 핸들은 결과를 가진 형식이 쥐고 읽는 접근자가 합류한다(호출처가 순서를 기억하지 않는다). 지금 게임의 개수로 "작다" 하지 않고 N 에 비례하면 대상이다(사용자 결정) |
| B 가 A 를 필요로 함 | `TaskHandle::runAfter` / `runBefore`. `isCompleted` 를 폴링하지 않고, 결과가 필요한 자리는 단계를 기다린다(`take` + sleep 금지) |
| N ms 마다 | 프레임 루프가 간격이 지났고 앞 일이 끝났을 때 일 하나를 낸다 |
| OS 를 기다림(소켓 · 파일 I/O · 자식 프로세스 · 렌더 스레드 …) | 제 스레드(`sw::thread` / `DedicatedWorker<T>`)에 `ThreadCreationKey` 로 주인을 적는다(`code-patterns` 강제) |

- **성능 선택은 상용 엔진이 하는 대로 정한다**(사용자 결정 2026-12-31): 언리얼 · 유니티가 결과를 늦게 보여 주는 일(식생 · 지형 · 복셀 짓기 등)은 한 프레임 이상 늦어져도 승인 없이 비동기로 한다. 결정적 실행은 낸 자리에서 끝낸다.
- **작업자는 읽고 주인이 쓴다**: 다른 쪽이 읽는 컨테이너를 키우지 않고, 기다리는 호출자가 쥘 수 있는 잠금을 두지 않고, 더러운 트랜스폼을 만들지 않는다. 병렬 본문마다 읽는 것 · 제 슬롯 하나 · 공유 쓰기 위치를 주석으로 적는다.
- 임포터는 `const` 에 상태가 없다. 쿠킹 · 임포트는 직렬이든 병렬이든 같은 바이트를 낸다(제 슬롯, 고정 순서 병합).
- **가변 정적 금지**(`code-patterns` 강제): 상태는 주인에 두고, 지연 초기화는 함수 지역 `static const`.
- 잡 방식 인터페이스는 읽기 · 쓰기를 순수 가상으로 선언한다(`getPoseAccess`).
- sleep 은 실제 시간이 필요할 때만. 측정 전에는 결함으로 세지 않는다: 헤더 전파 · 시작 시간 비중 · 배열 복사 · 프레임 경로 intern.

## Thread and GPU resource ownership

객체마다 소유 스레드가 하나다. 변경은 소유 지도로 검토한다.

- **GPU 자원**은 렌더 쪽에 만들기 길 하나 · 파괴 길 하나. 만든 뒤 바뀌면 렌더 프록시, 안 바뀌면 한 번 만들기, 스트리밍이면 atomic 핸들 게시. 만드는 쪽이 둘이면 잠금으로 덮지 않는다.
- 다른 스레드의 렌더 일은 `RenderThread::executeAndWait` 를 거치고, 렌더 쪽 객체는 `RenderThread::attach` 에서 한 번 넘긴다.
- 로드 작업자는 생성 · 역직렬화만 하고, 컴포넌트 훅은 묶음 끝에 게임 스레드에서 돈다.
- 오프스크린 씬 렌더러는 씬마다 수명 동안 하나, PSO 캐시만 공유한다.
- **프레임 패킷은 전체 상태를 싣고 한 번짜리 차분은 `RenderFramePacket::_deltas` 에 둔다**(빌드 크기 검사 강제).
- 작업자 결과는 잠금 아래 슬롯 + 세대(`SW_GUARDED_BY`)로 받는다. 작업자는 바이트를 만들고 객체는 게임 스레드가 소유한다.
- 씬 레지스트리: 쓰기는 잠금을 잡고, 읽기 창(`ComponentRegistry::View`)은 아무것도 등록되지 않는 동안에만 유효하다.

## 리팩토링 · 성능 판단

- 기본값은 합친다. 따로 둘 근거는 둘뿐: (a) 합치면 성능이 숫자로 떨어진다, (b) 형식이 막던 결함의 검사를 테스트 · static_assert · 로드 검증으로 옮길 수 없다. 차례는 합치기 → 이름 → 최적화(결함 · 계약 → 구조 장치 → 정본과 다른 성능 구조).
- 둘 중 하나를 남길 때는 유지보수가 쉬운 쪽(쓰는 곳이 많고, 도구가 보고, 컴파일 때 잡히는 쪽). 고칠 양(파일 · 호출 수)은 남길 근거가 아니며 기계적이면 스크립트 · `rename-symbol` 로 한다.
- 계약 차이는 정책 템플릿 인자 · 설정으로 흡수한다. 배포 전 데이터 호환 · "합치면 값이 바뀐다" 는 근거가 아니다. 차이가 결함이면 열거로 고르게 하지 말고 옳은 쪽 하나로 합친다.
- 형식 하나 · 열거 하나 · 함수 몇 개짜리 헤더는 따로 두지 않고 그것을 쓰는 주인 헤더에 둔다(언리얼 `*Types.h`). 주인은 함께 include 되는 곳이 가장 많은 헤더이고, 쓰는 쪽이 층 규칙(에디터 View 가 못 보는 `InputSubsystem.h`) · 플랫폼 폴더 때문에 볼 수 없으면 볼 수 있는 가장 가까운 헤더다. 주인 헤더에 넣으면 주인 우선(`cpp-style` 규칙 4)이 주인의 정적 멤버로 바꾸라고 하는 정적 함수 묶음은 그다음으로 함께 쓰이는 헤더에 둔다. 짝 `.cpp` 는 그대로 둔다. folder-layout 위반은 파일을 나누지 않고 주 형식 이름으로 바꾸거나 주인 헤더로 합쳐 푼다.
- 꼴을 바꾸는 갈래는 옛 꼴을 형식으로 못 짓게 한다(삭제 · `= delete` · 금지 이름 표).
- 리팩토링은 앞서 잰 성능 값보다 나빠지지 않아야 끝이다. 성능을 떨어뜨리는 변경은 리팩토링이 아니므로 되돌리거나 다시 한다(사용자 지시 2026-12-29).
- 헤더 구현을 `.cpp` 로 내리기만 하는 리팩토링은 하지 않는다. 과분할은 헤더 1 개에 `.cpp` 2 개 이상이면 합쳐 푼다(라이브러리 래퍼 · 플랫폼 종속 제외, 사용자 결정).
- 프레임당 0.1 ms 이상인 구간(CPU · GPU)은 모두 코드를 검토해 줄이거나, 아니면 까닭을 남긴다(사용자 결정). 큰 것부터 보고, 남기거나 되돌리는 판정은 잡음보다 큰 차이로 하되, 지금 장면만이 아니라 개체 수가 늘 때의 이득도 규모를 키워 본다(사용자 결정 2026-12-31).
  - 0.1 ms 미만이라도 직렬로 이어져 합이 넘는 구간은 병렬화하거나 기존 병렬 구간에 합칠 수 있는지 본다(사용자 결정). 구간이 각각 짧아도 모여 프레임 시간을 늘리는 구조면 고친다.
  - 병렬화 · GPU 이전보다 구조가 먼저다: 프레임 비용은 전체 개수가 아니라 바뀐 것 · 보이는 것의 수에 비례해야 하고, 판정은 목표 규모(캐릭터 8000)에서 한다.
  - CPU 계산은 Compute 셰이더로 옮길 수 있는지도 본다. CPU 가 읽는 결과도 이전 값을 들고 몇 프레임 늦게 갈아 끼워도 되면 Readback 으로 옮긴다(지연 프레임 수는 고정, 사용자 결정).
  - 게임 코드 작성 모델(GameObject · 컴포넌트)은 그대로 두고 건너뛰기 · 갱신 주기 · 공유 · 묶음 처리 · 캐시 친화 배치(풀 순서 순회, 뜨거운 값의 종류별 배열 `ComponentDataPool`)를 엔진 안에서 한다. 데이터 지향 전용 작성 모델은 그것으로 목표를 못 맞춘 대량 배경 객체에만 검토한다.
- 성능을 바꾸기 전에 재고 전 · 후를 견주되(조절 값은 합성 벤치), 게임 완성 전의 값은 예산 · 남겨 둘 기준선 · 고칠지의 기준으로 삼지 않는다. 고칠지는 상용 엔진과 견줘 정한다: 틀린 모양 · 규모에 따라 나빠지는 모양이면 고치고, 이미 정본이거나 상용 엔진도 하지 않으면 할 일을 지운다.

## Recurring defect shapes

형식이나 API 를 바꿔 그 모양을 쓸 수 없게 한다.

1. **번호 · 순서 · 경로 · 주소로 만든 신원(세대 없음)**: 세대가 있는 안정 id, 에셋 GUID, `IdentityToken`.
2. **한 사실을 두 곳이 안다**: 주인 하나, 다른 쪽은 읽는다.
3. **실패 · 잘림을 값으로 돌려주지 않는다**: `sw::expected` / `[[nodiscard]]`.
4. **빼먹어도 컴파일되는 플랫폼 훅**: 순수 가상.
5. **버전 올리기가 없는 세이브 · 설정**: `REFLECT( Version = N )` + `FormatUpgradeStep::makeTypePatch`, `StateFormatDesc` 단계, `FormatUpgradeStep::makeAssetXML`(배포부터. 배포 전 판은 [Constants](#constants), `serialization-compat-check` 은 보고만 한다). 런타임 상태는 `StateIO::reflected` 를 거치는 `PROPERTY( RuntimeState )`.
6. **호출 순서 규칙으로 다루는 상태 변화**: 상태를 다음 단계가 읽는 값에 담는다.
