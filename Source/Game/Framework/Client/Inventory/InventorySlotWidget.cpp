#include "pch.h"

#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    InventorySlotWidget::InventorySlotWidget( InventoryScreen& screen, int32 bagSlot )
        : ButtonWidget{}
        , _screen{ screen }
        , _bagSlot{ bagSlot }
    {
    }

    InventorySlotWidget::~InventorySlotWidget() = default;

    UIReply InventorySlotWidget::onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase )
    {
        const bool bRightDown = event._button == MouseButton::Right && event._type == UIPointerEventType::Down;
        if ( phase == UIRoutePhase::Bubble && bRightDown )
        {
            _screen.onSlotSecondary( _bagSlot );
            return UIReply::makeHandled().requestFocus( getID() );
        }
        const bool bLeft = phase == UIRoutePhase::Bubble && event._button == MouseButton::Left;
        if ( bLeft && event._type == UIPointerEventType::Down )
            _screen.onSlotPressed( _bagSlot );
        const UIReply reply = ButtonWidget::onPointerEvent( event, phase ); // 누름 · 클릭 · 포인터 잡기는 단추 그대로
        if ( bLeft && event._type == UIPointerEventType::Up )
            _screen.onSlotReleased( _bagSlot, event._position );
        return reply;
    }

    void InventorySlotWidget::handleClick()
    {
        ButtonWidget::handleClick();
        _screen.onSlotClicked( _bagSlot );
    }

    InventoryEquipSlotWidget::InventoryEquipSlotWidget( const hashed_string& equipSlot )
        : ButtonWidget{}
        , _equipSlot{ equipSlot }
    {
    }

    InventoryEquipSlotWidget::~InventoryEquipSlotWidget() = default;

    const EquipmentSlot* InventoryEquipSlotWidget::findSlot( const vector<EquipmentSlot>& listSlot ) const
    {
        return VectorUtil::findBy<&EquipmentSlot::_name>( listSlot, _equipSlot );
    }

    vector<InventoryEquipSlotWidget::SlotMatch> InventoryEquipSlotWidget::matchPanelChildren( PanelWidget& panel, const vector<EquipmentSlot>& listSlot )
    {
        vector<SlotMatch> listMatch;
        for ( uint32 index = 0; index < panel.getChildCount(); ++index )
        {
            InventoryEquipSlotWidget* const pButton = TypeCastUtil::castTo<InventoryEquipSlotWidget>( panel.getChild( index ) );
            const EquipmentSlot* const      pSlot   = pButton != nullptr ? pButton->findSlot( listSlot ) : nullptr;
            if ( pSlot != nullptr )
                listMatch.push_back( SlotMatch{ pButton, pSlot } );
        }
        return listMatch;
    }

    void InventoryEquipSlotWidget::handleClick()
    {
        ButtonWidget::handleClick();
        InventoryScreen* const pScreen = getTree() != nullptr ? TypeCastUtil::castTo<InventoryScreen>( getTree()->getScreen() ) : nullptr;
        if ( pScreen != nullptr )
            pScreen->onEquipSlotClicked( *this );
    }
} // namespace sw
