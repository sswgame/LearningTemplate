#include "pch.h"

#include "Game/Framework/Client/Wheel/RadialWheelComponent.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    RadialWheelComponent::RadialWheelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _wheelIndex{}
        , _weakRefSource{}
    {
        setCanEverTick( true );
    }

    RadialWheelComponent::~RadialWheelComponent() = default;

    void RadialWheelComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _wheelButton.empty() == false )
            _wheelIndex = PawnComponent::findOwnerButton( *this, _wheelButton );
        setCanEverTick( _wheelIndex.has_value() );
    }

    void RadialWheelComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    void RadialWheelComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr && pPawn->wasButtonTriggered( _wheelIndex ) )
            (void)openQuickWheel();
    }

    bool RadialWheelComponent::openQuickWheel()
    {
        UISubsystem*                    pUI        = game::findSubsystem<UISubsystem>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        const bool                      bCanOpen   = pUI != nullptr && pQuickSlot != nullptr;
        if ( bCanOpen == false || _screen.find() != nullptr )
            return false;
        vector<string> listLabel;
        for ( int32 local = 0; local < QuickSlotBar::kSlotsPerPage; ++local )
        {
            const QuickSlotEntry entry = pQuickSlot->getBar().getEntry( pQuickSlot->getBar().toSlotIndex( local ) );
            listLabel.push_back( entry.isEmpty() ? string( "-" ) : string( entry._id.c_str() ) );
        }
        _screen = UIOwnedScreen( *pUI, RadialMenuScreen::open( *pUI, _wheelDocument.path(), *this, listLabel ) );
        return _screen.isHeld();
    }

    void RadialWheelComponent::selectWheel( int32 index )
    {
        QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        if ( pQuickSlot != nullptr )
            (void)pQuickSlot->useSlot( index );
    }
} // namespace sw
