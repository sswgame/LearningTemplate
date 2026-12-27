#include "pch.h"

#include "Game/Framework/Client/Wheel/RadialWheelComponent.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    RadialWheelComponent::RadialWheelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _wheelIndex{}
        , _pageIndex{}
    {
        setCanEverTick( true );
    }

    RadialWheelComponent::~RadialWheelComponent() = default;

    void RadialWheelComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _wheelButton.empty() == false )
            _wheelIndex = PawnComponent::findOwnerButton( *this, _wheelButton );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( _pageAnalog.empty() == false && pPawn != nullptr )
            _pageIndex = pPawn->findAnalog( _pageAnalog );
        setCanEverTick( _wheelIndex.has_value() || _pageIndex.has_value() );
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
        if ( pPawn == nullptr )
            return;
        const bool bScrolled = _pageIndex.has_value() && pPawn->getIntent()._arrAnalog[*_pageIndex] != 0.0f;
        if ( bScrolled == false && pPawn->wasButtonTriggered( _wheelIndex ) == false )
            return;
        // 화면을 열고 퀵슬롯을 고치는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( RadialWheelComponent& component, GameObjectManager& )
        { component.applyInput(); } );
    }

    void RadialWheelComponent::applyInput()
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        if ( pPawn->wasButtonTriggered( _wheelIndex ) )
            (void)openQuickWheel();
        const float32             scroll     = _pageIndex.has_value() ? pPawn->getIntent()._arrAnalog[*_pageIndex] : 0.0f;
        QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        // 휠을 위로 굴리면 앞 쪽이다(복셀 핫바의 휠 방향과 같다).
        if ( scroll != 0.0f && pQuickSlot != nullptr )
            pQuickSlot->cyclePage( scroll > 0.0f ? -1 : 1 );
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
            listLabel.push_back( entry.isEmpty() ? string( "-" ) : string( entry._entryID.c_str() ) );
        }
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RadialMenuScreen::SelectDelegate onSelect = SW_DELEGATE_METHOD( RadialMenuScreen::SelectDelegate, &RadialWheelComponent::selectWheel, this );

        _screen = UIOwnedScreen( *pUI, RadialMenuScreen::open( *pUI, _wheelDocument.path(), listLabel, onSelect ) );
        return _screen.isHeld();
    }

    void RadialWheelComponent::selectWheel( int32 index )
    {
        QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        if ( pQuickSlot != nullptr )
            (void)pQuickSlot->useSlot( index );
    }
} // namespace sw
