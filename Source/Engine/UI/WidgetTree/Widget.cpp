#include "pch.h"

#include "Engine/UI/WidgetTree/Widget.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Window/CursorShape.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Style/WidgetStyle.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    // 칸마다 무효화 한 줄 — 세터와 바인딩(`onBoundPropertyChanged`)이 함께 읽는다. 표에 없는 칸은 kLayout | kPaint(보수적)다.
    struct Widget::BoundProperty
    {
        static constexpr WidgetPropertyDirty kOpacity{ SW_PROPERTY_NAME_TEXT( Widget, _opacity ), WidgetDirty::kOpacity };
        static constexpr WidgetPropertyDirty kRenderTransform{ SW_PROPERTY_NAME_TEXT( Widget, _renderTransform ), WidgetDirty::kTransform | WidgetDirty::kArrange }; // 지난 슬롯 위치에 다시 배치한다
        static constexpr WidgetPropertyDirty kVisibility{ SW_PROPERTY_NAME_TEXT( Widget, _visibility ), WidgetDirty::kVisibility };
        static constexpr WidgetPropertyDirty kEnabled{ SW_PROPERTY_NAME_TEXT( Widget, _bEnabled ), WidgetDirty::kStyle | WidgetDirty::kPaint }; // 꺼짐 상태 스타일이 바뀐다
        static constexpr WidgetPropertyDirty kStyleClass{ SW_PROPERTY_NAME_TEXT( Widget, _styleClass ), WidgetDirty::kStyle };
        static constexpr WidgetPropertyDirty kFlowDirection{ SW_PROPERTY_NAME_TEXT( Widget, _flowDirection ), WidgetDirty::kArrange };
        static constexpr WidgetPropertyDirty kOverrideFlowDirection{ SW_PROPERTY_NAME_TEXT( Widget, _bOverrideFlowDirection ), WidgetDirty::kArrange };
        static constexpr WidgetPropertyDirty kArrRow[] = { kOpacity, kRenderTransform, kVisibility, kEnabled, kStyleClass, kFlowDirection, kOverrideFlowDirection };
    };
} // namespace sw

namespace sw
{
    static_assert( CursorShape{} == CursorShape::Arrow, "Widget::_cursorShape{} relies on Arrow being the zero value (the header sees only the forward declaration)" );

    Widget::Widget()
        : _paintCache{}
        , _computedStyle{}
        , _styleTransition{}
        , _styleAncestorKey{ 0 }
        , _styleStates{ UIStyleState::kNone }
        , _geometry{}
        , _desiredSize{}
        , _lastAvailableSize{}
        , _lastSlotPosition{}
        , _lastSlotSize{}
        , _pParent{ nullptr }
        , _pTree{ nullptr }
        , _id{ IdentityToken::make() } // 번호 발급기 대신 정체성 토큰(`WidgetID`)
        , _dirtyFlags{ WidgetDirty::kLayout | WidgetDirty::kPaint | WidgetDirty::kStyle }
        , _layoutSerial{ 0 }
        , _paintAnchor{ constant::invalid_index::kUint32 }
        , _resolvedFlowDirection{ TextDirection::LeftToRight }
        , _bHovered{ SW_FALSE }
        , _bOverrideFlowDirection{ SW_FALSE }
        , _bOverrideCursor{ SW_FALSE }
        , _bEnabled{ SW_TRUE }
        , _bPointerCaptured{ SW_FALSE }
    {
    }

    Widget::~Widget() = default;

    const TypeInfo* Widget::getTypeInfo() const
    {
        return StaticType();
    }

    void Widget::setName( const hashed_string& name )
    {
        if ( _name.isEqual( name, TextCase::Exact ) )
            return;
        WidgetTree* pTree = _pTree;
        if ( pTree != nullptr )
            pTree->unregisterName( *this );
        _name = name;
        if ( pTree != nullptr )
            pTree->registerName( *this );
        invalidate( WidgetDirty::kStyle ); // 선택자 #이름 이 바뀐다
    }

    void Widget::setStyleClass( const string& styleClass )
    {
        if ( _styleClass == styleClass )
            return;
        _styleClass = styleClass;
        invalidate( BoundProperty::kStyleClass._dirtyReason );
    }

    void Widget::setVisibility( WidgetVisibility visibility )
    {
        if ( _visibility == visibility )
            return;
        _visibility = visibility;
        invalidate( BoundProperty::kVisibility._dirtyReason );
    }

    bool Widget::isVisible() const
    {
        return _visibility != WidgetVisibility::Collapsed && _visibility != WidgetVisibility::Hidden;
    }

    void Widget::setEnabled( bool bEnabled )
    {
        if ( _bEnabled == bEnabled )
            return;
        _bEnabled = bEnabled;
        invalidate( BoundProperty::kEnabled._dirtyReason );
    }

    bool Widget::isEnabledInHierarchy() const
    {
        for ( const Widget* pWidget = this; pWidget != nullptr; pWidget = pWidget->_pParent )
        {
            if ( pWidget->_bEnabled == false )
                return false;
        }
        return true;
    }

    void Widget::setOpacity( float32 opacity )
    {
        const float32 clamped = MathUtil::clamp( opacity, 0.0f, 1.0f );
        if ( _opacity == clamped )
            return;
        _opacity = clamped;
        invalidate( BoundProperty::kOpacity._dirtyReason );
    }

    void Widget::setRenderTransform( const WidgetRenderTransform& transform )
    {
        if ( _renderTransform == transform )
            return;
        _renderTransform = transform;
        // 기하에 덧씌워지는 값이다. 이 위젯을 지난 슬롯 위치에 다시 배치(measure 0)해 자기와 자손 기하에 새 변환을 적용한다.
        invalidate( BoundProperty::kRenderTransform._dirtyReason );
    }

    void Widget::setFlowDirection( optional<TextDirection> flowDirection )
    {
        if ( getFlowDirection() == flowDirection )
            return;
        _bOverrideFlowDirection = flowDirection.has_value();
        if ( flowDirection.has_value() )
            _flowDirection = *flowDirection;
        invalidate( BoundProperty::kFlowDirection._dirtyReason );
    }

    optional<TextDirection> Widget::getFlowDirection() const
    {
        if ( _bOverrideFlowDirection )
            return _flowDirection;
        return nullopt;
    }

    void Widget::setCursorShape( optional<CursorShape> shape )
    {
        _bOverrideCursor = shape.has_value();
        if ( shape.has_value() )
            _cursorShape = *shape;
    }

    optional<CursorShape> Widget::getCursorShape() const
    {
        if ( _bOverrideCursor )
            return _cursorShape;
        return nullopt;
    }

    void Widget::setPaintAnchor( uint32 anchor )
    {
        if ( _paintAnchor == anchor )
            return;
        _paintAnchor = anchor;
        invalidate( WidgetDirty::kTransform ); // 자손 캐시의 사각형도 앵커 번호를 가진다
    }

    void Widget::setLayoutSlot( const WidgetLayoutSlot& slot )
    {
        _slot = slot;
        invalidate( WidgetDirty::kLayout | WidgetDirty::kPaint ); // z 순서도 슬롯이다. 기하가 그대로여도 그리기 순서가 바뀐다
    }

    void Widget::invalidate( uint32 dirtyReason )
    {
        if ( dirtyReason == WidgetDirty::kNone )
            return;
        if ( _pTree != nullptr )
            _pTree->notifyDirty( *this, dirtyReason );
        else
            _dirtyFlags |= dirtyReason;
    }

    void Widget::setArrangedGeometry( const WidgetGeometry& geometry )
    {
        if ( _geometry == geometry )
            return;
        _geometry = geometry;
        invalidate( WidgetDirty::kPaint );
    }

    bool Widget::hasFocus() const
    {
        return _pTree != nullptr && _pTree->getFocusedWidget() == _id;
    }

    void Widget::describeAccessible( AccessibleInfo& outInfo )
    {
        outInfo._name = _accessibleName;
        outInfo._role = _accessibleName.empty() ? AccessibleRole::None : AccessibleRole::Group;
    }

    uint32 Widget::computeStyleStates() const
    {
        uint32 states = UIStyleState::kNone;
        if ( _bHovered )
            states |= UIStyleState::kHover;
        if ( hasFocus() )
            states |= UIStyleState::kFocus;
        if ( isEnabledInHierarchy() == false )
            states |= UIStyleState::kDisabled;
        return states;
    }

    const UIComputedStyle* Widget::getComputedStyle() const
    {
        if ( _styleTransition != nullptr )
            return &_styleTransition->_shown;
        return _computedStyle.get();
    }

    bool Widget::tryGetOwnStyleField( UIStyleField field, uint32 styleStates, float32 ( &outArr )[WidgetStyle::kComponentCount] ) const // 선언의 4 와 다르면 여기서 멈춘다
    {
        if ( UIStyleFieldTable::getComponentCount( field ) == 0 )
            return false;
        UIOwnStyle own{};
        fillOwnStyle( styleStates, own );
        if ( own.has( field ) == false )
            return false;
        own.getValue().readComponents( field, outArr );
        return true;
    }

    WidgetStyle Widget::computeEffectiveStyle() const
    {
        UIOwnStyle own{};
        fillOwnStyle( computeStyleStates(), own );
        WidgetStyle            style  = own.getValue();
        const UIComputedStyle* pStyle = getComputedStyle();
        if ( pStyle == nullptr )
            return style;
        for ( const UIStyleField field : EnumRange<UIStyleField>{} )
        {
            if ( pStyle->has( field ) )
                style.copyFieldFrom( pStyle->_value, field );
        }
        return style;
    }

    void Widget::fillOwnStyle( [[maybe_unused]] uint32 styleStates, UIOwnStyle& outStyle ) const
    {
        outStyle.set<UIStyleField::Opacity>( 1.0f ); // 스타일 불투명도는 위젯 불투명도에 곱해지는 값이라 정하지 않은 것은 1 이다
    }

    float32 Widget::computeEffectiveOpacity() const
    {
        const UIComputedStyle* pStyle = getComputedStyle();
        if ( pStyle != nullptr && pStyle->has( UIStyleField::Opacity ) )
            return _opacity * pStyle->_value._opacity;
        return _opacity;
    }

    Widget* Widget::findDescendant( const hashed_string& name )
    {
        if ( _name == name )
            return this;
        for ( const unique_ptr<Widget>& child : getChildren() )
        {
            Widget* pFound = child->findDescendant( name );
            if ( pFound != nullptr )
                return pFound;
        }
        return nullptr;
    }

    float2 Widget::computeFixedSize() const
    {
        float2                 fixedSize{ _slot._widthOverride, _slot._heightOverride };
        const UIComputedStyle* pStyle = getComputedStyle();
        if ( pStyle == nullptr || pStyle->has( UIStyleField::Size ) == false )
            return fixedSize;
        if ( fixedSize._x <= 0.0f )
            fixedSize._x = pStyle->_value._size._x;
        if ( fixedSize._y <= 0.0f )
            fixedSize._y = pStyle->_value._size._y;
        return fixedSize;
    }

    UIReply Widget::onPointerEvent( const UIPointerEvent& /*event*/, UIRoutePhase /*phase*/ )
    {
        return UIReply::makeUnhandled();
    }

    UIReply Widget::onActionEvent( const UIActionEvent& /*event*/, UIRoutePhase /*phase*/ )
    {
        return UIReply::makeUnhandled();
    }

    UIReply Widget::onTextEvent( const UITextEvent& /*event*/ )
    {
        return UIReply::makeUnhandled();
    }

    void Widget::onPointerCaptureLost()
    {
    }

    void Widget::onFocusChanged( bool /*bFocused*/ )
    {
    }

    void Widget::onHoverChanged( bool /*bHovered*/ )
    {
    }

    float2 Widget::computeDesiredSize( const UILayoutContext& /*context*/, const float2& /*availableSize*/ ) const
    {
        return float2{};
    }

    void Widget::paint( CanvasPainter& /*painter*/, const UIPaintContext& /*context*/ ) const
    {
    }

    void Widget::paintOverChildren( CanvasPainter& /*painter*/, const UIPaintContext& /*context*/ ) const
    {
    }

    void Widget::onAttachedToTree()
    {
    }

    void Widget::onDetachedFromTree()
    {
    }

    void Widget::synchronizeProperties()
    {
        _opacity = MathUtil::clamp( _opacity, 0.0f, 1.0f );
    }

    void Widget::notifyPropertyWritten( const PropertyInfo& property )
    {
        if ( _pTree != nullptr && isIdentityProperty( property ) )
            _pTree->refreshName( *this ); // 편집기가 세터를 거치지 않고 이름을 썼다 — 옛 이름으로 찾히지 않게 한다
        synchronizeProperties();
        onBoundPropertyChanged( property );
    }

    bool Widget::isIdentityProperty( const PropertyInfo& property )
    {
        return &property == StaticType()->findProperty( SW_PROPERTY_NAME( Widget, _name ).get() );
    }

    const PropertyName& Widget::getLayoutSlotPropertyName()
    {
        return SW_PROPERTY_NAME( Widget, _slot );
    }

    void Widget::onBoundPropertyChanged( const PropertyInfo& property )
    {
        const WidgetPropertyDirty* pRow = findBoundPropertyDirty( BoundProperty::kArrRow, property );
        invalidate( pRow != nullptr ? pRow->_dirtyReason : WidgetDirty::kLayout | WidgetDirty::kPaint );
    }

    const WidgetPropertyDirty* Widget::findBoundPropertyDirty( span<const WidgetPropertyDirty> listRow, const PropertyInfo& property ) const
    {
        const WidgetPropertyDirty* pFound = nullptr;
        for ( const WidgetPropertyDirty& row : listRow )
        {
            const hashed_string rowName{ row._pPropertyName };
            SW_ASSERT( getTypeInfo()->findProperty( rowName ) != nullptr && "Widget::findBoundPropertyDirty: 표의 칸 이름이 이 형식의 PROPERTY 가 아니다" );
            if ( pFound == nullptr && property._name == rowName )
                pFound = &row;
        }
        return pFound;
    }

    void Widget::onTextRevisionChanged()
    {
    }

    void Widget::onInputGlyphsChanged()
    {
    }

    void Widget::notifyValueEdited( const PropertyName& propertyName )
    {
        UIScreen* pScreen = _pTree != nullptr ? _pTree->getScreen() : nullptr;
        if ( pScreen != nullptr )
            pScreen->onWidgetValueEdited( *this, propertyName.get() );
    }

    UISubsystem* Widget::findUISubsystem() const
    {
        const UIScreen* const pScreen = _pTree != nullptr ? _pTree->getScreen() : nullptr;
        return pScreen != nullptr ? pScreen->getUISystem() : nullptr;
    }

    uint32 Widget::computeTreeDepth() const
    {
        uint32 depth = 1;
        for ( const PanelWidget* pAncestor = _pParent; pAncestor != nullptr; pAncestor = pAncestor->_pParent )
        {
            ++depth;
        }
        return depth;
    }

    void Widget::attachToTree( WidgetTree* pTree, PanelWidget* pParent, uint32 depth )
    {
        if ( kTreeLimits.allowsDepth( depth ) == false )
            reportFatalError( "Widget::attachToTree: the widget tree is deeper than %# levels - the style, layout and paint recursion cannot hold it", kTreeLimits._maxDepth );
        _pParent = pParent;
        _pTree   = pTree;
        if ( pTree == nullptr )
            return;
        pTree->registerWidget( *this );
        // 떨어져 있는 동안 쌓인 무효화를 트리의 목록으로 옮긴다(새 위젯은 생성자에서 레이아웃, 그리기, 스타일이 더티다).
        // 스타일은 항상 다시 맞춘다. 선택자가 조상을 보므로 다른 위치에 붙으면 결과가 달라지기 때문이다.
        const uint32 pendingDirty = ( _dirtyFlags & ~( WidgetDirty::kChildLayout | WidgetDirty::kLayoutRoot ) ) | WidgetDirty::kStyle;
        _dirtyFlags               = WidgetDirty::kNone;
        pTree->notifyDirty( *this, pendingDirty );
        onAttachedToTree();
        PanelWidget* const pPanel = asPanel(); // 자식이 있으면 패널이다 — 자식의 부모로 넘긴다
        for ( const unique_ptr<Widget>& child : getChildren() )
        {
            child->attachToTree( pTree, pPanel, depth + 1 );
        }
    }

    void Widget::detachFromTree()
    {
        if ( _pTree == nullptr )
            return;
        for ( const unique_ptr<Widget>& child : getChildren() )
        {
            child->detachFromTree();
        }
        onDetachedFromTree();
        _styleTransition.reset(); // 트리의 전환 목록은 다음 진행에서 이 번호를 버린다
        _pTree->unregisterWidget( *this );
        _pTree = nullptr;
    }
} // namespace sw
