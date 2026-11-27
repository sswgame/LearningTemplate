/**
 * @file ServiceStoreUtil.h
 * @brief 서비스 저장소를 쓰는 쪽의 공통 도우미입니다. 종료할 때 요청한 저장 작업을 시간 제한 안에서 회수하는 대기를 제공합니다.
 */
#pragma once
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Time/MonotonicClock.h"

#include "GameFramework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "GameFramework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "GameFramework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    /** @brief 서비스 저장소 사용 쪽 도우미입니다. */
    struct ServiceStoreUtil
    {
        /** @brief 종료 대기의 시간 제한(ms)입니다. 넘기면 남은 작업은 호출부가 실패로 정리한다. */
        static constexpr int64 kShutdownWaitMilliseconds = 5000;
        /** @brief 회수한 완료가 없을 때 다음 회수까지 쉬는 시간(1 ms)입니다. */
        static constexpr int64 kIdlePollSleepNanoseconds = constant::time::kNanosecondsPerMillisecond;

        /**
         * @brief @p isIdle() 이 true 가 되거나 시간 제한이 지날 때까지 @p pStore 의 완료를 거둡니다. @p pStore 가 null 이면 바로 돌아갑니다.
         * @details 걸음마다 @p onPoll() 을 먼저 부른 뒤 `pollCompletions` 를 부르고, 회수한 것이 없으면 1 ms 쉰다.
         *          @p onPoll 은 저장소 완료 말고도 거둘 것이 있는 서비스(영수증 검증 등)가 넘긴다. 남은 작업의 정리와 오류 로그는 호출부가 한다.
         * @code
         *     ServiceStoreUtil::flushUntilIdle( _pStore, [this]() { return _calls.isEmpty(); }, [this]() { pollReceipts(); } );
         * @endcode
         */
        template <typename TIsIdle, typename TPoll>
        static void flushUntilIdle( ServiceStore* pStore, TIsIdle&& isIdle, TPoll&& onPoll )
        {
            if ( pStore == nullptr )
                return;
            const Deadline deadline = Deadline::afterMilliseconds( kShutdownWaitMilliseconds );
            while ( isIdle() == false && deadline.isExpired() == false )
            {
                onPoll();
                if ( pStore->pollCompletions() == 0 )
                    MonotonicClock::sleepUntilNanoseconds( MonotonicClock::nowNanoseconds() + kIdlePollSleepNanoseconds );
            }
        }

        /**
         * @brief @p table 에서 @p prefix 로 시작하는 레코드를 모두 지웁니다(읽은 버전 조건, 한 트랜잭션에 한 쪽씩). 저장소 스레드에서 부릅니다.
         * @return 다 지웠으면 Ok, 그사이 바뀐 레코드가 있으면 Conflict, 저장소 문제면 그 결과입니다. 탈퇴 정리 훅(`IAfterDeleteAccount`)이 계정 접두어 표에 씁니다.
         */
        [[nodiscard]] static ServiceStoreResult erasePrefix( IServiceStoreConnection& connection, const hashed_string& table, string_view prefix )
        {
            constexpr int32 kPageSize = 32;
            while ( true )
            {
                vector<ServiceRecord>    listRecord;
                const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, table, prefix, "", kPageSize, false, listRecord )._result;
                if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
                    return listed;
                ServiceTransaction transaction;
                for ( const ServiceRecord& record : listRecord )
                {
                    transaction.erase( table, record._key, record._version );
                }
                const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
                if ( committed != ServiceStoreResult::Ok )
                    return committed;
            }
        }

        /** @brief 저장소 완료만 회수하는 `flushUntilIdle` 입니다. */
        template <typename TIsIdle>
        static void flushUntilIdle( ServiceStore* pStore, TIsIdle&& isIdle )
        {
            flushUntilIdle( pStore, isIdle, []() {} );
        }
    };
} // namespace sw
