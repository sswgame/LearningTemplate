#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneDirtySlots.h"

#include "Core/Algorithm/VectorUtil.h"

#include <algorithm>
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
        // 한 번에 적은 칸은 이미 오름차순이다(`GPUSceneSlotBuffer::apply` · 지난 행렬 기록). 여러 번 나눠 적힌 때만 정렬한다.
        uint32* const pSlot     = _listSlot.data();
        const size_t  slotCount = _listSlot.size();
        if ( std::is_sorted( pSlot, pSlot + slotCount ) == false )
            VectorUtil::sortRange( pSlot, pSlot + slotCount );
        // 구간 수는 칸 수를 넘지 않아 실패하지 않는다.
        (void)GPUInstanceDirtyRange::appendSlots( outListRun, span<const uint32>( pSlot, slotCount ), std::numeric_limits<uint32>::max() );
        return true;
    }

    void GPUSceneDirtySlots::clear()
    {
        uint8* const pFlag = _listFlag.data();
        for ( const uint32 slot : span<const uint32>( _listSlot ) )
        {
            pFlag[slot] = 0u;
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
