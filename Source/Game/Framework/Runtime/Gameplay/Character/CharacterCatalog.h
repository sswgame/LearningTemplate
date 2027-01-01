/**
 * @file CharacterCatalog.h
 * @brief 캐릭터 카탈로그(`*.characters.xml`)입니다. 캐릭터 하나의 몸 · 모습 · 능력 세트 · 태그 · 크기 범위 · 장비를 한 항목에 적습니다.
 * @details XML 형식:
 * @code
 *     <CharacterCatalog loot="guid:…">
 *       <Character id="town_guard" body="guid:…" appearance="guard" abilitySet="HubResident" tags="Role.Guard">
 *         <Scale min="0.9" max="1.2"/>                     <!-- 고정이면 min = max. 적지 않으면 1 -->
 *         <Equipment slot="Weapon" item="sword_knight"/>   <!-- 고정 -->
 *         <Equipment slot="Head" loot="guard_helmets"/>    <!-- 루트의 전리품 카탈로그에서 가중치로 하나(없음이 나오면 비운다) -->
 *       </Character>
 *     </CharacterCatalog>
 * @endcode
 *          캐릭터를 더할 때 고치는 곳은 항목 하나다. 세우기는 `CharacterSpawner`, 개체마다 굴린 값은 `CharacterIdentityComponent` 가 든다.
 *          다른 데이터(동료 · 길들이기 · 일정)는 캐릭터를 상속하지 않고 `CatalogKey<CharacterDef>` 로 가리킨다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbilitySetDef;
    struct CharacterAppearanceDef;
    struct ItemDef;

    /** @brief 개체의 몸 배율을 고르는 범위입니다(`<Scale min max/>`). 둘이 같으면 고정 크기입니다. */
    REFLECT()
    struct SW_GAME_API CharacterScaleRange
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Max = 10.0 )
        float32 _min{ 1.0f };
        PROPERTY( Required, Min = 0.1, Max = 10.0 )
        float32 _max{ 1.0f };
    };

    /** @brief 장비 칸 하나에 입힐 것입니다(`<Equipment slot item/>` · `<Equipment slot loot/>`). `item` 과 `loot` 중 정확히 하나를 적습니다. */
    REFLECT()
    struct SW_GAME_API CharacterEquipmentDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _slot{};
        PROPERTY( Tooltip = "Item every individual wears in this slot" )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Tooltip = "Loot table of the catalog's loot file that picks this individual's item; rolling nothing leaves the slot empty" )
        CatalogKey<LootTableDef> _loot{};
    };

    /** @brief 캐릭터 하나의 정의입니다(`<Character>`). */
    REFLECT()
    struct SW_GAME_API CharacterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Prefab spawned as this character's body" )
        AssetRef<PrefabAsset> _body{};
        PROPERTY( Tooltip = "Appearance preset the body wears; empty = what the prefab says" )
        CatalogKey<CharacterAppearanceDef> _appearance{};
        PROPERTY( Tooltip = "Ability set granted on begin play; empty = what the prefab says" )
        CatalogKey<AbilitySetDef> _abilitySet{};
        PROPERTY( Name = "tags", Tooltip = "Tags added to the spawned object (faction, role, group)" )
        TagContainer _tags{};
        PROPERTY( Name = "Scale" )
        CharacterScaleRange _scale{};
        PROPERTY( XMLForm = Repeated, Name = "Equipment" )
        vector<CharacterEquipmentDef> _listEquipment{};
    };

    /** @brief `<CharacterCatalog>` 루트의 칸입니다. */
    REFLECT()
    struct SW_GAME_API CharacterCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Loot catalog holding the tables the equipment rows roll" )
        AssetRef<LootCatalog> _loot{};
    };

    /**
     * @class CharacterCatalog
     * @brief `<CharacterCatalog>` 의 캐릭터 목록입니다.
     * @details 몸 프리팹이 정의를 받을 수 있는지(필요한 컴포넌트, 배율을 곱한 내비 반지름)를 읽을 때 본다 — 스폰하고서야 벽에 끼거나 장비가 조용히 빠지지 않게.
     */
    class SW_GAME_API CharacterCatalog : public GameCatalog<CharacterDef, XMLCatalog<CharacterCatalog>>
    {
        friend class XMLCatalog<CharacterCatalog>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `CharacterCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "characters", AssetTypeDesc::PathRule{ {}, {}, ".characters.xml" }, {} );
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kCharacterElement = "Character";

        /** @brief `loot` 를 적은 장비가 굴리는 전리품 카탈로그입니다. 루트가 적지 않았으면 nullptr 입니다. */
        const LootCatalog* findLoot() const { return _pLoot.get(); }
        /** @brief 캐릭터마다 몸 프리팹 경로를 더합니다 — 미리 읽기가 카탈로그와 함께 읽는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        static constexpr const utf8* kXMLRootName = "CharacterCatalog"; ///< 루트 원소(`XMLCatalog`)

        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool loadCharacter( const XMLNode& node, ValidationContext& context );
        /** @brief 장비 줄마다 `item` · `loot` 중 하나만 적었는지, 칸이 겹치지 않는지, 굴릴 표가 있는지 봅니다. */
        [[nodiscard]] bool validateEquipment( const CharacterDef& def, ValidationContext& context ) const;
        /** @brief 몸 프리팹을 씬 밖에 지어, 정의가 쓰는 컴포넌트가 있는지와 가장 큰 개체가 구운 내비메시를 다닐 수 있는지 봅니다. */
        [[nodiscard]] static bool validateBody( const CharacterDef& def, ValidationContext& context );

    private:
        SharedAssetRef<LootCatalog> _pLoot{};
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, CharacterCatalog );
} // namespace sw
