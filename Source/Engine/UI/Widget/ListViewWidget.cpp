#include "pch.h"

#include "Engine/UI/Widget/ListViewWidget.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/ScrollPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"

namespace sw
{
    ListViewWidget::ListViewWidget()
        : PanelWidget{}
        , _rowFactory{}
        , _rowBinder{}
        , _listRowItem{}
        , _scrollOffset{ 0.0f }
        , _viewportHeight{ 0.0f }
        , _itemCount{ 0 }
    {
        setClipChildren( true );
    }

    ListViewWidget::~ListViewWidget() = default;

    void ListViewWidget::synchronizeProperties()
    {
        PanelWidget::synchronizeProperties();
        _rowHeight = MathUtil::max( kMinRowHeight, _rowHeight );
    }

    void ListViewWidget::setItemCount( uint32 itemCount )
    {
        _itemCount = itemCount;
        for ( uint32& item : _listRowItem )
        {
            item = constant::InvalidIndex::kUint32; // 모두 다시 연결한다
        }
        _scrollOffset = getScrollRange().clampOffset( _scrollOffset );
        invalidate( WidgetDirty::Layout );
    }

    void ListViewWidget::setRowHeight( float32 rowHeight )
    {
        const float32 clamped = MathUtil::max( kMinRowHeight, rowHeight );
        if ( _rowHeight == clamped )
            return;
        _rowHeight = clamped;
        invalidate( WidgetDirty::Layout );
    }

    UIScrollRange ListViewWidget::getScrollRange() const
    {
        return UIScrollRange{ static_cast<float32>( _itemCount ) * _rowHeight, _viewportHeight };
    }

    void ListViewWidget::setScrollOffset( float32 scrollOffset )
    {
        const float32 clamped = getScrollRange().clampOffset( scrollOffset );
        if ( clamped == _scrollOffset )
            return;
        _scrollOffset = clamped;
        invalidate( WidgetDirty::Arrange );
    }

    void ListViewWidget::scrollToItem( uint32 itemIndex )
    {
        if ( itemIndex >= _itemCount )
            return;
        const float32 top = static_cast<float32>( itemIndex ) * _rowHeight - _scrollOffset; // 보이는 좌표
        setScrollOffset( _scrollOffset + getScrollRange().computeRevealDelta( top, top + _rowHeight, 0.0f ) );
    }

    optional<uint32> ListViewWidget::findItemIndex( const Widget& row ) const
    {
        const optional<uint32> rowIndex  = findChildIndex( &row );
        const bool             bRowKnown = rowIndex.has_value() && *rowIndex < _listRowItem.size();
        if ( bRowKnown == false || _listRowItem[*rowIndex] == constant::InvalidIndex::kUint32 )
            return nullopt;
        return _listRowItem[*rowIndex];
    }

    bool ListViewWidget::scrollIntoView( const Widget& widget )
    {
        // 그 위젯을 든 줄(이 패널의 자식)을 찾아 그 줄의 항목이 보이게.
        const Widget* pRow = &widget;
        while ( pRow != nullptr && pRow->getParent() != this )
        {
            pRow = pRow->getParent();
        }
        if ( pRow == nullptr )
            return false;
        const optional<uint32> itemIndex = findItemIndex( *pRow );
        if ( itemIndex.has_value() == false )
            return false; // 접힌 줄은 맡은 항목이 없다
        const float32 before = _scrollOffset;
        scrollToItem( *itemIndex );
        return before != _scrollOffset;
    }

    UIReply ListViewWidget::onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase )
    {
        if ( event._type != UIPointerEventType::Wheel || phase != UIRoutePhase::Bubble )
            return UIReply::makeUnhandled();
        const float32 before = _scrollOffset;
        setScrollOffset( _scrollOffset - event._wheel * _wheelStep );
        return before != _scrollOffset ? UIReply::makeHandled() : UIReply::makeUnhandled();
    }

    float2 ListViewWidget::computeDesiredSize( const UILayoutContext& /*context*/, const float2& /*availableSize*/ ) const
    {
        return float2{ 0.0f, static_cast<float32>( _itemCount ) * _rowHeight };
    }

    void ListViewWidget::ensureRowCount( uint32 rowCount )
    {
        if ( _rowFactory.isBound() == false )
            return;
        while ( _listRowItem.size() < rowCount )
        {
            unique_ptr<Widget> row = _rowFactory();
            if ( row == nullptr )
                return;
            (void)addChild( std::move( row ) );
            _listRowItem.push_back( constant::InvalidIndex::kUint32 );
        }
    }

    void ListViewWidget::arrangeChildren( const UILayoutContext& context, const float2& size )
    {
        _viewportHeight         = size._y;
        _scrollOffset           = getScrollRange().clampOffset( _scrollOffset );
        const uint32 windowRows = MathUtil::roundToIntClamped<uint32>( MathUtil::floor( size._y / _rowHeight ) ) + 2;
        ensureRowCount( MathUtil::min( windowRows, _itemCount ) );

        // 줄 경계에 맞은 스크롤이면 바로 윗줄부터 맡는다. 위젯이 없는 줄로는 포커스 탐색이 가지 못해, 보이는 첫 줄에서 위로 올라갈 수 없다.
        const uint32 rowCount  = static_cast<uint32>( _listRowItem.size() );
        const uint32 rowsAbove = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( _scrollOffset / _rowHeight ) );
        const uint32 firstItem = rowsAbove > 0 ? rowsAbove - 1 : 0;
        for ( uint32 rowIndex = 0; rowIndex < rowCount; ++rowIndex )
        {
            Widget& row = *getChild( rowIndex );
            // 항목 k 는 줄 k % 줄 수가 맡는다. 보이는 창 [first, first + 줄 수) 안에서 이 줄이 맡을 항목이다.
            const uint32 offsetInWindow = ( rowIndex + rowCount - firstItem % rowCount ) % rowCount;
            const uint32 itemIndex      = firstItem + offsetInWindow;
            if ( itemIndex >= _itemCount )
            {
                row.setVisibility( WidgetVisibility::Collapsed );
                _listRowItem[rowIndex] = constant::InvalidIndex::kUint32;
                continue;
            }
            if ( row.getVisibility() == WidgetVisibility::Collapsed )
                row.setVisibility( WidgetVisibility::Visible );
            if ( _listRowItem[rowIndex] != itemIndex )
            {
                _listRowItem[rowIndex] = itemIndex;
                if ( _rowBinder.isBound() )
                    _rowBinder( row, itemIndex );
            }
            const float32 top = static_cast<float32>( itemIndex ) * _rowHeight - _scrollOffset;
            arrangeChild( context, row, float2{ 0.0f, top }, float2{ size._x, _rowHeight } );
        }
    }

    void ListViewWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        outInfo._role = AccessibleRole::List;
        outInfo._name = getAccessibleName();
    }
} // namespace sw
