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
| 렌더 그래프 첨부 이름(파이프라인 서술의 첨부 선언 · 패스 입력 · 출력 · 깊이 첨부) | `hashed_string` 칸(대소문자 무시, 실행 열쇠와 같은 형식), 스왑체인 예약어는 `getSwapchainOutputName()` | Engine/Renderer/Pipeline/RenderGraphPassDesc.h | `string` 칸을 검사마다 `==` · `StringUtil::equals( IgnoreCase )` 로 골라 견주기, 이름을 intern 해 둔 `_resolved*` 사본 칸 |
| 데이터 경로 | `DataPath` | Engine/Serialization/Reference/DataPath.h | 경로 `string` |
| 이름으로 찾는 등록 표 | `NamedEntryRegistry` | Core/Registry/NamedEntryRegistry.h | 파일마다 `map<string, …>` 등록 |
| 등록 줄 거절 판정(null · 빈 이름 · 빈 필수 칸)과 사유 로그 | `validateRegistration`(이름 없는 표는 `validateUnnamedRegistration`) | Core/Registry/RegistrationList.h | 레지스트리마다 `p == nullptr \|\| isNullOrEmpty( p->_pName )` 손 조건 · 사유를 손으로 골라 `reportRegistrationRejected` 부르기 · 로그 없는 `return false` |
| 믿을 수 없는 쪽(네트워크 · 파일)이 쌓고 한 스레드가 가져가는 큐 | `BoundedLockedSwapQueue`(용량은 생성 인자, 차면 `push` · `pushOrAssign` 이 false) | Core/Concurrency/Queue/LockedSwapQueue.h | 상한 없는 `LockedSwapQueue` 에 바깥 입력 쌓기, 쌓는 길마다 손 개수 검사 |
| 조건식의 그냥 이름(호출 아닌 이름) 해석 | `ConditionNameResolver`(`none` · `declared` · `checkedByCaller`), 게임 플래그는 `GameFlags::makeNameResolver`(팩의 플래그 표). 호출 인자는 칸 형식이 대조한다(`flag` 의 `ConditionFlagArgument::_flag` 는 `FlagName`, `tag` 는 `TagID`) | Engine/Behavior/ConditionExpr.h · Game/Framework/Runtime/Base/Condition/GameFlags.h | 기본 해석 조건(모든 이름을 `flag` 로 넘김) · 이름 머리글로 종류 가르기 · 호출 인자를 이름 표로 한 번 더 대조하기 |
| 선언된 이름의 강형 키(태그 `TagID` · 게임 플래그 `FlagName`), 태그 계층 | 바탕 `DeclaredName<TRegistry>`(값은 표만 만든다). 표는 `TagRegistry` · `FlagRegistry`(`find` · 데이터 이름은 `resolve` · 태그만 코드용 `requireNative` · 계층 `TagID::isSubtagOf` · `TagRegistry::getParent`). 표의 줄은 이름 풀이 든다(`HashedStringPool::findDeclaredNameTable`, 종류는 `DeclaredNameDomain` 에 한 줄). 데이터 칸은 이 형식으로 두고 직렬화 처리기가 `resolve` 로 푼다(선언 안 된 이름은 로드 오류). 상태 직렬화 칸은 표 철자(`hashed_string`)를 싣는다. 선언은 팩마다 `<팩>/data/tags.xml` · `data/flags.xml`(기동 때 `DeclarationTableSubsystem`, 쿠킹은 `kArrTableFile`, 모드는 `mods/<id>/data/` 를 `ModSession` 이 `declarePack` · `removeNames` 로 올리고 뺀다). 플래그 표 `GameFlags` 는 `FlagName` 만 받는다. 에디터 칸 · CallInEditor 인자는 표 목록에서 고른다(`DeclaredNameCombo`, 목록은 `collectAll`). 테스트는 `Test/Framework/TestTags.h` · `TestFlags.h` | Core/String/Name/DeclaredName.h · TagRegistry.h · Engine/Behavior/FlagRegistry.h | 이름 해시로 키 짓기 · 점 접두로 부모 가르기 · 데이터의 태그 · 플래그 칸을 `hashed_string` 으로 두고 읽기 검사로 대조하기 · 플래그 값을 글 · 해시로 읽고 쓰기 · 선언 표 경로를 쿠킹 뿌리(`SW_ASSET_COOK_ROOT`)로 손으로 늘어놓기 · 코드가 접두를 이어 플래그 이름 짓기 · 모드 이름을 기본 팩 표에 선언하기 · 표마다 정적 맵을 따로 두기 |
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
| GPU 자원 만들기 · 업로드 한 번의 결과(됨 · 다시 시도 · 실패)와 실패 기억 | `RHISubmitResult`(`Accepted` · `Busy` · `Rejected`, 만들기 실패는 `Rejected`, 여럿은 `mergeSubmitResults`), 다음 시도는 `RHIRetryTracker<열쇠>`(`Busy` 는 `consumeRetry` 로 다시 냄, `Rejected` 는 같은 열쇠면 `canAttempt` 가 막음, 장치를 놓으면 `reset`) | Engine/Graphics/RHI/RHIFormat.h | 업로드 함수의 `bool` 결과 · `_bUploadRetry` · `_bAtlasCreateFailed` · `_hzbFailedWidth` 같은 칸마다 든 실패 표시 · `Rejected` 를 프레임마다 다시 내기 |
| 폴더 안 실제 경로(지우기 · 읽어 올리기를 가두기) | `FileUtil::isPathUnderFolder`(링크를 푼 실제 경로까지), 글 판정만이면 `PathText::isPathUnderRoot` | Core/File/FileUtil.h | `makeRelativePath` + `..` 손 검사 |
| 엔진 CB 의 bindless 번호 칸 판정 · 레지스트리 키 | `shaderslot::tryParseBindlessIndexField`(셰이더 쪽 선언은 매크로 `SW_ENGINE_TEXTURE_INDEX_<칸>` · `SW_ENGINE_BUFFER_INDEX_<키>`) | Engine/Graphics/Shader/Binding/ShaderBindingSlots.h | 이름 접미사(`endsWith( "Index" )`) 판정, 손으로 적은 `uint g_<이름>Index` |
| 셰이더 리소스 선언 → 엔진 구조 버퍼 · 레지스트리 키 · 레이아웃 슬롯 | `shaderslot::tryFindEngineStructuredBuffer` · `getEngineStructuredBufferKey`, 슬롯은 `ShaderBindingLayout::find( EngineStructuredBuffer )` | Engine/Graphics/Shader/Binding/ShaderBindingSlots.h · ShaderBindingLayout.h | 선언 이름에서 `g_` 를 떼어 키 · 별칭 짓기, `find( "SwMaterials" )` 같은 레지스트리 키 이름 찾기 |
| 원자적 쓰기 임시 · 끊긴 쓰기 잔재 · 프로세스가 남기는 복구 기록(저널 · 장부 · 자동 저장 넘겨받기 · 버릴 더미)의 주인 판정 | `FileSession`(세션 폴더 + OS 배타 잠금, `beginTemp` · `endTemp` 의도 기록, 끝난 세션의 잠금을 쥔 채 기록 주인이 거두는 `recoverAbandoned`) | Core/File/FileSession.h | 손으로 `.tmp` 붙이기, 이름 머리 · 접미 · 부분 문자열로 임시 · 더미를 골라 지우기, 파일 이름 · 내용의 pid 로 주인이 살았는지 묻기, 잠금 없이 "끝났나" 를 물은 뒤 넘겨받기, 부르는 쪽마다 잔재 정리 |
| 종류를 접두로 싣는 id · 저장소 키(만들기 · 읽기) | 그 id 형식 안의 `makeKeyedEnumTable` 접두 표 하나와 만들기 · 읽기 짝(원장은 `LedgerHolder::makeKey` · `tryParseKey`, `LedgerAssetID::make` · `getKind`) | Core/Container/EnumArray.h, Game/Framework/Runtime/Online/Ledger/LedgerTypes.h | 쓰는 곳마다 `startsWith( "acct/" )` 같은 글자 접두 비교 · 접두 상수 복사 |
| 서비스 저장소 키(만들기 · 읽기 · 열거 접두) | `ServiceKey<TShape>`(`kLayout` 한 줄, `tryParse` · `tryMake` · `makePrefix`) | Game/Framework/Runtime/Online/Store/ServiceKey.h | 접두 글자 상수, `substr` · `rfind` 로 키 자르기, `appendFormat` 키 조립 |
| 탈퇴 후속 작업(지운 계정의 키트 레코드 정리 · 고친 정리의 소급) | 판 있는 탈퇴 훅 `IAfterDeleteAccount`(`getVersion`). 판을 올리면 계정 키트가 묘비 선 계정 모두에 한 번 다시 부른다(`LoginStoreLogic::replayAfterDeleteAccount`, 판 있는 서버 백필) | Game/Framework/Runtime/Online/Identity/Server/IAfterDeleteAccount.h | 키트마다 소급 정리 예약 작업 · 진행 레코드, 다른 키트가 원장 묘비로 탈퇴 판정 |
| 판 있는 서버 백필(색인 채우기 · 고친 훅 다시 돌기 — 판 · 커서 · 쪽 · 배포 창 · 회차 차지) | 진행 줄과 쪽 하나는 `ServiceBackfillRecord::runPage` · `readDone`, 쪽의 일은 `IServiceBackfillStep`, 예약 회차는 `ServiceBackfillJob`, 배포 창은 `OnlineServerConfig::getBackfillRollout` | Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h, Game/Framework/Runtime/Online/Scheduler/Server/ServiceBackfillJob.h | 쓰는 곳마다 진행 레코드 · 판 비교 · 커서 · 끝 표지를 손으로 돌리기, 서비스마다 `holdRun` · `request` · 끝 표지 회차 짝을 다시 짜기 |
| 계정이 낀 묶음 찾기(탈퇴 정리가 계정의 채널 · 관계를 읽기) | 계정이 앞 칸인 색인 표(`ServiceKey`, 예 `ChatWhisperParticipantKey` `<참여자>/<날짜 끝>/<상대>`)를 쓰는 트랜잭션에 함께 넣고 TTL 색인 규칙으로 같은 기간에 지운다. 옛 데이터는 판 있는 서버 백필로 채운다 | Game/Framework/Kits/Feature/Online/Chat/Server/ChatLogic.cpp | 계정마다 표 전체를 훑어 참여자 칸으로 고르기(N × C) |
| 프로파일 구간의 종류(CPU · GPU 패스 · GPU 프레임 · GPU 컴퓨트) | `ProfileScopeKind`(`FrameProfilerSubsystem::registerScope` 가 받고 `getScopeKind` 로 읽는다) | Engine/Profiling/ProfileScopeID.h | 구간 이름 앞머리(`GPU.`)로 가르기 |
| 프로파일 구간의 통계 그룹(GPU 패스 · GPU 프레임 · 씬 서비스 …)과 장치(CPU · GPU) | 그룹은 등록 표 `ProfileStatGroup`(새 그룹은 상수 선언 + `SW_DEFINE_PROFILE_STAT_GROUP` 한 줄, `registerScope` 가 받고 `findScopeGroup` 의 주소로 견준다), 장치는 그룹이 드는 `ProfileDevice`(`getScopeDevice`) | Engine/Profiling/ProfileStatGroup.h | 구간 이름 앞머리(`GPU.`)로 가르기, 그룹마다 열거 값 · switch 늘리기 |
