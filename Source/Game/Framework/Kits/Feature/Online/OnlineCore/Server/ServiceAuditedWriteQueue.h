/**
 * @file ServiceAuditedWriteQueue.h
 * @brief 운영 변경(감사 붙은 쓰기)의 요청 태그별 완료 큐입니다. 저장소에 맡기고, 결과를 서비스 결과로 바꿔 쌓고, 커밋됐을 때만 부르는 쪽의 후속(다시 읽기 · 버스 알림)을 부릅니다.
 * @details - 감사 줄과 허락 가드는 `ServiceAuditedWrite::commit` 안에 있다. 이 큐는 그 앞뒤 순서(거절 → 맡김 → 완료 push → Ok 일 때만 후속)만 한 곳에 둔다.
 *          - 완료는 `OnlineServiceCompletion<TResult>`(요청 태그 + 서비스 결과)다. 같은 프로세스는 `takeCompletions`, GM 창(`I*Control`)은 `pollControlCompletions` 로 받는다.
 *          - 완료 람다가 이 큐의 주소를 잡는다. 큐를 든 서비스는 맡긴 저장소 일이 다 거둬질 때까지 살아 있어야 한다(`ServiceStoreTracker` 와 같은 계약). 서비스 스레드 하나에서만 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

namespace sw
{
    /** @brief 감사 붙은 쓰기의 완료 큐입니다. @p TResult 는 서비스의 결과 열거(`LiveOpsResult` 등)다. */
    template <typename TResult>
    class ServiceAuditedWriteQueue
    {
    public:
        using Completion    = OnlineServiceCompletion<TResult>;
        using ServiceResult = OnlineServiceResult<TResult>;

        ServiceAuditedWriteQueue()
            : _completionBuffer{}
        {
        }

        ServiceAuditedWriteQueue( const ServiceAuditedWriteQueue& )            = delete;
        ServiceAuditedWriteQueue& operator=( const ServiceAuditedWriteQueue& ) = delete;

        /** @brief 저장소에 가지 않은 요청(규칙 위반 · 깨진 키)을 `kInvalidRequest` 로 끝냅니다. */
        void rejectInvalid( uint64 requestTag ) { _completionBuffer.push( Completion{ requestTag, ServiceResult::fail( OnlineError::kInvalidRequest ) } ); }

        /** @brief @p job 을 @p store 에 맡깁니다. 끝나면 완료를 쌓고, 커밋됐을 때만 @p onCommitted() 를 부릅니다. */
        template <typename TOnCommitted>
        void submit( ServiceStoreTracker& store, ServiceAuditedWrite&& job, uint64 requestTag, TOnCommitted&& onCommitted )
        {
            store.submit( [pendingJob = std::move( job )]( IServiceStoreConnection& connection )
            { return pendingJob.commit( connection ); },
                          [this, requestTag, onCommitted = std::forward<TOnCommitted>( onCommitted )]( ServiceAuditedWriteResult result )
            {
                _completionBuffer.push( Completion{ requestTag, ServiceResult::fail( ServiceAuditedWrite::toErrorCode( result ) ) } ); // `fail( kOk )` 는 Ok 결과다
                if ( result == ServiceAuditedWriteResult::Ok )
                    onCommitted();
            } );
        }

        void takeCompletions( vector<Completion>& outListCompletion ) { _completionBuffer.takeAll( outListCompletion ); }

        /**
         * @brief GM 창의 완료입니다. 변경은 Ok 아니면 공통 범주로 끝나므로 범주 코드만 넘깁니다.
         * @details 답할 호출이 없는 요청(`ServiceControlCompletion::kUntrackedRequest`)은 넘기지 않고, 졌으면 경고로 남긴다.
         */
        void pollControlCompletions( vector<ServiceControlCompletion>& outListCompletion )
        {
            vector<Completion> listCompletion;
            _completionBuffer.takeAll( listCompletion );
            for ( const Completion& completion : listCompletion )
            {
                if ( completion._requestTag == ServiceControlCompletion::kUntrackedRequest )
                {
                    if ( completion._result._errorCode != OnlineError::kOk )
                        SW_LOG_WARNING_ID( "ServiceAuditedWriteQueue.UntrackedRequestFailed", "답을 기다리는 호출이 없는 운영 변경이 실패했다(오류 %#)", completion._result._errorCode );
                    continue;
                }
                outListCompletion.push_back( ServiceControlCompletion{ completion._requestTag, completion._result._errorCode } );
            }
        }

    private:
        EventBuffer<Completion> _completionBuffer;
    };
} // namespace sw
