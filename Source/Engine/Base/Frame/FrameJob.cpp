#include "pch.h"

#include "Engine/Base/Frame/FrameJob.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    struct FrameJob::State
    {
        TaskGroupHandle _stage{};
    };

    FrameJob::FrameJob( const utf8* pName )
        : _state{ make_unique<State>() }
        , _pName{ pName }
        , _bPending{ SW_FALSE }
        , _bOnWorkers{ SW_FALSE }
    {
    }

    FrameJob::~FrameJob()
    {
        wait();
    }

    void FrameJob::launch( const Delegate<void()>& body )
    {
        _bPending = SW_TRUE;
        if ( engine::isEveryEngineSubsystemBound() )
        {
            TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
            TaskHandle     task        = taskManager.emplaceTask( _pName, body );
            if ( task.isValid() )
            {
                taskManager.addToTaskGroup( _state->_stage, task, _pName );
                _bOnWorkers = SW_TRUE;
                task.submit();
                return;
            }
        }
        body();
    }

    void FrameJob::launchParallel( uint32 count, const Delegate<void( uint32, uint32 )>& body )
    {
        _bPending = SW_TRUE;
        if ( engine::isEveryEngineSubsystemBound() )
        {
            TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
            TaskHandle     task        = taskManager.emplaceParallelBlock( 0, count, body );
            if ( task.isValid() )
            {
                taskManager.addToTaskGroup( _state->_stage, task, _pName );
                _bOnWorkers = SW_TRUE;
                task.submit();
                return;
            }
        }
        body( 0, count );
    }

    void FrameJob::wait()
    {
        if ( _bOnWorkers == SW_FALSE )
            return;
        // 기다리는 동안 메인 스레드 태스크가 돌아 다시 들어올 수 있다 — 스테이지 참조를 하나 들고 기다린다.
        const TaskGroupHandle stage = _state->_stage;
        engine::getSubsystem<TaskSubsystem>().joinTaskGroup( stage, _pName );
        _bOnWorkers = SW_FALSE;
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
