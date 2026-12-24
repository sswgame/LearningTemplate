#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

namespace sw
{
    namespace
    {
        struct TamingRosterComponentInternal
        {
            static constexpr float32 kSummonOffset = 1.5f; ///< 주인 옆(m)
        };
    } // namespace

    TamingRosterComponent::TamingRosterComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    bool TamingRosterComponent::storeByName( const hashed_string& creatureName )
    {
        GameObjectManager* const pManager  = findMutableManager();
        GameObject* const        pCreature = pManager != nullptr ? pManager->findGameObjectByName( creatureName ) : nullptr;
        return pCreature != nullptr && store( *pCreature );
    }

    bool TamingRosterComponent::store( GameObject& creature )
    {
        GameObjectManager* const      pManager   = findMutableManager();
        const bool                    bAuthority = pManager != nullptr && pManager->getSubsystem<SceneNetLinkSubsystem>().hasAuthority();
        TameableComponent* const      pTameable  = bAuthority ? creature.getComponent<TameableComponent>() : nullptr;
        const bool                    bMine      = pTameable != nullptr && pTameable->isTamed() && pTameable->getTamer() == getOwner().getHandle();
        const auto                    pCatalog   = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies   = bMine && pCatalog != nullptr ? pCatalog->findSpecies( pTameable->getSpeciesID() ) : nullptr;
        const optional<float32>       ratio      = pSpecies != nullptr ? pTameable->findHealthRatio() : nullopt;
        const bool                    bDead      = ratio.has_value() == false || *ratio <= 0.0f;
        if ( bDead || getStoredCount() >= _capacity )
        {
            SW_LOG_WARNING_ID( "Taming.StoreRefused", "'%#' 은 '%#' 를 보관할 수 없다(자기 것이 아니거나 쓰러졌거나 자리가 없다)", getOwner().getName().c_str(), creature.getName().c_str() );
            return false;
        }
        TamedCreatureRecord record;
        record._speciesID   = pTameable->getSpeciesID();
        record._healthRatio = *ratio;
        record._affinity    = pTameable->getAffinity();
        record._loyalty     = pTameable->getLoyalty();
        record._order       = pTameable->getOrder();
        _listRecord.push_back( record );
        pTameable->releaseControl( *pManager );
        pManager->destroyGameObject( &creature );
        return true;
    }

    bool TamingRosterComponent::summon( int32 index )
    {
        GameObjectManager* const pManager   = findMutableManager();
        const bool               bInRange   = 0 <= index && index < getStoredCount();
        const bool               bAuthority = pManager != nullptr && pManager->getSubsystem<SceneNetLinkSubsystem>().hasAuthority();
        if ( bAuthority == false || bInRange == false )
            return false;
        const TamedCreatureRecord&    record    = _listRecord[static_cast<size_t>( index )];
        const auto                    pCatalog  = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies  = pCatalog != nullptr ? pCatalog->findSpecies( record._speciesID ) : nullptr;
        GameObject* const             pCreature = pSpecies != nullptr ? PrefabCache::spawnInScene( *pManager, pSpecies->_creaturePrefab.path(), SpawnLifetime::Persistent, "Summoned" ) : nullptr;
        TameableComponent* const      pTameable = pCreature != nullptr ? pCreature->getComponent<TameableComponent>() : nullptr;
        if ( pTameable == nullptr )
        {
            SW_LOG_ERROR_ID( "Taming.SummonFailed", "종 '%#' 의 프리팹이 길들일 수 있는 생물을 세우지 못했다", record._speciesID.c_str() );
            if ( pCreature != nullptr )
                pManager->destroyGameObject( pCreature );
            return false;
        }
        SceneComponent* const       pRoot  = pCreature->getPrimarySceneComponent();
        const SceneComponent* const pOwner = findOwnerScene();
        if ( pRoot != nullptr && pOwner != nullptr )
        {
            float3 position = pOwner->getWorldPosition();
            position._x += TamingRosterComponentInternal::kSummonOffset;
            pRoot->setLocalPosition( position );
        }
        pTameable->restoreTamed( getOwner().getHandle(), record._affinity, record._loyalty, record._healthRatio, record._order );
        _listRecord.erase( _listRecord.begin() + index );
        return true;
    }
} // namespace sw
