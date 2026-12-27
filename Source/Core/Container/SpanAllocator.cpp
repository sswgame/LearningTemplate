#include "pch.h"

#include "Core/Container/SpanAllocator.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    SpanAllocator::SpanAllocator()
        : _freeSpans{}
        , _deferredSpanList{}
        , _capacity{ 0 }
        , _allocatedCount{ 0 }
    {
    }

    SpanAllocator::SpanAllocator( uint32 capacity )
        : _freeSpans{}
        , _deferredSpanList{}
        , _capacity{ 0 }
        , _allocatedCount{ 0 }
    {
        reset( capacity );
    }

    void SpanAllocator::reset( uint32 capacity )
    {
        _freeSpans.clear();
        _deferredSpanList = RetireList<Span>{};
        _capacity         = capacity;
        _allocatedCount   = 0;
        if ( capacity > 0 )
            _freeSpans.push_back( Span{ 0, capacity } );
    }

    void SpanAllocator::grow( uint32 newCapacity )
    {
        if ( newCapacity <= _capacity )
            return;
        const uint32 oldCapacity = _capacity;
        _capacity                = newCapacity;
        // 꼬리에 빈 구간을 더한다 — 마지막 빈 구간이 옛 끝에 닿아 있으면 늘리고, 아니면 새로 둔다.
        const bool bTailFree = _freeSpans.empty() == false && _freeSpans.back()._offset + _freeSpans.back()._count == oldCapacity;
        if ( bTailFree )
            _freeSpans.back()._count += newCapacity - oldCapacity;
        else
            _freeSpans.push_back( Span{ oldCapacity, newCapacity - oldCapacity } );
    }

    uint32 SpanAllocator::allocate( uint32 count )
    {
        if ( count == 0 )
            return kInvalidOffset;

        // 가장 잘 맞는 빈 구간 — 크기가 같으면 곧바로, 아니면 가장 작게 남는 것. 큰 구간을 아껴 큰 메시가 들어갈 공간을 남긴다.
        size_t bestIndex = _freeSpans.size();
        for ( size_t index = 0; index < _freeSpans.size(); ++index )
        {
            const uint32 spanCount = _freeSpans[index]._count;
            if ( spanCount < count )
                continue;
            const bool bBetter = bestIndex == _freeSpans.size() || spanCount < _freeSpans[bestIndex]._count;
            if ( bBetter )
                bestIndex = index;
            if ( spanCount == count )
                break;
        }
        if ( bestIndex == _freeSpans.size() )
            return kInvalidOffset;

        Span&        span   = _freeSpans[bestIndex];
        const uint32 offset = span._offset;
        if ( span._count == count )
        {
            VectorUtil::removeAt( _freeSpans, bestIndex );
        }
        else
        {
            span._offset += count;
            span._count -= count;
        }
        _allocatedCount += count;
        return offset;
    }

    void SpanAllocator::free( uint32 offset, uint32 count )
    {
        if ( count == 0 )
            return;
        if ( insertFreeSpan( offset, count ) )
            _allocatedCount -= count;
    }

    void SpanAllocator::freeDeferred( uint32 offset, uint32 count, uint64 fenceValue )
    {
        if ( count == 0 )
            return;
        const bool bInRange = offset < _capacity && count <= _capacity - offset;
        if ( bInRange == false )
        {
            SW_ASSERT( false && "SpanAllocator::freeDeferred: the span is outside the capacity; ignoring it" );
            return;
        }
        _deferredSpanList.push( Span{ offset, count }, fenceValue );
    }

    void SpanAllocator::retireDeferred( uint64 fenceValue )
    {
        _readySpans.clear();
        _deferredSpanList.takeReady( fenceValue, _readySpans ); // 넣은 순서 그대로, 남는 것도 순서를 지킨다
        for ( const Span& span : _readySpans )
        {
            free( span._offset, span._count );
        }
    }

    bool SpanAllocator::insertFreeSpan( uint32 offset, uint32 count )
    {
        const bool bInRange = offset < _capacity && count <= _capacity - offset;
        if ( bInRange == false )
        {
            SW_ASSERT( false && "SpanAllocator::free: the span is outside the capacity; ignoring it" );
            return false;
        }

        // 시작 오름차순 위치 — 첫 번째로 offset 보다 뒤에서 시작하는 빈 구간 앞이다.
        const auto   insertPosition = VectorUtil::lowerBoundBy<&Span::_offset>( _freeSpans, offset );
        const size_t insertIndex    = static_cast<size_t>( insertPosition - _freeSpans.begin() );

        // 앞 · 뒤 빈 구간과 겹치면 이미 빈 구간을 다시 돌려받는 것이다(이중 반납). 받으면 다음 두 할당이 같은 구간을 서로 다른 대상에 준다.
        const bool bOverlapsPrevious = insertIndex > 0 && _freeSpans[insertIndex - 1]._offset + _freeSpans[insertIndex - 1]._count > offset;
        const bool bOverlapsNext     = insertIndex < _freeSpans.size() && offset + count > _freeSpans[insertIndex]._offset;
        if ( bOverlapsPrevious || bOverlapsNext )
        {
            SW_ASSERT( false && "SpanAllocator::free: the span is already free; ignoring the duplicate release" );
            return false;
        }

        const bool bTouchesPrevious = insertIndex > 0 && _freeSpans[insertIndex - 1]._offset + _freeSpans[insertIndex - 1]._count == offset;
        const bool bTouchesNext     = insertIndex < _freeSpans.size() && offset + count == _freeSpans[insertIndex]._offset;
        if ( bTouchesPrevious && bTouchesNext )
        {
            _freeSpans[insertIndex - 1]._count += count + _freeSpans[insertIndex]._count;
            VectorUtil::removeAt( _freeSpans, static_cast<size_t>( insertIndex ) );
        }
        else if ( bTouchesPrevious )
        {
            _freeSpans[insertIndex - 1]._count += count;
        }
        else if ( bTouchesNext )
        {
            _freeSpans[insertIndex]._offset = offset;
            _freeSpans[insertIndex]._count += count;
        }
        else
        {
            _freeSpans.insert( _freeSpans.begin() + static_cast<ptrdiff_t>( insertIndex ), Span{ offset, count } );
        }
        return true;
    }
} // namespace sw
