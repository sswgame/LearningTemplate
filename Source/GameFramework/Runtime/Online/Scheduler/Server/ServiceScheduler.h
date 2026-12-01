/**
 * @file ServiceScheduler.h
 * @brief 일일, 주간, 기간 작업입니다. 회차마다 서버 여럿 중 정확히 하나가 실행합니다(저장소의 "없어야 한다" 조건으로 회차를 차지한다). 시각은 UTC 벽시계 밀리초를 넘겨받습니다.
 * @details - 회차는 일정이 정한 시각이다(일일 HH:MM, 주간 요일 + HH:MM, 기간 [시작, 끝) 한 번). 서버가 꺼져 지나친 회차는 가장 최근 하나만 실행한다(밀린 일일 보상을 7 번 주지 않는다).
 *          - 차지 레코드 테이블은 `service_schedule` 이고 키 `<작업 id>/<회차 시각 16 진>` 에 {서버 id, 시작, 끝, 상태} 를 둔다. 실행하던 서버가 죽으면 `_leaseMs` 뒤 다른 서버가 이어받는다(버전 조건).
 *            그래서 처리기는 멱등이어야 한다(원장 분개 키에 회차를 넣는다. 예: `sched.daily_reward/<회차>`).
 *          - 처리기는 서비스 스레드(`pollCompletions` 를 부르는 스레드)에서 불리고, 저장 일은 스스로 맡긴다. 끝나면 `completeRun` 으로 알린다.
 *          - 차지 작업의 `complete` 가 이 객체를 부르므로, 저장소의 완료를 모두 회수하거나 저장소를 먼저 종료한 뒤에 이 객체를 지운다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/ExponentialBackoff.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Online/Store/Server/ServiceStoreTracker.h"
#include "GameFramework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "GameFramework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

namespace sw
{
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 회차 하나의 상태입니다. */
    ENUM()
    enum class ServiceScheduleRunState : uint8
    {
        Running = 0,
        Succeeded,
        Failed
    };

    /** @brief 회차 하나의 차지 레코드(`service_schedule`, 키 `<작업 id>/<회차 시각 16 진>`)입니다. */
    REFLECT()
    struct ServiceScheduleRunRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _serverID{ 0 };
        PROPERTY( Name = "_startMs" )
        UnixMilliseconds _start{};
        PROPERTY( Name = "_endMs" )
        UnixMilliseconds _end{};
        PROPERTY()
        ServiceScheduleRunState _state{ ServiceScheduleRunState::Running };

        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

namespace sw
{
    class ServiceStore;

    /** @brief 일정 종류입니다. */
    enum class ScheduleKind : uint8
    {
        Daily = 0,
        Weekly,
        Window,
        Interval ///< `_intervalMs` 마다(UTC 0 기준의 배수 시각). 만료 정리처럼 하루보다 잦은 일이다
    };
} // namespace sw

namespace sw
{
    /** @brief 작업 하나의 일정입니다. */
    struct ScheduleDef
    {
        string           _jobID{}; ///< `[0-9a-z_.]`
        UnixMilliseconds _windowStart{};
        UnixMilliseconds _windowEnd{};
        int64            _leaseMs{ 10 * constant::time::kSecondsPerMinute * constant::time::kMillisecondsPerSecond };
        int32            _minuteOfDay{ 0 }; ///< UTC 0..1439
        int32            _dayOfWeek{ 0 };   ///< Weekly 에서 쓴다. 0 은 월요일(ISO)
        int64            _intervalMs{ 0 };  ///< Interval — 1 분 이상
        ScheduleKind     _kind{ ScheduleKind::Daily };
    };
} // namespace sw

namespace sw
{
    /** @brief 차지한 회차 하나입니다. */
    struct ScheduledRun
    {
        string           _jobID{};
        UnixMilliseconds _occurrenceMs{ 0 }; ///< 회차의 정한 시각
        uint64           _runToken{ 0 };     ///< `completeRun` 에 돌려준다(차지 레코드의 버전)
    };
} // namespace sw

namespace sw
{
    /** @brief 회차를 차지했을 때 부르는 함수입니다(`ServiceScheduler::registerJob`). 주인은 작업을 등록한 동안 살아 있어야 한다. */
    using ScheduledJobFunction = Delegate<void( const ScheduledRun& run )>;
} // namespace sw

namespace sw
{
    /**
     * @class ServiceScheduler
     * @brief 서버 하나의 예약 작업 표입니다. 서비스 스레드 하나가 `tick` 한다.
     */
    class SW_GF_API ServiceScheduler
    {
    public:
        ServiceScheduler();
        ~ServiceScheduler();

        ServiceScheduler( const ServiceScheduler& )            = delete;
        ServiceScheduler& operator=( const ServiceScheduler& ) = delete;

        void initialize( ServiceStore& store, uint64 serverID );
        /** @brief 차지 레코드의 TTL(밀리초)을 알립니다. 0 이면 지우지 않는다. 이보다 긴 구간 작업(`Window`)은 등록을 거절한다 — 구간 안에서 레코드가 지워지면 다시 돈다. */
        void setRunTTLMs( int64 runTTLMs ) { _runTTLMs = runTTLMs; }
        void shutdown();

        /** @brief 작업을 등록합니다. 일정이 틀리면(작업 id 문자, 시각 범위, 임대) 경고를 남기고 등록하지 않습니다. 등록했으면 true 입니다. */
        [[nodiscard]] bool registerJob( const ScheduleDef& definition, const ScheduledJobFunction& function );
        /** @brief 회차가 된 작업을 저장소에서 차지해 보고, 차지한 것만 처리기를 부릅니다. 차지는 저장소 작업이라 결과는 다음 `pollCompletions` 에서 옵니다. */
        void update( UnixMilliseconds nowMs );
        /** @brief 처리기가 일을 마쳤음을 차지 레코드에 적습니다(끝 시각은 마지막 `tick` 시각. 임대가 지나 다른 서버가 이어받았으면 적지 않는다). */
        void completeRun( const ScheduledRun& run, bool bSucceeded );

        /** @brief 저장소에 요청해 아직 회수하지 않은 작업의 수입니다. */
        int32 getPendingJobCount() const { return _store.getOpenCount(); }

        /** @brief @p now 직전(포함)의 회차 시각(유닉스 밀리초)입니다(테스트 · 표시). 없으면 없음입니다. */
        static optional<int64>                                     computeLatestOccurrence( const ScheduleDef& definition, UnixMilliseconds now );
        static bool                                                isValidDefinition( const ScheduleDef& definition );
        static const ServiceRecordTable<ServiceScheduleRunRecord>& getTable(); ///< "service_schedule"
        /**
         * @brief 차지 레코드의 TTL 규칙입니다(TTL 색인 `service_schedule_expiry` + 옛 레코드 백필). 회차마다 하나씩 쌓이는 표다 — 1 분 간격 작업이면 해에 50 만 줄이다.
         * @details 지난 회차는 다시 차지하지 않으므로(가장 늦은 회차만 본다) 기간이 지난 레코드는 멱등의 근거가 아니다. 구간 작업은 `setRunTTLMs` 가 막는다.
         */
        static ServiceTTLRule makeRunTTLRule( int64 expireAfterMs );

    private:
        /** @brief 차지 일의 결과입니다. */
        enum class ClaimResult : uint8
        {
            Claimed = 0, ///< 이 서버가 돈다
            Finished,    ///< 이미 누군가 끝냈다
            Busy,        ///< 다른 서버가 실행하는 중. 임대가 지나면 다시 본다
            Retry        ///< 저장소에 닿지 못했다
        };

        static constexpr Duration kFirstRetryDelay = Duration::fromSeconds( 5 );
        static constexpr Duration kMaxRetryDelay   = Duration::fromSeconds( 60 );

        struct Job
        {
            ScheduleDef          _definition{};
            ScheduledJobFunction _function{};
            int64                _handledOccurrenceMs{ constant::invalid_index::kInt64 }; ///< 이 서버가 돌았거나 끝난 것을 본 마지막 회차
            int64                _retryOccurrenceMs{ constant::invalid_index::kInt64 };   ///< `_retryAt` 가 가리키는 회차
            UnixMilliseconds     _retryAt{};
            ExponentialBackoff   _retryBackoff{ ExponentialBackoff::createWithRandomSeed( kFirstRetryDelay ) }; ///< 저장소에 닿지 못할 때의 간격
            uint8                _bClaimPending{ SW_FALSE };
        };

        /** @brief 차지 일이 완료로 넘기는 값입니다. */
        struct ClaimReport
        {
            uint64           _runToken{ 0 };
            UnixMilliseconds _retryAt{}; ///< Busy 일 때만 — 다른 서버의 임대가 끝나는 시각이다
            ClaimResult      _result{ ClaimResult::Retry };
        };

        /** @brief 회차 하나를 차지해 봅니다(저장소 스레드). */
        static ClaimReport claimOccurrence( IServiceStoreConnection& connection, const string& jobID, int64 occurrenceMs, uint64 serverID, UnixMilliseconds now, int64 leaseMs );
        /** @brief 차지한 회차의 끝을 적습니다(저장소 스레드, 버전 조건 — 이어받긴 레코드는 건드리지 않는다). */
        static ServiceStoreResult writeFinish( IServiceStoreConnection& connection, const ScheduledRun& run, uint64 serverID, bool bSucceeded, UnixMilliseconds now );
        void                      onClaimCompleted( size_t jobIndex, int64 occurrenceMs, ClaimResult result, uint64 runToken, UnixMilliseconds retryAt );

    private:
        vector<Job>         _listJob;
        uint64              _serverID;
        UnixMilliseconds    _lastTickMs;
        int64               _runTTLMs; ///< 차지 레코드의 TTL. 구간 작업의 길이를 막는다
        ServiceStoreTracker _store;    ///< 저장소에 맡긴 일의 앞이다
    };
} // namespace sw
