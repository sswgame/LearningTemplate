#include "pch.h"

#include "Engine/UI/Widgets/BorderPanel.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Canvas/CanvasPainter.h"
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
        invalidate( WidgetDirty::kPaint );
    }

    void BorderPanel::setContentPadding( const float4& padding )
    {
        if ( _contentPadding == padding )
            return;
        _contentPadding = padding;
        invalidate( WidgetDirty::kLayout );
    }

    void BorderPanel::setShadow( const float4& color, float32 blur, const float2& offset )
    {
        _shadowColor  = color;
        _shadowBlur   = blur;
        _shadowOffset = offset;
        invalidate( WidgetDirty::kPaint );
    }

    void BorderPanel::fillOwnStyle( uint32 styleStates, UIOwnStyle& outStyle ) const
    {
        PanelWidget::fillOwnStyle( styleStates, outStyle );
        // 칠하는 쪽(`computeEffectiveBrush`)과 같은 상태 브러시를 읽는다 — 기본 브러시를 읽으면 버튼의 호버 · 누름 · 꺼짐 색으로 옮겨 가지 않고 끝에 튄다.
        const UIBrush& background = selectBackgroundBrush( styleStates );
        outStyle.set<UIStyleField::BackgroundColor>( background._color );
        outStyle.set<UIStyleField::CornerRadius>( background._cornerRadius );
        outStyle.set<UIStyleField::BorderColor>( background._borderColor );
        outStyle.set<UIStyleField::BorderWidth>( background._borderWidth );
        outStyle.set<UIStyleField::Padding>( _contentPadding );
        outStyle.set<UIStyleField::ShadowColor>( _shadowColor );
        outStyle.set<UIStyleField::ShadowOffset>( _shadowOffset );
        outStyle.set<UIStyleField::ShadowBlur>( _shadowBlur );
    }

    float4 BorderPanel::computeEffectivePadding() const
    {
        // `computeEffectiveStyle()._padding` 와 같은 값이다(자기 칸을 스타일이 덮는다). 글꼴 · 전환 글이 든 스타일 전체를 만들지 않는다 — 측정과 배치가 각각 부른다.
        const UIComputedStyle* pStyle = getComputedStyle();
        return pStyle != nullptr && pStyle->has( UIStyleField::Padding ) ? pStyle->_value._padding : _contentPadding;
    }

    UIBrush BorderPanel::computeEffectiveBrush() const
    {
        return makeBrush( computeEffectiveStyle() );
    }

    UIBrush BorderPanel::makeBrush( const WidgetStyle& style ) const
    {
        // 상태 브러시의 나머지 칸(이미지 등)은 그대로 두고, 자기 값과 스타일이 함께 정하는 칸만 겉모습에서 옮긴다.
        UIBrush brush       = getBackgroundBrush();
        brush._color        = style._backgroundColor;
        brush._cornerRadius = style._cornerRadius;
        brush._borderWidth  = style._borderWidth;
        brush._borderColor  = style._borderColor;
        return brush;
    }

    float2 BorderPanel::computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const
    {
        const float4  padding = computeEffectivePadding();
        const float32 padX    = padding._x + padding._z;
        const float32 padY    = padding._y + padding._w;
        if ( getChildCount() == 0 )
            return float2{ padX, padY };
        Widget&       child        = *getChild( 0 );
        const float4& childPadding = child.getLayoutSlot()._padding;
        const float32 childPadX    = childPadding._x + childPadding._z;
        const float32 childPadY    = childPadding._y + childPadding._w;
        const float2  childAvailable{ UILayoutPass::computeRemaining( availableSize._x, padX + childPadX ),
                                     UILayoutPass::computeRemaining( availableSize._y, padY + childPadY ) };
        const float2  desired = UILayoutPass::measure( child, context, childAvailable );
        return float2{ desired._x + childPadX + padX, desired._y + childPadY + padY };
    }

    void BorderPanel::arrangeChildren( const UILayoutContext& context, const float2& size )
    {
        if ( getChildCount() == 0 )
            return;
        const float4 padding = computeEffectivePadding();
        const float2 inner{ MathUtil::max( 0.0f, size._x - padding._x - padding._z ), MathUtil::max( 0.0f, size._y - padding._y - padding._w ) };
        arrangeChild( context, *getChild( 0 ), float2{ padding._x, padding._y }, inner );
    }

    void BorderPanel::paint( CanvasPainter& painter, const UIPaintContext& context ) const
    {
        (void)context;
        const float2&     size  = getGeometry()._size;
        const WidgetStyle style = computeEffectiveStyle();
        const UIBrush     brush = makeBrush( style );
        if ( style._shadowColor._w > 0.0f )
            painter.drawShadow( float2{}, size, brush._cornerRadius, style._shadowColor, style._shadowBlur, style._shadowOffset );
        if ( brush.isInvisible() == false )
            painter.fillRect( float2{}, size, brush.makeCanvasBrush() );
    }
} // namespace sw
