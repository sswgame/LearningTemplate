#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneDirtySlots.h"

#include "Core/Algorithm/VectorUtil.h"

#include <limits>

namespace sw
{
    void GPUSceneDirtySlots::resize( uint32 slotCount )
    {
        const uint32 oldCount = static_cast<uint32>( _flagList.size() );
        _flagList.resize( slotCount, 0u );
        if ( slotCount >= oldCount )
            return;
        VectorUtil::removeIf( _slots, [slotCount]( const uint32 slot )
        { return slot >= slotCount; } );
    }

    void GPUSceneDirtySlots::mark( uint32 slot )
    {
        if ( _flagList[slot] != 0u )
            return;
        _flagList[slot] = 1u;
        _slots.push_back( slot );
    }

    bool GPUSceneDirtySlots::collectRuns( vector<GPUInstanceDirtyRange>& outRuns )
    {
        outRuns.clear();
        if ( _bFullUploadPending != SW_FALSE )
            return false;
        VectorUtil::sort( _slots );
        // 구간 수는 칸 수를 넘지 않아 실패하지 않는다.
        for ( const uint32 slot : _slots )
        {
            (void)GPUInstanceDirtyRange::appendSlot( outRuns, slot, std::numeric_limits<uint32>::max() );
        }
        return true;
    }

    void GPUSceneDirtySlots::clear()
    {
        for ( const uint32 slot : _slots )
        {
            _flagList[slot] = 0u;
        }
        _slots.clear();
        _bFullUploadPending = SW_FALSE;
    }

    void GPUSceneDirtySlots::reset()
    {
        _slots.clear();
        _flagList.clear();
        _bFullUploadPending = SW_TRUE;
    }
} // namespace sw
