#include "pch.h"

#include "Core/Subsystem/DelegateSubsystem.h"

namespace sw
{
    DelegateSubsystem::DelegateSubsystem( const utf8* pName, span<const utf8* const> listDependency, StartDelegate onStart, StopDelegate onStop, span<const utf8* const> listDependent,
                                          MemoryTag memoryTag )
        : Subsystem{ memoryTag }
        , _pName{ pName }
        , _listDependency{ listDependency }
        , _listDependent{ listDependent }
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

    DelegateGameInstanceSubsystem::DelegateGameInstanceSubsystem( const utf8* pName, span<const utf8* const> listDependency, SubsystemHostMask host, ResetDelegate onReset, FindDelegate onFind )
        : _pName{ pName }
        , _listDependency{ listDependency }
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
