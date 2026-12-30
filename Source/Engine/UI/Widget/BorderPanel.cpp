#include "pch.h"

#include "Engine/UI/Widget/BorderPanel.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Style/WidgetStyle.h"

namespace sw
{
    BorderPanel::BorderPanel()
        : PanelWidget{}
    {
    }

    BorderPanel::~BorderPanel() = default;

    void BorderPanel::setBackground( const UIBrush& brush )
    {
        _background = brush;
        invalidate( WidgetDirty::Paint );
    }

    void BorderPanel::setContentPadding( const float4& padding )
    {
        if ( _contentPadding == padding )
            return;
        _contentPadding = padding;
        invalidate( WidgetDirty::Layout );
    }

    void BorderPanel::setShadow( const float4& color, float32 blur, const float2& offset )
    {
        _shadowColor  = color;
        _shadowBlur   = blur;
        _shadowOffset = offset;
        invalidate( WidgetDirty::Paint );
    }

    void BorderPanel::fillOwnStyle( UIStyleState styleStates, UIOwnStyle& outStyle ) const
    {
        PanelWidget::fillOwnStyle( styleStates, outStyle );
        // 칠하는 쪽(`paint`)과 같은 상태 브러시를 읽는다 — 기본 브러시를 읽으면 버튼의 호버 · 누름 · 꺼짐 색으로 옮겨 가지 않고 끝에 튄다.
        const UIBrush& background = selectBackgroundBrush( styleStates );
        outStyle.set<&WidgetStyle::_backgroundColor>( background._color );
        outStyle.set<&WidgetStyle::_cornerRadius>( background._cornerRadius );
        outStyle.set<&WidgetStyle::_borderColor>( background._borderColor );
        outStyle.set<&WidgetStyle::_borderWidth>( background._borderWidth );
        outStyle.set<&WidgetStyle::_padding>( _contentPadding );
        outStyle.set<&WidgetStyle::_shadowColor>( _shadowColor );
        outStyle.set<&WidgetStyle::_shadowOffset>( _shadowOffset );
        outStyle.set<&WidgetStyle::_shadowBlur>( _shadowBlur );
    }

    float4 BorderPanel::computeEffectivePadding() const
    {
        // `computeEffectiveStyle()._padding` 와 같은 값이다(자기 칸을 스타일이 덮는다). 글꼴 · 전환 글이 든 스타일 전체를 만들지 않는다 — 측정과 배치가 각각 부른다.
        return UIComputedStyle::pick<&WidgetStyle::_padding>( getComputedStyle(), _contentPadding );
    }

    float2 BorderPanel::computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const
    {
        const float2 padding = UILayoutPass::getPaddingSize( computeEffectivePadding() );
        if ( getChildCount() == 0 )
            return padding;
        Widget&      child        = *getChild( 0 );
        const float2 childPadding = UILayoutPass::getPaddingSize( child.getLayoutSlot()._padding );
        const float2 childAvailable{ UILayoutPass::computeRemaining( availableSize._x, padding._x + childPadding._x ),
                                     UILayoutPass::computeRemaining( availableSize._y, padding._y + childPadding._y ) };
        return UILayoutPass::measure( child, context, childAvailable ) + childPadding + padding;
    }

    void BorderPanel::arrangeChildren( const UILayoutContext& context, const float2& size )
    {
        if ( getChildCount() == 0 )
            return;
        const float4 padding     = computeEffectivePadding();
        const float2 paddingSize = UILayoutPass::getPaddingSize( padding );
        const float2 inner{ MathUtil::max( 0.0f, size._x - paddingSize._x ), MathUtil::max( 0.0f, size._y - paddingSize._y ) };
        arrangeChild( context, *getChild( 0 ), float2{ padding._x, padding._y }, inner );
    }

    void BorderPanel::paint( CanvasPainter& painter, const UIPaintContext& /*context*/ ) const
    {
        const float2&     size  = getGeometry()._size;
        const WidgetStyle style = computeEffectiveStyle();
        // 상태 브러시의 나머지 칸(이미지 등)은 그대로 두고, 자기 값과 스타일이 함께 정하는 칸만 겉모습에서 옮긴다.
        UIBrush brush       = getBackgroundBrush();
        brush._color        = style._backgroundColor;
        brush._cornerRadius = style._cornerRadius;
        brush._borderWidth  = style._borderWidth;
        brush._borderColor  = style._borderColor;
        if ( style._shadowColor._w > 0.0f )
            painter.drawShadow( float2{}, size, brush._cornerRadius, style._shadowColor, style._shadowBlur, style._shadowOffset );
        if ( brush.isInvisible() == false )
            painter.fillRect( float2{}, size, brush.makeCanvasBrush() );
    }
} // namespace sw
