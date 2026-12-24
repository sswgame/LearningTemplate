#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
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

    bool TamingRosterComponent::store( const hashed_string& creatureName )
    {
        GameObjectManager* const      pManager  = findMutableManager();
        GameObject* const             pCreature = pManager != nullptr ? pManager->findGameObjectByName( creatureName ) : nullptr;
        TameableComponent* const      pTameable = pCreature != nullptr ? pCreature->getComponent<TameableComponent>() : nullptr;
        const bool                    bMine     = pTameable != nullptr && pTameable->isTamed() && pTameable->getTamer() == getOwner().getHandle();
        const auto                    pCatalog  = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies  = bMine && pCatalog != nullptr ? pCatalog->findSpecies( pTameable->getSpeciesID() ) : nullptr;
        const optional<float32>       ratio     = pSpecies != nullptr ? pTameable->findHealthRatio() : nullopt;
        const bool                    bDead     = ratio.has_value() == false || *ratio <= 0.0f;
        if ( bDead || getStoredCount() >= _capacity )
        {
            SW_LOG_WARNING_ID( "Taming.StoreRefused", "'%#' 은 '%#' 를 보관할 수 없다(자기 것이 아니거나 쓰러졌거나 자리가 없다)", getOwner().getName().c_str(), creatureName.c_str() );
            return false;
        }
        TamedCreatureRecord record;
        record._speciesID   = pTameable->getSpeciesID();
        record._healthRatio = *ratio;
        record._affinity    = pTameable->getAffinity();
        record._loyalty     = pTameable->getLoyalty();
        record._evolution   = pTameable->getEvolution();
        _listRecord.push_back( record );
        pTameable->releaseControl( *pManager );
        pManager->destroyGameObject( pCreature );
        return true;
    }

    bool TamingRosterComponent::summon( int32 index )
    {
        GameObjectManager* const pManager = findMutableManager();
        const bool               bInRange = 0 <= index && index < getStoredCount();
        if ( pManager == nullptr || bInRange == false )
            return false;
        const TamedCreatureRecord&    record    = _listRecord[static_cast<size_t>( index )];
        const auto                    pCatalog  = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies  = pCatalog != nullptr ? pCatalog->findSpecies( record._speciesID ) : nullptr;
        GameObject* const             pCreature = pSpecies != nullptr ? PrefabCache::spawnInScene( *pManager, pSpecies->_creaturePrefab.path(), SpawnLifetime::Persistent, "Summoned" ) : nullptr;
        TameableComponent* const      pTameable = pCreature != nullptr ? pCreature->getComponent<TameableComponent>() : nullptr;
        // 프리팹의 종이 다르면 진화한 종이 말없이 앞 종으로 돌아간다.
        const bool bSameSpecies = pTameable != nullptr && pTameable->getSpeciesID() == record._speciesID;
        if ( bSameSpecies == false )
        {
            SW_LOG_ERROR_ID( "Taming.SummonFailed", "종 '%#' 의 프리팹이 그 종의 길들일 수 있는 생물을 세우지 못했다", record._speciesID.c_str() );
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
        pTameable->restoreTamed( getOwner().getHandle(), record._affinity, record._loyalty, record._healthRatio );
        pTameable->restoreEvolution( record._evolution );
        _listRecord.erase( _listRecord.begin() + index );
        return true;
    }

    bool TamingRosterComponent::evolve( int32 index, const hashed_string& targetID )
    {
        const bool bInRange = 0 <= index && index < getStoredCount();
        if ( bInRange == false )
            return false;
        TamedCreatureRecord&          record     = _listRecord[static_cast<size_t>( index )];
        const auto                    pCatalog   = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies   = pCatalog != nullptr ? pCatalog->findSpecies( record._speciesID ) : nullptr;
        InventoryComponent* const     pBag       = getOwner().getComponent<InventoryComponent>();
        Inventory* const              pInventory = pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
        EvolutionContext              context;
        context._friendship               = record._affinity;
        const EvolutionDef* const pChoice = pSpecies != nullptr ? EvolutionDef::findChoice( pSpecies->_listEvolution, context, targetID, pInventory ) : nullptr;
        if ( pChoice == nullptr || record._evolution.commit( *pChoice, record._speciesID, pInventory, true ) == false )
        {
            SW_LOG_WARNING_ID( "Taming.EvolveRefused", "'%#' 는 지금 '%#' 로 진화할 수 없다(호감 · 아이템 · 재료)", record._speciesID.c_str(), targetID.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "Taming.Evolved", "보관한 '%#' 가 '%#' 로 진화했다", record._speciesID.c_str(), targetID.c_str() );
        record._speciesID = targetID;
        return true;
    }

    bool TamingRosterComponent::devolve( int32 index )
    {
        const bool bInRange = 0 <= index && index < getStoredCount();
        if ( bInRange == false )
            return false;
        TamedCreatureRecord&          record = _listRecord[static_cast<size_t>( index )];
        const optional<hashed_string> past   = record._evolution.revert();
        if ( past.has_value() == false )
            return false;
        SW_LOG_INFO_ID( "Taming.Devolved", "보관한 '%#' 를 '%#' 로 되돌렸다", record._speciesID.c_str(), past->c_str() );
        record._speciesID = *past;
        return true;
    }
} // namespace sw
