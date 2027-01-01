#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kScaleSalt      = 0x43485343u; ///< "CHSC" — 같은 씨앗을 쓰는 크기 · 장비 · 외형의 수열을 가른다
        constexpr uint32 kEquipmentSalt  = 0x43484551u; ///< "CHEQ" — 칸 이름 해시와 섞어 칸마다 수열을 가른다
        constexpr uint32 kAppearanceSalt = 0x43484150u; ///< "CHAP"

        /** @brief @p catalog 의 캐릭터 @p characterID 입니다. 카탈로그를 읽지 못했거나 그 캐릭터가 없으면 오류를 남기고 nullptr 입니다. */
        const CharacterDef* findCharacter( const SharedAssetRef<CharacterCatalog>& pCatalog, const CatalogKey<CharacterDef>& characterID )
        {
            const CharacterDef* const pDef = pCatalog != nullptr ? pCatalog->find( characterID ) : nullptr;
            if ( pDef == nullptr )
                SW_LOG_ERROR_ID( "CharacterSpawner.UnknownCharacter", "캐릭터 카탈로그에 '%#' 가 없다", characterID.c_str() );
            return pDef;
        }
    } // namespace

    optional<CharacterRecord> CharacterRecord::tryRoll( const AssetRef<CharacterCatalog>& catalog, const CatalogKey<CharacterDef>& characterID, uint32 seed )
    {
        const SharedAssetRef<CharacterCatalog> pCatalog = catalog.load();
        const CharacterDef* const              pDef     = findCharacter( pCatalog, characterID );
        optional<CharacterRecord>              record   = pDef != nullptr ? tryRoll( *pCatalog, *pDef, seed ) : nullopt;
        if ( record.has_value() )
            record->_identity._catalog = catalog;
        return record;
    }

    optional<CharacterRecord> CharacterRecord::tryRoll( const CharacterCatalog& catalog, const CharacterDef& def, uint32 seed )
    {
        CharacterRecord record;
        record._identity._characterID = CatalogKey<CharacterDef>{ def._id };
        record._identity._seed        = seed;
        DeterministicRandom32 scaleRandom{ DeterministicRandom32::deriveSeed( seed, kScaleSalt ) };
        record._identity._scale = scaleRandom.nextRange( def._scale._min, def._scale._max );

        const LootCatalog* const pLoot = catalog.findLoot();
        for ( const CharacterEquipmentDef& equipment : def._listEquipment )
        {
            CharacterEquipmentDef worn;
            worn._slot = equipment._slot;
            worn._item = equipment._item;
            if ( equipment._loot.empty() == false )
            {
                DeterministicRandom32 random{ DeterministicRandom32::deriveSeed( DeterministicRandom32::deriveSeed( seed, kEquipmentSalt ), static_cast<uint32>( equipment._slot.getHash() ) ) };
                ItemStackList         items;
                const bool            bRolled = pLoot != nullptr && pLoot->roll( equipment._loot.key(), nullptr, random, items ); // 씨앗만 보는 굴림이라 조건 있는 줄은 표 오류다
                if ( bRolled == false || items.getTotalCount() > 1 )
                {
                    SW_LOG_ERROR_ID( "CharacterSpawner.LootNotOneItem", "캐릭터 '%#' 의 칸 '%#': 전리품 표 '%#' 가 없거나 아이템을 하나보다 많이 냈다", def._id.c_str(), equipment._slot.c_str(), equipment._loot.c_str() );
                    return nullopt;
                }
                if ( items.isEmpty() )
                    continue;
                worn._item = items.getItems().front()._item;
            }
            record._listEquipment.push_back( worn );
        }
        return record;
    }

    void CharacterRecord::capture( const GameObject& body )
    {
        const CharacterIdentityComponent* const pIdentity = body.getComponent<CharacterIdentityComponent>();
        if ( pIdentity != nullptr )
        {
            _identity      = pIdentity->getIdentity();
            _listEquipment = pIdentity->getPendingEquipment();
        }
        const CharacterEquipmentComponent* const pEquipment = body.getComponent<CharacterEquipmentComponent>();
        if ( pEquipment != nullptr && StateIO::writeBytes( *pEquipment, _equipmentState ) == false )
            SW_LOG_ERROR_ID( "CharacterRecord.EquipmentNotStored", "'%#' 의 장비를 기록에 담지 못했다", body.getName().c_str() );
    }

    bool CharacterRecord::applyTo( GameObject& body ) const
    {
        const SharedAssetRef<CharacterCatalog> pCatalog = _identity._catalog.load();
        const CharacterDef* const              pDef     = findCharacter( pCatalog, _identity._characterID );
        if ( pDef == nullptr )
            return false;

        // 받을 컴포넌트가 있는지는 카탈로그가 읽을 때 보았다(`CharacterCatalog::validateBody`). 시작 전이라 세트 · 프리셋은 `onBeginPlay` 가 쓴다.
        AbilitySystemComponent* const pAbility    = body.getComponent<AbilitySystemComponent>();
        const bool                    bSetAbility = pDef->_abilitySet.empty() == false && pAbility != nullptr;
        if ( bSetAbility && pAbility->setInitialAbilitySet( pDef->_abilitySet ) == false )
        {
            SW_LOG_ERROR_ID( "CharacterSpawner.AlreadyStarted", "캐릭터 '%#' 의 몸이 스폰 안에서 이미 시작해 능력 세트를 바꿀 수 없다", pDef->_id.c_str() );
            return false;
        }
        CharacterAppearanceComponent* const pAppearance = body.getComponent<CharacterAppearanceComponent>();
        if ( pDef->_appearance.empty() == false && pAppearance != nullptr )
            pAppearance->setPreset( pDef->_appearance.key(), DeterministicRandom32::deriveSeed( _identity._seed, kAppearanceSalt ) );
        for ( const TagID tag : pDef->_tags.getTags() )
        {
            body.addTag( tag );
        }
        if ( _equipmentState.empty() == false )
        {
            CharacterEquipmentComponent* const pEquipment = body.getComponent<CharacterEquipmentComponent>();
            if ( pEquipment != nullptr )
                ComponentStateCodec::restoreComponent( *pEquipment, vector<uint8>( _equipmentState ) ); // 세이브 복원과 같은 입구라야 늦은 적용(`DeferredStateRestore`)을 탄다
            else
                SW_LOG_WARNING_ID( "CharacterRecord.NoEquipment", "캐릭터 '%#' 의 몸에 장비 컴포넌트가 없어 기록의 장비를 입히지 못했다", pDef->_id.c_str() );
        }
        // 마지막에 붙인다 — 시작은 붙은 차례라 장비 컴포넌트가 열린 뒤에 굴린 장비를 넘긴다.
        CharacterIdentityComponent* const pIdentity = body.addComponent<CharacterIdentityComponent>();
        pIdentity->setTransient( body.isTransient() ); // 파생 몸은 주인이 기록으로 다시 세우므로 스냅샷이 붙인 컴포넌트를 또 싣지 않는다
        pIdentity->initialize( _identity, vector<CharacterEquipmentDef>( _listEquipment ) );
        return true;
    }

    GameObject* CharacterRecord::spawn( GameObjectManager& manager, const float3& position, SpawnLifetime lifetime, const utf8* pName ) const
    {
        const SharedAssetRef<CharacterCatalog> pCatalog = _identity._catalog.load();
        const CharacterDef* const              pDef     = findCharacter( pCatalog, _identity._characterID );
        if ( pDef == nullptr )
            return nullptr;
        GameObject* const     pCharacter = PrefabCache::spawnInScene( manager, pDef->_body.path(), lifetime, pName );
        SceneComponent* const pRoot      = pCharacter != nullptr ? pCharacter->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterSpawner.BodyNotSpawned", "캐릭터 '%#' 의 몸 '%#' 을 세우지 못했다", pDef->_id.c_str(), pDef->_body.path().c_str() );
            if ( pCharacter != nullptr )
                manager.destroyGameObject( pCharacter );
            return nullptr;
        }
        pRoot->setWorldPosition( position );
        if ( applyTo( *pCharacter ) )
            return pCharacter;
        manager.destroyGameObject( pCharacter );
        return nullptr;
    }

    GameObject* CharacterSpawner::spawn( GameObjectManager& manager, const AssetRef<CharacterCatalog>& catalog, const CatalogKey<CharacterDef>& characterID, const float3& position, uint32 seed )
    {
        const optional<CharacterRecord> record = CharacterRecord::tryRoll( catalog, characterID, seed );
        return record.has_value() ? record->spawn( manager, position, SpawnLifetime::Persistent, characterID.c_str() ) : nullptr;
    }
} // namespace sw
