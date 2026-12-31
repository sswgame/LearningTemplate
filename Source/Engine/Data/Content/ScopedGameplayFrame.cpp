#include "pch.h"

#include "Engine/Data/Content/ScopedGameplayFrame.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Data/Content/IGameplayReadListener.h"

namespace sw
{
    ScopedGameplayFrame::ScopedGameplayFrame( const bool bGameplayRunning )
        : _bActive{ bGameplayRunning ? SW_TRUE : SW_FALSE }
    {
        if ( _bActive == SW_TRUE )
            SW_DEV_CALL( _gameplayRead, onGameplayFrameChanged( true ) );
    }

    ScopedGameplayFrame::~ScopedGameplayFrame()
    {
        if ( _bActive == SW_TRUE )
            SW_DEV_CALL( _gameplayRead, onGameplayFrameChanged( false ) );
    }

    ScopedSyncReadAllowance::ScopedSyncReadAllowance()
    {
        SW_DEV_CALL( _gameplayRead, onSyncReadAllowanceChanged( true ) );
    }

    ScopedSyncReadAllowance::~ScopedSyncReadAllowance()
    {
        SW_DEV_CALL( _gameplayRead, onSyncReadAllowanceChanged( false ) );
    }
} // namespace sw
