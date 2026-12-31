#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Container/vector.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 본문을 부르는 동안 이 스레드의 틱 상태를 프레임 일의 것으로 바꿉니다. 워커 · 그 자리 실행이 같고, 본문이 부른 병렬 for 도 물려받습니다.
         * @details 상태를 통째로 바꾼다. 기다리며 돕는 스레드가 제 틱의 상태를 든 채 이 본문을 돌 수 있어, 표지만 얹으면 남의 틱이 한 일로 적힌다.
         */
        struct ScopedFrameJobBody
        {
            ScopedRollback<TickThreadState> _state;
            ScopedParallelForWrapper        _parallelForWrapper;

            /** @param blockStart 나눠 도는 본문이면 블록의 시작 번호, 하나로 도는 본문이면 `kNoParallelBlock` */
            explicit ScopedFrameJobBody( uint32 blockStart )
                : _state{ StructuralChangeBuffer::getThreadState(), makeState( blockStart ) }
                , _parallelForWrapper{ &StructuralChangeBuffer::runParallelWithTickState }
            {
            }

            static TickThreadState makeState( uint32 blockStart )
            {
                TickThreadState state{};
                state._parallelTickGroup  = TickThreadState::kFrameJob;
                state._parallelBlockStart = blockStart;
                state._parallelForDepth   = blockStart != TickThreadState::kNoParallelBlock ? 1 : 0; // 블록 칸을 이미 썼다
                return state;
            }
        };

        /** @brief 넘긴 본문 하나의 사본입니다. 태스크가 이 객체를 가리키므로 기다릴 때까지 자리가 바뀌지 않는다. */
        struct LaunchedBody
        {
            Delegate<void()>                 _body{};
            Delegate<void( uint32, uint32 )> _blockBody{};

            void run() const
            {
                const ScopedFrameJobBody scope{ TickThreadState::kNoParallelBlock };
                _body();
            }
            void runBlock( uint32 start, uint32 end ) const
            {
                const ScopedFrameJobBody scope{ start };
                _blockBody( start, end );
            }
        };
    } // namespace

    struct FrameJob::State
    {
        TaskGroupHandle                  _taskGroup{};
        vector<unique_ptr<LaunchedBody>> _listBody{};     ///< 본문 칸. 프레임마다 다시 쓴다(칸은 놓지 않는다)
        uint32                           _bodyCount{ 0 }; ///< 앞에서부터 쓰는 중인 칸 수

        /** @brief 다음 칸에 본문을 담습니다. 기다리면 모두 비운다(`clearBodies`). */
        const LaunchedBody& addBody( const LaunchedBody& body )
        {
            if ( _bodyCount == _listBody.size() )
                _listBody.push_back( make_unique<LaunchedBody>() );
            LaunchedBody& slot = *_listBody[_bodyCount++];
            slot               = body;
            return slot;
        }

        void clearBodies()
        {
            for ( uint32 index = 0; index < _bodyCount; ++index )
            {
                *_listBody[index] = LaunchedBody{};
            }
            _bodyCount = 0;
        }
    };

    FrameJob::FrameJob( const utf8* pName )
        : _state{ make_unique<State>() }
        , _pName{ pName }
        , _bPending{ SW_FALSE }
        , _bOnWorkers{ SW_FALSE }
        , _bBackground{ SW_FALSE }
    {
    }

    FrameJob::~FrameJob()
    {
        wait();
    }

    void FrameJob::launch( const Delegate<void()>& body )
    {
        launchSingle( body, false );
    }

    void FrameJob::launchSingle( const Delegate<void()>& body, bool bBackground )
    {
        _bPending = SW_TRUE;
        const LaunchedBody launched{ body, {} };
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            TaskHandle     task        = taskManager.emplaceTask( _pName, SW_DELEGATE_METHOD( TaskDelegate, &LaunchedBody::run, &_state->addBody( launched ) ) );
            if ( task.isValid() )
            {
                if ( bBackground )
                {
                    task.setPriority( Priority::Low );
                    _bBackground = SW_TRUE;
                }
                taskManager.addToTaskGroup( _state->_taskGroup, task, _pName );
                _bOnWorkers = SW_TRUE;
                task.submit();
                return;
            }
        }
        launched.run();
    }

    void FrameJob::launchParallel( uint32 count, const Delegate<void( uint32, uint32 )>& body )
    {
        _bPending = SW_TRUE;
        const LaunchedBody launched{ {}, body };
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            TaskHandle     task        = taskManager.emplaceParallelBlock( 0, count, SW_DELEGATE_METHOD( ParallelBlockDelegate, &LaunchedBody::runBlock, &_state->addBody( launched ) ) );
            if ( task.isValid() )
            {
                // 겹쳐 도는 물리 스텝의 Jolt 잡이 High 줄에 선다. 같은 프레임이 기다리는 이 블록이 Normal 이면 워커도 기다리며 돕는 스레드도 그 잡을 먼저 집어,
                // 스텝이 끝날 때까지 기다린다(우선순위 역전 — `GT.GPUScene.build.skinPalettesWait` 가 래그돌 16 → 64 구에서 0.07 → 0.42 ms).
                task.setPriority( Priority::High );
                taskManager.addToTaskGroup( _state->_taskGroup, task, _pName );
                _bOnWorkers = SW_TRUE;
                task.submit();
                return;
            }
        }
        launched.runBlock( 0, count );
    }

    void FrameJob::launchBackground( const Delegate<void()>& body )
    {
        launchSingle( body, true );
    }

    bool FrameJob::isBackgroundAvailable()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return false;
        return engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 && DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() == false;
    }

    bool FrameJob::isDone() const
    {
        return _bOnWorkers == SW_FALSE || engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().isTaskGroupComplete( _state->_taskGroup );
    }

    void FrameJob::wait()
    {
        if ( _bOnWorkers == SW_FALSE )
            return;
        // 기다리는 동안 메인 스레드 태스크가 돌아 다시 들어올 수 있다 — 태스크 그룹 참조를 하나 들고 기다린다.
        const TaskGroupHandle taskGroup   = _state->_taskGroup;
        TaskSubsystem&        taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
        if ( _bBackground == SW_TRUE )
            taskManager.waitTaskGroup( taskGroup, _pName );
        else
            taskManager.joinTaskGroup( taskGroup, _pName );
        _bOnWorkers  = SW_FALSE;
        _bBackground = SW_FALSE;
        _state->clearBodies();
    }

    bool FrameJob::finish()
    {
        wait();
        if ( _bPending == SW_FALSE )
            return false;
        _bPending = SW_FALSE;
        return true;
    }
} // namespace sw
