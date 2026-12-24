#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/UtilityGridComponent.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    UtilityGridComponent::UtilityGridComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    int32 UtilityGridComponent::computeShutoffDay( uint32 seed, uint32 index, const UtilityDef& def )
    {
        DeterministicRandom32 random( DeterministicRandom32::deriveSeed( seed, index + 1 ) );
        return random.nextInt( def._minDay, def._maxDay );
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

    void UtilityGridComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _elapsed += context.getDeltaTime().count();
        if ( _bApplied == SW_TRUE && getDay() == _appliedDay )
            return;
        context.deferPostTickOnComponent( *this, []( UtilityGridComponent& self, GameObjectManager& manager )
        { self.applyOutages( manager ); } );
    }

    void UtilityGridComponent::onStateApplied( bool /*bRestored*/ )
    {
        _bApplied = SW_FALSE; // 다음 틱이 되돌린 날에 맞춘다
    }

    void UtilityGridComponent::applyOutages( GameObjectManager& manager )
    {
        _appliedDay = getDay();
        _bApplied   = SW_TRUE;
        for ( const UtilityDef& utility : _listUtility )
        {
            const bool bOn = isOn( utility._id ) != 0;
            for ( const hashed_string& targetName : utility._listTarget )
            {
                GameObject* const pTarget = manager.findGameObjectByName( targetName );
                if ( pTarget == nullptr )
                    continue;
                InteractableComponent* const pInteractable = pTarget->getComponent<InteractableComponent>();
                if ( pInteractable != nullptr )
                    pInteractable->setEnabled( bOn );
                pTarget->forEachComponentOfType<MeshComponent>( [bOn]( MeshComponent* pMesh )
                { pMesh->setVisible( bOn ); } );
            }
        }
    }
} // namespace sw
