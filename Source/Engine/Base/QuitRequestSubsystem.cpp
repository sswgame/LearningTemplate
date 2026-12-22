#include "pch.h"

#include "Engine/Base/QuitRequestSubsystem.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/EngineSubsystemRegistration.h"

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

    void QuitRequestSubsystem::replaceRequest( ProcessExitCode exitCode )
    {
        _bRequested = SW_FALSE;
        request( exitCode );
    }
} // namespace sw

namespace sw
{
    // 종료 요청 · 코드 — 호스트 · 엔진 · 모듈이 건다.
    SW_ENGINE_SUBSYSTEM_SLOT( QuitRequestSubsystem );
    SW_ENGINE_SUBSYSTEM( QuitRequestSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
