#include "pch.h"

#include "Engine/Foundation/QuitRequestSubsystem.h"

#include "Core/Log/Logger.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"

namespace sw
{
    QuitRequestSubsystem::QuitRequestSubsystem()
        : _exitCode{ ProcessExitCode::Passed }
        , _bRequested{ SW_FALSE }
    {
    }

    void QuitRequestSubsystem::request( ProcessExitCode exitCode )
    {
        if ( _bRequested )
            return;
        _bRequested = SW_TRUE;
        _exitCode   = exitCode;
        SW_LOG_INFO_ID( "Engine.QuitRequestedExitCode", "Quit requested (exit code %# %#)", static_cast<int32>( exitCode ), findProcessExitCodeLabel( static_cast<int32>( exitCode ) ) );
    }
} // namespace sw

namespace sw
{
    // 종료 요청 · 코드 — 호스트 · 엔진 · 모듈이 건다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( QuitRequestSubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( QuitRequestSubsystem ) );
} // namespace sw
