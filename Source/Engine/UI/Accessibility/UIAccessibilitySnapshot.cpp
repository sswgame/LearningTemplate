#include "pch.h"

#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"

#include "Core/Base/Constants.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Foundation/Reflection/HasStaticType.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct UIAccessibilityTreeInternal
        {
            /** @brief 위젯에 적어 둔 이름은 키이거나 원문이라 읽을 때 풉니다. 다른 데서 온 이름(글 위젯의 보이는 글)은 이미 푼 것이라 두고 갑니다. */
            static void resolveAuthoredName( const Widget& widget, string& inoutName )
            {
                if ( inoutName.empty() == false && inoutName == widget.getAccessibleName() )
                    inoutName = LocalizedText::resolveNow( inoutName );
            }

            /** @brief @p widget 와 자손을 읽는 순서로 훑어 노드를 덧붙입니다. @p parentNode 는 지금까지 가장 가까운 노드 조상(-1 이면 루트 아래)입니다. */
            static void visit( Widget& widget, const optional<uint32>& parentNode, uint32 screen, const WidgetID& focusedWidget, UIAccessibilitySnapshot& inoutSnapshot )
            {
                // 보이지 않거나 완전히 투명하면 자손까지 읽지 않는다(화면에 없는 것을 읽어 주면 안 된다).
                if ( widget.isVisible() == false || widget.getOpacity() <= 0.0f )
                    return;
                AccessibleInfo info{};
                widget.describeAccessible( info );
                optional<uint32> nodeIndex = parentNode;
                if ( info._role != AccessibleRole::None )
                {
                    // 이름이 없으면 레이블 위젯의 글이 이름이다(옵션 행: 슬라이더 옆 글).
                    const bool bLabelled = info._name.empty() && widget.getAccessibleLabelledBy().empty() == false && widget.getTree() != nullptr;
                    if ( bLabelled )
                    {
                        Widget* pLabel = widget.getTree()->findWidgetByName( widget.getAccessibleLabelledBy() );
                        if ( pLabel != nullptr )
                            info._name = UIAccessibilitySnapshot::collectLabel( *pLabel );
                    }
                    resolveAuthoredName( widget, info._name );
                    if ( widget.isEnabledInHierarchy() == false )
                        info._states |= AccessibleState::kDisabled;
                    if ( widget.supportsFocus() )
                        info._states |= AccessibleState::kFocusable;
                    const bool bFocused = focusedWidget != kInvalidWidgetID && widget.getID() == focusedWidget;
                    if ( bFocused )
                        info._states |= AccessibleState::kFocused;

                    const UIRect   bounds = widget.getGeometry().computeScreenBounds();
                    AccessibleNode node{};
                    node._widget     = widget.getID();
                    node._screen     = screen;
                    node._parent     = parentNode;
                    node._bounds     = float4{ bounds._left, bounds._top, bounds._right - bounds._left, bounds._bottom - bounds._top };
                    const bool bLeaf = info._bLeaf;
                    node._info       = std::move( info );
                    nodeIndex        = inoutSnapshot.appendNode( std::move( node ) );
                    if ( bFocused )
                        inoutSnapshot._focusedNode = nodeIndex;
                    if ( bLeaf )
                        return;
                }
                PanelWidget* pPanel = widget.asPanel();
                if ( pPanel == nullptr )
                    return;
                for ( uint32 childIndex = 0; childIndex < pPanel->getChildCount(); ++childIndex )
                {
                    visit( *pPanel->getChild( childIndex ), nodeIndex, screen, focusedWidget, inoutSnapshot );
                }
            }

            /**
             * @brief @p widget 아래 글 위젯의 보이는 글을 트리 순서로 이어 붙입니다. 글이 아닌 위젯은 `describeAccessible` 을 부르지 않고 자식만 걷는다 —
             *        단추의 이름이 이 함수를 부르므로, 단추 자신에게 `describeAccessible` 을 부르면 끝없이 돈다.
             */
            static void appendLabel( Widget& widget, string& inoutLabel )
            {
                if ( widget.isVisible() == false )
                    return;
                if ( castTo<TextWidget>( &widget ) != nullptr )
                {
                    AccessibleInfo info{};
                    widget.describeAccessible( info );
                    if ( info._role == AccessibleRole::Text && info._name.empty() == false )
                    {
                        if ( inoutLabel.empty() == false )
                            inoutLabel += ' ';
                        resolveAuthoredName( widget, info._name );
                        inoutLabel += info._name;
                    }
                    return;
                }
                PanelWidget* pPanel = widget.asPanel();
                if ( pPanel == nullptr )
                    return;
                for ( uint32 childIndex = 0; childIndex < pPanel->getChildCount(); ++childIndex )
                {
                    appendLabel( *pPanel->getChild( childIndex ), inoutLabel );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    uint32 UIAccessibilitySnapshot::appendNode( AccessibleNode node )
    {
        const uint32 index = static_cast<uint32>( _listNode.size() );
        // 부모(없으면 루트)의 자식 끝에 잇는다. 참조는 `push_back` 앞에서만 쓴다.
        optional<uint32>& firstSibling = node._parent.has_value() ? _listNode[*node._parent]._firstChild : _firstRoot;
        optional<uint32>& lastSibling  = node._parent.has_value() ? _listNode[*node._parent]._lastChild : _lastRoot;
        node._previousSibling          = lastSibling;
        node._nextSibling.reset();
        node._firstChild.reset();
        node._lastChild.reset();
        if ( lastSibling.has_value() )
        {
            AccessibleNode& previous = _listNode[*lastSibling];
            previous._nextSibling    = index;
            node._indexInParent      = previous._indexInParent + 1u;
        }
        else
        {
            firstSibling        = index;
            node._indexInParent = 0;
        }
        lastSibling = index;
        if ( node._widget.isValid() )
            _mapWidgetKeyToNode[node._widget.getKey()] = index;
        _listNode.push_back( std::move( node ) );
        return index;
    }

    optional<uint32> UIAccessibilitySnapshot::findNode( uint32 screen, const WidgetID& widget ) const
    {
        return widget.isValid() ? findNodeByWidgetKey( screen, widget.getKey() ) : nullopt;
    }

    optional<uint32> UIAccessibilitySnapshot::findNodeByWidgetKey( uint32 screen, uint64 widgetKey ) const
    {
        const auto found = _mapWidgetKeyToNode.find( widgetKey );
        if ( found == _mapWidgetKeyToNode.end() || _listNode[found->second]._screen != screen )
            return nullopt;
        return found->second;
    }

    optional<uint32> UIAccessibilitySnapshot::findNodeAt( const float2& position ) const
    {
        optional<uint32> found;
        for ( size_t index = 0; index < _listNode.size(); ++index )
        {
            const AccessibleNode& node = _listNode[index];
            if ( found.has_value() && node._screen != _listNode[*found]._screen )
                break; // 아래 화면이다 — 위 화면이 이미 점을 가졌다
            if ( UIRect::makeFromPositionSize( node._bounds._x, node._bounds._y, node._bounds._z, node._bounds._w ).contains( position ) )
                found = static_cast<uint32>( index ); // 한 화면 안에서는 부모가 자식보다 앞이라 마지막이 가장 깊다
        }
        return found;
    }

    optional<uint32> UIAccessibilitySnapshot::findChild( const optional<uint32>& parent, bool bFirst ) const
    {
        if ( parent.has_value() == false )
            return bFirst ? _firstRoot : _lastRoot;
        return bFirst ? _listNode[*parent]._firstChild : _listNode[*parent]._lastChild;
    }

    optional<uint32> UIAccessibilitySnapshot::findSibling( uint32 node, bool bForward ) const
    {
        return bForward ? _listNode[node]._nextSibling : _listNode[node]._previousSibling;
    }

    vector<uint32> UIAccessibilitySnapshot::collectChildren( const optional<uint32>& parent ) const
    {
        vector<uint32> listChild;
        for ( optional<uint32> child = findChild( parent, true ); child.has_value(); child = _listNode[*child]._nextSibling )
        {
            listChild.push_back( *child );
        }
        return listChild;
    }

    uint32 UIAccessibilitySnapshot::countChildren( const optional<uint32>& parent ) const
    {
        const optional<uint32> last = findChild( parent, false );
        return last.has_value() ? _listNode[*last]._indexInParent + 1u : 0u; // 마지막 자식의 몇째 + 1
    }

    optional<uint32> UIAccessibilitySnapshot::findChildAt( const optional<uint32>& parent, uint32 index ) const
    {
        optional<uint32> child = findChild( parent, true );
        while ( child.has_value() && _listNode[*child]._indexInParent < index )
        {
            child = _listNode[*child]._nextSibling;
        }
        return child.has_value() && _listNode[*child]._indexInParent == index ? child : nullopt;
    }

    uint32 UIAccessibilitySnapshot::computeIndexInParent( uint32 node ) const
    {
        return _listNode[node]._indexInParent;
    }

    void UIAccessibilitySnapshot::appendTree( const WidgetTree& tree, uint32 screen, WidgetID focusedWidget, UIAccessibilitySnapshot& inoutSnapshot )
    {
        Widget* pRoot = tree.getRoot();
        if ( pRoot != nullptr )
            UIAccessibilityTreeInternal::visit( *pRoot, nullopt, screen, std::move( focusedWidget ), inoutSnapshot );
    }

    string UIAccessibilitySnapshot::collectLabel( Widget& root )
    {
        // 글 위젯이 자기 이름을 알려 주는 쪽이 `describeAccessible` 이라 같은 길로 읽는다(리치 텍스트 표기도 벗겨진다).
        string label;
        UIAccessibilityTreeInternal::appendLabel( root, label );
        return label;
    }
} // namespace sw
