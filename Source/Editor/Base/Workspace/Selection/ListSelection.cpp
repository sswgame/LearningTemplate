#include "pch.h"

#include "Editor/Base/Workspace/Selection/ListSelection.h"

#include "Core/Math/MathUtil.h"

#include <algorithm>

namespace sw::editor
{
    ListSelection::ListSelection()
        : _indexList{}
        , _anchor{ kNone }
        , _active{ kNone }
        , _bRange{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ListSelection::select( int32 index, SelectionMode mode )
    {
        if ( index < 0 )
        {
            if ( mode == SelectionMode::Replace || mode == SelectionMode::Extend )
                clear();
            return;
        }
        switch ( mode )
        {
            case SelectionMode::Replace:
            {
                _indexList.clear();
                _anchor = index;
                _active = index;
                _bRange = SW_TRUE;
                return;
            }
            case SelectionMode::Add:
            {
                commitRange();
                const auto it = std::lower_bound( _indexList.begin(), _indexList.end(), index );
                if ( it == _indexList.end() || *it != index )
                    _indexList.insert( it, index );
                _anchor = index;
                _active = index;
                return;
            }
            case SelectionMode::Remove:
            {
                commitRange();
                const auto it = std::lower_bound( _indexList.begin(), _indexList.end(), index );
                if ( it != _indexList.end() && *it == index )
                    _indexList.erase( it );
                _anchor = index;
                refreshActive();
                return;
            }
            case SelectionMode::Toggle:
            {
                select( index, isSelected( index ) ? SelectionMode::Remove : SelectionMode::Add );
                return;
            }
            case SelectionMode::Extend:
            {
                _indexList.clear();
                extendTo( index );
                return;
            }
            case SelectionMode::ExtendAdd:
            {
                commitRange();
                extendTo( index );
                return;
            }
        }
    }

    void ListSelection::extendTo( int32 index )
    {
        if ( _anchor == kNone )
        {
            select( index );
            return;
        }
        _active = index;
        _bRange = SW_TRUE;
    }

    void ListSelection::clear()
    {
        _indexList.clear();
        _anchor = kNone;
        _active = kNone;
        _bRange = SW_FALSE;
    }

    bool ListSelection::isSelected( int32 index ) const
    {
        if ( index < 0 )
            return false;
        const bool bInRange = _bRange && getRangeFirst() <= index && index <= getRangeLast();
        if ( bInRange )
            return true;
        return std::binary_search( _indexList.begin(), _indexList.end(), index );
    }

    uint32 ListSelection::getCount() const
    {
        uint32 count = static_cast<uint32>( _indexList.size() );
        if ( _bRange )
        {
            const int32     first   = getRangeFirst();
            const int32     last    = getRangeLast();
            const ptrdiff_t overlap = std::upper_bound( _indexList.begin(), _indexList.end(), last ) - std::lower_bound( _indexList.begin(), _indexList.end(), first );
            count += static_cast<uint32>( last - first + 1 - overlap );
        }
        return count;
    }

    int32 ListSelection::getFirst() const
    {
        const int32 listFirst = _indexList.empty() ? kNone : _indexList.front();
        if ( _bRange == false )
            return listFirst;
        return listFirst != kNone && listFirst < getRangeFirst() ? listFirst : getRangeFirst();
    }

    int32 ListSelection::getLast() const
    {
        const int32 listLast = _indexList.empty() ? kNone : _indexList.back();
        if ( _bRange == false )
            return listLast;
        return listLast > getRangeLast() ? listLast : getRangeLast();
    }

    void ListSelection::clamp( size_t count )
    {
        if ( count == 0 )
        {
            clear();
            return;
        }
        const int32 lastIndex = static_cast<int32>( count ) - 1;
        _indexList.erase( std::upper_bound( _indexList.begin(), _indexList.end(), lastIndex ), _indexList.end() );
        _anchor = MathUtil::min( _anchor, lastIndex );
        if ( _bRange )
        {
            _active = MathUtil::min( _active, lastIndex );
            return;
        }
        if ( _active > lastIndex )
            _active = kNone;
        refreshActive();
    }

    void ListSelection::onItemRemoved( int32 index )
    {
        if ( index < 0 )
            return;
        const auto it        = std::lower_bound( _indexList.begin(), _indexList.end(), index );
        const auto shiftFrom = _indexList.erase( it, it != _indexList.end() && *it == index ? it + 1 : it );
        for ( auto shiftIt = shiftFrom; shiftIt != _indexList.end(); ++shiftIt )
        {
            --*shiftIt;
        }

        if ( _bRange )
        {
            const int32 first = getRangeFirst();
            const int32 last  = getRangeLast();
            if ( index < first )
            {
                --_anchor;
                --_active;
            }
            else if ( index <= last )
            {
                if ( first == last )
                    _bRange = SW_FALSE; // 구간이 지운 항목 하나뿐이었다
                else if ( _anchor == last )
                    --_anchor;
                else
                    --_active;
            }
            if ( _bRange )
                return;
            _active = kNone;
            _anchor = kNone;
        }
        else
        {
            if ( _anchor > index )
                --_anchor;
            if ( _active == index )
                _active = kNone;
            else if ( _active > index )
                --_active;
        }
        refreshActive();
    }

    void ListSelection::commitRange()
    {
        if ( _bRange == false )
            return;
        const int32 first = getRangeFirst();
        const int32 last  = getRangeLast();
        for ( int32 index = first; index <= last; ++index )
        {
            _indexList.push_back( index );
        }
        VectorUtil::sortUnique( _indexList );
        _bRange = SW_FALSE;
    }

    void ListSelection::refreshActive()
    {
        if ( _active != kNone && isSelected( _active ) )
            return;
        _active = _indexList.empty() ? kNone : _indexList.back();
    }
} // namespace sw::editor
