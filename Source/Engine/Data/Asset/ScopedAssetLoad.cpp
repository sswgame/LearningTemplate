#include "pch.h"

#include "Engine/Data/Asset/ScopedAssetLoad.h"

#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    uint64 AssetLoadRecord::computeTotalNanoseconds() const
    {
        uint64 total = 0;
        for ( const uint64 nanos : _phaseNanosArray )
        {
            total += nanos;
        }
        return total;
    }

    ScopedAssetLoad::ScopedAssetLoad( const utf8* pType, string_view path )
        : _pListener{ engine::EngineScopeUtil::findSubsystem<IAssetLoadListener>() }
        , _record{}
        , _phaseStart{}
        , _phase{ AssetLoadPhase::IO }
        , _bActive{ SW_FALSE }
    {
        if ( _pListener == nullptr || _pListener->isRecording() == false )
            return;
        _record._type       = hashed_string( pType );
        _record._path       = string( path );
        const bool bWorker  = engine::EngineScopeUtil::isEveryEngineSubsystemBound() && engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().isMainThread() == false;
        _record._bAsync     = bWorker ? SW_TRUE : SW_FALSE;
        _record._bSucceeded = SW_FALSE;
        _phaseStart         = MonotonicClock::now();
        _bActive            = SW_TRUE;
    }

    ScopedAssetLoad::~ScopedAssetLoad()
    {
        if ( _bActive == SW_FALSE )
            return;
        beginPhase( AssetLoadPhase::Count );
        _pListener->submit( _record ); // 받는 쪽이 있고 켜져 있을 때만 `_bActive` 가 선다
    }

    void ScopedAssetLoad::beginPhase( AssetLoadPhase phase )
    {
        if ( _bActive == SW_FALSE )
            return;
        const MonotonicNanoseconds now = MonotonicClock::now();
        if ( _phase != AssetLoadPhase::Count && now > _phaseStart )
            _record._phaseNanosArray[_phase] += static_cast<uint64>( ( now - _phaseStart ).toNanoseconds() );
        _phase      = phase;
        _phaseStart = now;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( IAssetLoadListener );
} // namespace sw
