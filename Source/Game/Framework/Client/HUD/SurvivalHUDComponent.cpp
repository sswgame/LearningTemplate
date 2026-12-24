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
#include "Game/Framework/Runtime/Gameplay/Survival/Component/HordeSpawnerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/RescueComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/SurvivorMeleeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/TrapComponent.h"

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
        IHUDViewModelBinder* const pBinder         = game::findSubsystem<IHUDViewModelBinder>();
        const bool                 bViewModelBound = pBinder != nullptr && _viewModel != nullptr;
        if ( bViewModelBound )
            (void)pBinder->bindHUDViewModel( getOwner(), nullptr ); // 뷰모델은 이 컴포넌트와 함께 사라진다 — HUD 에서 먼저 뗀다
        _viewModel.reset();
        _bShown = SW_FALSE;
        Component::onEndPlay();
    }

    void SurvivalHUDComponent::update( const GameObjectManager& manager )
    {
        static const hashed_string kHealth{ "health" };
        static const hashed_string kWound{ "wound" };
        static const hashed_string kInfection{ "infection" };

        const GameObject& owner = getOwner();
        SurvivalHUDValues values;
        if ( const HordeSpawnerComponent* pHorde = manager.getComponentRegistry().findUniqueActive<HordeSpawnerComponent>() )
            values._wave = pHorde->getWave();
        if ( const SurvivorMeleeComponent* pMelee = owner.getComponent<SurvivorMeleeComponent>() )
            values._kills = pMelee->getKillCount();
        if ( const InventoryComponent* pBag = InventoryComponent::findForUser( owner ) )
            values._materialCount = pBag->countItem( _material );
        if ( const NeedsComponent* pNeeds = owner.getComponent<NeedsComponent>() )
        {
            values._healthRatio    = pNeeds->getRatio( kHealth );
            values._woundRatio     = pNeeds->getRatio( kWound );
            values._infectionRatio = pNeeds->getRatio( kInfection );
        }
        for ( const TrapComponent* pTrap : manager.getComponentRegistry().getAll<TrapComponent>() )
        {
            if ( pTrap->isArmed() )
                ++values._armedTrapCount;
        }
        for ( const RescueComponent* pRescue : manager.getComponentRegistry().getAll<RescueComponent>() )
        {
            if ( pRescue->isFollowing() )
                ++values._followerCount;
        }

        if ( _viewModel == nullptr )
            _viewModel = make_unique<SurvivalHUDViewModel>();
        _viewModel->setValues( values );
        // HUD 가 없는 씬이면 값만 들고 보일 곳이 없다. 같은 뷰모델을 다시 거는 것은 아무 일도 하지 않는다.
        IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>();
        const bool                 bBound  = pBinder != nullptr && pBinder->bindHUDViewModel( getOwner(), _viewModel.get() );
        _bShown                            = bBound ? SW_TRUE : SW_FALSE;
        _wave                              = values._wave;
        _materialCount                     = values._materialCount;
        _armedTrapCount                    = values._armedTrapCount;
        _followerCount                     = values._followerCount;
    }
} // namespace sw
