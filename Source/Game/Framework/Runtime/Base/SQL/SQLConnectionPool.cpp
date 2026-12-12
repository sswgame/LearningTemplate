#include "pch.h"

#include "Game/Framework/Runtime/Base/SQL/SQLConnectionPool.h"

#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/thread.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/ExponentialBackoff.h"
#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Base/GameFrameworkThreadAccess.h"
#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

#include <algorithm>
#include <chrono>

namespace sw
{
    namespace
    {
        struct SQLConnectionPoolInternal
        {
            static constexpr Duration kFirstRetryDelay = Duration::fromMilliseconds( 100 );
            static constexpr Duration kMaxRetryDelay   = Duration::fromSeconds( 5 );

            /** @brief 닫힌 연결입니다. 모든 호출이 ConnectionLost 를 반환하며, 다시 여는 중이거나 종료 중인 작업에 씁니다. */
            class ClosedConnection final : public ISQLConnection
            {
            public:
                SQLResult execute( string_view sql, const SQLValue* pParam, int32 paramCount, SQLRowSet* pOutRowSet ) override
                {
                    (void)sql;
                    (void)pParam;
                    (void)paramCount;
                    if ( pOutRowSet != nullptr )
                        pOutRowSet->clear();
                    return SQLResult::ConnectionLost;
                }

                SQLResult executeScript( string_view sql ) override
                {
                    (void)sql;
                    return SQLResult::ConnectionLost;
                }

                const SQLDialect& getDialect() const override
                {
                    static const SQLDialect s_dialect{};
                    return s_dialect;
                }

                const utf8* getLastErrorText() const override { return "connection is closed"; }
                bool        isAlive() const override { return false; }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    SQLConnectionPool::SQLConnectionPool()
        : _listWorker{}
        , _listQueuedJob{}
        , _listCompleted{}
        , _settings{}
        , _mutex{}
        , _jobReady{}
        , _jobDone{}
        , _pDriver{}
        , _pendingCount{ 0 }
        , _waiterCount{ 0 }
        , _bStopping{ SW_FALSE }
    {
    }

    SQLConnectionPool::~SQLConnectionPool()
    {
        shutdown();
        // 회수하지 않은 작업은 complete 없이 버린다. 맡긴 서비스가 먼저 종료되어 complete 가 가리킬 대상이 없기 때문이며, 메모리 구현도 같다.
        ScopedLock<mutex> lock{ _mutex };
        _listCompleted.clear();
    }

    expected<void> SQLConnectionPool::initialize( ISQLDriver* pDriver, const SQLConnectionPoolDesc& settings )
    {
        if ( pDriver == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "SQL connection pool has no driver" } );
        // 연결 수는 설정이 정한다 — 범위 밖 값을 조용히 1로 맞추면 설정을 틀리게 준 쪽이 모른다(폴백 금지).
        if ( settings._workerCount < 1 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "SQL connection pool needs _workerCount >= 1" } );
        expected<unique_ptr<ISQLConnection>> probe = pDriver->openConnection( settings._connection, settings._secret.reveal() );
        if ( probe.has_value() == false )
            return unexpected( probe.error() );
        _pDriver.set( pDriver );
        _settings.set( settings );
        // 일꾼 대기 술어와 `submit` 이 깃발과 워커 목록을 잠금 아래에서 읽는다. 다른 스레드의 `submit` 이 늘어나는 목록을 읽지 않게 워커도 잠금 아래에서 세운다
        // (워커는 연결을 연 뒤에야 잠금을 기다린다).
        ScopedLock<mutex> lock{ _mutex };
        _bStopping = SW_FALSE;
        _listWorker.reserve( static_cast<size_t>( settings._workerCount ) );
        for ( int32 workerIndex = 0; workerIndex < settings._workerCount; ++workerIndex )
        {
            _listWorker.emplace_back( GameFrameworkThreadAccess::getKey(), &SQLConnectionPool::runWorker, this, workerIndex );
        }
        return {};
    }

    void SQLConnectionPool::shutdown()
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _bStopping = SW_TRUE;
        }
        _jobReady.notify_all();
        for ( sw::thread& worker : _listWorker )
        {
            if ( worker.joinable() )
                worker.join();
        }
        _listWorker.clear();
        // 워커가 없거나(초기화 전) 남긴 작업은 닫힌 연결로 실행해 완료 큐에 넣는다.
        SQLConnectionPoolInternal::ClosedConnection closed;
        for ( ;; )
        {
            unique_ptr<ISQLJob> job;
            {
                ScopedLock<mutex> lock{ _mutex };
                if ( _listQueuedJob.empty() )
                    break;
                job = std::move( _listQueuedJob.front() );
                _listQueuedJob.pop_front();
            }
            job->cancel(); // 종료 때문에 실행하지 못한 일이다 — 연결 고장과 다르다
            job->run( closed );
            {
                ScopedLock<mutex> lock{ _mutex };
                _listCompleted.push_back( std::move( job ) );
            }
            _jobDone.notify_all(); // 다른 스레드의 `waitCompletions` 가 시한까지 자지 않게 한다
        }
        _settings.reset(); // 비밀값까지 비운다 — 다시 initialize 할 수 있다
        _pDriver.reset();
    }

    void SQLConnectionPool::submit( unique_ptr<ISQLJob> job )
    {
        // 작업은 두 갈래 중 한 곳으로만 옮긴다: 대기열, 아니면 받지 못한 작업(`rejected`). 옮긴 뒤에는 `job` 을 다시 읽지 않는다.
        unique_ptr<ISQLJob> rejected;
        bool                bCancelled = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            ++_pendingCount;
            bCancelled = _bStopping == SW_TRUE; // 시작하지 않은 풀(워커 없음)은 취소가 아니라 쓸 수 없는 풀이다
            if ( bCancelled || _listWorker.empty() )
                rejected = std::move( job );
            else
                _listQueuedJob.push_back( std::move( job ) );
        }
        if ( rejected == nullptr )
        {
            _jobReady.notify_one();
            return;
        }
        SQLConnectionPoolInternal::ClosedConnection closed;
        if ( bCancelled )
            rejected->cancel();
        rejected->run( closed );
        {
            ScopedLock<mutex> lock{ _mutex };
            _listCompleted.push_back( std::move( rejected ) );
        }
        _jobDone.notify_all(); // 워커가 끝낸 일과 같다 — 기다리는 쪽을 깨운다
    }

    int32 SQLConnectionPool::pollCompletions()
    {
        // complete 안에서 새 작업을 맡길 수 있다. 그래서 꺼낸 목록을 락 밖에서 순회한다. 메모리 구현과 같은 순서 규약이다.
        vector<unique_ptr<ISQLJob>> listReady;
        {
            ScopedLock<mutex> lock{ _mutex };
            listReady.swap( _listCompleted );
            _pendingCount -= static_cast<int32>( listReady.size() );
        }
        for ( unique_ptr<ISQLJob>& job : listReady )
        {
            job->complete();
        }
        return static_cast<int32>( listReady.size() );
    }

    int32 SQLConnectionPool::waitCompletions( const Deadline& deadline )
    {
        {
            UniqueLock<mutex> lock{ _mutex };
            ++_waiterCount;
            (void)_jobDone.wait_for( lock, std::chrono::milliseconds( deadline.getRemaining().toMilliseconds() ), [this]() SW_REQUIRES_LOCK( _mutex )
            { return _listCompleted.empty() == false || _pendingCount == 0; } );
            --_waiterCount;
        }
        return pollCompletions();
    }

    int32 SQLConnectionPool::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _pendingCount;
    }

    int32 SQLConnectionPool::getWaiterCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _waiterCount;
    }

    void SQLConnectionPool::runWorker( int32 workerIndex )
    {
        StringBuilder<constant::buffer::kMax32> threadName;
        threadName.appendFormat( "SQLWorker%#", workerIndex );
        ThreadName::setCurrentThreadName( threadName.c_str() );

        SQLConnectionPoolInternal::ClosedConnection closed;
        unique_ptr<ISQLConnection>                  connection;
        ExponentialBackoff                          backoff = ExponentialBackoff::createWithRandomSeed( SQLConnectionPoolInternal::kFirstRetryDelay );
        Deadline                                    retryAt = Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( 0 ) );
        expected<unique_ptr<ISQLConnection>>        opened  = _pDriver->openConnection( _settings->_connection, _settings->_secret.reveal() );
        if ( opened.has_value() )
            connection = std::move( *opened );
        else
            SW_LOG_WARNING_ID( "SQLConnectionPool.SQLWorkerCouldNot", "SQL worker %# could not connect: %# (%#)", workerIndex, opened.error().message(), opened.error().detail() );
        for ( ;; )
        {
            unique_ptr<ISQLJob> job;
            bool                bStopping = false;
            {
                UniqueLock<mutex> lock{ _mutex };
                _jobReady.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
                { return _bStopping == SW_TRUE || _listQueuedJob.empty() == false; } );
                if ( _listQueuedJob.empty() )
                    return; // 종료 중이고 남은 작업이 없다
                job = std::move( _listQueuedJob.front() );
                _listQueuedJob.pop_front();
                bStopping = _bStopping == SW_TRUE;
            }
            const bool bNeedsReconnect  = connection == nullptr || connection->isAlive() == false;
            const bool bShouldReconnect = bNeedsReconnect && bStopping == false && retryAt.isExpired();
            if ( bShouldReconnect )
            {
                expected<unique_ptr<ISQLConnection>> reopened = _pDriver->openConnection( _settings->_connection, _settings->_secret.reveal() );
                connection                                    = reopened.has_value() ? std::move( *reopened ) : unique_ptr<ISQLConnection>{};
                if ( reopened.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "SQLConnectionPool.SQLWorkerCouldNot2", "SQL worker %# could not reconnect: %# (%#)", workerIndex, reopened.error().message(), reopened.error().detail() );
                    retryAt = Deadline::after( SystemMonotonicClock::get(), backoff.takeDelay( SQLConnectionPoolInternal::kMaxRetryDelay ) ); // 워커 · 서버마다 지터가 달라 살아난 DB 에 한꺼번에 붙지 않는다
                }
                else
                {
                    backoff.reset();
                }
            }
            const bool bUsable = connection != nullptr && connection->isAlive() && bStopping == false;
            if ( bUsable )
            {
                job->run( *connection );
            }
            else
            {
                if ( bStopping )
                    job->cancel(); // 종료 중이라 닫힌 연결로 끝내는 일은 취소다(재연결 중인 일은 연결 고장으로 남는다)
                job->run( closed );
            }
            {
                ScopedLock<mutex> lock{ _mutex };
                _listCompleted.push_back( std::move( job ) );
            }
            _jobDone.notify_all();
        }
    }
} // namespace sw
