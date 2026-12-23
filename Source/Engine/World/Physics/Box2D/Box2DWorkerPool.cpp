#include "pch.h"

#include "Engine/World/Physics/Box2D/Box2DWorkerPool.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/thread.h"

namespace sw
{
    namespace
    {
        struct Box2DWorkerPoolInternal
        {
            /**
             * @brief 대기열이 비었을 때 잠들기 전에 다시 볼 횟수입니다(양보 한 번에 한 번 본다).
             * @details Box2D 는 한 스텝 안에서 짧은 태스크를 여러 번 넣는다(충돌 → 솔버 → 바디 마무리). 그 사이마다 잠들고 깨면 깨우는 비용이
             *          태스크보다 크다. 스텝과 스텝 사이(프레임 길이)에는 이만큼 본 뒤 잠든다. 물리 폴더는 OS 시계를 읽지 않아(EngineLayers.toml [folderGuard])
             *          시간 대신 횟수로 센다. 양보 한 번이 1 µs 안팎이라 수십 µs 를 돈다(enkiTS · Jolt 잡 시스템도 횟수로 돈다).
             */
            static constexpr uint32 kSpinCount = 64;
        };
    } // namespace
} // namespace sw

namespace sw
{
    Box2DWorkerPool::Box2DWorkerPool( uint32 workerCount, const ThreadCreationKey& key )
        : _listThread{}
        , _stepThread{}
        , _listTask{}
        , _listFreeTask{}
        , _listQueued{}
        , _spinLock{}
        , _wakeWord{ 0 }
        , _nextQueuedIndex{ 0 }
        , _workerCount{ workerCount < 2 ? 2u : workerCount }
    {
        _listThread.reserve( _workerCount - 1 );
        for ( uint32 threadIndex = 1; threadIndex < _workerCount; ++threadIndex )
        {
            _listThread.push_back( sw::thread( key, "Box2DWorker", &Box2DWorkerPool::runWorker, this ) );
        }
    }

    Box2DWorkerPool::~Box2DWorkerPool()
    {
        for ( sw::thread& thread : _listThread )
        {
            thread.request_stop(); // 워드를 올리기 전에 — 깨어난 일꾼이 정지를 본다
        }
        _wakeWord.fetch_add( 1, std::memory_order_release );
        Futex::wakeAll( _wakeWord );
        for ( sw::thread& thread : _listThread )
        {
            thread.join();
        }
    }

    void* Box2DWorkerPool::enqueueTask( b2TaskCallbackFcn* pTask, void* pTaskContext, void* pUserContext )
    {
        Box2DWorkerPool& pool = *static_cast<Box2DWorkerPool*>( pUserContext );
        pool._stepThread.assumeHeld(); // Box2D 는 이 콜백을 스텝(`b2World_Step`)을 부른 스레드에서만 부른다
        return pool.enqueue( pTask, pTaskContext );
    }

    void Box2DWorkerPool::finishTask( void* pUserTask, void* pUserContext )
    {
        Box2DWorkerPool& pool = *static_cast<Box2DWorkerPool*>( pUserContext );
        pool._stepThread.assumeHeld(); // Box2D 는 이 콜백을 스텝(`b2World_Step`)을 부른 스레드에서만 부른다
        pool.finish( static_cast<Task*>( pUserTask ) );
    }

    Box2DWorkerPool::Task* Box2DWorkerPool::enqueue( b2TaskCallbackFcn* pTask, void* pTaskContext )
    {
        Task* pRecord = nullptr;
        if ( _listFreeTask.empty() )
        {
            _listTask.push_back( make_unique<Task>() );
            pRecord = _listTask.back().get();
        }
        else
        {
            pRecord = _listFreeTask.back();
            _listFreeTask.pop_back();
        }

        pRecord->_pCallback = pTask;
        pRecord->_pContext  = pTaskContext;
        pRecord->_bDone.store( false, std::memory_order_relaxed );
        {
            ScopedLock<SpinLock> lock{ _spinLock };
            _listQueued.push_back( pRecord );
            _wakeWord.fetch_add( 1, std::memory_order_release );
        }
        Futex::wakeOne( _wakeWord ); // 스텝 스레드는 finishTask 에서 함께 꺼낸다
        return pRecord;
    }

    void Box2DWorkerPool::finish( Task* pTask )
    {
        if ( pTask == nullptr )
            return;
        // 기다리는 동안 스텝 스레드가 대기열(다른 태스크 포함)을 함께 비운다.
        while ( pTask->_bDone.load( std::memory_order_acquire ) == false )
        {
            if ( tryRunOne() == false )
                ThreadUtil::yield();
        }
        _listFreeTask.push_back( pTask );
    }

    bool Box2DWorkerPool::tryRunOne()
    {
        Task* pTask = nullptr;
        {
            ScopedLock<SpinLock> lock{ _spinLock };
            if ( _nextQueuedIndex >= _listQueued.size() )
                return false;
            pTask = _listQueued[_nextQueuedIndex];
            ++_nextQueuedIndex;
            if ( _nextQueuedIndex == _listQueued.size() )
            {
                // 다 꺼냈으면 처음으로 되돌린다(용량은 남아 다음 스텝이 할당하지 않는다).
                _listQueued.clear();
                _nextQueuedIndex = 0;
            }
        }
        pTask->_pCallback( pTask->_pContext );
        pTask->_bDone.store( true, std::memory_order_release ); // 이 뒤로는 기록을 건드리지 않는다(스텝 스레드가 다시 쓴다)
        return true;
    }

    void Box2DWorkerPool::runWorker( const StopToken& stopToken )
    {
        while ( stopToken.isStopRequested() == false )
        {
            const uint32 seenWake = _wakeWord.load( std::memory_order_acquire );
            if ( tryRunOne() )
                continue;
            bool bRan = false;
            for ( uint32 spin = 0; spin < Box2DWorkerPoolInternal::kSpinCount && stopToken.isStopRequested() == false; ++spin )
            {
                if ( tryRunOne() )
                {
                    bRan = true;
                    break;
                }
                ThreadUtil::yield();
            }
            if ( bRan == false )
                Futex::wait( _wakeWord, seenWake ); // 그 사이 넣었으면 워드가 바뀌어 바로 돌아온다
        }
    }
} // namespace sw
