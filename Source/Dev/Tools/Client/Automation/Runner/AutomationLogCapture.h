/**
 * @file AutomationLogCapture.h
 * @brief 자동화 시나리오 동안 남은 로그 줄을 모읍니다. `<ExpectLog>` 가 이것으로 줄을 셉니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/LogRecord.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationTimeline.h"

namespace sw
{
    struct AutomationLogCheckResult;

    class AutomationLogPolicy;

    /** @struct AutomationLogLine @brief 시나리오 동안 남은 로그 한 줄(`ExpectLog` 가 세고 로그 게이트가 본다)입니다. */
    struct AutomationLogLine
    {
        string   _message{};
        string   _id{}; ///< 줄의 종류 id(`SW_LOG_WARNING_ID`). id 없이 남긴 줄은 빈 글 — 허용 목록으로 가릴 수 없다
        uint32   _frameIndex{ 0 };
        LogLevel _level{ LogLevel::Info };
        uint8    _bRunnerLine{ SW_FALSE }; ///< 실행기 자신의 줄([Scenario])이다 — `containsLine` 만 보지 않는다
    };

    /**
     * @class AutomationLogCapture
     * @brief 전역 로그 리스너를 등록해 시나리오 동안의 로그 줄을 프레임 번호와 함께 모읍니다(`AutomationRunner` 의 값 멤버).
     * @details 로그는 아무 스레드에서나 오므로 목록은 잠금으로 보호한다. 줄의 프레임은 받은 순간이 아니라 남긴 순번(`LogEvent::Metadata::_sequence`)으로 정한다 — 미룬 줄이 다음 프레임의 줄로 세어지지 않는다.
     *          실행기 자신의 줄(`[Scenario]`)도 모아 id 로 센다(`Automation.HeldClockFrame`). 로그 게이트는 그 줄도 다른 줄처럼 id 로 판정한다.
     *          리스너가 `this` 를 가리키므로 복사 · 이동하지 않는다.
     */
    class SW_DEV_TOOLS_API AutomationLogCapture final : public IAutomationLogCounter
    {
    public:
        /** @brief 시나리오 동안 모으는 로그 줄 상한입니다. 넘친 줄은 수만 세고, 그 수가 있으면 로그 게이트가 진다. */
        static constexpr size_t kMaxLogLine = 20000;

        /** @param maxLogLine 모을 줄 상한입니다(테스트가 넘침을 작은 수로 본다). */
        explicit AutomationLogCapture( size_t maxLogLine = kMaxLogLine );
        /** @brief 아직 등록돼 있으면 리스너를 해제합니다. */
        ~AutomationLogCapture() override;

        AutomationLogCapture( const AutomationLogCapture& )            = delete;
        AutomationLogCapture& operator=( const AutomationLogCapture& ) = delete;

        /** @brief 전역 로그 리스너를 등록해 모으기 시작합니다. */
        void start();
        /** @brief 리스너를 해제합니다. 모은 줄은 그대로 둡니다. 이미 멈췄으면 아무것도 하지 않습니다. */
        void stop();

        /** @brief 이후 남는 줄에 적을 시나리오 프레임 번호입니다(게임 스레드가 프레임 시작에 정한다). */
        void setFrameIndex( uint32 frameIndex );
        /**
         * @brief 프레임 @p sinceFrame 이후 줄 가운데 종류 id 가 @p id 이고 본문이 @p contains 를 담은 줄 수입니다(@p contains 가 비면 id 만 본다).
         * @details 사건은 id 로 센다 — 문구가 바뀌어도 같은 사건을 센다. @p contains 는 그 사건의 값(경로 · 수)을 좁히는 데만 쓴다.
         */
        uint32 countLinesWithID( const string& id, const string& contains, uint32 sinceFrame ) const;
        /** @brief 감시 값 `Log.Count` 의 창구입니다 — 시작부터 종류 id 가 @p id 인 줄 수(`countLinesWithID` 와 같은 셈). */
        [[nodiscard]] uint32 countLogLinesWithID( string_view id ) const override { return countLinesWithID( string( id ), string{}, 0 ); }
        /** @brief 모은 줄을 모두 @p policy 로 판정해 처리하지 않은 줄 · 허용 항목이 맞은 id 를 돌려줍니다. 상한을 넘어 버린 줄이 있으면 그 수를 처리하지 않은 줄 하나로 더합니다. */
        [[nodiscard]] AutomationLogCheckResult evaluateLines( const AutomationLogPolicy& policy ) const;
        /** @brief 모은 줄 가운데 @p needle 을 담은 줄이 있으면 true 입니다(프레임 무관). */
        bool containsLine( string_view needle ) const;
        /** @brief 지금까지 모은 Warning · Error 줄 수입니다(허용 판정 전 — 진행 표시용, 판정은 `evaluateLines`). 아무 스레드에서나 읽는다. */
        uint32 getWarningErrorCount() const { return _warningErrorCount.load( std::memory_order_relaxed ); }
        /** @brief 앞서 부른 뒤로(프레임 하나) 줄이 가장 오래 끊긴 구간을 꺼내고 지금부터 다시 잽니다. 모으는 중이 아니거나 @p bKeep 이 false 면 빈 구간입니다(`AutomationLogGapTracker::finishFrame`). */
        [[nodiscard]] AutomationLogGap takeLongestGap( bool bKeep );

    private:
        /** @brief 프레임 하나가 시작된 순간의 다음 순번입니다. */
        struct FrameStart
        {
            uint64 _firstSequence{ 0 };
            uint32 _frameIndex{ 0 };
        };

        void onLogWritten( const LogEntry& entry );
        /** @brief 순번 @p sequence 인 줄을 남긴 프레임입니다. 첫 프레임 앞이면 0 입니다. */
        uint32 findFrameIndex( uint64 sequence ) const SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex                          _mutex;
        vector<AutomationLogLine> _listLogLine SW_GUARDED_BY( _mutex ); ///< 시나리오 동안 남은 로그(상한 `_maxLogLine`) — 로그를 쓴 스레드가 넣는다
        Subscription                           _listenerSubscription;   ///< 전역 로그 리스너 구독(`start` ~ `stop`). 비어 있으면 듣지 않는다
        vector<FrameStart> _listFrameStart     SW_GUARDED_BY( _mutex ); ///< 프레임이 바뀔 때마다 하나(순번 순서) — 늦게 온 줄도 남긴 프레임을 찾는다
        uint32 _droppedLineCount               SW_GUARDED_BY( _mutex ); ///< 상한에 막혀 버린 줄 수(0 이 아니면 로그 게이트가 진다)
        AutomationLogGapTracker _gapTracker    SW_GUARDED_BY( _mutex ); ///< 줄이 끊긴 구간(긴 프레임의 까닭 — `takeLongestGap`)
        size_t                                 _maxLogLine;
        atomic<uint32>                         _warningErrorCount; ///< 모은 Warning · Error 줄 수(로그를 쓴 스레드가 올린다, 상한 없이 센다)
    };
} // namespace sw
