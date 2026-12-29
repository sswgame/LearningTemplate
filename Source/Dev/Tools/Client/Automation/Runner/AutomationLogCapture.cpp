#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogCapture.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    namespace
    {
        struct AutomationLogCaptureInternal
        {
            /**
             * @brief 감시 값 `Log.Count` 입니다. 실행기가 모은 줄 가운데 종류 id 가 key 인 줄 수 — 로그로만 드러나는 비동기 사건(GPU 메시지 되읽기)을 고정 대기 없이 `<WaitUntil>` 로 기다린다.
             * @details 수집기는 실행기의 값 멤버라 감시 값 문맥으로 받는다(`AutomationWatchQuery::_pLogCounter`) — 전역 수집기를 찾지 않는다. 문맥이 없으면(녹화기) 값이 없다.
             */
            [[nodiscard]] static bool tryGetLogCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                if ( query._pLogCounter == nullptr )
                {
                    outValue.setText( "no scenario run is collecting log lines here" );
                    return false;
                }
                outValue.setNumber( query._pLogCounter->countLogLinesWithID( query._key ) );
                return true;
            }
        };
    } // namespace

    // 그리며 기다린다: 기다리는 줄을 렌더 스레드가 그린 프레임에서 남길 수 있다(GPU 메시지 되읽기 · `RHIContractCheck.Done`). 그리지 않는 프레임으로 기다리면 그 줄이 오지 않는다.
    // `Render` 가 아니라 `DrawnFrame` 이다: 줄 수는 CPU 가 세고, 같은 줄을 세는 `<ExpectLog>` 도 백엔드 판정이 아니다. `Render` 이던 때는 게임 규칙 줄을 세는 시나리오 10 개가 이 한 줄로 네 백엔드에서 돌았다.
    // 렌더러 · GPU 가 남기는 줄을 보는 시나리오(GPU 메시지 · RHI 계약)는 그 백엔드 감시 값(`RHI.*` · `GPU.*`)을 함께 읽어 모든 백엔드에서 돈다.
    SW_AUTOMATION_QUERY_WATCH( logCount, "Log.Count", "Log lines whose log id is key, collected since the scenario started (the same lines <ExpectLog> counts)", &AutomationLogCaptureInternal::tryGetLogCount,
                               false, true, DrawnFrame );
    // 같은 수를 Simulation 으로 읽는다: 게임 스레드가 남기는 줄(넷 세션 사건 · 온라인 응답)의 대기가 그리지 않고 배속을 받는다(여러 프로세스 시나리오는 장벽이 가장 느린 프로세스에 묶는다).
    // 렌더 스레드가 남기는 줄을 이것으로 기다리면 시한 뒤 그려 보기가 `WatchSourceMismatch` 로 진다.
    SW_AUTOMATION_QUERY_WATCH( logSimulationCount, "Log.SimulationCount", "Log.Count for lines a game step writes: the same count, waited for without drawing", &AutomationLogCaptureInternal::tryGetLogCount,
                               false, true, Simulation );

    AutomationLogCapture::AutomationLogCapture( size_t maxLogLine )
        : _mutex{}
        , _listLogLine{}
        , _listenerSubscription{}
        , _listFrameStart{}
        , _droppedLineCount{ 0 }
        , _gapTracker{}
        , _maxLogLine{ maxLogLine }
        , _warningErrorCount{ 0 }
    {
    }

    AutomationLogCapture::~AutomationLogCapture()
    {
        stop();
    }

    void AutomationLogCapture::start()
    {
        if ( _listenerSubscription.isActive() )
            return;
        {
            scoped_lock<mutex> lock{ _mutex };
            _gapTracker.start( MonotonicClock::now() );
        }
        _listenerSubscription = Logger::registerGlobalListener( SW_DELEGATE_METHOD( LogWrittenDelegate, &AutomationLogCapture::onLogWritten, this ) );
    }

    void AutomationLogCapture::stop()
    {
        _listenerSubscription.reset();
    }

    void AutomationLogCapture::setFrameIndex( uint32 frameIndex )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _listFrameStart.empty() || _listFrameStart.back()._frameIndex != frameIndex )
            _listFrameStart.push_back( FrameStart{ LogEvent::Metadata::getNextSequence(), frameIndex } );
    }

    uint32 AutomationLogCapture::countLinesWithID( const string& id, const string& contains, uint32 sinceFrame ) const
    {
        uint32             matchCount = 0;
        scoped_lock<mutex> lock{ _mutex };
        for ( const AutomationLogLine& line : _listLogLine )
        {
            const bool bMatch = line._frameIndex >= sinceFrame && line._id == id && ( contains.empty() || line._message.find( contains ) != string::npos );
            if ( bMatch )
                ++matchCount;
        }
        return matchCount;
    }

    AutomationLogCheckResult AutomationLogCapture::evaluateLines( const AutomationLogPolicy& policy ) const
    {
        AutomationLogCheckResult result;
        scoped_lock<mutex>       lock{ _mutex };
        for ( const AutomationLogLine& line : _listLogLine )
        {
            policy.evaluate( line._level, line._id, line._message, result );
        }
        if ( _droppedLineCount > 0 )
        {
            // 상한 뒤의 줄은 보지 못했다. 그 안에 처리하지 않은 경고 · 오류가 있을 수 있으니 통과로 치지 않는다.
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( result._listUnhandled, "[Error] (id=Automation.LogCaptureOverflow) %# log line(s) past the %#-line capture limit were not evaluated", _droppedLineCount, static_cast<uint32>( _maxLogLine ) );
        }
        return result;
    }

    bool AutomationLogCapture::containsLine( string_view needle ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        // 실행기 줄은 다른 줄의 글을 옮겨 적을 수 있다(실패 보고) — 그 사건이 남은 것으로 치지 않는다.
        return ContainerUtil::containsIf( _listLogLine, [&]( const AutomationLogLine& line )
        { return line._bRunnerLine == SW_FALSE && string_view( line._message ).find( needle ) != string_view::npos; } );
    }

    uint32 AutomationLogCapture::findFrameIndex( uint64 sequence ) const
    {
        // 거의 모든 줄이 마지막 프레임의 것이라 뒤에서부터 본다.
        for ( size_t index = _listFrameStart.size(); index > 0; --index )
        {
            const FrameStart& start = _listFrameStart[index - 1];
            if ( start._firstSequence <= sequence )
                return start._frameIndex;
        }
        return 0;
    }

    AutomationLogGap AutomationLogCapture::takeLongestGap( bool bKeep )
    {
        if ( _listenerSubscription.isActive() == false )
            return {};
        scoped_lock<mutex> lock{ _mutex };
        return _gapTracker.finishFrame( MonotonicClock::now(), bKeep );
    }

    void AutomationLogCapture::onLogWritten( const LogEntry& entry )
    {
        // 시나리오 안에서 도는 단위 테스트(에디터 자체 테스트 `<EditorSelfTest>`)의 케이스가 기대한 줄은 그 케이스가 판정한다 — 두 번 세지 않는다.
        if ( test::TestRunner::isExpectedLog( entry._pID ) )
            return;
        // 실행기 자신의 줄([Scenario])도 모은다. ExpectLog 는 id 로 세므로 실패 줄(Automation.EvaluationWarning)이 단언 문구를 되풀이해도 다른 id 를 맞추지 않고,
        // 실행기 사건(Automation.HeldClockFrame)은 셀 수 있어야 한다. 로그 게이트는 이 줄도 id 로 판정한다(`AutomationLogPolicy::kArrRunnerDeclaredID`).
        const bool bRunnerLine     = AutomationLogPolicy::isRunnerMessage( string_view{ entry._message } );
        const bool bWarningOrError = entry._level == LogLevel::Warning || entry._level == LogLevel::Error;
        if ( bRunnerLine == false && bWarningOrError )
            (void)_warningErrorCount.fetch_add( 1, std::memory_order_relaxed ); // 진행 표시용 수 — 판정은 끝의 로그 게이트(`evaluateLines`)가 한다
        // 글 복사는 잠금 밖에서 한다 — 모든 스레드의 로그가 이 잠금을 지나므로 잠금 안은 순번 조회와 넣기만 둔다.
        AutomationLogLine line{};
        line._message     = entry._message;
        line._id          = entry._pID != nullptr ? entry._pID : "";
        line._level       = entry._level;
        line._bRunnerLine = bRunnerLine ? SW_TRUE : SW_FALSE;
        scoped_lock<mutex> lock{ _mutex };
        _gapTracker.recordLine( line._id, MonotonicClock::now() );
        if ( _listLogLine.size() >= _maxLogLine )
        {
            ++_droppedLineCount; // 버린 줄은 판정하지 못했다 — `evaluateLines` 가 게이트를 지운다
            return;
        }
        line._frameIndex = findFrameIndex( entry._metadata._sequence );
        _listLogLine.push_back( std::move( line ) );
    }
} // namespace sw
