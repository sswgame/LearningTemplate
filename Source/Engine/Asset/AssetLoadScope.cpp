#include "pch.h"

#include "Engine/Asset/AssetLoadScope.h"

#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    uint64 AssetLoadRecord::computeTotalNanos() const
    {
        uint64 total = 0;
        for ( const uint64 nanos : _arrPhaseNanos )
        {
            total += nanos;
        }
        return total;
    }

    AssetLoadScope::AssetLoadScope( const utf8* pKind, string_view path )
        : _pObserver{ engine::findSubsystem<IAssetLoadObserver>() }
        , _record{}
        , _phaseStart{}
        , _phase{ AssetLoadPhase::IO }
        , _bActive{ SW_FALSE }
    {
        if ( _pObserver == nullptr || _pObserver->isRecording() == false )
            return;
        _record._kind       = hashed_string( pKind );
        _record._path       = string( path );
        const bool bWorker  = engine::isEveryEngineSubsystemBound() && engine::getSubsystem<TaskSubsystem>().isMainThread() == false;
        _record._bAsync     = bWorker ? SW_TRUE : SW_FALSE;
        _record._bSucceeded = SW_FALSE;
        _phaseStart         = MonotonicClock::now();
        _bActive            = SW_TRUE;
    }

    AssetLoadScope::~AssetLoadScope()
    {
        if ( _bActive == SW_FALSE )
            return;
        beginPhase( AssetLoadPhase::Count );
        _pObserver->submit( _record ); // 받는 쪽이 있고 켜져 있을 때만 `_bActive` 가 선다
    }

    void AssetLoadScope::beginPhase( AssetLoadPhase phase )
    {
        if ( _bActive == SW_FALSE )
            return;
        const MonotonicNanoseconds now = MonotonicClock::now();
        if ( _phase != AssetLoadPhase::Count && now > _phaseStart )
            _record._arrPhaseNanos[_phase] += static_cast<uint64>( ( now - _phaseStart ).toNanoseconds() );
        _phase      = phase;
        _phaseStart = now;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_SLOT( IAssetLoadObserver, HostOnly );
} // namespace sw
