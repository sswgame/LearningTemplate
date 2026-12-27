#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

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

    bool TamingRosterComponent::hasAuthority() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
    }

    bool TamingRosterComponent::storeByName( const hashed_string& creatureName )
    {
        GameObjectManager* const pManager  = findMutableManager();
        GameObject* const        pCreature = pManager != nullptr ? pManager->findGameObjectByName( creatureName ) : nullptr;
        return pCreature != nullptr && store( *pCreature );
    }

    bool TamingRosterComponent::store( GameObject& creature )
    {
        GameObjectManager* const      pManager  = findMutableManager();
        TameableComponent* const      pTameable = hasAuthority() ? creature.getComponent<TameableComponent>() : nullptr;
        const bool                    bOwned    = pTameable != nullptr && pTameable->isTamed() && pTameable->getTamer() == getOwner().getHandle();
        const bool                    bMine     = bOwned && creature.isDestroyed() == false; // 되감기가 꺼 둔 생물을 다시 담지 않는다
        const auto                    pCatalog  = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies  = bMine && pCatalog != nullptr ? pCatalog->findSpecies( pTameable->getSpeciesID() ) : nullptr;
        const optional<float32>       ratio     = pSpecies != nullptr ? pTameable->findHealthRatio() : nullopt;
        const bool                    bDead     = ratio.has_value() == false || *ratio <= 0.0f;
        const bool                    bRidden   = pSpecies != nullptr && pTameable->isRidden();
        const bool                    bRefused  = bDead || bRidden;
        if ( bRefused || getStoredCount() >= _capacity )
        {
            SW_LOG_INFO_ID( "Taming.StoreRefused", "'%#' 은 '%#' 를 보관할 수 없다(자기 것이 아니거나 쓰러졌거나 타는 중이거나 자리가 없다)", getOwner().getName().c_str(), creature.getName().c_str() );
            return false;
        }
        TamedCreatureRecord record = pTameable->makeRecord( *ratio );
        record._receipt            = creature.getObjectID();
        _listRecord.push_back( record );
        pTameable->destroyAfterTransfer( *pManager, makeStoreUndo( record ) );
        return true;
    }

    DestroyUndo TamingRosterComponent::makeStoreUndo( const TamedCreatureRecord& record ) const
    {
        // 보관 기록은 PROPERTY 라 `_bUndoDestroy` 인 주인만 되감기 기록에 싣는다. 표시는 값과 깃발로 나눠 든다(델리게이트 인라인 버퍼 40 B)
        const optional<RewindMark> mark      = RewindComponent::markTransfer( getOwner(), true );
        const RewindMark           stored    = mark.has_value() ? *mark : RewindMark{};
        const bool                 bRecorded = mark.has_value();
        return SW_DELEGATE_LAMBDA( DestroyUndo, [owner = getOwner().getHandle(), receipt = record._receipt, speciesID = record._speciesID, stored, bRecorded]( GameObjectManager& manager, const ObjectRemovalKey& )
        {
            GameObject* const            pOwner  = manager.resolveGameObject( owner );
            TamingRosterComponent* const pRoster = pOwner != nullptr ? pOwner->getComponent<TamingRosterComponent>() : nullptr;
            if ( pRoster == nullptr )
                return DestroyUndoResult::Refused;
            // 보관함이 제 기록을 가졌으면 손으로 빼지 않는다 — 그 기록이 보관한 순간 앞으로 돌아갔을 때만 생물이 되살아난다(예산이 다했거나 막힌 보관함에는 기록이 남는다)
            if ( bRecorded )
                return RewindComponent::hasRevertedTransfer( *pOwner, stored ) ? DestroyUndoResult::Undone : DestroyUndoResult::NotYet;
            return pRoster->takeBackStored( receipt, speciesID ) ? DestroyUndoResult::Undone : DestroyUndoResult::Refused;
        } );
    }

    bool TamingRosterComponent::takeBackStored( uint64 receipt, const hashed_string& speciesID )
    {
        for ( size_t index = 0; index < _listRecord.size(); ++index )
        {
            // 보관한 채 진화시켰으면 재료를 이미 썼다
            if ( _listRecord[index]._receipt != receipt || _listRecord[index]._speciesID != speciesID )
                continue;
            _listRecord.erase( _listRecord.begin() + static_cast<ptrdiff_t>( index ) );
            return true;
        }
        return false; // 이미 소환했다
    }

    bool TamingRosterComponent::summon( int32 index )
    {
        GameObjectManager* const pManager = findMutableManager();
        const bool               bInRange = 0 <= index && index < getStoredCount();
        if ( hasAuthority() == false || bInRange == false )
            return false;
        const TamedCreatureRecord&    record   = _listRecord[static_cast<size_t>( index )];
        const auto                    pCatalog = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( record._speciesID ) : nullptr;
        const SceneComponent* const   pOwner   = findOwnerScene();
        if ( pSpecies == nullptr || pOwner == nullptr )
            return false;
        float3 position = pOwner->getWorldPosition();
        position._x += TamingRosterComponentInternal::kSummonOffset;
        if ( TameableComponent::spawnFromRecord( *pManager, *pSpecies, record, getOwner().getHandle(), position, "Summoned" ) == nullptr )
            return false;
        _listRecord.erase( _listRecord.begin() + index );
        return true;
    }

    bool TamingRosterComponent::evolve( int32 index, const hashed_string& targetID )
    {
        const bool bInRange = 0 <= index && index < getStoredCount();
        if ( hasAuthority() == false || bInRange == false )
            return false;
        TamedCreatureRecord&          record     = _listRecord[static_cast<size_t>( index )];
        const auto                    pCatalog   = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies   = pCatalog != nullptr ? pCatalog->findSpecies( record._speciesID ) : nullptr;
        InventoryComponent* const     pBag       = InventoryComponent::findForUser( getOwner() );
        Inventory* const              pInventory = pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
        EvolutionContext              context;
        context._level                    = record._level;
        context._friendship               = record._loyalty;
        const EvolutionDef* const pChoice = pSpecies != nullptr ? EvolutionDef::findChoice( pSpecies->_listEvolution, context, targetID, pInventory ) : nullptr;
        if ( pChoice == nullptr || record._evolution.commit( *pChoice, record._speciesID, pInventory, true ) == false )
        {
            SW_LOG_WARNING_ID( "Taming.EvolveRefused", "'%#' 는 지금 '%#' 로 진화할 수 없다(충성도 · 레벨 · 아이템 · 재료)", record._speciesID.c_str(), targetID.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "Taming.StoredEvolved", "보관한 '%#' 가 '%#' 로 진화했다", record._speciesID.c_str(), targetID.c_str() );
        record._speciesID = targetID;
        return true;
    }

    bool TamingRosterComponent::devolve( int32 index )
    {
        const bool bInRange = 0 <= index && index < getStoredCount();
        if ( hasAuthority() == false || bInRange == false )
            return false;
        TamedCreatureRecord&          record = _listRecord[static_cast<size_t>( index )];
        const optional<hashed_string> past   = record._evolution.revert();
        if ( past.has_value() == false )
            return false;
        record._evolution.decline( record._level ); // 소환하자마자 같은 조건으로 다시 진화하지 않는다
        SW_LOG_INFO_ID( "Taming.Devolved", "보관한 '%#' 를 '%#' 로 되돌렸다", record._speciesID.c_str(), past->c_str() );
        record._speciesID = *past;
        return true;
    }
} // namespace sw
