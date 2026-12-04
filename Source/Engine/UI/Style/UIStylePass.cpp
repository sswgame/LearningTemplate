#include "pch.h"

#include "Engine/UI/Style/UIStylePass.h"

#include "Core/Container/vector.h"

#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/WidgetStyle.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    uint32 UIStylePass::makeDirtyReason( uint32 changedProperties )
    {
        if ( changedProperties == 0 )
            return WidgetDirty::kNone;
        uint32 reason = WidgetDirty::kPaint;
        for ( uint32 index = 0; index < static_cast<uint32>( UIStyleField::Count ); ++index )
        {
            const UIStyleField field = static_cast<UIStyleField>( index );
            if ( ( changedProperties & UIStyleFieldTable::makeBit( field ) ) == 0 )
                continue;
            const uint32 flags = UIStyleFieldTable::getFlags( field );
            if ( ( flags & UIStyleFieldTable::kAffectsLayout ) != 0 )
                reason |= WidgetDirty::kLayout;
            if ( ( flags & UIStyleFieldTable::kAffectsSubtree ) != 0 )
                reason |= WidgetDirty::kTransform;
        }
        return reason;
    }

    uint32 UIStylePass::update( WidgetTree& tree, UIStyleResolver& styleResolver, bool bNavigationMode )
    {
        if ( tree._listStyleDirty.empty() )
            return 0;
        // 목록을 떼어 순회한다. 다시 맞추며 거는 무효화(kLayout, kPaint)가 목록을 건드리지 않게 하기 위해서다.
        vector<WidgetID>& listDirty = tree._listStylePassScratch; // 트리가 든 버퍼와 맞바꾼다(용량을 프레임 사이에 지킨다)
        listDirty.clear();
        listDirty.swap( tree._listStyleDirty );
        uint32 restyledCount = 0;
        for ( const WidgetID& id : listDirty )
        {
            Widget* pWidget = tree.findWidgetByID( id );
            if ( pWidget == nullptr || ( pWidget->_dirtyFlags & WidgetDirty::kStyle ) == 0 )
                continue; // 떨어졌거나 이미 조상과 함께 맞췄다
            // 가장 위의 스타일 더티 조상부터 처리한다. 부모 스타일이 먼저 정해져야 하기 때문이다.
            Widget* pStart = pWidget;
            for ( Widget* pAncestor = pWidget->getParent(); pAncestor != nullptr; pAncestor = pAncestor->getParent() )
            {
                if ( ( pAncestor->_dirtyFlags & WidgetDirty::kStyle ) != 0 )
                    pStart = pAncestor;
            }
            restyledCount += restyle( *pStart, styleResolver, bNavigationMode );
        }
        return restyledCount;
    }

    uint32 UIStylePass::restyle( Widget& widget, UIStyleResolver& styleResolver, bool bNavigationMode )
    {
        const bool bSelfDirty = ( widget._dirtyFlags & WidgetDirty::kStyle ) != 0;
        // 부모는 목표(공유하는) 스타일로 쓴다. 전환 중인 보간 값을 물려받으면 공유 키가 프레임마다 바뀐다.
        const UIComputedStyle*                  pParentStyle = widget.getParent() != nullptr ? widget.getParent()->_computedStyle.get() : nullptr;
        uint64                                  ancestorKey{ 0 };
        const shared_ptr<const UIComputedStyle> style             = styleResolver.computeStyle( widget, pParentStyle, bNavigationMode, ancestorKey );
        const uint32                            changedProperties = UIComputedStyle::computeChangedProperties( widget._computedStyle.get(), style.get() );
        const bool                              bPropagate        = style != widget._computedStyle || ancestorKey != widget._styleAncestorKey;
        const uint32                            styleStates       = widget.computeStyleStates();
        if ( changedProperties != 0 )
            UIStyleTransitionState::onStyleChanged( widget, widget._computedStyle.get(), style.get(), changedProperties, widget._styleStates, styleStates );
        widget._computedStyle    = style;
        widget._styleAncestorKey = ancestorKey;
        widget._styleStates      = styleStates;
        widget._dirtyFlags &= ~WidgetDirty::kStyle;

        uint32 reason = makeDirtyReason( changedProperties );
        if ( bSelfDirty )
            reason |= WidgetDirty::kPaint;
        if ( reason != WidgetDirty::kNone )
            widget.invalidate( reason );

        uint32 restyledCount = 1;
        for ( const unique_ptr<Widget>& pChild : widget.getChildren() )
        {
            Widget& child = *pChild;
            if ( bPropagate || ( child._dirtyFlags & WidgetDirty::kStyle ) != 0 )
                restyledCount += restyle( child, styleResolver, bNavigationMode );
        }
        return restyledCount;
    }
} // namespace sw
