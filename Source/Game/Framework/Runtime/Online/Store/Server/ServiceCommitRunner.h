/**
 * @file ServiceCommitRunner.h
 * @brief 저장소 커밋의 유일한 길입니다 — 시도 함수를 받아 버전 충돌이면 다시 부르는 실행기와, 시도 하나가 쥐는 커밋할 수 있는 연결입니다.
 * @details 서비스가 "읽고, 판단하고, 커밋하고, 충돌이면 다시" 를 손 `for` 로 되풀이하면 상한 · 다 썼을 때의 답 · 로그가 자리마다 달라진다(로그인 재접속은 멀쩡한 세션을 InvalidToken 으로
 *          끊었고, 거래 복구는 닫지 못한 거래를 Ok 로 넘겼다). 그래서 연결의 `commit` 은 보호이고, 부를 수 있는 것은 이 실행기가 만든 `ServiceCommitAttempt` 와 `commitOnce` 뿐이다.
 *          Nakama `ExecuteInTx`(40xxx 오류면 5 번까지 클로저를 다시 부르고 마지막 오류를 돌려준다), Spanner `ReadWriteTransaction`(ABORTED 면 함수를 다시 부르고, 함수가 받는 트랜잭션에는 Commit 이 없다)과
 *          같은 모양이다. 시도 사이에 자지 않는다(Nakama 와 같다) — 저장소 스레드를 세우면 다른 일이 기다린다. 간격을 두는 다시 하기는 클라이언트의 `kBusy` 백오프가 맡는다.
 *
 *          규칙은 다음과 같다.
 *          - 판단에 쓰는 읽기는 시도 함수 안에서 한다. 시도마다 새 읽기 집합(`ServiceReadSetConnection`)이라 읽은 것이 모두 그 시도의 커밋 조건이다.
 *          - 시도 함수는 `optional<T>` 를 돌려준다 — 값이면 끝난 답이고, 비면 "다시"(충돌)다.
 *          - 다 썼을 때의 답은 하나다: 서비스 결과는 `OnlineError::kBusy`(커밋되지 않았으므로 멱등 키 없이도 다시 해도 된다), 저장소 · 원장 결과는 `Conflict`. 경고 로그는 실행기가 남긴다.
 *          - 적용됐는지 모르는 커밋(`Unavailable`)은 다시 하지 않는다. 멱등 기록이 있으면 `ServiceIdempotency::commit` · `LedgerStore::commitTransfer` 가 기록을 읽어 가린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include <utility>

namespace sw
{
    /**
     * @class ServiceCommitAttempt
     * @brief 시도 하나의 연결입니다. 읽기는 그 시도의 커밋 조건이 되고, 커밋할 수 있다. `ServiceCommitRunner` 만 만든다.
     */
    class SW_GAME_API ServiceCommitAttempt final : public IServiceStoreConnection
    {
    public:
        [[nodiscard]] ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override { return _readSet.readRecord( table, key, outRecord ); }
        void                             discardReadSet() override { _readSet.discardReadSet(); }
        /**
         * @brief 읽은 레코드를 조건으로 붙여 커밋합니다. `Conflict` 면 시도 함수는 빈 값을 돌려주어 다시 불리거나, 어긋난 쓰기 번호로 업무 답을 정합니다.
         * @details 결과 정보(어긋난 쓰기 번호)가 필요하면 `ServiceCommitRunner::commitOnce( attempt, transaction, &info )` 를 쓴다. 가상 함수에 기본 인자를 두면 부르는 형식의 값이 쓰여 두 번째 인자 있는 꼴은 보호 오버로드로 둔다.
         */
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction ) { return commit( transaction, nullptr ); }
        /**
         * @brief 커밋해 시도 함수의 답으로 바꿉니다. 충돌이면 빈 값(다시), Ok 면 @p okAnswer, 그 밖은 적용됐는지 모르므로 `kUnavailable` 입니다.
         * @details 커밋이 된 뒤에만 할 일(결과 모으기)이 있으면 답이 @p okAnswer 와 같은지 보고 한다.
         */
        template <typename T>
        [[nodiscard]] optional<T> commitAnswer( const ServiceTransaction& transaction, T okAnswer )
        {
            const ServiceStoreResult committed = commit( transaction );
            if ( committed == ServiceStoreResult::Conflict )
                return nullopt;
            if ( committed != ServiceStoreResult::Ok )
                return T::fail( OnlineError::kUnavailable );
            return okAnswer;
        }

    protected:
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override;
        [[nodiscard]] ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override;

    private:
        friend struct ServiceCommitRunner;

        explicit ServiceCommitAttempt( IServiceStoreConnection& connection )
            : _readSet{ connection }
        {
        }

    private:
        ServiceReadSetConnection _readSet;
    };

    /** @brief 커밋 실행기입니다(전부 static, 저장소 스레드에서 부른다). */
    struct SW_GAME_API ServiceCommitRunner
    {
        /** @brief 충돌이 상한까지 이어졌을 때의 답입니다. 서비스 결과(`OnlineServiceResult`)는 `kBusy` 다. 다른 결과 형식은 특수화한다. */
        template <typename T>
        struct ConflictResult
        {
            [[nodiscard]] static T make() { return T::fail( OnlineError::kBusy ); }
        };

        template <>
        struct ConflictResult<ServiceStoreResult>
        {
            [[nodiscard]] static ServiceStoreResult make() { return ServiceStoreResult::Conflict; }
        };

        static constexpr int32 kRemovalPageSize = 32; ///< `erasePrefix` 가 한 번에 읽어 지우는 줄 수

        /**
         * @brief @p attemptFunction( `ServiceCommitAttempt&` ) 을 값을 돌려줄 때까지(상한 `OnlineLimit::kMaxConflictRetry`) 부릅니다.
         * @param pName 로그에 적는 일 이름(`"Trade.Invite"`)
         */
        template <typename T, typename TAttemptFunction>
        [[nodiscard]] static T run( IServiceStoreConnection& connection, const utf8* pName, TAttemptFunction&& attemptFunction )
        {
            for ( int32 attemptIndex = 0; attemptIndex < OnlineLimit::kMaxConflictRetry; ++attemptIndex )
            {
                ServiceCommitAttempt attempt( connection );
                optional<T>          answer = attemptFunction( attempt );
                if ( answer.has_value() )
                    return std::move( *answer );
            }
            reportExhausted( pName );
            return ConflictResult<T>::make();
        }

        /**
         * @brief `run` 의 상태 열거 판입니다. @p attemptFunction( `ServiceCommitAttempt&` ) 이 `T` 를 돌려주고 `T::Conflict` 면 다시, 그 밖의 값은 끝난 답입니다.
         * @details `T` 는 `Conflict` 열거자가 있고 `ConflictResult<T>` 가 있는 상태 열거(`ServiceStoreResult` · `LedgerResult`)다. 시도마다 "Conflict 면 nullopt" 람다를 따로 쓰지 않는다.
         */
        template <typename T, typename TAttemptFunction>
        [[nodiscard]] static T runStatus( IServiceStoreConnection& connection, const utf8* pName, TAttemptFunction&& attemptFunction )
        {
            return run<T>( connection, pName,
                           [&attemptFunction]( ServiceCommitAttempt& attempt ) -> optional<T>
            {
                const T answer = attemptFunction( attempt );
                if ( answer == T::Conflict )
                    return nullopt;
                return answer;
            } );
        }

        /**
         * @brief 다시 하지 않는 커밋 하나입니다 — 충돌이 곧 답인 쓰기(차지 · 기대 버전을 받은 바꾸기)와 다음 회차가 다시 보는 정리에 씁니다.
         * @details 요청에 답하는 "읽고 판단하고 쓰기" 는 `run` 을 쓴다 — 여기서 충돌을 받으면 다시 읽을 길이 없다.
         *          `run` 의 시도 연결(`ServiceCommitAttempt`)을 넘기면 읽기 집합 조건을 붙인 시도 커밋이고, @p pOutInfo 로 어긋난 쓰기 번호 · 커밋 버전을 받는다.
         */
        [[nodiscard]] static ServiceStoreResult commitOnce( IServiceStoreConnection& connection, const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo = nullptr );

        /**
         * @brief 모아 쓰는 @p inoutTransaction 이 쓰기 @p nextWriteCount 개를 더 받으면 상한(`ServiceTransaction::kMaxWriteCount`)을 넘을 때 지금까지를 `commitOnce` 하고 비웁니다.
         * @return 더 받을 수 있으면 아무것도 하지 않고 Ok, 커밋했으면 그 결과입니다. 끝에 남은 쓰기는 `commitRemaining` 이 커밋한다.
         */
        [[nodiscard]] static ServiceStoreResult commitWhenFull( IServiceStoreConnection& connection, ServiceTransaction& inoutTransaction, size_t nextWriteCount = 1 );
        /** @brief 모아 쓴 @p transaction 의 남은 쓰기를 `commitOnce` 합니다. 비었으면 Ok 입니다. */
        [[nodiscard]] static ServiceStoreResult commitRemaining( IServiceStoreConnection& connection, const ServiceTransaction& transaction );

        /**
         * @brief @p table 에서 @p prefix 로 시작하는 레코드를 모두 지웁니다(읽은 버전 조건, 한 쪽씩 `commitOnce`). 저장소 스레드에서 부릅니다.
         * @return 다 지웠으면 Ok, 그사이 바뀐 레코드가 있으면 Conflict, 저장소 문제면 그 결과입니다. 탈퇴 정리 훅(`IAccountDeletionListener`)이 계정 접두어 표에 씁니다.
         */
        [[nodiscard]] static ServiceStoreResult erasePrefix( IServiceStoreConnection& connection, const hashed_string& table, string_view prefix );

        /**
         * @brief `erasePrefix` 와 같고, 지우는 줄마다 @p stageRow( `const ServiceRecord&`, `ServiceTransaction&` )가 짝 쓰기(만료 색인 · 역색인)를 같은 쪽 트랜잭션에 붙입니다.
         * @details 쪽 하나는 `kRemovalPageSize` 줄이다. 줄마다 짝 쓰기는 하나까지라 쪽의 쓰기가 상한(`ServiceTransaction::kMaxWriteCount`) 안이다.
         */
        template <typename TStageRow>
        [[nodiscard]] static ServiceStoreResult erasePrefix( IServiceStoreConnection& connection, const hashed_string& table, string_view prefix, TStageRow&& stageRow )
        {
            static_assert( kRemovalPageSize * 2 <= ServiceTransaction::kMaxWriteCount, "줄마다 짝 쓰기 하나를 더한 쪽이 쓰기 상한을 넘는다" );
            while ( true )
            {
                vector<ServiceRecord>    listRecord;
                const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, table, prefix, "", kRemovalPageSize, SortOrder::Ascending, listRecord )._result;
                if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
                    return listed;
                ServiceTransaction transaction;
                for ( const ServiceRecord& record : listRecord )
                {
                    transaction.erase( table, record._key, record._version );
                    stageRow( record, transaction );
                }
                const ServiceStoreResult committed = commitOnce( connection, transaction );
                if ( committed != ServiceStoreResult::Ok )
                    return committed;
            }
        }

    private:
        static void reportExhausted( const utf8* pName );
    };
} // namespace sw
