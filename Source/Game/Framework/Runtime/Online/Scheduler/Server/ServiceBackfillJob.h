/**
 * @file ServiceBackfillJob.h
 * @brief 백필(`ServiceBackfillRecord`)을 예약 회차로 돌리는 서비스 쪽 앞입니다.
 * @details 예약 테이블에 구간 작업을 올리고, 회차를 차지한 서버 하나가 저장소에 쪽 하나씩 맡긴다. 쪽이 남으면 같은 회차를 들고 다음 틱에 잇고,
 *          배포 창 때문에 처음부터 다시 돌 바퀴는 다음 회차에 맡긴다. 끝 표지를 본 서버는 저장소 일 없이 회차를 돌려준다. 서버마다 돌리면 같은 쪽을 겹쳐 훑고 진행 쓰기가 서로 Conflict 로 진다.
 *          서비스의 틱 스레드에서만 쓴다. 예약 테이블이 이 객체의 함수를 부르므로 옮기지 않는다(서비스 멤버로 둔다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CoreFwd.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

namespace sw
{
    /**
     * @class ServiceBackfillJob
     * @brief 백필 하나의 예약 회차 · 이어 돌기 · 끝 표지입니다.
     */
    class SW_GAME_API ServiceBackfillJob final
    {
    public:
        ServiceBackfillJob();

        ServiceBackfillJob( const ServiceBackfillJob& )            = delete;
        ServiceBackfillJob& operator=( const ServiceBackfillJob& ) = delete;

        /** @brief 예약 테이블에 @p pJobID 를 @p interval 마다 올립니다. 올리지 못하면 오류 로그를 남기고 false 이다. @p pJobID 는 정적 글이어야 한다. */
        [[nodiscard]] bool initialize( ServiceScheduler& scheduler, const utf8* pJobID, Duration interval );
        /** @brief 도는 표시를 내립니다. 맡긴 일은 서비스가 `ServiceStoreTracker` 로 거둔다. */
        void shutdown();

        /**
         * @brief 돌 차례면 @p runPage 를 저장소 스레드에 맡깁니다. @p runPage 는 `ServiceStoreResult( IServiceStoreConnection&, ServiceBackfillReport& outReport )` 이고 값으로 잡은 것만 쓴다.
         * @details 쪽을 만드는 값(훅 목록 같은 것)을 차례가 아닐 때 복사하지 않도록, 부르는 쪽은 `tryStart` 로 먼저 묻고 람다를 만든다.
         */
        template <typename TRunPage>
        void start( ServiceStoreTracker& store, TRunPage&& runPage )
        {
            store.submit( [runPage = std::forward<TRunPage>( runPage )]( IServiceStoreConnection& connection ) mutable
            {
                ServiceStoreRead<ServiceBackfillReport> read;
                read._result = runPage( connection, read._value );
                return read;
            }, [this]( const ServiceStoreRead<ServiceBackfillReport>& read, ServiceStoreCompletion completion )
            { complete( read._result, read._value, completion ); } );
        }

        /** @brief 저장소가 있고 회차를 들었으며 도는 중이 아니면 시작 표시를 하고 true 입니다. 참이면 같은 틱에 `start` 를 부른다. */
        [[nodiscard]] bool tryStart( const ServiceStoreTracker& store, UnixMilliseconds now );

    private:
        void onScheduledRun( const ScheduledRun& run );
        void complete( ServiceStoreResult result, const ServiceBackfillReport& report, ServiceStoreCompletion completion );

    private:
        ServicePeriodicJob _job; ///< 주기 없이 예약 회차(`holdRun`)와 남은 것 잇기(`request`)로만 돈다
        ServiceScheduler*  _pScheduler;
        const utf8*        _pJobID;
        uint8              _bDone; ///< 이 서버가 끝 표지를 봤다
    };
} // namespace sw
