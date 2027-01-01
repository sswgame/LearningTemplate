#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneDirtySlots.h"

#include "Core/Algorithm/VectorUtil.h"

#include <algorithm>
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
        // 한 번에 적은 칸은 이미 오름차순이다(`GPUSceneSlotBuffer::apply` · 지난 행렬 기록). 여러 번 나눠 적혀 섞인 때(구성원 고치기의 구간은 드나든 칸 뒤에 움직인 칸이 온다)만 칸 순으로 다시 놓는다.
        uint32* const pSlot        = _listSlot.data();
        const size_t  changedCount = _listSlot.size();
        const size_t  slotCount    = _listFlag.size();
        const bool    bSorted      = std::is_sorted( pSlot, pSlot + changedCount );
        const bool    bScanFlags   = bSorted == false && changedCount * GPUSceneDirtySlotsInternal::kFlagScanRatio >= slotCount;
        if ( bScanFlags )
        {
            // 표시가 선 칸이 곧 목록의 칸이라 목록을 그 자리에서 칸 순으로 다시 쓴다. 많이 바뀌었으면 표시 한 바퀴(칸마다 1 바이트)가 정렬(N log N)보다 싸다.
            const uint8* const pFlag  = std::as_const( _listFlag ).data();
            uint32*            pWrite = pSlot;
            for ( size_t slot = 0; slot < slotCount; ++slot )
            {
                if ( pFlag[slot] == 0u )
                    continue;
                *pWrite = static_cast<uint32>( slot );
                ++pWrite;
            }
        }
        else if ( bSorted == false )
        {
            VectorUtil::sortRange( pSlot, pSlot + changedCount );
        }
        // 구간 수는 칸 수를 넘지 않아 실패하지 않는다.
        (void)GPUInstanceDirtyRange::appendSlots( outListRun, span<const uint32>( pSlot, changedCount ), std::numeric_limits<uint32>::max() );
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
