#include "pch.h"

#include "Editor/Common/Workspace/Selection/ListSelection.h"

#include <algorithm>

namespace sw::editor
{
    ListSelection::ListSelection()
        : _listIndex{}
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
                _listIndex.clear();
                _anchor = index;
                _active = index;
                _bRange = SW_TRUE;
                return;
            }
            case SelectionMode::Add:
            {
                commitRange();
                const auto it = std::lower_bound( _listIndex.begin(), _listIndex.end(), index );
                if ( it == _listIndex.end() || *it != index )
                    _listIndex.insert( it, index );
                _anchor = index;
                _active = index;
                return;
            }
            case SelectionMode::Remove:
            {
                commitRange();
                const auto it = std::lower_bound( _listIndex.begin(), _listIndex.end(), index );
                if ( it != _listIndex.end() && *it == index )
                    _listIndex.erase( it );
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
                _listIndex.clear();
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
        _listIndex.clear();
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
        return std::binary_search( _listIndex.begin(), _listIndex.end(), index );
    }

    uint32 ListSelection::getCount() const
    {
        uint32 count = static_cast<uint32>( _listIndex.size() );
        if ( _bRange )
        {
            const int32 first   = getRangeFirst();
            const int32 last    = getRangeLast();
            const auto  overlap = std::upper_bound( _listIndex.begin(), _listIndex.end(), last ) - std::lower_bound( _listIndex.begin(), _listIndex.end(), first );
            count += static_cast<uint32>( last - first + 1 - overlap );
        }
        return count;
    }

    int32 ListSelection::getFirst() const
    {
        const int32 listFirst = _listIndex.empty() ? kNone : _listIndex.front();
        if ( _bRange == false )
            return listFirst;
        return listFirst != kNone && listFirst < getRangeFirst() ? listFirst : getRangeFirst();
    }

    int32 ListSelection::getLast() const
    {
        const int32 listLast = _listIndex.empty() ? kNone : _listIndex.back();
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
        _listIndex.erase( std::upper_bound( _listIndex.begin(), _listIndex.end(), lastIndex ), _listIndex.end() );
        if ( _anchor > lastIndex )
            _anchor = lastIndex;
        if ( _bRange )
        {
            if ( _active > lastIndex )
                _active = lastIndex;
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
        const auto it        = std::lower_bound( _listIndex.begin(), _listIndex.end(), index );
        const auto shiftFrom = _listIndex.erase( it, it != _listIndex.end() && *it == index ? it + 1 : it );
        for ( auto shiftIt = shiftFrom; shiftIt != _listIndex.end(); ++shiftIt )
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
        _listIndex.reserve( _listIndex.size() + static_cast<size_t>( last - first + 1 ) );
        for ( int32 index = first; index <= last; ++index )
        {
            _listIndex.push_back( index );
        }
        std::sort( _listIndex.begin(), _listIndex.end() );
        _listIndex.erase( std::unique( _listIndex.begin(), _listIndex.end() ), _listIndex.end() );
        _bRange = SW_FALSE;
    }

    void ListSelection::refreshActive()
    {
        if ( _active != kNone && isSelected( _active ) )
            return;
        _active = _listIndex.empty() ? kNone : _listIndex.back();
    }
} // namespace sw::editor
