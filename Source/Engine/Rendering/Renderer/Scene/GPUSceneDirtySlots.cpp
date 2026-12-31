#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneDirtySlots.h"

#include "Core/Algorithm/VectorUtil.h"

#include <limits>

namespace sw
{
    void GPUSceneDirtySlots::resize( uint32 slotCount )
    {
        const uint32 oldCount = static_cast<uint32>( _listFlag.size() );
        _listFlag.resize( slotCount, 0u );
        if ( slotCount >= oldCount )
            return;
        VectorUtil::removeIf( _listSlot, [slotCount]( const uint32 slot )
        { return slot >= slotCount; } );
    }

    void GPUSceneDirtySlots::mark( uint32 slot )
    {
        if ( _listFlag[slot] != 0u )
            return;
        _listFlag[slot] = 1u;
        _listSlot.push_back( slot );
    }

    void GPUSceneDirtySlots::markAll( span<const uint32> listSlot )
    {
        const size_t oldCount  = _listSlot.size();
        const size_t slotCount = _listFlag.size();
        VectorUtil::resizeForOverwrite( _listSlot, oldCount + listSlot.size() );
        uint8* const pFlag  = _listFlag.data();
        uint32*      pWrite = _listSlot.data() + oldCount;
        for ( const uint32 slot : listSlot )
        {
            SW_ASSERT( slot < slotCount );
            if ( pFlag[slot] != 0u )
                continue;
            pFlag[slot] = 1u;
            *pWrite     = slot;
            ++pWrite;
        }
        VectorUtil::resizeForOverwrite( _listSlot, static_cast<size_t>( pWrite - _listSlot.data() ) );
    }

    bool GPUSceneDirtySlots::collectRuns( vector<GPUInstanceDirtyRange>& outListRun )
    {
        outListRun.clear();
        if ( _bFullUploadPending != SW_FALSE )
            return false;
        VectorUtil::sort( _listSlot );
        // 구간 수는 칸 수를 넘지 않아 실패하지 않는다.
        for ( const uint32 slot : _listSlot )
        {
            (void)GPUInstanceDirtyRange::appendSlot( outListRun, slot, std::numeric_limits<uint32>::max() );
        }
        return true;
    }

    void GPUSceneDirtySlots::clear()
    {
        for ( const uint32 slot : _listSlot )
        {
            _listFlag[slot] = 0u;
        }
        _listSlot.clear();
        _bFullUploadPending = SW_FALSE;
    }

    void GPUSceneDirtySlots::reset()
    {
        _listSlot.clear();
        _listFlag.clear();
        _bFullUploadPending = SW_TRUE;
    }
} // namespace sw
