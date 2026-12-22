#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUBatchMembershipPatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    namespace
    {
        struct GPUBatchMembershipPatchInternal
        {
            /** @brief 배치 번호, 그다음 칸 순입니다. */
            static bool isBefore( const GPUBatchMemberEntry& entryA, const GPUBatchMemberEntry& entryB )
            {
                return entryA._batchIndex != entryB._batchIndex ? entryA._batchIndex < entryB._batchIndex : entryA._slot < entryB._slot;
            }
        };
    } // namespace

    void GPUBatchMembershipPatch::reset( uint32 slotCount )
    {
        // 지난 빌드에 표시한 칸만 되돌린다(칸 수만큼 지우지 않는다).
        for ( const GPUBatchMemberEntry& entry : _listEnter )
        {
            _listFlag[entry._slot] = 0u;
        }
        for ( const GPUBatchMemberEntry& entry : _listLeave )
        {
            _listFlag[entry._slot] = 0u;
        }
        _listFlag.resize( slotCount, 0u );
        _listEnter.clear();
        _listLeave.clear();
    }

    void GPUBatchMembershipPatch::markLeave( uint32 batchIndex, uint32 slot )
    {
        SW_ASSERT( slot < _listFlag.size() );
        _listFlag[slot] = static_cast<uint8>( _listFlag[slot] | kLeave );
        _listLeave.push_back( GPUBatchMemberEntry{ batchIndex, slot } );
    }

    void GPUBatchMembershipPatch::addEnter( uint32 batchIndex, uint32 slot )
    {
        SW_ASSERT( slot < _listFlag.size() );
        _listFlag[slot] = static_cast<uint8>( _listFlag[slot] | kEnter );
        _listEnter.push_back( GPUBatchMemberEntry{ batchIndex, slot } );
    }

    void GPUBatchMembershipPatch::rewriteOrder( GPUMeshBatch* pBatch, uint32 batchCount, uint32 freshBatchBegin, const vector<uint32>& listOldOrder,
                                                vector<uint32>& outListOrder )
    {
        // 배치 안은 칸 순이다(결정적이다). 다시 나누기도 배치 안을 칸 순으로 놓으므로(`GPUSceneBuilder::SortEntry::isDrawnBefore`) 칸이 어느 빌드에
        // 들어왔든(머티리얼이 늦게 준비된 칸 포함) 차례가 같다. 끝에 붙이면 도착 차례가 그리기 차례로 남는다.
        VectorUtil::sort( _listEnter, &GPUBatchMembershipPatchInternal::isBefore );
        VectorUtil::sort( _listLeave, &GPUBatchMembershipPatchInternal::isBefore );
        // 비우지 않고 크기만 맞춘다 — 비우면 차례 수만큼 0 으로 다시 채운다.
        outListOrder.resize( listOldOrder.size() + _listEnter.size() );
        uint32*       pOut        = outListOrder.data();
        const uint32* pOld        = listOldOrder.data();
        const uint32  oldOrderEnd = static_cast<uint32>( listOldOrder.size() );
        uint32        written     = 0;
        const auto    copyOld     = [pOut, pOld, &written]( uint32 begin, uint32 end )
        {
            Memory::copy( pOut + written, pOld + begin, static_cast<size_t>( end - begin ) * sizeof( uint32 ) );
            written += end - begin;
        };

        uint32 visibleBase  = 0;
        uint32 headCapacity = 0;
        size_t enterCursor  = 0;
        size_t leaveCursor  = 0;
        for ( uint32 batchIndex = 0; batchIndex < batchCount; ++batchIndex )
        {
            GPUMeshBatch& batch    = pBatch[batchIndex];
            const bool    bFresh   = batchIndex >= freshBatchBegin; // 이번에 끝에 붙인 배치 — 지난 구성원이 없다
            const uint32  oldCount = bFresh ? 0u : batch._instanceCount;
            const uint32  oldEnd   = MathUtil::min( batch._instanceBase + oldCount, oldOrderEnd );
            uint32        cursor   = MathUtil::min( batch._instanceBase, oldEnd );
            batch._instanceBase    = written;
            // 드나드는 칸을 칸 순으로 하나씩 반영한다 — 그 앞의 남는 구성원은 통째로 베낀다.
            while ( true )
            {
                const bool bLeave = leaveCursor < _listLeave.size() && _listLeave[leaveCursor]._batchIndex == batchIndex;
                const bool bEnter = enterCursor < _listEnter.size() && _listEnter[enterCursor]._batchIndex == batchIndex;
                if ( bLeave == false && bEnter == false )
                    break;
                const bool   bTakeLeave = bLeave && ( bEnter == false || _listLeave[leaveCursor]._slot <= _listEnter[enterCursor]._slot );
                const uint32 slot       = bTakeLeave ? _listLeave[leaveCursor]._slot : _listEnter[enterCursor]._slot;
                const uint32 position   = static_cast<uint32>( std::lower_bound( pOld + cursor, pOld + oldEnd, slot ) - pOld );
                copyOld( cursor, position );
                cursor = position;
                if ( bTakeLeave )
                {
                    SW_ASSERT( position < oldEnd && pOld[position] == slot );
                    ++cursor;
                    ++leaveCursor;
                }
                else
                {
                    pOut[written++] = slot;
                    ++enterCursor;
                }
            }
            copyOld( cursor, oldEnd );
            batch._instanceCount = written - batch._instanceBase;
            const bool bLODLevel = bFresh == false && oldCount == 0u && batch._lodLevelCount == 0u;
            if ( bLODLevel == false )
                headCapacity = batch._instanceCount;
            batch._visibleBase     = visibleBase;
            batch._visibleCapacity = bLODLevel ? headCapacity : batch._instanceCount;
            visibleBase += batch._visibleCapacity;
        }
        outListOrder.resize( written );
        SW_ASSERT( enterCursor == _listEnter.size() && leaveCursor == _listLeave.size() ); // 드나드는 칸의 배치 번호가 범위 안이어야 모두 반영된다
    }
} // namespace sw
