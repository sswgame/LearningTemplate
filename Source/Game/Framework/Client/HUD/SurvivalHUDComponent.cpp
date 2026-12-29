#include "pch.h"

#include "Game/Framework/Client/HUD/SurvivalHUDComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/HUD/SurvivalHUDViewModel.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/HordeSpawnerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/RescueComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/SurvivorMeleeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/TrapComponent.h"

namespace sw
{
    SurvivalHUDComponent::SurvivalHUDComponent( GameObject& owner )
        : Component{ owner }
        , _viewModel{}
    {
    }

    SurvivalHUDComponent::~SurvivalHUDComponent() = default;

    void SurvivalHUDComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( SurvivalHUDComponent& self, GameObjectManager& manager )
        { self.update( manager ); } );
    }

    void SurvivalHUDComponent::onEndPlay()
    {
        IHUDViewModelBinder::release( getOwner(), _viewModel );
        Component::onEndPlay();
    }

    void SurvivalHUDComponent::update( const GameObjectManager& manager )
    {
        const GameObject& owner          = getOwner();
        int32             armedTrapCount = 0;
        for ( const TrapComponent* pTrap : manager.getComponentRegistry().getAll<TrapComponent>() )
        {
            if ( pTrap->isArmed() )
                ++armedTrapCount;
        }
        int32 followerCount = 0;
        for ( const RescueComponent* pRescue : manager.getComponentRegistry().getAll<RescueComponent>() )
        {
            if ( pRescue->isFollowing() )
                ++followerCount;
        }
        const HordeSpawnerComponent* const  pHorde = manager.getComponentRegistry().findUniqueActive<HordeSpawnerComponent>();
        const SurvivorMeleeComponent* const pMelee = owner.getComponent<SurvivorMeleeComponent>();
        const InventoryComponent* const     pBag   = InventoryComponent::findForUser( owner );
        const NeedsComponent* const         pNeeds = owner.getComponent<NeedsComponent>();

        // HUD 가 없는 씬이면 값만 들고 보일 곳이 없다. 원천 컴포넌트가 없는 칸은 처음 값(수 0, 비율 1 = 멀쩡함)이다.
        (void)IHUDViewModelBinder::ensureBound( getOwner(), _viewModel );
        SurvivalHUDViewModel& hud = *_viewModel;
        hud.set( hud._wave, pHorde != nullptr ? pHorde->getWave() : 0 );
        hud.set( hud._kills, pMelee != nullptr ? pMelee->getKillCount() : 0 );
        hud.set( hud._materialCount, pBag != nullptr ? pBag->countItem( _material ) : 0 );
        hud.set( hud._armedTrapCount, armedTrapCount );
        hud.set( hud._followerCount, followerCount );
        hud.setRatio( hud._healthRatio, pNeeds != nullptr ? pNeeds->getRatio( _healthNeed ) : 1.0f );
        hud.setRatio( hud._woundRatio, pNeeds != nullptr ? pNeeds->getRatio( _woundNeed ) : 1.0f );
        hud.setRatio( hud._infectionRatio, pNeeds != nullptr ? pNeeds->getRatio( _infectionNeed ) : 1.0f );
        hud.setRatio( hud._hungerRatio, pNeeds != nullptr ? pNeeds->getRatio( _hungerNeed ) : 1.0f );
        hud.setRatio( hud._waterRatio, pNeeds != nullptr ? pNeeds->getRatio( _waterNeed ) : 1.0f );
    }
} // namespace sw
