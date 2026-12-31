#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotBuffer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineThreadAccess.h"

namespace sw
{
    GPUInstance GPUSceneSlotBuffer::makeHole()
    {
        GPUInstance hole{};
        hole._meshBatchIndex = kHoleBatchIndex;
        return hole;
    }

    void GPUSceneSlotBuffer::apply( const vector<GPUInstance>& listSlotInstance, const vector<GPUInstanceDirtyRange>& listDirtyRange, bool bAllDirty )
    {
        const uint32 slotCount = static_cast<uint32>( listSlotInstance.size() );
        const uint32 oldCount  = static_cast<uint32>( _listSlot.size() );
        if ( slotCount != oldCount )
        {
            _listSlot.resize( slotCount, makeHole() );
            _dirty.resize( slotCount ); // 줄면 버린 꼬리의 기록을 걷어 낸다
            // 새 칸의 GPU 내용은 모른다 — 바뀐 칸으로 세고 내용을 받는다(구간에 없어도).
            for ( uint32 slot = oldCount; slot < slotCount; ++slot )
            {
                _listSlot[slot] = listSlotInstance[slot];
                _dirty.mark( slot );
                _listChangedSlot.push_back( slot );
            }
        }

        // 구간이 비고 "전체" 가 아니면 바뀐 칸이 없다(빌더는 바뀐 칸을 모두 구간으로 싣고, 넘치면 "전체" 로 보낸다 — 카메라만 움직인 빌드).
        collectCompareBlocks( listDirtyRange, bAllDirty, slotCount );
        // 작업자는 제 블록의 칸(블록끼리 겹치지 않는다)과 제 블록의 표시에만 쓴다. 바뀐 칸 장부는 뒤에서 칸 차례로 적는다.
        const GPUInstance* const pSource = listSlotInstance.data();
        GPUInstance* const       pStored = _listSlot.data();
        EngineThreadAccess::parallelFor( span<CompareBlock>( _listCompareBlock ), ParallelSchedule::byCost(), [pSource, pStored]( uint32, CompareBlock& block )
        {
            uint64 changedMask = 0; // 블록끼리 캐시 라인을 나눠 써서 끝에 한 번만 적는다
            for ( uint32 offset = 0; offset < block._count; ++offset )
            {
                const uint32 slot = block._start + offset;
                // 비트로 견준다 — 엡실론 비교는 조금씩 움직이는 물체를 영원히 "안 바뀜" 으로 본다(`DrawCandidate::operator==` 와 같은 까닭). 패딩 칸도 0 으로 맞춰 둔 값이다.
                if ( Memory::compare( &pStored[slot], &pSource[slot], sizeof( GPUInstance ) ) == 0 )
                    continue;
                pStored[slot] = pSource[slot];
                changedMask |= uint64{ 1 } << offset;
            }
            block._changedMask = changedMask;
        } );
        const span<const CompareBlock> listBlock = _listCompareBlock;
        const size_t                   oldChange = _listChangedSlot.size();
        VectorUtil::resizeForOverwrite( _listChangedSlot, oldChange + listBlock.size() * kCompareBlockSlotCount ); // 다 바뀐 만큼 열고 아래에서 줄인다
        uint32* pWrite = _listChangedSlot.data() + oldChange;
        for ( const CompareBlock& block : listBlock )
        {
            if ( block._changedMask == 0 )
                continue;
            for ( uint32 offset = 0; offset < block._count; ++offset )
            {
                if ( ( block._changedMask & ( uint64{ 1 } << offset ) ) == 0 )
                    continue;
                *pWrite = block._start + offset;
                ++pWrite;
            }
        }
        VectorUtil::resizeForOverwrite( _listChangedSlot, static_cast<size_t>( pWrite - _listChangedSlot.data() ) );
        _dirty.markAll( span<const uint32>( _listChangedSlot ).subspan( oldChange ) );
    }

    void GPUSceneSlotBuffer::collectCompareBlocks( const vector<GPUInstanceDirtyRange>& listDirtyRange, bool bAllDirty, uint32 slotCount )
    {
        _listCompareBlock.clear();
        if ( bAllDirty )
        {
            // 비교만 한다 — 내용이 같은 칸은 올리지 않는다(배치를 다시 나눠 배치 번호가 그대로인 칸).
            addCompareBlocks( 0, slotCount );
            return;
        }
        // 구간이 겹치면 두 작업자가 같은 칸을 쓴다 — 시작 차례로 합쳐 겹침을 없앤 뒤 자른다.
        _listCompareRange.assign( listDirtyRange.begin(), listDirtyRange.end() );
        VectorUtil::sort( _listCompareRange, []( const GPUInstanceDirtyRange& lhs, const GPUInstanceDirtyRange& rhs )
        { return lhs._start < rhs._start; } );
        uint32 runStart = 0;
        uint32 runEnd   = 0;
        for ( const GPUInstanceDirtyRange& range : _listCompareRange )
        {
            if ( range._start > runEnd )
            {
                addCompareBlocks( runStart, runEnd );
                runStart = range._start;
            }
            runEnd = MathUtil::max( runEnd, MathUtil::min( range._start + range._count, slotCount ) );
        }
        addCompareBlocks( runStart, runEnd );
    }

    void GPUSceneSlotBuffer::addCompareBlocks( uint32 start, uint32 end )
    {
        for ( uint32 blockStart = start; blockStart < end; blockStart += kCompareBlockSlotCount )
        {
            _listCompareBlock.push_back( CompareBlock{ blockStart, MathUtil::min( kCompareBlockSlotCount, end - blockStart ), 0 } );
        }
    }

    void GPUSceneSlotBuffer::takeChangedSlots( vector<uint32>& outListSlot )
    {
        outListSlot.clear();
        outListSlot.swap( _listChangedSlot );
    }

    void GPUSceneSlotBuffer::reset()
    {
        _listSlot.clear();
        _listChangedSlot.clear();
        _dirty.reset();
    }
} // namespace sw
