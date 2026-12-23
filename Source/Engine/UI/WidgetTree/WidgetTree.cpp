#include "pch.h"

#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/UIPointerState.h"

namespace sw
{
    namespace
    {
        void collectRecursive( Widget& widget, vector<Widget*>& inoutListWidget )
        {
            inoutListWidget.push_back( &widget );
            for ( const unique_ptr<Widget>& child : widget.getChildren() )
            {
                collectRecursive( *child, inoutListWidget );
            }
        }
    } // namespace
} // namespace sw

namespace sw
{
    WidgetTree::WidgetTree()
        : _root{}
        , _mapIDToWidget{}
        , _mapNameToWidget{}
        , _listLayoutDirtyRoot{}
        , _listPaintDirty{}
        , _listStyleDirty{}
        , _listLayoutPassScratch{}
        , _listStylePassScratch{}
        , _pFocusManager{ nullptr }
        , _listPointerState{}
        , _pScreen{ nullptr }
        , _focusedWidget{ kInvalidWidgetID }
        , _layoutUIScale{ 0.0f }
        , _layoutTextScale{ 0.0f }
        , _layoutTextRevision{ 0 }
        , _layoutGlyphRevision{ 0 }
        , _layoutSafeInsets{}
        , _paintUIScale{ 0.0f }
        , _paintAtlasGeneration{ 0 }
        , _paintOutput{}
        , _bPaintOutputStale{ SW_TRUE }
        , _structureGeneration{ 1 }
        , _layoutSerial{ 0 }
        , _measureCount{ 0 }
        , _listRetiredWidget{}
        , _dispatchDepth{ 0 }
    {
    }

    WidgetTree::~WidgetTree()
    {
        SW_ASSERT( _dispatchDepth == 0 ); // 전달 중에 트리(화면)를 지우면 돌아온 핸들러가 지운 트리를 읽는다 — 화면 닫기는 `UISubsystem::applyPendingCloses` 로 미룬다
        if ( _pFocusManager != nullptr )
            _pFocusManager->removeTree( *this );
        while ( _listPointerState.empty() == false ) // removeTree 가 목록에서 제 줄을 뺀다
        {
            _listPointerState.back()->removeTree( *this );
        }
        setRoot( nullptr );
    }

    void WidgetTree::setRoot( unique_ptr<Widget> root )
    {
        if ( _root != nullptr )
        {
            _root->detachFromTree();
            retireWidget( std::move( _root ) );
        }
        _listLayoutDirtyRoot.clear();
        _listPaintDirty.clear();
        _listStyleDirty.clear();
        _root = std::move( root );
        if ( _root != nullptr )
        {
            SW_ASSERT( _root->getParent() == nullptr && _root->getTree() == nullptr );
            _root->attachToTree( this, nullptr, 1 );
        }
    }

    WidgetTree::DispatchScope::DispatchScope( WidgetTree& tree )
        : _pTree{ &tree }
    {
        ++_pTree->_dispatchDepth;
    }

    WidgetTree::DispatchScope::~DispatchScope()
    {
        SW_ASSERT( _pTree->_dispatchDepth > 0 );
        --_pTree->_dispatchDepth;
        if ( _pTree->_dispatchDepth != 0 )
            return;
        vector<unique_ptr<Widget>> listRetired;
        listRetired.swap( _pTree->_listRetiredWidget ); // 지우는 소멸자가 다시 떼어도 목록을 도는 중에 바뀌지 않는다
        listRetired.clear();
    }

    void WidgetTree::retireWidget( unique_ptr<Widget> widget )
    {
        if ( widget == nullptr )
            return;
        SW_ASSERT( widget->getTree() == nullptr && widget->getParent() == nullptr );
        if ( _dispatchDepth == 0 )
            return; // 전달 밖이면 그 위젯이 호출 스택에 없으므로 여기서 지운다
        _listRetiredWidget.push_back( std::move( widget ) );
    }

    Widget* WidgetTree::findWidgetByName( const hashed_string& name ) const
    {
        const auto iter = _mapNameToWidget.find( name );
        return iter != _mapNameToWidget.end() ? iter->second : nullptr;
    }

    Widget* WidgetTree::findWidgetByID( const WidgetID& id ) const
    {
        const auto iter = _mapIDToWidget.find( id );
        return iter != _mapIDToWidget.end() ? iter->second : nullptr;
    }

    void WidgetTree::notifyDirty( Widget& widget, uint32 dirtyReason )
    {
        const uint32 previous = widget._dirtyFlags;
        widget._dirtyFlags |= dirtyReason;
        _bPaintOutputStale = SW_TRUE; // 무엇이든 바뀌면 다음 그리기는 트리를 순회한다(자식을 떼기만 한 경우도 포함하며, 레이아웃만 무효화한다)
        if ( ( dirtyReason & WidgetDirty::kVisibility ) != 0 )
            widget._dirtyFlags |= WidgetDirty::kLayout | WidgetDirty::kPaint; // Collapsed 를 오가면 위치가 바뀌므로 보수적으로 레이아웃도 무효화한다
        const uint32 kPaintLike = WidgetDirty::kPaint | WidgetDirty::kTransform | WidgetDirty::kOpacity;
        if ( ( widget._dirtyFlags & kPaintLike ) != 0 && ( previous & kPaintLike ) == 0 )
            _listPaintDirty.push_back( widget._id );
        if ( ( dirtyReason & WidgetDirty::kStyle ) != 0 && ( previous & WidgetDirty::kStyle ) == 0 )
            _listStyleDirty.push_back( widget._id );
        // 배치만: 크기는 그대로라 위로 번지지 않는다. 이 위젯을 지난 위치에 다시 배치할 루트로 적는다(스크롤 오프셋).
        if ( ( dirtyReason & WidgetDirty::kArrange ) != 0 && ( previous & WidgetDirty::kArrange ) == 0 )
            addLayoutRoot( widget );
        if ( ( widget._dirtyFlags & WidgetDirty::kLayout ) == 0 || ( previous & WidgetDirty::kLayout ) != 0 )
            return;
        // 레이아웃: 부모 쪽으로 kChildLayout 을 올린다. 부모의 크기가 자식에 의존하지 않으면(레이아웃 경계) 거기서 멈추고
        // 그 부모를 "다시 측정할 루트" 로 적는다. 이미 kChildLayout 인 조상을 만나면 그 위는 이미 표시된 것이다.
        Widget* pCurrent = &widget;
        while ( pCurrent->_pParent != nullptr )
        {
            PanelWidget* pParent = pCurrent->_pParent;
            if ( ( pParent->_dirtyFlags & WidgetDirty::kChildLayout ) != 0 )
                return;
            pParent->_dirtyFlags |= WidgetDirty::kChildLayout;
            if ( pParent->isLayoutBoundary() )
            {
                addLayoutRoot( *pParent );
                return;
            }
            pCurrent = pParent;
        }
        addLayoutRoot( *pCurrent ); // 루트까지 올라갔다
    }

    void WidgetTree::addLayoutRoot( Widget& widget )
    {
        if ( ( widget._dirtyFlags & WidgetDirty::kLayoutRoot ) != 0 )
            return;
        widget._dirtyFlags |= WidgetDirty::kLayoutRoot;
        _listLayoutDirtyRoot.push_back( widget._id );
    }

    bool WidgetTree::hasPendingJobs() const
    {
        return _listLayoutDirtyRoot.empty() == false || _listPaintDirty.empty() == false || _listStyleDirty.empty() == false;
    }

    void WidgetTree::clearAllDirty()
    {
        for ( const auto& [id, pWidget] : _mapIDToWidget )
        {
            pWidget->_dirtyFlags = WidgetDirty::kNone;
        }
        _listLayoutDirtyRoot.clear();
        _listPaintDirty.clear();
        _listStyleDirty.clear();
        _bPaintOutputStale = SW_TRUE;
    }

    void WidgetTree::collectWidgetsInDocumentOrder( vector<Widget*>& outListWidget ) const
    {
        outListWidget.clear();
        if ( _root != nullptr )
            collectRecursive( *_root, outListWidget );
    }

    void WidgetTree::registerWidget( Widget& widget )
    {
        ++_structureGeneration;
        _mapIDToWidget[widget._id] = &widget;
        if ( widget._name.empty() == false )
            registerName( widget );
    }

    void WidgetTree::unregisterWidget( Widget& widget )
    {
        ++_structureGeneration;
        _mapIDToWidget.erase( widget._id );
        if ( widget._name.empty() == false )
            unregisterName( widget );
        if ( _focusedWidget == widget._id )
            _focusedWidget = kInvalidWidgetID;
    }

    void WidgetTree::registerName( Widget& widget )
    {
        ++_structureGeneration; // 이름을 바꾸면(`Widget::setName`) 빼고 다시 넣는다 — 같은 이름이 있어 등록을 거절해도 표시 이름은 바뀌었다
        if ( widget._name.empty() )
            return;
        const auto iter = _mapNameToWidget.find( widget._name );
        if ( iter != _mapNameToWidget.end() && iter->second != &widget )
        {
            SW_LOG_WARNING_ID( "UI.WidgetNameDuplicate", "[UI] Widget name '%#' is used twice in one tree - findWidget returns the first one", widget._name.c_str() );
            return;
        }
        _mapNameToWidget[widget._name] = &widget;
    }

    void WidgetTree::refreshName( Widget& widget )
    {
        for ( auto iter = _mapNameToWidget.begin(); iter != _mapNameToWidget.end(); ++iter )
        {
            if ( iter->second != &widget )
                continue;
            _mapNameToWidget.erase( iter );
            break; // 위젯 하나는 한 줄이다
        }
        registerName( widget );
    }

    void WidgetTree::unregisterName( Widget& widget )
    {
        ++_structureGeneration;
        if ( widget._name.empty() )
            return;
        const auto iter = _mapNameToWidget.find( widget._name );
        if ( iter != _mapNameToWidget.end() && iter->second == &widget )
            _mapNameToWidget.erase( iter );
    }
} // namespace sw
