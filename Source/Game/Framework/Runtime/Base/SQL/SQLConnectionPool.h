/**
 * @file SQLConnectionPool.h
 * @brief SQL 연결 풀입니다. 전용 워커 스레드 N개가 각자 연결 하나를 열어 작업 큐를 비우고, 끝난 작업은 완료 큐에 쌓습니다. `pollCompletions` 를 부른 스레드가 complete 를 실행합니다.
 * @details DB 를 기다리는 작업이라 TaskSubsystem 워커가 아니라 전용 스레드를 쓴다. 로그, 파일 감시, 네트워크 스레드와 같은 규칙이다.
 *          `DedicatedWorker` 로 바꾸지 않는다 — 그것은 소비자 하나인데 이 풀은 연결 N 개가 한 줄을 나눠 꺼내고 연결 · 재연결 백오프가 스레드마다 있다(언리얼도 DB 연결마다 FRunnable).
 *          연결이 끊기면 그 워커가 다음 작업 전에 다시 연다. 이때 지수 백오프를 쓰며 최대 5초까지 늘어난다.
 *          다시 여는 동안의 작업은 닫힌 연결로 실행되어 `ConnectionLost` 를 받으며, 멈춰서 기다리지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/deque.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include <condition_variable>
#include <thread>

namespace sw
{
    class Deadline;
    class ISQLConnection;
    class ISQLDriver;

    /**
     * @class ISQLJob
     * @brief 풀의 작업 하나입니다. `run` 은 워커에서, `complete` 는 완료를 회수하는 스레드에서 실행합니다.
     */
    class ISQLJob
    {
    public:
        ISQLJob()          = default;
        virtual ~ISQLJob() = default;

        ISQLJob( const ISQLJob& )            = delete;
        ISQLJob& operator=( const ISQLJob& ) = delete;

        virtual void run( ISQLConnection& connection ) = 0;
        virtual void complete()                        = 0;
        /**
         * @brief 풀이 종료 중이라 이 작업을 닫힌 연결로 끝내려 할 때 `run` 앞에서 부릅니다. 작업이 취소와 연결 고장을 가르고 싶을 때 겹쳐 씁니다.
         * @details 기본은 아무것도 하지 않는다(풀 자체 테스트의 작업처럼 가르지 않는 작업).
         */
        virtual void cancel() {}
    };
} // namespace sw

namespace sw
{
    /** @brief 풀 설정입니다. */
    struct SQLConnectionPoolDesc
    {
        string     _connection{};     ///< 드라이버 고유의 접속 문자열이다. 비밀은 포함하지 않는다
        SecretText _secret{};         ///< 비밀번호이다. 연결을 다시 열 때도 쓰므로 풀이 보관하고, 설정 사본마다 사라질 때 지운다
        int32      _workerCount{ 2 }; ///< 연결 수이다. SQLite 는 쓰기가 하나뿐이므로 읽기 하나와 쓰기 하나, 즉 2면 충분하다
    };
} // namespace sw

namespace sw
{
    /**
     * @class SQLConnectionPool
     * @brief 연결 풀입니다. `submit` 은 어느 스레드에서나 부를 수 있고, `pollCompletions` 는 작업을 맡긴 서비스 스레드 하나에서만 부릅니다.
     */
    class SW_GAME_API SQLConnectionPool
    {
    public:
        SQLConnectionPool();
        ~SQLConnectionPool();

        SQLConnectionPool( const SQLConnectionPool& )            = delete;
        SQLConnectionPool& operator=( const SQLConnectionPool& ) = delete;

        /** @brief 이 스레드에서 연결 하나를 먼저 열어 보고(기동 오류를 바로 알린다) 워커를 시작합니다. 열지 못하면 false 와 실패 이유를 반환하며 폴백은 없습니다. */
        [[nodiscard]] expected<void> initialize( ISQLDriver* pDriver, const SQLConnectionPoolDesc& settings );
        /** @brief 새 작업을 막고, 남은 작업은 닫힌 연결로 실행해 완료 큐에 넣은 뒤 워커를 합류시킵니다. 그 뒤 `pollCompletions` 한 번이 모두 회수합니다. */
        void shutdown();

        void  submit( unique_ptr<ISQLJob> job );
        int32 pollCompletions();
        /** @brief 끝난 작업이 생기거나(또는 남은 작업이 없거나) @p deadline 이 지날 때까지 기다린 뒤 `pollCompletions` 합니다. */
        int32 waitCompletions( const Deadline& deadline );
        /** @brief 맡았지만 아직 회수하지 않은 작업의 수입니다. */
        int32 getPendingCount() const;
        /** @brief `waitCompletions` 안에서 잠든 스레드 수입니다. 잠금 아래에서 세고 그 잠금을 놓으며 잠들므로, 1 을 본 쪽은 그 스레드가 알림을 기다리는 중임을 안다(테스트가 잠 없이 맞춘다). */
        int32 getWaiterCount() const;

    private:
        void                                 runWorker( int32 workerIndex );
        expected<unique_ptr<ISQLConnection>> openConnection() const;
        /** @brief 끝난 작업을 완료 큐에 넣고 `waitCompletions` 로 잠든 스레드를 깨웁니다. 워커 · 거절 · 종료의 세 길이 같은 순서를 지킵니다. */
        void finishJob( unique_ptr<ISQLJob> job );
        /** @brief 작업을 닫힌 연결로 실행해(`ConnectionLost`) 끝냅니다. @p bCancelled 면 먼저 `cancel` 을 부릅니다(종료 때문에 못 한 일). 거절 · 종료 · 재연결 중의 세 길이 씁니다. */
        void finishOnClosedConnection( unique_ptr<ISQLJob> job, bool bCancelled );

    private:
        vector<sw::thread>                         _listWorker;
        deque<unique_ptr<ISQLJob>> _listQueuedJob  SW_GUARDED_BY( _mutex );
        vector<unique_ptr<ISQLJob>> _listCompleted SW_GUARDED_BY( _mutex );
        OnceInit<SQLConnectionPoolDesc>            _settings;
        mutable mutex                              _mutex;
        std::condition_variable_any                _jobReady;
        std::condition_variable_any                _jobDone; ///< 끝난 작업이 생겼다(`waitCompletions`)
        OnceInit<ISQLDriver*>                      _pDriver;
        int32 _pendingCount                        SW_GUARDED_BY( _mutex );
        int32 _waiterCount                         SW_GUARDED_BY( _mutex );
        uint8                                      _bStopping;
    };
} // namespace sw
