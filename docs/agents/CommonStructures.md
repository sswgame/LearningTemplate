# CommonStructures

같은 일을 하는 형식은 하나만 둔다. 새 형식 · 함수 · 열거를 만들기 전에 이 표에서 그 일을 찾는다. 있으면 정본을 쓰고, 정본이 받지 못하면 정본을 넓힌다(옆에 새로 만들지 않는다). 따로 둘 근거는 CppStyle 의 둘뿐이다: 합치면 성능이 숫자로 떨어짐, 형식이 막던 결함을 옮길 수 없음.

공용 형식(Core · Foundation 의 새 형식, 여러 폴더가 쓸 결과 형식 · 열거 · 도움 함수)은 공용 형식 갈래(작업 종류 `restructure`)만 만든다. 결함 수정 · 기능 작업자(`implement`)는 표에 없는 공용 형식이 필요하면 만들지 않고 자기 폴더 안에서 끝내거나, 필요한 형식을 보고에 적는다. 통합 담당이 그 보고를 모아 공용 형식 갈래를 띄운다.

통합 담당(에이전트 `integrator`)은 갈래를 합칠 때 갈래끼리 따로 들인 같은 일 형식을 정본 하나로 모으고, 옛 이름을 `Config/Rules/Lint/NamingWordsBannedNames.json` 에 올리고, 이 표에 줄을 더한다.

## 표

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 게임 시간 쿨다운 · 지속 · 반복 간격 | `Countdown` | Core/Time/Countdown.h | 맨 `float += dt` · `x -= dt` 손 루프 |
| 실제 시간 간격(입력 · UI) | `RealCountdown` | Core/Time/Countdown.h | `Countdown` 에 실제 시간을 넣기 |
| 초당 분수 비율 → 정수 발생, 거리 · 시간을 단위 길이로 센 걸음 · 주기 | `RateAccumulator`(`add( 거리 / 단위 )` · `takeWhole`) | Core/Time/Countdown.h | 손 누적기 · `while ( x >= 단위 ) x -= 단위` · 몫 세는 도움 함수 |
| 길이를 아는 글 | `fixed_string` + `formatstring` | Core/String/fixed_string.h | 래퍼 함수, 길이를 아는데 `StringBuilder` |
| 길이를 모르는 글 · 정체성 글 | `StringBuilder` | Core/String/StringBuilder.h | 고정 크기 버퍼에 이어 붙이기 |
| 글 나누기 · 잇기 | `StringUtil`(`takeToken` · `forEachToken` · `split` · `trySplitOnce` · `join`) | Core/String/StringUtil.h | 파일마다 손 파서 · 나누기를 감싼 도우미 |
| 글자 종류(영문자 · 숫자 · 허용 문장 부호) | `CharUtil`(`isAlphaNumeric` · `isAnyOf`) | Core/Base/CharUtil.h | `'a' <= ch && ch <= 'z'` 손 비교 |
| 절대 경로 글인가(드라이브 · UNC · `/`) | `AbsolutePath::isStrictAbsolute`, 드라이브 표기는 `PathRules::hasDrivePrefix` | Core/Path/AbsolutePath.h · PathRules.h | `folder[1] == ':'` 손 판정 |
| 비밀 값(비밀번호 · 토큰 · 키) | `SecretText`, 비밀 쓰개 `BitWriter::makeSecret()` | Engine/Serialization/Serializer/SecretText.h | 평문 `string` · 손으로 지우기 |
| 데이터 경로 | `DataPath` | Engine/Serialization/Reference/DataPath.h | 경로 `string` |
| 이름으로 찾는 등록 표 | `NamedEntryRegistry` | Core/Registry/NamedEntryRegistry.h | 파일마다 `map<string, …>` 등록 |
| 조건식의 그냥 이름(호출 아닌 이름) 해석 | `ConditionNameResolver`(`none` · `declared`), 게임 플래그는 `GameFlags::makeNameResolver`(`FlagRegistry::isDeclared`) | Engine/Behavior/ConditionExpr.h · Game/Framework/Runtime/Base/Condition/GameFlags.h | 기본 해석 조건(모든 이름을 `flag` 로 넘김) · 이름 머리글로 종류 가르기 |
| 선언된 이름의 강형 키(태그 `TagID` · 게임 플래그 `FlagName`), 태그 계층 | 바탕 `DeclaredName<TRegistry>`(값은 표만 만든다). 표는 `TagRegistry` · `FlagRegistry`(`find` · 데이터 이름은 `resolve` · 태그만 코드용 `requireNative` · 계층 `TagID::isSubtagOf` · `TagRegistry::getParent`). 데이터 칸은 이 형식으로 두고 직렬화 처리기가 `resolve` 로 푼다(선언 안 된 이름은 로드 오류). 상태 직렬화 칸은 표 철자(`hashed_string`)를 싣는다. 선언은 팩마다 `<팩>/data/tags.xml` · `data/flags.xml`(기동 때 `DeclarationTableSubsystem`, 쿠킹은 `kArrTableFile`, 모드는 `mods/<id>/data/` 를 `ModSession` 이 `declarePack` · `removeNames` 로 올리고 뺀다). 에디터 칸은 표 목록에서 고른다(`DeclaredNamePropertyDrawer`, 목록은 `collectAll`). 테스트는 `Test/Framework/TestTags.h` · `TestFlags.h` | Core/String/Name/DeclaredName.h · TagRegistry.h · Engine/Behavior/FlagRegistry.h | 이름 해시로 키 짓기 · 점 접두로 부모 가르기 · 데이터의 태그 · 플래그 칸을 `hashed_string` 으로 두고 읽기 검사로 대조하기 · 선언 표 경로를 쿠킹 뿌리(`SW_ASSET_COOK_ROOT`)로 손으로 늘어놓기 · 코드가 접두를 이어 플래그 이름 짓기 · 모드 이름을 기본 팩 표에 선언하기 |
| 관찰자 등록 슬롯 | `ObserverSlot` | Core/Base/ObserverSlot.h | 단일 칸 콜백 · 손 구독 목록 |
| 게임 데이터 카탈로그 | `GameCatalog` · `XMLCatalog` · `XMLCatalogReadResult` | Game/Framework/Runtime/Base/GameData | 카탈로그마다 `load()` 몸통 복사 |
| 같은 경고 한 번만 | `LogOnce`(`SW_LOG_*_ONCE_ID`) | Core/Log/LogOnce.h | 손 `static bool` 표지 |
| 속도 제한 | `TokenBucket`(서버 여럿이 한 셈을 나누면 캐시 `CacheRequest::makeIncrement` 고정 창) | Game/Framework/Runtime/Online/RateLimit/TokenBucket.h | 손 창 · 손 카운터 |
| 밖 저장소 연결의 전송 보안 · 이 기계 판정 | `TransportSecurity`(`isLocalHost` · `validate`), 루프백은 `NetAddress::isLoopback` | Foundation/Network/TransportSecurity.h | 드라이버마다 `"localhost"` · `"127.0.0.1"` 글자 비교 |
| 자동화 대상 찾기 | `AutomationTarget` | Dev/Engine/Automation/AutomationWatchRegistry.h | 이름이 같으면 첫째를 고르는 찾기 |
| 에디터 겹치지 않는 이름 | `EditorNaming::makeUnique` | Editor/Common/Workspace/EditorNaming.h | 파일마다 번호 붙이기 루프 |
| 읽기 한 번의 결과(없음 · 읽기 실패 · 읽음) | `ReadResult`, 있을 수도 있는 글 파일은 `readOptionalTextFile` | Core/Base/ReadResult.h · Core/File/FileUtil.h | 읽기 실패를 "없음" 으로 접기 · 형식마다 따로 든 없음/못 읽음 열거 |
| 폴더 안 실제 경로(지우기 · 읽어 올리기를 가두기) | `FileUtil::isPathUnderFolder`(링크를 푼 실제 경로까지), 글 판정만이면 `PathText::isPathUnderRoot` | Core/File/FileUtil.h | `makeRelativePath` + `..` 손 검사 |
