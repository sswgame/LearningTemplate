/**
 * @file PartyItemSpawner.h
 * @brief 파티 미니 게임에 나오는 아이템의 정의(카탈로그)입니다. 나오는 아이템 · 가중치와 간격 · 수명 · 높이 · 동시 상한만 둡니다. 놓인 아이템은 진행(`PartyItemSpawnProgress`)이 갖습니다.
 * @details 아이템이 무엇을 하는지는 모른다. 아이템은 공통 `ItemCatalog` 에 있고, 효과 이름은 `PartyItem` 조각(`PartyItemFragment::_effect`), 수치는 아이템의 `<Stats>` 다.
 *          미니 게임이 읽는다(트램펄린 아레나는 `SuperBounce`, `Heavy`, `Shield` 를 쓴다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Reference/CatalogKey.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct ItemDef;

    /**
     * @brief 파티 아이템의 아이템 조각입니다(`<Item id="anvil"><Stats duration="8" knockbackTaken="0.5"/><PartyItem effect="Heavy"/></Item>`, 공통 `ItemCatalog`).
     * @details 효과의 수치는 아이템의 `<Stats>`(`ItemDef::_stats`)다. 언리얼 Lyra 아이템 조각 자리다.
     */
    REFLECT()
    struct SW_KIT_API PartyItemFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "PartyItem";

        PROPERTY( Required )
        hashed_string _effect{}; ///< 미니 게임이 읽는 효과 이름이다
    };

    /** @brief `<Spawn item="spring" weight="3"/>` 하나입니다. 읽으면 스폰 표 항목이 된다. 아이템은 `PartyItem` 조각이 붙은 공통 아이템이다(다른 파일이라 무대를 열 때 본다). */
    REFLECT()
    struct PartyItemSpawnEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "item", Required )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 아이템이 나오는 규칙(루트 속성)입니다. 간격 · 상한은 카탈로그의 스폰 표(`SpawnTable` 간격 방식)에 옮긴다. 놓을 원판(가운데 · 반지름)은 무대가 정한다. */
    REFLECT()
    struct PartyItemSpawnRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s )
        Duration _minInterval{ Duration::fromSeconds( 4 ) };
        PROPERTY( Min = "_minInterval", Units = s )
        Duration _maxInterval{ Duration::fromSeconds( 8 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _lifetime{ Duration::fromSeconds( 10 ) }; ///< 0 이면 주울 때까지 남는다
        PROPERTY( Min = 0.0 )
        float32 _height{ 1.5f }; ///< 아이템이 놓이는 높이
        PROPERTY( Min = 1 )
        int32 _maxActive{ 2 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PartyItemSpawner
     * @brief `<PartyItems minInterval="4" maxInterval="8" lifetime="10" height="1.5" maxActive="2"><Spawn item="spring" weight="3"/><Spawn item="anvil" weight="2"/></PartyItems>` 를 읽습니다.
     * @details 아이템의 효과 · 수치는 공통 `ItemCatalog` 의 `PartyItem` 조각과 `<Stats>` 다. 한 아이템을 두 번 적으면 오류이고 뒤의 줄을 넣지 않는다.
     *          공유 캐시의 한 벌을 여러 진행이 빌려 읽는다(진행의 감독이 이 표를 가리킨다).
     */
    class SW_KIT_API PartyItemSpawner : public XMLCatalog<PartyItemSpawner>
    {
        friend class XMLCatalog<PartyItemSpawner>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<PartyItemSpawner>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".partyitems.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PartyItemSpawner.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "PartyItemSpawner", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        PartyItemSpawner();

        /** @brief @p itemID 가 나오는 아이템이면 true 입니다. */
        bool                         hasItem( const hashed_string& itemID ) const { return _table.findEntry( itemID ) != nullptr; }
        const vector<SpawnEntryDef>& getEntries() const { return _table.getEntries(); }
        /** @brief 간격 방식 스폰 표입니다. 진행의 감독이 빌려 읽는다. */
        const SpawnTable&          getTable() const { return _table; }
        const PartyItemSpawnRules& getSettings() const { return _settings; }

    private:
        static constexpr const utf8* kXMLRootName = "PartyItems"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadSpawn( const XMLNode& node, ValidationContext& context );
        /** @brief 규칙을 두고 간격 · 상한을 스폰 표에 옮깁니다. */
        void applySettings( const PartyItemSpawnRules& settings );

    private:
        SpawnTable          _table;
        PartyItemSpawnRules _settings;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<PartyItemSpawner>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, PartyItemSpawner );
} // namespace sw
