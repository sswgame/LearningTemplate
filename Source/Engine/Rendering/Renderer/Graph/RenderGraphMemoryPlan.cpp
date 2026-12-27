#include "pch.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraphMemoryPlan.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    bool RenderGraphMemoryPlan::overlapsInTime( const RenderGraphMemoryItem& left, const RenderGraphMemoryItem& right )
    {
        return left._firstLevel <= right._lastLevel && right._firstLevel <= left._lastLevel;
    }

    RenderGraphMemoryPlan RenderGraphMemoryPlan::make( const vector<RenderGraphMemoryItem>& items )
    {
        RenderGraphMemoryPlan plan;
        plan._offsets.assign( items.size(), 0 );
        // 큰 것부터 놓는다 — 작은 것이 큰 것의 틈을 채운다. 같은 크기는 앞 레벨, 그다음 목록 차례(결정적).
        vector<uint32> orders;
        orders.reserve( items.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( items.size() ); ++index )
        {
            // `MathUtil::align` 은 0 이하 정렬이면 값을 그대로 돌려줘, 백엔드가 0 을 주면 정렬 안 된 오프셋이 조용히 나온다.
            SW_ASSERT( items[index]._sizeBytes == 0 || MathUtil::isPowerOfTwo( items[index]._alignment ) );
            if ( items[index]._sizeBytes > 0 )
                orders.push_back( index );
            plan._sumBytes += items[index]._sizeBytes;
        }
        VectorUtil::sort<SortStability::Stable>( orders, [&items]( uint32 left, uint32 right )
        {
            if ( items[left]._sizeBytes != items[right]._sizeBytes )
                return items[left]._sizeBytes > items[right]._sizeBytes;
            return items[left]._firstLevel < items[right]._firstLevel;
        } );

        vector<uint32> placedList;
        placedList.reserve( orders.size() );
        for ( const uint32 index : orders )
        {
            const RenderGraphMemoryItem& item = items[index];
            // 수명이 겹치는 이미 놓은 항목의 바이트 구간을 피해 가장 낮은 정렬된 자리를 찾는다. 피할 구간에 걸리면 그 끝 뒤로 옮겨 다시 본다(구간 수만큼 돌면 끝난다).
            uint64 offset = 0;
            bool   bMoved = true;
            while ( bMoved )
            {
                bMoved = false;
                for ( const uint32 placedIndex : placedList )
                {
                    const RenderGraphMemoryItem& placed      = items[placedIndex];
                    const uint64                 placedBegin = plan._offsets[placedIndex];
                    const uint64                 placedEnd   = placedBegin + placed._sizeBytes;
                    const bool                   bBytes      = offset < placedEnd && placedBegin < offset + item._sizeBytes;
                    if ( bBytes == false || overlapsInTime( item, placed ) == false )
                        continue;
                    offset = MathUtil::align( placedEnd, item._alignment );
                    bMoved = true;
                }
            }
            offset               = MathUtil::align( offset, item._alignment );
            plan._offsets[index] = offset;
            plan._heapBytes      = MathUtil::max( plan._heapBytes, offset + item._sizeBytes );
            placedList.push_back( index );
        }
        return plan;
    }
} // namespace sw
