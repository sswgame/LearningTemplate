#include "pch.h"

#include "Core/Subsystem/DelegateSubsystem.h"

namespace sw
{
    DelegateSubsystem::DelegateSubsystem( const utf8* pName, MemoryTag memoryTag, span<const utf8* const> dependencies, StartDelegate onStart, StopDelegate onStop,
                                          span<const utf8* const> dependentList )
        : Subsystem{ memoryTag }
        , _pName{ pName }
        , _dependencies{ dependencies }
        , _dependentList{ dependentList }
        , _onStart{ std::move( onStart ) }
        , _onStop{ std::move( onStop ) }
    {
    }

    SubsystemInitResult DelegateSubsystem::initializeSubsystem()
    {
        if ( _onStart.isBound() && _onStart() == false )
            return SubsystemInitResult::Failed;
        return SubsystemInitResult::Succeeded;
    }

    void DelegateSubsystem::shutdownSubsystem()
    {
        if ( _onStop.isBound() )
            _onStop();
    }

    DelegateGameInstanceSubsystem::DelegateGameInstanceSubsystem( const utf8* pName, span<const utf8* const> dependencies, SubsystemHostMask host, ResetDelegate onReset, FindDelegate onFind )
        : _pName{ pName }
        , _dependencies{ dependencies }
        , _onReset{ std::move( onReset ) }
        , _onFind{ std::move( onFind ) }
        , _host{ host }
    {
    }

    void DelegateGameInstanceSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( _onReset.isBound() )
            _onReset( boundary );
    }

    const utf8* DelegateGameInstanceSubsystem::findGameInstanceStateName() const
    {
        return _onFind.isBound() ? _onFind() : nullptr;
    }
} // namespace sw
