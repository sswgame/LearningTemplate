#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationHangWatchdog.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Process/Process.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/BusyTimeAccumulator.h"
#include "Core/Time/IClock.h"

#include "Dev/Engine/Automation/AutomationResult.h"
#include "Dev/Engine/Automation/AutomationTimeLimits.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCode.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationReportWriter.h"
#include "Dev/Tools/DevToolsThreadAccess.h"

#include "sw/config/AutomationReportKeys.gen.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestReportWriter.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace sw
{
    namespace
    {
        struct AutomationHangWatchInternal
        {
            /** @brief 행 보고 글 버퍼의 크기(바이트)입니다. 재현 명령(1 KB)과 이름들을 이스케이프한 크기를 잡는다. 모자라면 `format` 이 0 을 내고 보고를 쓰지 않는다. */
            static constexpr uint32 kReportCapacity = 8192;

            /** @brief `reason` 글의 버퍼 크기(바이트)입니다. 고정 문구(200 자 안팎)와 숫자 둘에 마지막 단계(`kLastStepBytes`)를 더해도 넉넉하다. */
            static constexpr uint32 kReasonCapacity = AutomationHangPayload::kLastStepBytes + 512;

            /** @brief 문자열 멤버 하나를 씁니다. */
            static void writeStringField( JSONWriter& writer, string_view key, string_view value )
            {
                writer.key( key );
                writer.valueString( value );
            }
        };

        struct AutomationHangCommandInternal
        {
            /**
             * @brief 한 번에 멈출 수 있는 가장 긴 시간입니다. 행 감시가 먼저 프로세스를 끝내므로 정상 실행에서는 닿지 않는다 — 감시 없이 손으로 부른 실행이
             *        영영 멈추지 않게 하는 상한이고, 정지 시한(`AutomationTimeLimits::kProcessStall`)보다 짧다(값은 `Config/Dev/TimeLimits.json`).
             */
            static constexpr Duration kMaxHang = Duration::fromSeconds( TimeLimitConfig::kMaxHangCommandSeconds );
            static_assert( kMaxHang < AutomationTimeLimits::kProcessStall, "the hang command must end before the stall kill" );

            /** @brief `automation.hang <seconds>`: 호출한 게임 스레드를 그만큼 붙잡습니다(프레임 경계를 지나지 않는다). */
            static DevCommandResult runHang( const vector<string>& listArgument )
            {
                int32 seconds = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, static_cast<int32>( TimeLimitConfig::kMaxHangCommandSeconds ), seconds ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "hang must be 1..%# s", TimeLimitConfig::kMaxHangCommandSeconds );
                    return DevCommandFailure::make( replyBuilder.view() ); // 성공 답이면 행 감시 시나리오가 멈추지 않은 실행을 멈춘 것으로 읽는다
                }
                SystemMonotonicClock::sleep( Duration::fromSeconds( seconds ) );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "the game thread was held for %# s", seconds );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    void AutomationHangPayload::assign( utf8* pDestination, uint32 capacity, string_view text )
    {
        if ( pDestination == nullptr || capacity == 0 )
            return;
        // UTF-8 글자 중간에서 자르지 않는다 — 이어지는 바이트 위에서는 앞 글자 시작까지 물러난다.
        const size_t count = StringUtil::floorToUTF8Boundary( text, text.size() < capacity ? text.size() : static_cast<size_t>( capacity - 1 ) );
        std::memcpy( pDestination, text.data(), count );
        std::memset( pDestination + count, 0, capacity - count );
    }
} // namespace sw

namespace sw
{
    bool AutomationHangPayload::isDeadlineExceeded( Duration elapsed, Duration limit, Duration grace )
    {
        return elapsed > limit + grace;
    }

    uint32 AutomationHangPayload::format( const AutomationHangPayload& payload, string_view resultName, string_view failureKindName, uint32 elapsedMilliseconds, utf8* pOutText,
                                          uint32 capacity )
    {
        using Internal = AutomationHangWatchInternal;
        if ( pOutText == nullptr || capacity == 0 )
            return 0;
        // 게임 스레드가 멈춘 채 힙 잠금을 쥐고 있을 수 있다 — 고정 버퍼 쓰기기와 스택 버퍼만 쓰고 할당하지 않는다.
        JSONWriter                              writer{ pOutText, capacity, 2 };
        const string_view                       lastStep = string_view{ payload._lastStep };
        fixed_string<Internal::kReasonCapacity> reason;
        reason.assignFormat( "hang watchdog: the scenario was not ended by the runner within its wall-clock limit of %# ms plus grace (elapsed %# ms) - the game thread stopped running frames; "
                             "last known position: %#",
                             payload._wallLimitMilliseconds, elapsedMilliseconds, payload._lastStep );
        // 실행기 보고(`AutomationReportWriter`)와 같은 공통 형식 · 같은 `run` 칸이다. 행은 실패 종류 `Hang` 이다. 읽는 쪽이 `<종류> - <까닭>` 을 짓는다.
        TestReportWriter report{ writer, TestReportKind::Scenario };
        AutomationReportWriter::writeRun( writer, AutomationReportRun{ string_view{ payload._backend }, string_view{ payload._game }, string_view{ payload._startedAt },
                                                                       string_view{ payload._reproduce }, payload._startedUnixMs > 0 ? payload._startedUnixMs : 0,
                                                                       getAutomationExitStatus( AutomationResult::TimedOut ), payload._wallLimitMilliseconds, true } );
        report.beginItems();
        report.beginItem( TestReportItem{ string_view{ payload._scenario }, resultName, failureKindName, reason.view(),
                                          elapsedMilliseconds, nullptr } );
        Internal::writeStringField( writer, AutomationReportKey::kStep, lastStep );
        writer.key( AutomationReportKey::kFrames );
        writer.valueUint( payload._frame );
        Internal::writeStringField( writer, AutomationReportKey::kLastStep, lastStep );
        for ( const utf8* pListName : { AutomationReportKey::kUpdatedGoldens, AutomationReportKey::kNearLimitGoldens, AutomationReportKey::kGoldenSamples, AutomationReportKey::kUnhandledLogs,
                                        AutomationReportKey::kAllowedLogs, AutomationReportKey::kMetrics, AutomationReportKey::kRecords } )
        {
            writer.key( pListName );
            writer.beginArray();
            writer.endArray();
        }
        report.endItem();
        report.finish();
        if ( writer.isComplete() == false )
        {
            pOutText[0] = '\0';
            return 0;
        }
        // 실행기 보고(`AutomationReportWriter`)처럼 줄바꿈으로 끝낸다.
        uint32 length = static_cast<uint32>( writer.getWrittenSize() );
        if ( length + 1 < capacity )
        {
            pOutText[length++] = '\n';
            pOutText[length]   = '\0';
        }
        return length;
    }
} // namespace sw

namespace sw
{
    AutomationHangWatchdog::AutomationHangWatchdog()
        : _snapshot{}
        , _settings{}
        , _arrResultName{}
        , _arrFailureKindName{}
        , _thread{}
        , _state{ static_cast<uint32>( State::Idle ) }
    {
    }

    AutomationHangWatchdog::~AutomationHangWatchdog()
    {
        (void)stop();
    }

    void AutomationHangWatchdog::start( const Settings& settings )
    {
        if ( _thread.joinable() )
            return;
        _settings = settings;
        AutomationHangPayload::assign( _arrResultName, AutomationHangPayload::kResultBytes, getEnumName( AutomationResult::TimedOut ) );
        AutomationHangPayload::assign( _arrFailureKindName, AutomationHangPayload::kResultBytes, getEnumName( AutomationFailureKind::Hang ) );
        _state.store( static_cast<uint32>( State::Running ) );
        _thread = thread( DevToolsThreadAccess::getKey(), [this]()
        { run(); } );
    }

    bool AutomationHangWatchdog::stop()
    {
        if ( _thread.joinable() == false )
            return false;
        uint32 expected = static_cast<uint32>( State::Running );
        (void)_state.compare_exchange_strong( expected, static_cast<uint32>( State::Stopped ) ); // 이미 Fired 면 그대로 — 아래 합류가 행 처리가 끝나기를 기다린다
        Futex::wakeAll( _state );                                                                // 감시 스레드는 이 워드에서 시한까지 잠들어 있다
        _thread.join();
        return _state.load() == static_cast<uint32>( State::Fired );
    }

    void AutomationHangWatchdog::run()
    {
        ThreadName::setCurrentThreadName( "AutomationHangWatch" );
        while ( _state.load() == static_cast<uint32>( State::Running ) )
        {
            Duration elapsed = SystemMonotonicClock::get().now() - _settings._start;
            if ( _settings._pExcludedBusy != nullptr ) // 시계는 스스로 잠근다 — 컴파일 워커가 쥔 다른 잠금과 얽히지 않는다
                elapsed -= _settings._pExcludedBusy->getBusy( SystemMonotonicClock::get().now() ) - _settings._excludedBusyAtStart;
            if ( AutomationHangPayload::isDeadlineExceeded( elapsed, _settings._limit, _settings._grace ) )
            {
                uint32 expected = static_cast<uint32>( State::Running );
                if ( _state.compare_exchange_strong( expected, static_cast<uint32>( State::Fired ) ) )
                    handleHang( static_cast<uint32>( elapsed.toMilliseconds() ) );
                return;
            }
            // 멈춤(`stop` 이 상태를 바꾸고 깨운다)이나 남은 시한까지 잠든다. 빼는 바쁜 시간은 늘기만 해 시한은 뒤로만 간다 — 깬 뒤 다시 잰다.
            constexpr int64 kMaxWaitMilliseconds = 0x7fffffff;                                                             // 대기 시한은 uint32 밀리초다
            const int64     remainingMilli       = ( _settings._limit + _settings._grace - elapsed ).toMilliseconds() + 1; // 밀리초 아래를 올림한다(넘어야 행이다)
            (void)Futex::waitFor( _state, static_cast<uint32>( State::Running ), static_cast<uint32>( remainingMilli < kMaxWaitMilliseconds ? remainingMilli : kMaxWaitMilliseconds ) );
        }
    }

    void AutomationHangWatchdog::handleHang( uint32 elapsedMilliseconds ) const
    {
        using Internal = AutomationHangWatchInternal;
        AutomationHangPayload payload;
        // 게임 스레드의 갱신과 겹치면 몇 번만 다시 읽는다. 한 번도 쓰지 못했거나 갱신 도중에 멈췄으면 빈 값으로 쓴다.
        if ( _snapshot.readRetrying( payload ) == false )
            payload = AutomationHangPayload{};
        utf8         arrReport[Internal::kReportCapacity]{};
        const uint32 length = AutomationHangPayload::format( payload, _arrResultName, _arrFailureKindName, elapsedMilliseconds, arrReport, Internal::kReportCapacity );
        if ( length == 0 )
            (void)std::fputs( "\n[Scenario] ERROR hang watchdog: the hang report did not fit its buffer - no report written\n", stderr );
        else if ( payload._reportPath[0] != '\0' )
            (void)FileUtil::writeCrashFile( payload._reportPath, arrReport, length ); // 행 경로 — 못 써도 문맥 · 덤프를 이어 남긴다
        // 크래시와 같은 할당 없는 기록 — 컨텍스트 파일(`Scenario` 키)과 빵부스러기 파일.
        if ( _settings._pCrashHandler != nullptr )
        {
            (void)_settings._pCrashHandler->addBreadcrumbWithoutWaiting( "[Scenario] hang watchdog fired" ); // 멈춘 게임 스레드가 빵부스러기 잠금을 쥐고 섰을 수 있다
            _settings._pCrashHandler->reportHang( "ScenarioHang" );                                          // 컨텍스트 + (Windows) 모든 스레드의 미니덤프 — 어디서 멈췄는지는 덤프가 말한다
        }
        // 로거를 거치지 않는다(비동기 로거는 크래시 직전 줄을 잃는다) — stderr 에 직접 적고 비운다.
        (void)std::fputs( "\n[Scenario] ERROR hang watchdog: the runner did not end the scenario in time - report written, exiting. Last position: ", stderr );
        (void)std::fputs( payload._lastStep, stderr );
        (void)std::fputs( "\n", stderr );
        (void)std::fflush( stderr );
        const int32 exitCode = _settings._exitCode;
        if ( _settings._pTerminate != nullptr )
            _settings._pTerminate( exitCode );
        else
            Process::exitImmediately( exitCode ); // 정리 없이 — `std::_Exit` 는 Windows 에서 DLL 분리 처리(모듈 정적 소멸자)를 이 스레드에서 돌린다
    }

    SW_DEV_COMMAND( AutomationHang, "automation.hang", "automation.hang <seconds>", "Block the calling game thread for that many seconds (hang watchdog checks)",
                    &AutomationHangCommandInternal::runHang );
} // namespace sw
