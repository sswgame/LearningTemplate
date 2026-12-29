#include "pch.h"

#include "Engine/UI/Widget/CheckBoxWidget.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Style/UIWidgetSkin.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    struct CheckBoxWidget::BoundProperty
    {
        /** @brief 체크 칸의 무효화입니다(`:checked` 스타일과 표시). 세터와 바인딩이 함께 읽는다. */
        static constexpr WidgetPropertyDirty kChecked{ SW_PROPERTY_NAME_TEXT( CheckBoxWidget, _bChecked ), WidgetDirty::Style | WidgetDirty::Paint };
        static constexpr WidgetPropertyDirty kArrRow[] = { kChecked };
    };

    CheckBoxWidget::CheckBoxWidget()
        : ButtonWidget{}
        , _onCheckedChanged{}
        , _boxColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox._box._color }
        , _boxBorderColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox._box._borderColor }
        , _markColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox._mark._color }
        , _bChecked{ SW_FALSE }
    {
        const UIWidgetSkin::CheckBox& skin = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox;
        setBackground( skin._brush._normal );
        setStateBrushes( skin._brush._hovered, skin._brush._pressed, skin._brush._disabled );
        setContentPadding( skin._padding );
    }

    CheckBoxWidget::~CheckBoxWidget() = default;

    void CheckBoxWidget::setChecked( bool bChecked )
    {
        if ( _bChecked == bChecked )
            return;
        _bChecked = bChecked;
        invalidate( BoundProperty::kChecked._dirtyReason );
    }

    UIStyleState CheckBoxWidget::computeStyleStates() const
    {
        return ButtonWidget::computeStyleStates() | ( _bChecked ? UIStyleState::Checked : UIStyleState::None );
    }

    void CheckBoxWidget::onBoundPropertyChanged( const PropertyInfo& property )
    {
        const WidgetPropertyDirty* pRow = findBoundPropertyDirty( BoundProperty::kArrRow, property );
        if ( pRow != nullptr )
        {
            invalidate( pRow->_dirtyReason );
            return;
        }
        ButtonWidget::onBoundPropertyChanged( property );
    }

    void CheckBoxWidget::handleClick()
    {
        setChecked( _bChecked == false );
        _onCheckedChanged.broadcast( _bChecked );
        notifyValueEdited( SW_PROPERTY_NAME( CheckBoxWidget, _bChecked ) );
        ButtonWidget::handleClick();
    }

    float2 CheckBoxWidget::computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const
    {
        const UIWidgetSkin::CheckBox& skin    = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox;
        const float32                 boxSpan = skin._boxSize._x + skin._labelGap;
        if ( getChildCount() == 0 )
            return skin._boxSize;
        const float2 childAvailable{ UILayoutPass::computeRemaining( availableSize._x, boxSpan ), availableSize._y };
        const float2 desired = UILayoutPass::measure( *getChild( 0 ), context, childAvailable );
        return float2{ boxSpan + desired._x, MathUtil::max( skin._boxSize._y, desired._y ) };
    }

    void CheckBoxWidget::arrangeChildren( const UILayoutContext& context, const float2& size )
    {
        if ( getChildCount() == 0 )
            return;
        // 왼쪽에서 오른쪽으로 배치한다. 오른쪽에서 왼쪽이면 arrangeChild 가 거울 배치해 텍스트가 상자 왼쪽에 간다.
        const UIWidgetSkin::CheckBox& skin    = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox;
        const float32                 boxSpan = skin._boxSize._x + skin._labelGap;
        arrangeChild( context, *getChild( 0 ), float2{ boxSpan, 0.0f }, float2{ MathUtil::max( 0.0f, size._x - boxSpan ), size._y } );
    }

    void CheckBoxWidget::paint( CanvasPainter& painter, const UIPaintContext& context ) const
    {
        ButtonWidget::paint( painter, context ); // 호버와 누름 바탕
        const UIWidgetSkin::CheckBox& skin = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._checkBox;
        const float2&                 size = getGeometry()._size;
        const float2                  boxPosition{ isRightToLeft() ? size._x - skin._boxSize._x : 0.0f, ( size._y - skin._boxSize._y ) * 0.5f };
        const bool                    bEnabled = isEnabledInHierarchy();
        CanvasBrush                   box{};
        box._color        = UIWidgetSkin::makeStateColor( _boxColor, bEnabled, skin._disabledOpacity );
        box._borderColor  = UIWidgetSkin::makeStateColor( _boxBorderColor, bEnabled, skin._disabledOpacity );
        box._borderWidth  = skin._box._borderWidth;
        box._cornerRadius = skin._box._cornerRadius;
        painter.fillRect( boxPosition, skin._boxSize, box );
        if ( _bChecked == false )
            return;
        const float4& inset = skin._boxPadding;
        CanvasBrush   mark{};
        mark._color        = UIWidgetSkin::makeStateColor( _markColor, bEnabled, skin._disabledOpacity );
        mark._cornerRadius = skin._mark._cornerRadius;
        painter.fillRect( float2{ boxPosition._x + inset._x, boxPosition._y + inset._y }, float2{ skin._boxSize._x - inset._x - inset._z, skin._boxSize._y - inset._y - inset._w }, mark );
    }

    void CheckBoxWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        ButtonWidget::describeAccessible( outInfo );
        outInfo._role = AccessibleRole::CheckBox;
        if ( _bChecked )
            outInfo._states |= AccessibleState::Checked;
    }
} // namespace sw
