#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/UtilityGridComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 판 시계를 읽고 남의 오브젝트를 끄는 일이라 틱이 아니라 프레임 시스템에서 돈다. */
        class UtilityGridSystem final : public ComponentFrameSystem<UtilityGridSystem, UtilityGridComponent, &UtilityGridComponent::applyOutages>
        {
        public:
            /** @brief 매니저의 프레임 시스템 키입니다. */
            static constexpr const utf8* kFrameSystemKey = "UtilityGridSystem";
        };
    } // namespace
} // namespace sw

namespace sw
{
    UtilityGridComponent::UtilityGridComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    int32 UtilityGridComponent::computeShutoffDay( uint32 seed, uint32 index, const UtilityDef& def )
    {
        DeterministicRandom32 random( DeterministicRandom32::deriveSeed( seed, index + 1 ) );
        return random.nextInt( def._minDay, def._maxDay );
    }

    void UtilityGridComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)UtilityGridSystem::getOrCreate( manager );
    }

    void UtilityGridComponent::onUnregister( GameObjectManager& manager )
    {
        UtilityGridSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    int32 UtilityGridComponent::getDay() const
    {
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( findManager() );
        return pWorld != nullptr ? pWorld->getClock().getDay() : 0;
    }

    int32 UtilityGridComponent::isOn( const hashed_string& id ) const
    {
        for ( size_t index = 0; index < _listUtility.size(); ++index )
        {
            if ( _listUtility[index]._id == id )
                return getDay() < computeShutoffDay( _seed, static_cast<uint32>( index ), _listUtility[index] ) ? 1 : 0;
        }
        return 0;
    }

    void UtilityGridComponent::onStateApplied( bool /*bRestored*/ )
    {
        _bApplied = SW_FALSE; // 다음 프레임이 되돌린 날에 맞춘다
    }

    void UtilityGridComponent::applyOutages( GameObjectManager& manager )
    {
        const int32 day = getDay();
        if ( _bApplied == SW_TRUE && day == _appliedDay )
            return;
        _appliedDay = day;
        _bApplied   = SW_TRUE;
        for ( const UtilityDef& utility : _listUtility )
        {
            if ( isOn( utility._id ) != 0 )
                continue;
            for ( const hashed_string& targetName : utility._listTarget )
            {
                GameObject* const pTarget = manager.findGameObjectByName( targetName );
                if ( pTarget == nullptr )
                {
                    SW_LOG_ERROR_ID( "UtilityGrid.NoTarget", "'%#': utility '%#' names a missing object '%#'", getOwnerName().c_str(), utility._id.c_str(), targetName.c_str() );
                    continue;
                }
                InteractableComponent* const pInteractable = pTarget->getComponent<InteractableComponent>();
                if ( pInteractable != nullptr )
                    pInteractable->setEnabled( false );
                pTarget->forEachComponentOfType<LightComponent>( []( LightComponent* pLight )
                { pLight->setIntensity( 0.0f ); } );
            }
        }
    }
} // namespace sw
