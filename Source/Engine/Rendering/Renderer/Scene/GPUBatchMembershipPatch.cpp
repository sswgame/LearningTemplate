#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUBatchMembershipPatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    namespace
    {
        struct GPUBatchMembershipPatchInternal
        {
            /** @brief 구간 시작 순입니다. */
            static bool isRangeBefore( const GPUInstanceDirtyRange& rangeA, const GPUInstanceDirtyRange& rangeB ) { return rangeA._start < rangeB._start; }

            /** @brief 차례 [@p start, @p start + @p count) 를 바뀐 구간에 더합니다. 바로 앞 구간에 이어지면 늘립니다. */
            static void appendRange( vector<GPUInstanceDirtyRange>& inoutListRange, uint32 start, uint32 count )
            {
                if ( inoutListRange.empty() == false && inoutListRange.back()._start + inoutListRange.back()._count == start )
                    inoutListRange.back()._count += count;
                else
                    inoutListRange.push_back( GPUInstanceDirtyRange{ start, count } );
            }

            /** @brief 배치 번호, 그다음 칸 순입니다. */
            static bool isBefore( const GPUBatchMemberEntry& entryA, const GPUBatchMemberEntry& entryB )
            {
                return entryA._batchIndex != entryB._batchIndex ? entryA._batchIndex < entryB._batchIndex : entryA._slot < entryB._slot;
            }
        };
    } // namespace

    void GPUInstanceOrder::truncate( uint32 count )
    {
        if ( count >= getCount() )
            return;
        _listSlot.resize( count );
        _changedFrom = MathUtil::min( _changedFrom, count );
    }

    void GPUInstanceOrder::append( uint32 slot )
    {
        _changedFrom = MathUtil::min( _changedFrom, getCount() );
        _listSlot.push_back( slot );
    }

    void GPUInstanceOrder::replace( vector<uint32>& inoutListSlot, const vector<GPUInstanceDirtyRange>& listChanged )
    {
        // 줄기만 했으면 구간이 없어도 바뀐 것이다(새 목록을 발행해야 한다).
        if ( inoutListSlot.size() < _listSlot.size() )
            _changedFrom = MathUtil::min( _changedFrom, static_cast<uint32>( inoutListSlot.size() ) );
        _listSlot.swap( inoutListSlot );
        _listChanged.insert( _listChanged.end(), listChanged.begin(), listChanged.end() );
    }

    void GPUInstanceOrder::takeChanges( vector<GPUInstanceDirtyRange>& outListRange )
    {
        const uint32 count = getCount();
        if ( _changedFrom < count )
            _listChanged.push_back( GPUInstanceDirtyRange{ _changedFrom, count - _changedFrom } );
        // 고치기와 꼬리 재방출이 겹쳐 적을 수 있다 — 겹친 복사 구간을 내지 않도록 정렬해 합친다.
        VectorUtil::sort( _listChanged, &GPUBatchMembershipPatchInternal::isRangeBefore );
        outListRange.clear();
        for ( const GPUInstanceDirtyRange& range : _listChanged )
        {
            const uint32 end = MathUtil::min( range._start + range._count, count );
            if ( range._start >= end )
                continue;
            if ( outListRange.empty() == false && range._start <= outListRange.back()._start + outListRange.back()._count )
                outListRange.back()._count = MathUtil::max( outListRange.back()._start + outListRange.back()._count, end ) - outListRange.back()._start;
            else
                outListRange.push_back( GPUInstanceDirtyRange{ range._start, end - range._start } );
        }
        _listChanged.clear();
        _changedFrom = kUnchanged;
    }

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

    void GPUBatchMembershipPatch::rewriteOrder( GPUMeshBatch* pBatch, uint32 batchCount, uint32 freshBatchBegin, GPUInstanceOrder& ioOrder )
    {
        // 배치 안은 칸 순이다(결정적이다). 다시 나누기도 배치 안을 칸 순으로 놓으므로(`GPUSceneBuilder::SortEntry::isDrawnBefore`) 칸이 어느 빌드에
        // 들어왔든(머티리얼이 늦게 준비된 칸 포함) 차례가 같다. 끝에 붙이면 도착 차례가 그리기 차례로 남는다.
        VectorUtil::sort( _listEnter, &GPUBatchMembershipPatchInternal::isBefore );
        VectorUtil::sort( _listLeave, &GPUBatchMembershipPatchInternal::isBefore );
        // 비우지 않고 크기만 맞춘다 — 비우면 차례 수만큼 0 으로 다시 채운다.
        const vector<uint32>& listOldOrder = ioOrder.getSlots();
        _listScratchOrder.resize( listOldOrder.size() + _listEnter.size() );
        _listScratchChanged.clear();
        uint32*       pOut        = _listScratchOrder.data();
        const uint32* pOld        = listOldOrder.data();
        const uint32  oldOrderEnd = static_cast<uint32>( listOldOrder.size() );
        uint32        written     = 0;
        const auto    copyOld     = [this, pOut, pOld, &written]( uint32 begin, uint32 end )
        {
            // 베낀 블록은 자리가 밀렸을 때만 값이 다르다(차례의 칸은 겹치지 않는다).
            if ( written != begin && begin < end )
                GPUBatchMembershipPatchInternal::appendRange( _listScratchChanged, written, end - begin );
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
                    if ( written >= oldOrderEnd || pOld[written] != slot )
                        GPUBatchMembershipPatchInternal::appendRange( _listScratchChanged, written, 1u );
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
        _listScratchOrder.resize( written );
        ioOrder.replace( _listScratchOrder, _listScratchChanged );
        SW_ASSERT( enterCursor == _listEnter.size() && leaveCursor == _listLeave.size() ); // 드나드는 칸의 배치 번호가 범위 안이어야 모두 반영된다
    }
} // namespace sw
