#include "pch.h"

#include "Engine/UI/WidgetTree/UIPointerState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    UIPointerState::UIPointerState()
        : _hoverPath{}
        , _scratchPath{}
        , _pHoverTree{ nullptr }
        , _pCaptureTree{ nullptr }
        , _captured{ kInvalidWidgetID }
    {
    }

    UIPointerState::~UIPointerState()
    {
        WidgetTree* const pHoverTree   = _pHoverTree;
        WidgetTree* const pCaptureTree = _pCaptureTree;
        _pHoverTree                    = nullptr;
        _pCaptureTree                  = nullptr;
        relinkTree( pHoverTree );
        relinkTree( pCaptureTree );
    }

    UIPointerState::UIPointerState( const UIPointerState& )
        : UIPointerState{}
    {
    }

    UIPointerState& UIPointerState::operator=( const UIPointerState& other )
    {
        if ( this == &other )
            return *this;
        if ( _pHoverTree != nullptr )
            removeTree( *_pHoverTree );
        if ( _pCaptureTree != nullptr )
            removeTree( *_pCaptureTree );
        return *this;
    }

    UIPointerResult UIPointerState::process( WidgetTree& tree, const UIPointerEvent& event, UIWidgetPath* pHitPath )
    {
        const WidgetTree::ScopedEventDispatch dispatch{ tree }; // 들고 남(hover)과 경로 전달이 한 구간이다
        UIPointerResult                       result{};
        // 잡은 위젯이 떨어졌으면 잡기를 해제한다.
        const bool bCaptureLost = _captured != kInvalidWidgetID && ( _pCaptureTree == nullptr || _pCaptureTree->findWidgetByID( _captured ) == nullptr );
        if ( bCaptureLost )
            (void)setCapture( nullptr, kInvalidWidgetID );

        const bool bCapturedHere = _captured != kInvalidWidgetID && _pCaptureTree == &tree;
        const bool bHasFoundPath = pHitPath != nullptr && pHitPath->isEmpty() == false;
        const bool bUseFoundPath = bHasFoundPath && event._touchTargetSize <= 0.0f;
        if ( bCapturedHere )
        {
            (void)UIWidgetPath::makePathTo( tree, _captured, _scratchPath );
            result._bHitWidget = SW_TRUE;
        }
        else if ( bUseFoundPath )
        {
            _scratchPath._listWidget.swap( pHitPath->_listWidget ); // 화면을 고르며 이미 찾은 경로다
            result._bHitWidget = SW_TRUE;
        }
        else
        {
            const bool bHit    = event._touchTargetSize > 0.0f ? UIWidgetPath::hitTestTouch( tree, event._position, event._touchTargetSize, _scratchPath )
                                                               : UIWidgetPath::hitTest( tree, event._position, _scratchPath );
            result._bHitWidget = bHit ? SW_TRUE : SW_FALSE;
        }
        updateHover( &tree, _scratchPath );

        WidgetID      handler = kInvalidWidgetID;
        const UIReply reply   = UIWidgetPath::routePointerEvent( tree, _scratchPath, event, handler );
        if ( reply.isHandled() == false )
            return result;
        result._bHandled     = SW_TRUE;
        result._handler      = handler;
        result._focusRequest = reply._focusRequest;
        if ( reply._bCapturePointer == SW_TRUE )
            (void)setCapture( &tree, handler );
        else if ( reply._bReleasePointer == SW_TRUE && _captured == handler )
            (void)setCapture( nullptr, kInvalidWidgetID );
        return result;
    }

    void UIPointerState::clearHover()
    {
        _scratchPath._listWidget.clear();
        updateHover( nullptr, _scratchPath );
    }

    void UIPointerState::cancelCapture()
    {
        WidgetTree* const pTree   = _pCaptureTree;
        Widget* const     pWidget = setCapture( nullptr, kInvalidWidgetID );
        if ( pWidget == nullptr )
            return;
        const WidgetTree::ScopedEventDispatch dispatch{ *pTree };
        pWidget->onPointerCaptureLost();
    }

    void UIPointerState::removeTree( const WidgetTree& tree )
    {
        if ( _pHoverTree == &tree )
        {
            WidgetTree* const pPrevious = _pHoverTree;
            _pHoverTree                 = nullptr;
            _hoverPath._listWidget.clear();
            relinkTree( pPrevious );
        }
        if ( _pCaptureTree == &tree )
            (void)setCapture( nullptr, kInvalidWidgetID );
    }

    void UIPointerState::relinkTree( WidgetTree* const pPrevious )
    {
        const bool bStillUsed = pPrevious == _pHoverTree || pPrevious == _pCaptureTree;
        if ( pPrevious != nullptr && bStillUsed == false )
            (void)VectorUtil::removeSingleSwap( pPrevious->_listPointerState, this );
        if ( _pHoverTree != nullptr )
            (void)VectorUtil::addUnique( _pHoverTree->_listPointerState, this );
        if ( _pCaptureTree != nullptr )
            (void)VectorUtil::addUnique( _pCaptureTree->_listPointerState, this );
    }

    Widget* UIPointerState::setCapture( WidgetTree* pTree, const WidgetID& widget )
    {
        WidgetTree* const pPrevious = _pCaptureTree;
        const bool        bSame     = _pCaptureTree == pTree && _captured == widget;
        Widget*           pReleased = bSame == false && _pCaptureTree != nullptr ? _pCaptureTree->findWidgetByID( _captured ) : nullptr;
        if ( pReleased != nullptr )
        {
            pReleased->_bPointerCaptured = false;
            pReleased->invalidate( WidgetDirty::kStyle | WidgetDirty::kPaint ); // 누름 · 끌기 모양
        }
        _pCaptureTree = widget != kInvalidWidgetID ? pTree : nullptr;
        _captured     = _pCaptureTree != nullptr ? widget : kInvalidWidgetID;
        relinkTree( pPrevious );
        Widget* const pCaptured = _pCaptureTree != nullptr ? _pCaptureTree->findWidgetByID( _captured ) : nullptr;
        if ( pCaptured != nullptr && pCaptured->_bPointerCaptured == false )
        {
            pCaptured->_bPointerCaptured = true;
            pCaptured->invalidate( WidgetDirty::kStyle | WidgetDirty::kPaint );
        }
        return pReleased;
    }

    void UIPointerState::updateHover( WidgetTree* pTree, const UIWidgetPath& newPath )
    {
        // 다른 트리로 옮겼으면 공통 조상이 없다.
        uint32 common = 0;
        if ( pTree == _pHoverTree )
        {
            const uint32 limit = static_cast<uint32>( MathUtil::min( _hoverPath._listWidget.size(), newPath._listWidget.size() ) );
            while ( common < limit && _hoverPath._listWidget[common] == newPath._listWidget[common] )
            {
                ++common;
            }
        }
        // 빠진 쪽: 잎부터 Leave.
        if ( _pHoverTree != nullptr )
        {
            const WidgetTree::ScopedEventDispatch dispatch{ *_pHoverTree };
            for ( uint32 index = static_cast<uint32>( _hoverPath._listWidget.size() ); index > common; --index )
            {
                Widget* pWidget = _pHoverTree->findWidgetByID( _hoverPath._listWidget[index - 1] );
                if ( pWidget == nullptr )
                    continue;
                pWidget->_bHovered = false;
                pWidget->invalidate( WidgetDirty::kStyle );
                pWidget->onHoverChanged( false );
            }
        }
        // 새로 든 쪽: 루트부터 Enter.
        if ( pTree != nullptr )
        {
            const WidgetTree::ScopedEventDispatch dispatch{ *pTree };
            for ( uint32 index = common; index < static_cast<uint32>( newPath._listWidget.size() ); ++index )
            {
                Widget* pWidget = pTree->findWidgetByID( newPath._listWidget[index] );
                if ( pWidget == nullptr )
                    continue;
                pWidget->_bHovered = true;
                pWidget->invalidate( WidgetDirty::kStyle );
                pWidget->onHoverChanged( true );
            }
        }
        WidgetTree* const pPrevious = _pHoverTree;
        _pHoverTree                 = newPath.isEmpty() ? nullptr : pTree;
        _hoverPath                  = newPath;
        relinkTree( pPrevious );
    }
} // namespace sw
