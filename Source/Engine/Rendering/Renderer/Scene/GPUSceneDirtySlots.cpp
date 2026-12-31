#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneDirtySlots.h"

#include "Core/Algorithm/VectorUtil.h"

#include <limits>
#include <utility>

namespace sw
{
    namespace
    {
        struct GPUSceneDirtySlotsInternal
        {
            /// @brief 바뀐 칸이 칸 수의 이 분의 1 이상이면 정렬하지 않고 표시를 훑습니다. 정렬은 바뀐 칸마다 log N(만 칸에 약 13) 번 견주고 훑기는 모든 칸을 한 번 읽는다.
            static constexpr uint32 kFlagScanRatio = 16;
        };
    } // namespace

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
        // 구간 수는 칸 수를 넘지 않아 `appendSlot` 이 실패하지 않는다.
        constexpr uint32 kMaxRunCount = std::numeric_limits<uint32>::max();
        const uint32     slotCount    = static_cast<uint32>( _listFlag.size() );
        if ( static_cast<uint64>( _listSlot.size() ) * GPUSceneDirtySlotsInternal::kFlagScanRatio >= slotCount )
        {
            // 많이 바뀌었으면 표시를 칸 순으로 훑는다. 모두 움직이는 장면은 프레임마다 여기로 오고, 표시 한 바퀴(칸마다 1 바이트)가 정렬(N log N)보다 싸다.
            const uint8* const pFlag = std::as_const( _listFlag ).data();
            for ( uint32 slot = 0; slot < slotCount; ++slot )
            {
                if ( pFlag[slot] != 0u )
                    (void)GPUInstanceDirtyRange::appendSlot( outListRun, slot, kMaxRunCount );
            }
            return true;
        }
        VectorUtil::sort( _listSlot );
        for ( const uint32 slot : _listSlot )
        {
            (void)GPUInstanceDirtyRange::appendSlot( outListRun, slot, kMaxRunCount );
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
