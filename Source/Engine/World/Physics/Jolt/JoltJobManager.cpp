#include "pch.h"

#include "Engine/World/Physics/Jolt/JoltJobManager.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include <cstdlib>

namespace sw
{
    namespace
    {
        /** @brief 이 스레드가 지금 태스크로 잡을 실행 중이면 그 실행 칸 번호, 아니면 -1 입니다(잡 안에서 스텝을 기다릴 때 자기 칸을 건너뛴다). */
        thread_local int32 t_executingSlot{ constant::InvalidIndex::kInt32 };
        /** @brief `CreateJobs` 가 한 번에 큐에 넣는 잡 수입니다(스택 배열 크기). */
        constexpr JPH::uint32 kQueueBatchCount = 64;
    } // namespace

    JoltJobManager::EngineJob::EngineJob( const utf8* pJobName, JPH::ColorArg color, JoltJobManager* pManager, const JobFunction& jobFunction, JPH::uint32 dependencyCount,
                                          const ProfileScopeID& scopeID )
        : Job{ pJobName, color, pManager, JobFunction{ [this]()
    { runBody(); } },
               dependencyCount }
        , _function{ jobFunction }
        , _scopeID{ scopeID }
    {
    }

    void JoltJobManager::EngineJob::runBody()
    {
        const ScopedFrameProfile scope{ _scopeID };
        // 꺼내서 부른다 — Jolt 는 장벽에 끝났다고 알리기 전에 본문의 캡처를 없앤다(5.7.0 `Job::Execute`). 뒤에 없애면 캡처가 이미 지운 데이터를 볼 수 있다.
        const JobFunction function = std::move( _function );
        function();
    }

    JoltJobManager::JoltJobManager( uint32 maxBarrierCount )
        : JPH::JobSystemWithBarrier{ maxBarrierCount }
        , _pTaskManager{ nullptr }
        , _jobTaskGroup{}
        , _maxConcurrency{ 1 }
        , _arrExecutorSlot{}
        , _executorExit{}
        , _jobs{}
        , _scopeMutex{}
        , _mapNameToScope{}
        , _queuedJob{ kMaxJobCount }
    {
        _jobs.Init( kMaxJobCount, kMaxJobCount );
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            _pTaskManager = &engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            // 태스크 그룹은 만들 때 한 번만 쓴다 — 이후 `addTask` 는 원자 연산이라 여러 스레드가 동시에 `QueueJob` 해도 된다.
            _jobTaskGroup   = _pTaskManager->createTaskGroup( "JoltJobs" );
            _maxConcurrency = _pTaskManager->getWorkerCount() + 1;
        }
    }

    JoltJobManager::~JoltJobManager()
    {
        // 큐에 남은 잡을 여기서 비운다(이미 실행된 잡이면 Execute 가 건너뛴다). 그다음 이미 나간 태스크가 참조를 놓을 때까지 기다린다.
        for ( Job* pJob = popQueuedJob(); pJob != nullptr; pJob = popQueuedJob() )
        {
            pJob->Execute();
            pJob->Release();
        }
        // 이미 나간 태스크가 이 객체를 쥐고 있다. 끝날 때까지 기다린다(기한을 두고 포기하지 않는다 — 오래 걸리면 `waitTaskGroup` 가 주기적으로 남은 태스크를 오류로 남긴다).
        if ( _pTaskManager != nullptr )
            _pTaskManager->waitTaskGroup( _jobTaskGroup, "JoltJobManager" );
    }

    int32 JoltJobManager::GetMaxConcurrency() const
    {
        return static_cast<int32>( _maxConcurrency );
    }

    JPH::JobHandle JoltJobManager::CreateJob( const utf8* pJobName, JPH::ColorArg color, const JobFunction& jobFunction, JPH::uint32 dependencyCount )
    {
        // 핸들이 참조 하나를 가진다. 의존이 없으면 바로 큐에 넣는다.
        JobHandle handle{ allocateJob( pJobName, color, jobFunction, dependencyCount, getOrRegisterScope( pJobName ) ) };
        if ( dependencyCount == 0 )
            QueueJob( handle.GetPtr() );
        return handle;
    }

    void JoltJobManager::CreateJobs( const utf8* pJobName, JPH::ColorArg color, const JobFunction& jobFunction, JobHandle* pOutHandle, JPH::uint32 jobCount,
                                     JPH::uint32 dependencyCount )
    {
        const ProfileScopeID scopeID = getOrRegisterScope( pJobName );
        Job*                 arrJob[kQueueBatchCount];
        JPH::uint32          batchCount = 0;
        for ( JPH::uint32 jobIndex = 0; jobIndex < jobCount; ++jobIndex )
        {
            arrJob[batchCount]   = allocateJob( pJobName, color, jobFunction, dependencyCount, scopeID );
            pOutHandle[jobIndex] = JobHandle{ arrJob[batchCount] };
            ++batchCount;
            if ( batchCount == kQueueBatchCount || jobIndex + 1 == jobCount )
            {
                if ( dependencyCount == 0 )
                    QueueJobs( arrJob, batchCount );
                batchCount = 0;
            }
        }
    }

    ProfileScopeID JoltJobManager::getOrRegisterScope( const utf8* pJobName )
    {
        scoped_lock<mutex> lock{ _scopeMutex };
        const auto [scopeIter, bNewName] = _mapNameToScope.try_emplace( pJobName );
        if ( bNewName )
            scopeIter->second = FrameProfilerSubsystem::registerEngineNamedScope( "Task.Jolt.", pJobName, nullptr );
        return scopeIter->second;
    }

    JPH::JobSystem::Job* JoltJobManager::allocateJob( const utf8* pJobName, JPH::ColorArg color, const JobFunction& jobFunction, JPH::uint32 dependencyCount, const ProfileScopeID& scopeID )
    {
        // 잡 슬롯이 다 찼으면 다른 스레드가 잡을 끝내 슬롯을 돌려줄 때까지 양보하며 다시 확인한다(Jolt JobSystemThreadPool 과 같은 처리).
        JPH::uint32 index = JPH::FixedSizeFreeList<EngineJob>::cInvalidObjectIndex;
        for ( ;; )
        {
            index = _jobs.ConstructObject( pJobName, color, this, jobFunction, dependencyCount, scopeID );
            if ( index != JPH::FixedSizeFreeList<EngineJob>::cInvalidObjectIndex )
                break;
            ThreadUtil::yield();
        }
        return &_jobs.Get( index );
    }

    void JoltJobManager::QueueJob( Job* pJob )
    {
        QueueJobs( &pJob, 1 );
    }

    void JoltJobManager::enqueueJob( Job* pJob )
    {
        // 큐가 참조 하나를 가진다. 태스크가 실행한 뒤에 해제한다.
        pJob->AddRef();
        while ( _queuedJob.enqueue( pJob ) == false )
        {
            // 용량이 살아 있는 잡 상한이라 정말 가득 찼다면 잡 수 계약이 깨진 것이다 — 조용히 버리거나 그 자리에서 돌리지 않고 멈춘다.
            if ( _queuedJob.size() >= _queuedJob.capacity() )
                FatalFormat::reportFatalError( "JoltJobManager: the job queue is full (%# slots) - more queued jobs than maxJobCount", _queuedJob.capacity() );
            ThreadUtil::yield(); // 꺼내는 쪽이 칸을 되돌리는 중(잠깐)
        }
    }

    void JoltJobManager::QueueJobs( Job** ppJob, JPH::uint jobCount )
    {
        if ( _pTaskManager == nullptr )
        {
            for ( JPH::uint jobIndex = 0; jobIndex < jobCount; ++jobIndex )
            {
                enqueueJob( ppJob[jobIndex] );
                runQueuedJob();
            }
            return;
        }
        // 모두 넣은 뒤 한 번만 깨운다(Jolt `JobSystemThreadPool::QueueJobs` 가 세마포어를 한 번 올리는 자리) — 잡마다 깨우면 작은 잡 묶음에서 깨우기가 일보다 크다.
        TaskSubsystem::SubmitBatch batch{ *_pTaskManager };
        for ( JPH::uint jobIndex = 0; jobIndex < jobCount; ++jobIndex )
        {
            enqueueJob( ppJob[jobIndex] );
            TaskHandle handle = _pTaskManager->emplaceTask( "JoltJob", SW_DELEGATE_METHOD( TaskDelegate, &JoltJobManager::runQueuedJob, this ) );
            // 폴백 없음 — 태스크를 못 내면(풀이 바닥났거나 종료 중) 그 자리에서 몰래 돌리지 않고 멈춘다. 스텝을 부른 스레드는 장벽 · `WaitForJobs` 에서 큐를 도우므로
            // 태스크가 늦어도 끝나지만, 태스크가 아예 없으면 잡 참조가 새고 스텝 순서가 실행마다 달라진다(언리얼 Chaos 도 태스크 그래프가 없으면 스텝을 내지 않는다).
            if ( handle.isValid() == false )
                FatalFormat::reportFatalError( "JoltJobManager: the task pool refused a physics job (pool exhausted or shutting down)" );
            // 스텝을 호출한 스레드가 장벽에서 곧바로 기다린다. 게임 스레드의 대량 잡 뒤에 줄을 서지 않게 High 레인으로 낸다.
            handle.setPriority( Priority::High );
            _jobTaskGroup.addTask( handle ); // 제출 전에 넣는다(태스크 그룹 계약)
            batch.submit( handle );
        }
    }

    void JoltJobManager::FreeJob( Job* pJob )
    {
        _jobs.DestructObject( static_cast<EngineJob*>( pJob ) ); // 이 잡 시스템의 잡은 모두 `allocateJob` 이 만든다
    }

    void JoltJobManager::WaitForJobs( Barrier* pBarrier )
    {
        JPH::JobSystemWithBarrier::WaitForJobs( pBarrier );
        // 칸별 수를 태스크 그룹 대기로 바꾸지 않는다 — 태스크 그룹은 다른 스텝의 잡 태스크까지 세고, 잡 안에서 부르면 자기 태스크를 기다린다(Unity JobHandle 도 장벽 하나만 기다린다).
        // 장벽에 붙기 전에 끝난 잡은 장벽이 기다리지 않는다. 지금 실행 중인 칸마다 그 실행이 나올 때까지 기다려 선후를 맺는다(파일 머리말 주의).
        for ( uint32 slotIndex = 0; slotIndex < kMaxExecutorSlotCount; ++slotIndex )
        {
            if ( static_cast<int32>( slotIndex ) == t_executingSlot )
                continue;
            const ExecutorSlot& slot         = _arrExecutorSlot[slotIndex];
            const uint64        enteredCount = slot._enterCount.load( std::memory_order_acquire );
            while ( slot._exitCount.load( std::memory_order_acquire ) < enteredCount )
            {
                // 큐에 남은 잡(다른 장벽의 것이어도)을 이 스레드가 먼저 돌린다(Jolt `BarrierImpl::Wait` · 엔진 `waitTaskGroup` 의 돕기와 같은 규칙).
                if ( tryRunQueuedJob() )
                    continue;
                // 큐가 비면 그 칸의 실행이 나올 때까지 잠든다(Jolt 장벽이 세마포어에서 잠드는 자리). 양보하며 돌면 그 칸의 워커가 선점됐을 때
                // 이 스레드가 코어를 계속 쥐어, 병렬 ctest 처럼 프로세스끼리 코어를 나눠 쓰면 스텝 하나가 수십 배 늦어진다.
                // 잠든 동안 남은 잡은 각 잡의 태스크와 그 스텝을 부른 스레드의 장벽이 돌린다.
                const uint32 epoch = _executorExit.prepareWait();
                if ( slot._exitCount.load( std::memory_order_acquire ) >= enteredCount )
                {
                    _executorExit.cancelWait();
                    break;
                }
                _executorExit.commitWait( epoch, 0 );
            }
        }
    }

    void JoltJobManager::runQueuedJob()
    {
        (void)tryRunQueuedJob(); // 태스크 본문 — 장벽이 먼저 돌려 큐가 비었으면 할 일이 없다
    }

    bool JoltJobManager::tryRunQueuedJob()
    {
        Job* pJob = popQueuedJob();
        if ( pJob != nullptr )
        {
            if ( _pTaskManager != nullptr )
            {
                const uint32  slotIndex    = MathUtil::min( _pTaskManager->getOrCreateCurrentThreadScratchSlot(), kMaxExecutorSlotCount - 1 );
                ExecutorSlot& slot         = _arrExecutorSlot[slotIndex];
                const int32   previousSlot = t_executingSlot;
                t_executingSlot            = static_cast<int32>( slotIndex );
                slot._enterCount.fetch_add( 1, std::memory_order_acq_rel );
                pJob->Execute();
                slot._exitCount.fetch_add( 1, std::memory_order_release );
                _executorExit.notifyAll(); // 잠든 `WaitForJobs` 가 없으면 펜스와 읽기 하나로 끝난다
                t_executingSlot = previousSlot;
            }
            else
            {
                pJob->Execute();
            }
            pJob->Release();
        }
        return pJob != nullptr;
    }

    JPH::JobSystem::Job* JoltJobManager::popQueuedJob()
    {
        // 잡마다 태스크 하나가 꺼내므로 "넣은 잡이 남았는데 비었다" 로 돌아가면 그 잡을 꺼낼 태스크가 없어진다. 앞 칸을 예약만 한 생산자가
        // 있으면(남은 수가 0 이 아니면) 그 생산자가 쓰기를 마칠 때까지 기다린다.
        Job* pJob = nullptr;
        while ( _queuedJob.dequeue( pJob ) == false )
        {
            if ( _queuedJob.empty() )
                return nullptr;
            ThreadUtil::yield();
        }
        return pJob;
    }
} // namespace sw
