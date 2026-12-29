#include "pch.h"

#include "Game/Framework/Client/Marker/ObjectiveMarkerComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    namespace
    {
        struct ObjectiveMarkerComponentInternal
        {
            static constexpr int32       kNoMeters     = -1; ///< 아직 거리를 쓰지 않았다
            static constexpr const utf8* kArrowName    = "Arrow";
            static constexpr const utf8* kLabelName    = "Label";
            static constexpr const utf8* kDistanceName = "Distance";

            static void setFontSize( TextWidget& widget, float32 fontSize )
            {
                TextLayoutStyle style = widget.getTextStyle();
                style._fontSize       = fontSize;
                widget.setTextStyle( style );
            }
        };
    } // namespace

    ObjectiveMarkerComponent::ObjectiveMarkerComponent( GameObject& owner )
        : WidgetComponent{ owner }
        , _arrowWidget{ kInvalidWidgetID }
        , _distanceWidget{ kInvalidWidgetID }
        , _labelWidget{ kInvalidWidgetID }
        , _shownMeters{ ObjectiveMarkerComponentInternal::kNoMeters }
        , _bStyleDirty{ SW_FALSE }
    {
        setClampToScreenEdge( true );
        setPivot( float2{ 0.5f, 1.0f } );
    }

    ObjectiveMarkerComponent::~ObjectiveMarkerComponent() = default;

    void ObjectiveMarkerComponent::setLabel( string_view label )
    {
        _label       = label;
        _bStyleDirty = SW_TRUE;
    }

    void ObjectiveMarkerComponent::setArrowColor( const SRGBColor& color )
    {
        _arrowColor  = color;
        _bStyleDirty = SW_TRUE;
    }

    void ObjectiveMarkerComponent::applyStyle( BorderPanel& arrow, TextWidget& label ) const
    {
        UIBrush brush = arrow.getBackground();
        brush._color  = _arrowColor.toEncoded(); // UI 는 감마 공간이라 적은 sRGB 그대로 넘긴다
        arrow.setBackground( brush );
        label.setText( _label );
    }

    string_view ObjectiveMarkerComponent::getDefaultDocument( const EngineDefaultAssets& documents ) const
    {
        return documents._uiObjectiveMarker.get();
    }

    bool ObjectiveMarkerComponent::onDocumentCreated( Widget& content )
    {
        using Internal             = ObjectiveMarkerComponentInternal;
        BorderPanel* pArrow        = TypeCastUtil::castTo<BorderPanel>( content.findDescendant( hashed_string( Internal::kArrowName ) ) );
        TextWidget*  pLabel        = TypeCastUtil::castTo<TextWidget>( content.findDescendant( hashed_string( Internal::kLabelName ) ) );
        TextWidget*  pDistance     = TypeCastUtil::castTo<TextWidget>( content.findDescendant( hashed_string( Internal::kDistanceName ) ) );
        const bool   bWidgetsFound = pArrow != nullptr && pLabel != nullptr && pDistance != nullptr;
        if ( bWidgetsFound == false )
        {
            SW_LOG_ERROR_ID( "ObjectiveMarkerComponent.DocumentNeeds", "Objective marker document needs a BorderPanel '%#' and TextWidgets '%#' and '%#' - the marker is not shown", Internal::kArrowName, Internal::kLabelName,
                             Internal::kDistanceName );
            return false;
        }
        applyStyle( *pArrow, *pLabel );
        WidgetLayoutSlot arrowSlot = pArrow->getLayoutSlot();
        arrowSlot._widthOverride   = _arrowSize._x;
        arrowSlot._heightOverride  = _arrowSize._y;
        pArrow->setLayoutSlot( arrowSlot );
        Internal::setFontSize( *pLabel, _fontSize );
        Internal::setFontSize( *pDistance, _fontSize );
        _arrowWidget    = pArrow->getID();
        _distanceWidget = pDistance->getID();
        _labelWidget    = pLabel->getID();
        _shownMeters    = Internal::kNoMeters;
        _bStyleDirty    = SW_FALSE;
        return true;
    }

    bool ObjectiveMarkerComponent::needsMarkerPlacement() const
    {
        return true;
    }

    void ObjectiveMarkerComponent::onMarkerPlaced( Widget& marker, const WidgetMarkerPlacement& placement )
    {
        const WidgetTree* pTree  = marker.getTree();
        Widget*           pArrow = pTree != nullptr ? pTree->findWidgetByID( _arrowWidget ) : nullptr;
        if ( pArrow == nullptr )
            return; // 코드가 다른 내용을 넘겼다
        if ( _bStyleDirty )
        {
            BorderPanel* const pBar   = TypeCastUtil::castTo<BorderPanel>( pArrow );
            TextWidget* const  pTitle = TypeCastUtil::castTo<TextWidget>( pTree->findWidgetByID( _labelWidget ) );
            if ( pBar != nullptr && pTitle != nullptr )
                applyStyle( *pBar, *pTitle );
            _bStyleDirty = SW_FALSE;
        }
        // 방향 막대 — 가장자리에 붙었을 때만, 화면 가운데에서 목표 쪽으로 돈다.
        pArrow->setVisibility( placement._bClamped == SW_TRUE ? WidgetVisibility::HitTestInvisible : WidgetVisibility::Hidden );
        WidgetRenderTransform transform = pArrow->getRenderTransform();
        transform._angle                = Radians::fromRadians( placement._edgeAngle );
        transform._pivot                = float2{ 0.5f, 0.5f };
        pArrow->setRenderTransform( transform );
        // 거리 — 1 m 단위가 바뀔 때만 글을 쓴다(글 배치는 비싸다).
        const int32 meters = MathUtil::roundToInt<int32>( placement._distance );
        if ( meters == _shownMeters )
            return;
        _shownMeters          = meters;
        TextWidget* pDistance = TypeCastUtil::castTo<TextWidget>( pTree->findWidgetByID( _distanceWidget ) );
        if ( pDistance != nullptr )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%# m", meters );
            pDistance->setText( textBuilder.toString() );
        }
    }
} // namespace sw
