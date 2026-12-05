#include "pch.h"

#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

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
        if ( phase == UIRoutePhase::Bubble && event._button == MouseButton::Right && event._kind == UIPointerEventKind::Down )
        {
            _screen.onSlotSecondary( _bagSlot );
            return UIReply::makeHandled().requestFocus( getID() );
        }
        const bool bLeft = phase == UIRoutePhase::Bubble && event._button == MouseButton::Left;
        if ( bLeft && event._kind == UIPointerEventKind::Down )
            _screen.onSlotPressed( _bagSlot );
        const UIReply reply = ButtonWidget::onPointerEvent( event, phase ); // 누름 · 클릭 · 포인터 잡기는 단추 그대로
        if ( bLeft && event._kind == UIPointerEventKind::Up )
            _screen.onSlotReleased( _bagSlot, event._position );
        return reply;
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

    InventoryCommand InventoryEquipSlotWidget::makeCommand( int32 heldSlot ) const
    {
        InventoryCommand command{};
        command._equipSlot = _equipSlot;
        command._kind      = heldSlot != InventoryCommand::kNoSlot ? InventoryCommandKind::Equip : InventoryCommandKind::Unequip;
        command._fromSlot  = heldSlot;
        return command;
    }
} // namespace sw
