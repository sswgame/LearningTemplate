#include "pch.h"

#include "Engine/UI/Widget/SliderWidget.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/WidgetTree/UIReply.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct SliderWidgetInternal
        {
            /** @brief 한 단계를 정하지 않았을 때의 범위 비율입니다. */
            static constexpr float32 kDefaultStepFraction = 0.05f;

            /** @brief 값 · 범위 · 색은 그리기만 바뀝니다. 세터와 칸 표가 함께 읽는다. */
            static constexpr WidgetDirty kPaintDirty = WidgetDirty::Paint;
        };
    } // namespace

    struct SliderWidget::BoundProperty
    {
        static constexpr WidgetPropertyDirty kArrRow[] = {
            {SW_PROPERTY_NAME_TEXT( SliderWidget,    _value ), SliderWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( SliderWidget, _minValue ), SliderWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( SliderWidget, _maxValue ), SliderWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( SliderWidget,     _step ), SliderWidgetInternal::kPaintDirty}
        };
    };

    struct ProgressBarWidget::BoundProperty
    {
        static constexpr WidgetPropertyDirty kArrRow[] = {
            {SW_PROPERTY_NAME_TEXT( ProgressBarWidget,         _percent ), SliderWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( ProgressBarWidget,       _fillColor ), SliderWidgetInternal::kPaintDirty},
            {SW_PROPERTY_NAME_TEXT( ProgressBarWidget, _backgroundColor ), SliderWidgetInternal::kPaintDirty}
        };
    };

    SliderWidget::SliderWidget()
        : Widget{}
        , _onValueChanged{}
        , _trackColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._slider._trackColor }
        , _fillColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._slider._fillColor }
        , _thumbColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._slider._thumbColor }
    {
    }

    SliderWidget::~SliderWidget() = default;

    const PropertyName& SliderWidget::getValuePropertyName()
    {
        return SW_PROPERTY_NAME( SliderWidget, _value );
    }

    const PropertyName& SliderWidget::getMinValuePropertyName()
    {
        return SW_PROPERTY_NAME( SliderWidget, _minValue );
    }

    const PropertyName& SliderWidget::getMaxValuePropertyName()
    {
        return SW_PROPERTY_NAME( SliderWidget, _maxValue );
    }

    const PropertyName& SliderWidget::getStepPropertyName()
    {
        return SW_PROPERTY_NAME( SliderWidget, _step );
    }

    void SliderWidget::setRange( float32 minValue, float32 maxValue, float32 step )
    {
        // NaN · 무한대 범위는 값 자르기 · 비율 계산을 NaN 으로 만든다. 부른 쪽 결함이라 단언하고 범위를 그대로 둔다.
        const bool bFinite = MathUtil::isFinite( minValue ) && MathUtil::isFinite( maxValue ) && MathUtil::isFinite( step );
        if ( SW_ENSURE( bFinite, "SliderWidget::setRange rejects a non-finite range (%#, %#, %#)", minValue, maxValue, step ) == false )
            return;
        _minValue = minValue;
        _maxValue = MathUtil::max( minValue, maxValue );
        _step     = MathUtil::max( 0.0f, step );
        setValue( _value );
        invalidate( SliderWidgetInternal::kPaintDirty );
    }

    void SliderWidget::setValue( float32 value )
    {
        const float32 clamped = MathUtil::clamp( value, _minValue, _maxValue );
        if ( clamped == _value || MathUtil::isFinite( clamped ) == false ) // NaN 은 범위로 잘리지 않는다 — 스크린 리더(다른 프로세스)가 보낸 값도 여기로 온다
            return;
        _value = clamped;
        invalidate( SliderWidgetInternal::kPaintDirty );
        _onValueChanged.broadcast( _value );
    }

    void SliderWidget::setValueFromUser( float32 value )
    {
        const float32 previous = _value;
        setValue( value );
        if ( _value != previous )
            notifyValueEdited( getValuePropertyName() );
    }

    void SliderWidget::synchronizeProperties()
    {
        Widget::synchronizeProperties();
        // 세터(`setRange`, `setValue`)와 같은 제한이다. 알림은 부르지 않는다(문서 · 바인딩이 쓴 값이다).
        _maxValue = MathUtil::max( _minValue, _maxValue );
        _step     = MathUtil::max( 0.0f, _step );
        _value    = MathUtil::isFinite( _value ) ? MathUtil::clamp( _value, _minValue, _maxValue ) : _minValue;
    }

    void SliderWidget::onBoundPropertyChanged( const PropertyInfo& property )
    {
        const WidgetPropertyDirty* pRow = findBoundPropertyDirty( BoundProperty::kArrRow, property );
        if ( pRow != nullptr )
        {
            invalidate( pRow->_dirtyReason );
            return;
        }
        Widget::onBoundPropertyChanged( property );
    }

    float32 SliderWidget::computeFraction() const
    {
        const float32 range = _maxValue - _minValue;
        return range > 0.0f ? ( _value - _minValue ) / range : 0.0f;
    }

    float32 SliderWidget::computeEffectiveStep() const
    {
        return _step > 0.0f ? _step : ( _maxValue - _minValue ) * SliderWidgetInternal::kDefaultStepFraction;
    }

    float32 SliderWidget::computeValueAt( const float2& screenPoint ) const
    {
        float2 local{};
        if ( getGeometry().inverseTransformPoint( screenPoint, local ) == false )
            return _value;
        const float32 thumbSize = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._slider._thumbSize;
        const float32 usable    = MathUtil::max( 1.0f, getGeometry()._size._x - thumbSize );
        float32       fraction  = MathUtil::saturate( ( local._x - thumbSize * 0.5f ) / usable );
        if ( isRightToLeft() )
            fraction = 1.0f - fraction;
        return _minValue + fraction * ( _maxValue - _minValue );
    }

    UIReply SliderWidget::onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase )
    {
        if ( phase != UIRoutePhase::Bubble )
            return UIReply::makeUnhandled();
        switch ( event._type )
        {
            case UIPointerEventType::Down:
            {
                if ( event._button != MouseButton::Left )
                    return UIReply::makeUnhandled();
                setValueFromUser( computeValueAt( event._position ) );
                return UIReply::makeHandled().capturePointer().requestFocus( getID() );
            }
            case UIPointerEventType::Move:
            {
                // 끌기는 잡기다(`hasPointerCapture`) — 잡기를 잃으면(마우스 잠금) 버튼 없이 커서를 따라가지 않는다.
                if ( hasPointerCapture() == false )
                    return UIReply::makeUnhandled();
                setValueFromUser( computeValueAt( event._position ) );
                return UIReply::makeHandled();
            }
            case UIPointerEventType::Up:
            {
                if ( hasPointerCapture() == false || event._button != MouseButton::Left )
                    return UIReply::makeUnhandled();
                return UIReply::makeHandled().releasePointer();
            }
            default:
            {
                return UIReply::makeUnhandled();
            }
        }
    }

    UIReply SliderWidget::onActionEvent( const UIActionEvent& event, UIRoutePhase phase )
    {
        if ( phase != UIRoutePhase::Bubble )
            return UIReply::makeUnhandled();
        const bool bLeft  = event._action == hashed_string( UIActionName::kNavigateLeft );
        const bool bRight = event._action == hashed_string( UIActionName::kNavigateRight );
        if ( bLeft == false && bRight == false )
            return UIReply::makeUnhandled();
        const float32 step = computeEffectiveStep();
        // 화면 왼쪽이 최소다(오른쪽에서 왼쪽이면 최대). 액션 방향은 화면 기준이다.
        const bool bDecrease = bLeft != isRightToLeft();
        setValueFromUser( _value + ( bDecrease ? -step : step ) );
        return UIReply::makeHandled();
    }

    float2 SliderWidget::computeDesiredSize( const UILayoutContext& /*context*/, const float2& /*availableSize*/ ) const
    {
        return engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._slider._size;
    }

    void SliderWidget::paint( CanvasPainter& painter, const UIPaintContext& /*context*/ ) const
    {
        const UIWidgetSkin::Slider& skin     = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._slider;
        const float2&               size     = getGeometry()._size;
        const bool                  bOn      = isEnabledInHierarchy();
        const float32               half     = skin._thumbSize * 0.5f;
        const float32               usable   = MathUtil::max( 0.0f, size._x - skin._thumbSize );
        const float32               trackY   = ( size._y - skin._trackThickness ) * 0.5f;
        float32                     fraction = computeFraction();
        if ( isRightToLeft() )
            fraction = 1.0f - fraction;
        const float32 thumbX = usable * fraction;

        const float32 radius = skin._trackThickness * 0.5f;
        CanvasBrush   track{};
        track._color        = UIWidgetSkin::makeStateColor( _trackColor, bOn, skin._disabledOpacity );
        track._cornerRadius = float4{ radius, radius, radius, radius };
        painter.fillRect( float2{ half, trackY }, float2{ usable, skin._trackThickness }, track );
        CanvasBrush fill        = track;
        fill._color             = UIWidgetSkin::makeStateColor( _fillColor, bOn, skin._disabledOpacity );
        const float32 fillStart = isRightToLeft() ? half + thumbX : half;
        const float32 fillWidth = isRightToLeft() ? usable - thumbX : thumbX;
        if ( fillWidth > 0.0f )
            painter.fillRect( float2{ fillStart, trackY }, float2{ fillWidth, skin._trackThickness }, fill );
        CanvasBrush thumb{};
        thumb._color        = UIWidgetSkin::makeStateColor( _thumbColor, bOn, skin._disabledOpacity );
        thumb._cornerRadius = float4{ half, half, half, half };
        painter.fillRect( float2{ thumbX, ( size._y - skin._thumbSize ) * 0.5f }, float2{ skin._thumbSize, skin._thumbSize }, thumb );
    }

    ProgressBarWidget::ProgressBarWidget()
        : Widget{}
        , _fillColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._progressBar._fillColor }
        , _backgroundColor{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._progressBar._backgroundColor }
    {
    }

    ProgressBarWidget::~ProgressBarWidget() = default;

    void ProgressBarWidget::setPercent( float32 percent )
    {
        const float32 clamped = MathUtil::saturate( percent );
        if ( clamped == _percent )
            return;
        _percent = clamped;
        invalidate( SliderWidgetInternal::kPaintDirty );
    }

    void ProgressBarWidget::synchronizeProperties()
    {
        Widget::synchronizeProperties();
        _percent = MathUtil::saturate( _percent );
    }

    void ProgressBarWidget::onBoundPropertyChanged( const PropertyInfo& property )
    {
        const WidgetPropertyDirty* pRow = findBoundPropertyDirty( BoundProperty::kArrRow, property );
        if ( pRow != nullptr )
        {
            invalidate( pRow->_dirtyReason );
            return;
        }
        Widget::onBoundPropertyChanged( property );
    }

    void ProgressBarWidget::setFillColor( const float4& color )
    {
        if ( _fillColor == color )
            return;
        _fillColor = color;
        invalidate( SliderWidgetInternal::kPaintDirty );
    }

    void ProgressBarWidget::setBackgroundColor( const float4& color )
    {
        if ( _backgroundColor == color )
            return;
        _backgroundColor = color;
        invalidate( SliderWidgetInternal::kPaintDirty );
    }

    float2 ProgressBarWidget::computeDesiredSize( const UILayoutContext& /*context*/, const float2& /*availableSize*/ ) const
    {
        return engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._progressBar._size;
    }

    void ProgressBarWidget::paint( CanvasPainter& painter, const UIPaintContext& /*context*/ ) const
    {
        const float2& size   = getGeometry()._size;
        const float32 radius = MathUtil::min( engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._progressBar._cornerRadius, size._y * 0.5f );
        CanvasBrush   background{};
        background._color        = _backgroundColor;
        background._cornerRadius = float4{ radius, radius, radius, radius };
        if ( _backgroundColor._w > 0.0f )
            painter.fillRect( float2{}, size, background );
        const float32 fillWidth = size._x * _percent;
        if ( fillWidth <= 0.0f )
            return;
        CanvasBrush fill = background;
        fill._color      = _fillColor;
        painter.fillRect( float2{ isRightToLeft() ? size._x - fillWidth : 0.0f, 0.0f }, float2{ fillWidth, size._y }, fill );
    }

    void SliderWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        outInfo._role       = AccessibleRole::Slider;
        outInfo._bLeaf      = true;
        outInfo._name       = getAccessibleName();
        outInfo._bHasRange  = true;
        outInfo._rangeMin   = _minValue;
        outInfo._rangeMax   = _maxValue;
        outInfo._rangeValue = _value;
        outInfo._rangeStep  = computeEffectiveStep();
    }

    void ProgressBarWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        outInfo._role  = AccessibleRole::ProgressBar;
        outInfo._bLeaf = true;
        outInfo._name  = getAccessibleName();
        outInfo._states |= AccessibleState::ReadOnly;
        outInfo._bHasRange  = true;
        outInfo._rangeMin   = 0.0f;
        outInfo._rangeMax   = 1.0f;
        outInfo._rangeValue = _percent;
    }
} // namespace sw
