/**
 * @file JoltJobManager.h
 * @brief Jolt 의 잡을 엔진 태스크 시스템(`TaskSubsystem`)으로 실행하는 잡 시스템입니다. Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않습니다.
 * @details Jolt 는 스텝 하나를 의존 관계가 있는 잡 그래프로 나누고, 스텝을 호출한 스레드는 장벽(`Barrier`)에서 남은 잡을 직접 실행하며 기다린다
 *          (`JobSystemWithBarrier`). 잡끼리 서로를 바쁘게 기다리지 않으므로(`JobSystemSingleThreaded` 로도 돈다) 엔진의 공유 워커 풀에 잡을 넘겨도
 *          교착이 없다. 워커가 모두 다른 일을 해도 호출한 스레드가 혼자 끝낸다. 그래서 물리 전용 스레드를 따로 띄우지 않는다.
 *
 *          잡 하나를 큐에 넣을 때마다 엔진 태스크 하나를 낸다. 태스크는 큐에서 잡 하나를 꺼내 실행하고(이미 장벽이 실행했으면 Jolt 가 건너뛴다)
 *          참조를 해제한다. 태스크 풀이 바닥나면 멈춘다(폴백 없음). `WaitForJobs` 는 실행 중인 잡이 나오기를 기다리는 동안 큐의 잡을 돕고,
 *          큐가 비면 잠든다(`EventCount`). 작은 씬은 이 잡 시스템을 쓰지 않고 호출 스레드에서 스텝한다(`JoltPhysicsScene::step`).
 *
 *          잡마다 계측 구간 `Task.Jolt.<잡 이름>`(`FindCollisions` · `SolveVelocityConstraints` · `SoftBodyCollide` …)을 연다. 워커에서 돈 것과 장벽이 직접 돈 것이 모두 들어
 *          스레드 합이고, 게임 스레드가 기다린 시간은 스텝을 부른 구간(`GT.Physics.stepWorlds`)이다. 한 스레드 스텝은 이 잡 시스템을 쓰지 않아 들지 않는다.
 *
 *          주의: Jolt 는 잡을 장벽에 붙이기 전에 끝난 잡을 relaxed 원자 연산으로만 알아채고 기다리지 않는다(`Job::SetBarrier`). 그 잡을 실행한
 *          워커와 스텝을 부른 스레드 사이에 선후(happens-before)가 없어, 다음 스텝이 같은 임시 메모리에 `Step` 을 만들면 앞 잡의 읽기와 겹친다
 *          (TSan 이 `PhysicsUpdateContext::Step` 생성자로 보고). 그래서 `WaitForJobs` 는 장벽을 기다린 뒤 그때 잡을 실행 중이던 스레드마다
 *          그 실행이 끝나기를 기다린다(슬롯별 들어감 · 나옴 수, 나옴은 release).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>

namespace sw
{
    class TaskSubsystem;

    /** @class JoltJobManager @brief 엔진 태스크로 도는 Jolt 잡 시스템입니다. 파일 머리말 참고. */
    class JoltJobManager final : public JPH::JobSystemWithBarrier
    {
    public:
        /** @brief 동시에 살아 있을 수 있는 잡 수입니다(Jolt 예제의 `cMaxPhysicsJobs`). 씬의 한 스레드 스텝(`JobSystemSingleThreaded`)도 같은 상한을 쓴다. */
        static constexpr uint32 kMaxJobCount = 2048;

        /** @brief 동시에 쓸 수 있는 장벽의 상한을 받아 만듭니다. */
        explicit JoltJobManager( uint32 maxBarrierCount );
        /** @brief 남은 잡 태스크가 모두 끝날 때까지 기다립니다(큐에 남은 것은 여기서 실행한다). */
        ~JoltJobManager() override;

        int32     GetMaxConcurrency() const override;
        JobHandle CreateJob( const utf8* pJobName, JPH::ColorArg color, const JobFunction& jobFunction, JPH::uint32 dependencyCount ) override;
        /** @brief 같은 잡 @p jobCount 개를 만듭니다. 의존이 없으면 모아 큐에 넣어 깨우기를 묶습니다. */
        void CreateJobs( const utf8* pJobName, JPH::ColorArg color, const JobFunction& jobFunction, JobHandle* pOutHandle, JPH::uint32 jobCount, JPH::uint32 dependencyCount ) override;
        /** @brief 장벽을 기다리고, 그때 잡을 실행 중이던 태스크가 모두 끝나기를 기다립니다(파일 머리말 주의). */
        void WaitForJobs( Barrier* pBarrier ) override;

    private:
        /** @brief 태스크를 실행하는 스레드 하나(스크래치 슬롯)의 잡 실행 수입니다. 나옴 수는 release 로 올려 기다리는 쪽이 그 실행과 선후를 맺는다. */
        struct alignas( constant::memory::kCacheLineBytes ) ExecutorSlot
        {
            atomic<uint64> _enterCount; ///< 기본 생성이 0 이다
            atomic<uint64> _exitCount;
        };
        static constexpr uint32 kMaxExecutorSlotCount = 64; ///< 넘는 슬롯 번호는 마지막 칸을 나눠 쓴다

        /**
         * @brief 본문을 계측 구간으로 감싼 잡입니다.
         * @details `Job::Execute` 는 가상이 아니고 장벽이 직접 부르기도 해, 부르는 쪽이 아니라 잡의 본문에서 구간을 연다. 본문을 멤버로 들어 감싸도 할당이 늘지 않는다.
         */
        struct EngineJob final : Job
        {
            JobFunction    _function;
            ProfileScopeID _scopeID;

            EngineJob( const utf8* pJobName, JPH::ColorArg color, JoltJobManager* pManager, const JobFunction& jobFunction, JPH::uint32 dependencyCount, const ProfileScopeID& scopeID );

            void runBody();
        };

    protected:
        void QueueJob( Job* pJob ) override;
        void QueueJobs( Job** ppJob, JPH::uint jobCount ) override;
        void FreeJob( Job* pJob ) override;

    private:
        /** @brief 잡 이름의 계측 구간입니다. 처음 보는 이름이면 등록합니다. 잡이 잡을 만들므로 여러 스레드가 함께 부른다. */
        ProfileScopeID getOrRegisterScope( const utf8* pJobName );
        /** @brief 잡 슬롯 하나를 잡아 만듭니다. 큐에는 넣지 않습니다. */
        Job* allocateJob( const utf8* pJobName, JPH::ColorArg color, const JobFunction& jobFunction, JPH::uint32 dependencyCount, const ProfileScopeID& scopeID );
        /** @brief 잡의 참조를 잡아 큐에 넣습니다. 큐가 가득 차면 멈춥니다. */
        void enqueueJob( Job* pJob );
        /** @brief 엔진 태스크 하나의 본문입니다. 큐에서 잡 하나를 꺼내 실행하고 참조를 해제합니다. */
        void runQueuedJob();
        /** @brief 큐에서 잡 하나를 꺼내 실행합니다. 꺼낸 잡이 있었으면 true 입니다(`WaitForJobs` 의 돕기). */
        bool tryRunQueuedJob();
        /** @brief 큐에서 잡 하나를 꺼냅니다. 비었으면 nullptr 입니다(예약만 하고 아직 쓰지 않은 생산자가 있으면 기다린다). */
        Job* popQueuedJob();

    private:
        TaskSubsystem* _pTaskManager; ///< 엔진 서비스가 묶여 있지 않으면 nullptr 이다(잡을 그 자리에서 실행한다)
        /** @brief 이 잡 시스템이 낸 엔진 태스크 전부입니다. 소멸이 `waitTaskGroup` 로 기다린다(따로 센 수를 양보하며 돌지 않는다 — 태스크 매니저의 대기 · 진단을 쓴다). */
        TaskGroupHandle _jobTaskGroup;
        uint32          _maxConcurrency;
        ExecutorSlot    _arrExecutorSlot[kMaxExecutorSlotCount];
        /** @brief 칸의 나옴 수가 오를 때 깨웁니다(`WaitForJobs` 가 잠드는 곳). 워커마다 쓰므로 읽기만 하는 앞 칸들과 캐시 라인을 나눈다. */
        alignas( constant::memory::kCacheLineBytes ) EventCount _executorExit;
        JPH::FixedSizeFreeList<EngineJob>                          _jobs;
        mutex                                                      _scopeMutex;
        unordered_map<const void*, ProfileScopeID> _mapNameToScope SW_GUARDED_BY( _scopeMutex ); ///< 잡 이름 리터럴의 주소 → 계측 구간
        /**
         * @brief 실행을 기다리는 잡입니다(MPMC 락프리, Jolt `JobSystemThreadPool` 의 잡 큐와 같은 자리).
         * @details 용량은 살아 있는 잡 상한(`kMaxJobCount`)이다 — 큐에 든 잡은 참조를 쥐어 잡 칸을 놓지 않으므로 그 수를 넘을 수 없다.
         *          그래서 가득 참은 결함이고 멈춘다. Vyukov 링의 잠깐 false(`ConcurrentQueue.h` 머리말)는 다시 시도한다.
         */
        ConcurrentQueue<Job*, kRuntimeQueueCapacity> _queuedJob;
    };
} // namespace sw
