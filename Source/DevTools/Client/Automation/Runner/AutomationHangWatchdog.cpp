#include "pch.h"

#include "DevTools/Client/Automation/Runner/AutomationHangWatchdog.h"

#include "Core/Concurrency/ThreadName.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/BusyTimeAccumulator.h"
#include "Core/Time/MonotonicClock.h"

#include "DevTools/Client/Automation/Runner/AutomationExitCode.h"
#include "DevTools/DevToolsThreadAccess.h"

#include "Engine/Automation/AutomationResult.h"
#include "Engine/Automation/Scenario/AutomationTimeLimits.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Serialization/JSON/JSONWriter.h"

#include "sw/config/AutomationReportKeys.gen.h"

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
            /** @brief 감시 스레드가 시한을 다시 보는 간격(나노초)입니다. 합류가 이만큼 늦을 수 있다. */
            static constexpr int64 kPollNanoseconds = 10 * constant::time::kNanosecondsPerMillisecond;
            /** @brief 행 보고 글 버퍼의 크기(바이트)입니다. 재현 명령(1 KB)과 이름들을 이스케이프해도 넉넉하다. */
            static constexpr uint32 kReportCapacity = 8192;

            /** @brief `reason` 글의 버퍼 크기(바이트)입니다. 고정 문구(200 자 안팎)와 숫자 둘에 마지막 단계(`kLastStepBytes`)를 더해도 넉넉하다. */
            static constexpr uint32 kReasonCapacity = AutomationHangPayload::kLastStepBytes + 512;

            static string_view toView( const utf8* pText ) { return string_view{ pText }; }

            /** @brief 문자열 멤버 하나를 씁니다. */
            static void writeStringField( JSONWriter& writer, string_view key, string_view value )
            {
                writer.key( key );
                writer.valueString( value );
            }

            /** @brief 부호 없는 정수 멤버 하나를 씁니다. */
            static void writeNumberField( JSONWriter& writer, string_view key, uint64 value )
            {
                writer.key( key );
                writer.valueUint( value );
            }
        };

        struct AutomationHangCommandInternal
        {
            /**
             * @brief 한 번에 멈출 수 있는 가장 긴 시간(초)입니다. 행 감시가 먼저 프로세스를 끝내므로 정상 실행에서는 닿지 않는다 — 감시 없이 손으로 부른 실행이
             *        영영 멈추지 않게 하는 상한이고, 정지 시한(`AutomationTimeLimits::kProcessStallSeconds`)보다 짧다(값은 `Config/Dev/TimeLimits.json`).
             */
            static constexpr int32 kMaxHangSeconds = static_cast<int32>( TimeLimitConfig::kMaxHangCommandSeconds );
            static_assert( static_cast<uint32>( kMaxHangSeconds ) < AutomationTimeLimits::kProcessStallSeconds, "the hang command must end before the stall kill" );

            /** @brief `automation.hang <seconds>`: 호출한 게임 스레드를 그만큼 붙잡습니다(프레임 경계를 지나지 않는다). */
            static bool runHang( const vector<string>& listArgument, string& outReply )
            {
                int32 seconds = 0;
                if ( listArgument.size() != 1 || StringUtil::parseInt( listArgument[0], seconds ) == false )
                    return false;
                const bool bInRange = 1 <= seconds && seconds <= kMaxHangSeconds;
                if ( bInRange == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "hang must be 1..%# s", kMaxHangSeconds );
                    outReply = string( replyBuilder.view() );
                    return true;
                }
                MonotonicClock::sleepUntilNanoseconds( MonotonicClock::nowNanoseconds() + static_cast<int64>( seconds ) * constant::time::kNanosecondsPerSecond );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "the game thread was held for %# s", seconds );
                outReply = string( replyBuilder.view() );
                return true;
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
    AutomationHangSnapshot::AutomationHangSnapshot()
        : _version{ 0 }
        , _arrWord{}
    {
    }

    void AutomationHangSnapshot::publish( const AutomationHangPayload& payload )
    {
        uint64 arrWord[kWordCount];
        std::memcpy( arrWord, &payload, sizeof( AutomationHangPayload ) );
        const uint32 version = _version.load( std::memory_order_relaxed );
        _version.store( version + 1, std::memory_order_relaxed ); // 홀수 = 쓰는 중
        std::atomic_thread_fence( std::memory_order_release );
        for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
        {
            _arrWord[wordIndex].store( arrWord[wordIndex], std::memory_order_relaxed );
        }
        _version.store( version + 2, std::memory_order_release );
    }

    bool AutomationHangSnapshot::tryRead( AutomationHangPayload& outPayload ) const
    {
        for ( uint32 attempt = 0; attempt < kMaxAttempts; ++attempt )
        {
            const uint32 before = _version.load( std::memory_order_acquire );
            const bool   bBusy  = ( before & 1u ) != 0;
            if ( before == 0 )
                return false; // 한 번도 쓰지 않았다
            if ( bBusy )
                continue;
            uint64 arrWord[kWordCount];
            for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
            {
                arrWord[wordIndex] = _arrWord[wordIndex].load( std::memory_order_relaxed );
            }
            std::atomic_thread_fence( std::memory_order_acquire );
            if ( _version.load( std::memory_order_relaxed ) != before )
                continue;
            std::memcpy( &outPayload, arrWord, sizeof( AutomationHangPayload ) );
            return true;
        }
        return false;
    }
} // namespace sw

namespace sw
{
    bool AutomationHangPayload::isDeadlineExceeded( float64 elapsedSeconds, float32 limitSeconds, float32 graceSeconds )
    {
        return elapsedSeconds > static_cast<float64>( limitSeconds ) + static_cast<float64>( graceSeconds );
    }

    uint32 AutomationHangPayload::format( const AutomationHangPayload& payload, uint32 elapsedMilliseconds, utf8* pOutText, uint32 capacity )
    {
        using Internal = AutomationHangWatchInternal;
        if ( pOutText == nullptr || capacity == 0 )
            return 0;
        // 게임 스레드가 멈춘 채 힙 잠금을 쥐고 있을 수 있다 — 고정 버퍼 쓰기기와 스택 버퍼만 쓰고 할당하지 않는다.
        JSONWriter                              writer{ pOutText, capacity, 2 };
        const string_view                       lastStep = Internal::toView( payload._lastStep );
        fixed_string<Internal::kReasonCapacity> reason;
        formatstring( reason.data(), reason.capacity(),
                      "hang watchdog: the scenario was not ended by the runner within its wall-clock limit of %# ms plus grace (elapsed %# ms) - the game thread stopped running frames; "
                      "last known position: %#",
                      payload._wallLimitMilliseconds, elapsedMilliseconds, payload._lastStep );
        writer.beginObject();
        Internal::writeStringField( writer, AutomationReportKey::kName, Internal::toView( payload._scenario ) );
        Internal::writeStringField( writer, AutomationReportKey::kResult, Internal::toView( payload._result ) );
        Internal::writeNumberField( writer, AutomationReportKey::kExitCode, static_cast<uint64>( getAutomationExitStatus( AutomationResult::TimedOut ) ) );
        Internal::writeNumberField( writer, AutomationReportKey::kFrames, payload._frame );
        Internal::writeStringField( writer, AutomationReportKey::kReason, reason.view() );
        // 실행기 보고와 같은 판정 칸(`AutomationReportWriter`) — 행은 실패 종류 `Hang` 이다. 읽는 쪽이 `<종류> - <까닭>` 을 짓는다.
        writer.key( AutomationReportKey::kFailure );
        writer.beginObject();
        Internal::writeStringField( writer, AutomationReportKey::kKind, Internal::toView( payload._failureKind ) );
        Internal::writeStringField( writer, AutomationReportKey::kReason, reason.view() );
        Internal::writeStringField( writer, AutomationReportKey::kStep, lastStep );
        writer.endObject();
        Internal::writeStringField( writer, AutomationReportKey::kBackend, Internal::toView( payload._backend ) );
        Internal::writeStringField( writer, AutomationReportKey::kGame, Internal::toView( payload._game ) );
        Internal::writeStringField( writer, AutomationReportKey::kStartedAt, Internal::toView( payload._startedAt ) );
        Internal::writeNumberField( writer, AutomationReportKey::kStartedAtUnixMs, payload._startedUnixMs > 0 ? static_cast<uint64>( payload._startedUnixMs ) : 0u );
        Internal::writeNumberField( writer, AutomationReportKey::kWallMilliseconds, elapsedMilliseconds );
        Internal::writeNumberField( writer, AutomationReportKey::kWallLimitMilliseconds, payload._wallLimitMilliseconds );
        Internal::writeStringField( writer, AutomationReportKey::kLastStep, lastStep );
        Internal::writeStringField( writer, AutomationReportKey::kReproduce, Internal::toView( payload._reproduce ) );
        writer.key( AutomationReportKey::kHang );
        writer.valueBool( true );
        for ( const utf8* pListName : { AutomationReportKey::kFailures, AutomationReportKey::kUpdatedGoldens, AutomationReportKey::kNearLimitGoldens, AutomationReportKey::kGoldenSamples, AutomationReportKey::kUnhandledLogs, AutomationReportKey::kAllowedLogs, AutomationReportKey::kMetrics, AutomationReportKey::kRecords } )
        {
            writer.key( pListName );
            writer.beginArray();
            writer.endArray();
        }
        writer.endObject();
        // 실행기 보고(`AutomationReportWriter`)처럼 줄바꿈으로 끝낸다. 넘쳐 잘렸으면 덧붙이지 않는다.
        uint32 length = static_cast<uint32>( writer.getWrittenSize() );
        if ( writer.isComplete() && length + 1 < capacity )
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
        _thread.join();
        return _state.load() == static_cast<uint32>( State::Fired );
    }

    void AutomationHangWatchdog::run()
    {
        using Internal = AutomationHangWatchInternal;
        ThreadName::setCurrentThreadName( "AutomationHangWatch" );
        while ( _state.load() == static_cast<uint32>( State::Running ) )
        {
            float64 elapsedSeconds = MonotonicClock::nowSeconds() - _settings._startSeconds;
            if ( _settings._pExcludedBusy != nullptr ) // 시계는 스스로 잠근다 — 컴파일 워커가 쥔 다른 잠금과 얽히지 않는다
                elapsedSeconds -= _settings._pExcludedBusy->getBusySecondsSince( _settings._excludedBusyAtStartNanoseconds, MonotonicClock::nowNanoseconds() );
            if ( AutomationHangPayload::isDeadlineExceeded( elapsedSeconds, _settings._limitSeconds, _settings._graceSeconds ) )
            {
                uint32 expected = static_cast<uint32>( State::Running );
                if ( _state.compare_exchange_strong( expected, static_cast<uint32>( State::Fired ) ) )
                    handleHang( static_cast<uint32>( elapsedSeconds * static_cast<float64>( constant::time::kMillisecondsPerSecond ) ) );
                return;
            }
            MonotonicClock::sleepUntilNanoseconds( MonotonicClock::nowNanoseconds() + Internal::kPollNanoseconds );
        }
    }

    void AutomationHangWatchdog::handleHang( uint32 elapsedMilliseconds ) const
    {
        using Internal = AutomationHangWatchInternal;
        AutomationHangPayload payload;
        if ( _snapshot.tryRead( payload ) == false )
            payload = AutomationHangPayload{}; // 한 번도 쓰지 못했거나 갱신 도중에 멈췄다 — 빈 값으로 쓴다
        utf8         arrReport[Internal::kReportCapacity]{};
        const uint32 length = AutomationHangPayload::format( payload, elapsedMilliseconds, arrReport, Internal::kReportCapacity );
        if ( payload._reportPath[0] != '\0' )
            (void)FileUtil::writeCrashFile( payload._reportPath, arrReport, length ); // 행 경로 — 못 써도 문맥 · 덤프를 이어 남긴다
        // 크래시와 같은 할당 없는 기록 — 컨텍스트 파일(`Scenario` 키)과 빵부스러기 파일.
        if ( _settings._pCrashHandler != nullptr )
        {
            _settings._pCrashHandler->addBreadcrumb( "[Scenario] hang watchdog fired" );
            _settings._pCrashHandler->reportHang( "ScenarioHang" ); // 컨텍스트 + (Windows) 모든 스레드의 미니덤프 — 어디서 멈췄는지는 덤프가 말한다
        }
        // 로거를 거치지 않는다(비동기 로거는 크래시 직전 줄을 잃는다) — stderr 에 직접 적고 비운다.
        std::fputs( "\n[Scenario] ERROR hang watchdog: the runner did not end the scenario in time - report written, exiting. Last position: ", stderr );
        std::fputs( payload._lastStep, stderr );
        std::fputs( "\n", stderr );
        std::fflush( stderr );
        const int32 exitCode = _settings._exitCode;
        if ( _settings._pTerminate != nullptr )
            _settings._pTerminate( exitCode );
        else
            Process::exitImmediately( exitCode ); // 정리 없이 — `std::_Exit` 는 Windows 에서 DLL 분리 처리(모듈 정적 소멸자)를 이 스레드에서 돌린다
    }

    SW_DEV_COMMAND( AutomationHang, "automation.hang", "automation.hang <seconds>", "Block the calling game thread for that many seconds (hang watchdog checks)",
                    &AutomationHangCommandInternal::runHang );
} // namespace sw
