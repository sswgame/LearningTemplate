#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kScaleSalt      = 0x43485343u; ///< "CHSC" — 같은 씨앗을 쓰는 크기 · 장비 · 외형의 수열을 가른다
        constexpr uint32 kEquipmentSalt  = 0x43484551u; ///< "CHEQ" — 칸 이름 해시와 섞어 칸마다 수열을 가른다
        constexpr uint32 kAppearanceSalt = 0x43484150u; ///< "CHAP"
    } // namespace

    optional<CharacterRoll> CharacterRoll::tryMake( const CharacterCatalog& catalog, const CharacterDef& def, uint32 seed )
    {
        CharacterRoll roll;
        roll._identity._characterID = CatalogKey<CharacterDef>{ def._id };
        roll._identity._seed        = seed;
        DeterministicRandom32 scaleRandom{ DeterministicRandom32::deriveSeed( seed, kScaleSalt ) };
        roll._identity._scale = scaleRandom.nextRange( def._scale._min, def._scale._max );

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
            roll._listEquipment.push_back( worn );
        }
        return roll;
    }

    GameObject* CharacterSpawner::spawn( GameObjectManager& manager, const CharacterCatalog& catalog, const CatalogKey<CharacterDef>& characterID, const float3& position, uint32 seed )
    {
        const CharacterDef* const pDef = catalog.find( characterID );
        if ( pDef == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterSpawner.UnknownCharacter", "캐릭터 카탈로그에 '%#' 가 없다", characterID.c_str() );
            return nullptr;
        }
        optional<CharacterRoll> roll = CharacterRoll::tryMake( catalog, *pDef, seed );
        if ( roll.has_value() == false )
            return nullptr;

        GameObject* const     pCharacter = PrefabCache::spawnInScene( manager, pDef->_body.path(), SpawnLifetime::Persistent, pDef->_id.c_str() );
        SceneComponent* const pRoot      = pCharacter != nullptr ? pCharacter->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterSpawner.BodyNotSpawned", "캐릭터 '%#' 의 몸 '%#' 을 세우지 못했다", pDef->_id.c_str(), pDef->_body.path().c_str() );
            if ( pCharacter != nullptr )
                manager.destroyGameObject( pCharacter );
            return nullptr;
        }
        pRoot->setWorldPosition( position );

        // 받을 컴포넌트가 있는지는 카탈로그가 읽을 때 보았다(`CharacterCatalog::validateBody`). 시작 전이라 세트 · 프리셋은 `onBeginPlay` 가 쓴다.
        AbilitySystemComponent* const pAbility    = pCharacter->getComponent<AbilitySystemComponent>();
        const bool                    bSetAbility = pDef->_abilitySet.empty() == false && pAbility != nullptr;
        if ( bSetAbility && pAbility->setInitialAbilitySet( pDef->_abilitySet ) == false )
        {
            SW_LOG_ERROR_ID( "CharacterSpawner.AlreadyStarted", "캐릭터 '%#' 의 몸이 스폰 안에서 이미 시작해 능력 세트를 바꿀 수 없다", pDef->_id.c_str() );
            manager.destroyGameObject( pCharacter );
            return nullptr;
        }
        CharacterAppearanceComponent* const pAppearance = pCharacter->getComponent<CharacterAppearanceComponent>();
        if ( pDef->_appearance.empty() == false && pAppearance != nullptr )
            pAppearance->setPreset( pDef->_appearance.key(), DeterministicRandom32::deriveSeed( seed, kAppearanceSalt ) );
        for ( const TagID tag : pDef->_tags.getTags() )
        {
            pCharacter->addTag( tag );
        }
        // 마지막에 붙인다 — 시작은 붙은 차례라 장비 컴포넌트가 열린 뒤에 굴린 장비를 넘긴다.
        pCharacter->addComponent<CharacterIdentityComponent>()->initialize( roll->_identity, std::move( roll->_listEquipment ) );
        return pCharacter;
    }
} // namespace sw
