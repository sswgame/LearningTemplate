# CommonStructures

같은 일을 하는 형식은 하나만 둔다. 새 형식 · 함수 · 열거를 만들기 전에 이 표에서 그 일을 찾는다. 있으면 정본을 쓰고, 정본이 받지 못하면 정본을 넓힌다(옆에 새로 만들지 않는다). 따로 둘 근거는 CppStyle 의 둘뿐이다: 합치면 성능이 숫자로 떨어짐, 형식이 막던 결함을 옮길 수 없음.

공용 형식(Core · Foundation 의 새 형식, 여러 폴더가 쓸 결과 형식 · 열거 · 도움 함수)은 공용 형식 갈래(작업 종류 `restructure`)만 만든다. 결함 수정 · 기능 작업자(`implement`)는 표에 없는 공용 형식이 필요하면 만들지 않고 자기 폴더 안에서 끝내거나, 필요한 형식을 보고에 적는다. 통합 담당이 그 보고를 모아 공용 형식 갈래를 띄운다.

통합 담당(에이전트 `integrator`)은 갈래를 합칠 때 갈래끼리 따로 들인 같은 일 형식을 정본 하나로 모으고, 옛 이름을 `Config/Rules/Lint/NamingWordsBannedNames.json` 에 올리고, 이 표에 줄을 더한다.

## 표

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 게임 시간 쿨다운 · 지속 · 반복 간격 | `Countdown` | Core/Time/Countdown.h | 맨 `float += dt` · `x -= dt` 손 루프 |
| 실제 시간 간격(입력 · UI) | `RealCountdown` | Core/Time/Countdown.h | `Countdown` 에 실제 시간을 넣기 |
| 초당 분수 비율 → 정수 발생 | `RateAccumulator` | Core/Time/Countdown.h | 손 누적기 · `while ( x >= 1 ) x -= 1` |
| 길이를 아는 글 | `fixed_string` + `formatstring` | Core/String/fixed_string.h | 래퍼 함수, 길이를 아는데 `StringBuilder` |
| 길이를 모르는 글 · 정체성 글 | `StringBuilder` | Core/String/StringBuilder.h | 고정 크기 버퍼에 이어 붙이기 |
| 글 나누기 · 잇기 | `StringUtil`(`takeToken` · `trySplitOnce` · `join`) | Core/String/StringUtil.h | 파일마다 손 파서 |
| 비밀 값(비밀번호 · 토큰 · 키) | `SecretText`, 비밀 쓰개 `BitWriter::makeSecret()` | Engine/Serialization/Serializer/SecretText.h | 평문 `string` · 손으로 지우기 |
| 데이터 경로 | `DataPath` | Engine/Serialization/Reference/DataPath.h | 경로 `string` |
| 이름으로 찾는 등록 표 | `NamedEntryRegistry` | Core/Registry/NamedEntryRegistry.h | 파일마다 `map<string, …>` 등록 |
| 관찰자 등록 슬롯 | `ObserverSlot` | Core/Base/ObserverSlot.h | 단일 칸 콜백 · 손 구독 목록 |
| 게임 데이터 카탈로그 | `GameCatalog` · `XMLCatalog` · `XMLCatalogReadResult` | Game/Framework/Runtime/Base/GameData | 카탈로그마다 `load()` 몸통 복사 |
| 같은 경고 한 번만 | `LogOnce`(`SW_LOG_*_ONCE_ID`) | Core/Log/LogOnce.h | 손 `static bool` 표지 |
| 속도 제한 | `TokenBucket` | Game/Framework/Runtime/Online/RateLimit/TokenBucket.h | 손 창 · 손 카운터 |
| 자동화 대상 찾기 | `AutomationTarget` | Dev/Engine/Automation/AutomationWatchRegistry.h | 이름이 같으면 첫째를 고르는 찾기 |
| 에디터 겹치지 않는 이름 | `EditorNaming::makeUnique` | Editor/Common/Workspace/EditorNaming.h | 파일마다 번호 붙이기 루프 |
| 서비스 저장소 키(만들기 · 읽기 · 열거 접두) | `ServiceKey<TShape>`(`kLayout` 한 줄, `tryParse` · `tryMake` · `makePrefix`) | Game/Framework/Runtime/Online/Store/ServiceKey.h | 접두 글자 상수, `substr` · `rfind` 로 키 자르기, `appendFormat` 키 조립 |
| 있을 수도 있는 글 파일 읽기 | `readOptionalTextFile`(없음 · 읽기 실패 · 읽음을 가른다) | Core/File/FileUtil.h | 읽기 실패를 "없음" 으로 접기 |
| 탈퇴 후속 작업(지운 계정의 키트 레코드 정리 · 고친 정리의 소급) | 판 있는 탈퇴 훅 `IAfterDeleteAccount`(`getVersion`). 판을 올리면 계정 키트가 묘비 선 계정 모두에 한 번 다시 부른다(`LoginStoreLogic::replayAfterDeleteAccount`, 진행은 판 있는 백필 진행 `ServiceTTLBackfillRecord`) | Game/Framework/Runtime/Online/Identity/Server/IAfterDeleteAccount.h | 키트마다 소급 정리 예약 작업 · 진행 레코드, 다른 키트가 원장 묘비로 탈퇴 판정 |
