# CommonStructures

같은 일을 하는 형식은 하나만 둔다. 새 형식 · 함수 · 열거를 만들기 전에 이 표에서 그 일을 찾는다. 있으면 정본을 쓰고, 정본이 받지 못하면 정본을 넓힌다(옆에 새로 만들지 않는다). 따로 둘 근거는 CppStyle 의 둘뿐이다: 합치면 성능이 숫자로 떨어짐, 형식이 막던 결함을 옮길 수 없음.

공용 형식(Core · Foundation 의 새 형식, 여러 폴더가 쓸 결과 형식 · 열거 · 도움 함수)은 공용 형식 갈래(작업 종류 `restructure`)만 만든다. 결함 수정 · 기능 작업자(`implement`)는 표에 없는 공용 형식이 필요하면 만들지 않고 자기 폴더 안에서 끝내거나, 필요한 형식을 보고에 적는다. 통합 담당이 그 보고를 모아 공용 형식 갈래를 띄운다.

통합 담당(에이전트 `integrator`)은 갈래를 합칠 때 갈래끼리 따로 들인 같은 일 형식을 정본 하나로 모으고, 옛 이름을 `Config/Rules/Lint/NamingWordsBannedNames.json` 에 올리고, 이 표에 줄을 더한다.

## 표

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 게임 시간 쿨다운 · 지속 · 반복 간격 · 진행률 | `Countdown`(= `CountdownT<GameClockTag>`), 진행률은 `getProgress( 정의의 전체 길이 )` | Core/Time/Countdown.h | 맨 `float += dt` · `x -= dt` 손 루프, 전체 길이를 상태에 다시 적고 `getRemaining() / total` 을 손으로 쓰기 |
| 판 경과 · "N 걸음 전" · 마지막으로 받은 걸음 | `StepCount<TTag>`(uint64 걸음 수, 초는 `getElapsed( step )`, 쿨다운 · 만료는 `getElapsedSince( 그 걸음, step )`), "아직 없음" 은 `optional<StepCount<TTag>>`(상태 코덱 `StateIO::value( optional<T>& )`) | Core/Time/StepCount.h | 맨 `float32 _time += dt` · `rebase` · `-1e9` 같은 "아직 없음" 마법값 |
| 실제 시간 간격(입력 · UI) | `RealCountdown`(= `CountdownT<RealClockTag>`) | Core/Time/Countdown.h | `Countdown` 에 실제 시간을 넣기 |
| 프레임 관찰자(훅)가 받는 이번 프레임 시간 | `EngineFrameContext::_deltaTime`(`GameSeconds`) · `_unscaledDeltaTime`(`RealSeconds`) | Engine/EngineFrameHooks.h | 맨 `float32` 시간 칸, 훅 안에서 `GameTimeScaleSubsystem` 을 다시 읽기 |
| 초당 분수 비율 → 정수 발생, 거리 · 시간을 단위 길이로 센 걸음 · 주기 | `RateAccumulator`(`add( 거리 / 단위 )` · `takeWhole`) | Core/Time/Countdown.h | 손 누적기 · `while ( x >= 단위 ) x -= 단위` · 몫 세는 도움 함수 |
| 길이를 아는 글 | `fixed_string`(`assignFormat` · `appendFormat`, 넘치면 멈춤) | Core/String/fixed_string.h | `formatInto( x.data(), x.capacity() + 1, … )` 용량 짝짓기, 래퍼 함수, 길이를 아는데 `StringBuilder` |
| 잘라도 되는 글(로그 백엔드처럼 경고가 재귀하는 곳, 길이를 모르는 표시 글) | `fixed_string::assignTruncated` · `appendTruncated` · `assignFormatTruncated` · `appendFormatTruncated`, 맨 버퍼는 `formatTruncated`(쓴 길이) | Core/String/fixed_string.h · formatString.h | 기본 대입 · 이어 붙이기의 잘림에 기대기, 경로 · 키 · 식별자 · 와이어 글에 쓰기 |
| 버퍼에 서식 쓰기(잘리면 실패) | `formatInto` → `[[nodiscard]] FormatResult`(쓴 길이 · 드는 길이 · 잘림) | Core/String/formatString.h | 결과를 버리기, 쓰고 나서 `strlen` 으로 길이 다시 재기 |
| UTF-8 글자 경계에서 자르기 | `StringUtil::floorToUTF8Boundary` | Core/String/StringUtil.h | 이어지는 바이트(10xxxxxx)를 세는 손 루프 |
| 길이를 모르는 글 · 정체성 글 | `StringBuilder`(힙으로 자람, 늘리기 실패는 멈춤) | Core/String/StringBuilder.h | 고정 크기 버퍼에 이어 붙이기 |
| 글 나누기 · 잇기 | `StringUtil`(`takeToken` · `forEachToken` · `split` · `trySplitOnce` · `join`) | Core/String/StringUtil.h | 파일마다 손 파서 · 나누기를 감싼 도우미 |
| 글자 종류(영문자 · 숫자 · 허용 문장 부호) | `CharUtil`(`isAlphaNumeric` · `isAnyOf`) | Core/Base/CharUtil.h | `'a' <= ch && ch <= 'z'` 손 비교 |
| 절대 경로 글인가(드라이브 · UNC · `/`) | `AbsolutePath::isStrictAbsolute`, 드라이브 표기는 `PathRules::hasDrivePrefix` | Core/Path/AbsolutePath.h · PathRules.h | `folder[1] == ':'` 손 판정 |
| 비밀 값(비밀번호 · 토큰 · 키) | `SecretText`, 비밀 쓰개 `BitWriter::makeSecret()` | Engine/Serialization/Serializer/SecretText.h | 평문 `string` · 손으로 지우기 |
| 바깥 바이트의 개수 · 바이트 · 깊이 상한, 길이 접두 좁히기 | `ReadLimits` · `WriteLimits` · `narrowLength` | Core/Serialization/ReadLimits.h | 읽기기마다 손 개수 검사, `static_cast<uint32>( size )` 길이 접두 |
| 유한한 실수인가(읽은 값 · 시간 길이 · 누적량, 상수 평가 포함) | `MathUtil::isFinite` | Core/Math/MathUtil.h | `x - x == 0` · 지수 비트 마스크 손 판정, 형식마다 둔 `isFinite` 사본 |
| 데이터 경로 | `DataPath` | Engine/Serialization/Reference/DataPath.h | 경로 `string` |
| 이름으로 찾는 등록 표 | `NamedEntryRegistry` | Core/Registry/NamedEntryRegistry.h | 파일마다 `map<string, …>` 등록 |
| 등록 줄 거절 판정(null · 빈 이름 · 빈 필수 칸)과 사유 로그 | `validateRegistration`(이름 없는 표는 `validateUnnamedRegistration`) | Core/Registry/RegistrationList.h | 레지스트리마다 `p == nullptr \|\| isNullOrEmpty( p->_pName )` 손 조건 · 사유를 손으로 골라 `reportRegistrationRejected` 부르기 · 로그 없는 `return false` |
| 믿을 수 없는 쪽(네트워크 · 파일)이 쌓고 한 스레드가 가져가는 큐 | `BoundedLockedSwapQueue`(용량은 생성 인자, 차면 `push` · `pushOrAssign` 이 false) | Core/Concurrency/Queue/LockedSwapQueue.h | 상한 없는 `LockedSwapQueue` 에 바깥 입력 쌓기, 쌓는 길마다 손 개수 검사 |
| 부른 쪽이 깬 전제 조건(필수 값 없음 · 중복 등록): 모든 구성에서 멈추고 테스트 단언 가로채기에서만 센다 | `internal::reportContractViolation`(종류 `ContractViolation`) | Core/Base/Macros.h | `tryCaptureAssert` · `reportFatal` 손 조합, Release 에서 사라지는 `SW_ASSERT` 뒤 역참조 |
| `CloseHandle` 로 닫는 Windows 핸들 소유(스레드별은 `thread_local`) | `ScopedWindowsHandle` | Core/Base/Windows/ScopedWindowsHandle.h | 파일마다 소멸자에서 `CloseHandle` 하는 지역 형식 |
| 파이프에 쓰는 동안 SIGPIPE 막기(POSIX) | `ScopedPipeSignalBlock`(EPIPE 뒤 `consumeBrokenPipeSignal`), 소켓은 `MSG_NOSIGNAL` | Core/Process/Posix/ScopedPipeSignalBlock.h | `signal( SIGPIPE, SIG_IGN )` 전역 무시(자식에 상속), 손 `pthread_sigmask` · `sigtimedwait` |
| 플랫폼이 UDP 포트 하나를 소켓 여럿에 나눌 수 있나 | `PlatformSocketUtil::kbCanShareUDPPort` | Foundation/Network/Transport/PlatformSocketUtil.h | 파일마다 `SW_PLATFORM_LINUX` 로 고른 상수 |
| 관찰자 등록 슬롯 | `ObserverSlot` | Core/Base/ObserverSlot.h | 단일 칸 콜백 · 손 구독 목록 |
| 게임 데이터 카탈로그 | `GameCatalog` · `XMLCatalog` · 표 줄 `XMLCatalogElement`, 더하기는 `[[nodiscard]] tryAdd`(XML 읽기는 `GameDataXML::addUnique`, 공개 더하기 API 의 결과는 `GameDataXML::isAdded`) | Game/Framework/Runtime/Base/GameData | 카탈로그마다 `load()` 몸통 복사 · 겹친 id 를 로그만 남기는 `add` · 결과를 돌려주지 않는 `void addX` |
| XML 표 읽기 · 카탈로그 루트 읽기 결과 | `[[nodiscard]] XMLElementReadResult`(비공개 읽은 수 · 틀린 수, 판정은 `isClean` · 항목이 있어야 하면 `isLoaded`, 표로 못 적는 손 읽기만 `makeCounted`), 표 줄 · 몸통은 `XMLElementRow.h`, 카탈로그 루트는 `XMLCatalogLoader::readInDocumentOrder` · `readInTableOrder`, 필수 섹션은 표 줄 `.required()` | Engine/Serialization/XML/XMLElementReadResult.h · Game/Framework/Runtime/Base/GameData/XMLCatalog.h | `loadRoot` 가 `uint32` 읽은 수를 돌려줌 · `CatalogReadResult` · `XMLCatalogReadResult` · 공개 수 칸 · `_rulesCount` 를 세는 손 검사 |
| 같은 경고 한 번만 | `LogOnce`(`SW_LOG_*_ONCE_ID`) | Core/Log/LogOnce.h | 손 `static bool` 표지 |
| 속도 제한 | `TokenBucket`(서버 여럿이 한 셈을 나누면 캐시 `CacheRequest::makeIncrement` 고정 창) | Game/Framework/Runtime/Online/RateLimit/TokenBucket.h | 손 창 · 손 카운터 |
| 밖 저장소 연결의 전송 보안 · 이 기계 판정 | `TransportSecurity`(`isLocalHost` · `validate`), 루프백은 `NetAddress::isLoopback` | Foundation/Network/TransportSecurity.h | 드라이버마다 `"localhost"` · `"127.0.0.1"` 글자 비교 |
| 자동화 대상 찾기 | `AutomationTarget` | Dev/Engine/Automation/AutomationWatchRegistry.h | 이름이 같으면 첫째를 고르는 찾기 |
| 에디터 겹치지 않는 이름 | `EditorNaming::makeUnique` | Editor/Common/Workspace/EditorNaming.h | 파일마다 번호 붙이기 루프 |
| 개발 명령 결과 | `DevCommandResult`(성공 `DevCommandReply::ok`, 실패 `DevCommandFailure::make` · `invalidArguments`) | Engine/Console/DevCommandRegistrySubsystem.h | 실패 문구를 `DevCommandReply::ok` 에 담기 · 명령 결과를 `expected<string, …>` 로 따로 두기 |
| 읽기 한 번의 결과(없음 · 읽기 실패 · 읽음) | `ReadResult`, 있을 수도 있는 글 파일은 `readOptionalTextFile` | Core/Base/ReadResult.h · Core/File/FileUtil.h | 읽기 실패를 "없음" 으로 접기 · 형식마다 따로 든 없음/못 읽음 열거 |
| 폴더 안 실제 경로(지우기 · 읽어 올리기를 가두기) | `FileUtil::isPathUnderFolder`(링크를 푼 실제 경로까지), 글 판정만이면 `PathText::isPathUnderRoot` | Core/File/FileUtil.h | `makeRelativePath` + `..` 손 검사 |
| 엔진 CB 의 bindless 번호 칸 판정 · 레지스트리 키 | `shaderslot::tryParseBindlessIndexField`(셰이더 쪽 선언은 매크로 `SW_ENGINE_TEXTURE_INDEX_<칸>` · `SW_ENGINE_BUFFER_INDEX_<키>`) | Engine/Graphics/Shader/Binding/ShaderBindingSlots.h | 이름 접미사(`endsWith( "Index" )`) 판정, 손으로 적은 `uint g_<이름>Index` |
| 셰이더 리소스 선언 → 엔진 구조 버퍼 · 레지스트리 키 · 레이아웃 슬롯 | `shaderslot::tryFindEngineStructuredBuffer` · `getEngineStructuredBufferKey`, 슬롯은 `ShaderBindingLayout::find( EngineStructuredBuffer )` | Engine/Graphics/Shader/Binding/ShaderBindingSlots.h · ShaderBindingLayout.h | 선언 이름에서 `g_` 를 떼어 키 · 별칭 짓기, `find( "SwMaterials" )` 같은 레지스트리 키 이름 찾기 |
