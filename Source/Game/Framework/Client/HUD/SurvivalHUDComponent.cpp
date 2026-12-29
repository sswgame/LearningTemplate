/**
 * @file SurvivalHUDComponent.cpp
 * @brief 생존자의 HUD 값을 모읍니다 — 물결 · 처치 · 재료 · 설치된 함정 · 따라오는 동료 · 몸 상태(Project Zomboid 의 상태 표시).
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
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

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SurvivalHUDComponent
     * @brief `HUDControllerComponent` 와 같은 오브젝트(생존자)에 붙습니다. 틱 뒤에 값을 모아 뷰모델에 넣고 HUD 에 겁니다.
     */
    REFLECT( Category = "UI", DisplayName = "Survival HUD", Tooltip = "Feeds the survival HUD of the survivor this object is (needs a HUD Controller)" )
    class SurvivalHUDComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit SurvivalHUDComponent( GameObject& owner );
        ~SurvivalHUDComponent() override;

        void onTick( TickContext& context ) override;
        void onEndPlay() override;

    private:
        /** @brief 씬에서 값을 읽어 뷰모델에 넣고 HUD 에 겁니다(게임 스레드, 틱 밖). */
        void update( const GameObjectManager& manager );

    private:
        PROPERTY( Required, Category = "HUD", DisplayName = "Material", Tooltip = "Item of the survivor's bag shown as the building material" )
        hashed_string _material{};
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Health Need", Tooltip = "Need of the survivor shown as the health bar" )
        hashed_string _healthNeed{ "health" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Wound Need", Tooltip = "Need of the survivor shown as the wound bar" )
        hashed_string _woundNeed{ "wound" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Infection Need", Tooltip = "Need of the survivor shown as the infection bar" )
        hashed_string _infectionNeed{ "infection" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Hunger Need", Tooltip = "Need of the survivor shown as the hunger bar" )
        hashed_string _hungerNeed{ "hunger" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Water Need", Tooltip = "Need of the survivor shown as the thirst bar" )
        hashed_string _waterNeed{ "thirst" };

        PROPERTY( NoSave )
        unique_ptr<SurvivalHUDViewModel> _viewModel;
    };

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

#include "SurvivalHUDComponent.cpp.gen.inl"
