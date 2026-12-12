/**
 * @file KartItemCatalog.h
 * @brief 카트 아이템을 정의합니다. 아이템 조각(바나나, 녹색 껍질, 빨간 껍질, 부스터, 방어막, 1등 공격, 공통 `ItemCatalog` 에 붙는다)과, 뒤처질수록 강한 아이템이 나오는 순위별 뽑기 테이블을 다룹니다.
 * @details 뽑기는 기반 `LootCatalog` 를 쓴다. 순위 구간마다 테이블 하나(`<RankTable from="1" to="2"><Entry item="banana" weight="30"/>`)를 등록하고,
 *          상자를 먹은 차의 순위로 테이블을 골라 한 번 굴린다. 난수는 호출하는 쪽의 `GameRandom` 이므로 시드가 같으면 같은 아이템이 나온다.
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

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameRandom;
    struct ItemDef;
    struct ProjectileDef;
    class ValidationContext;
    class XMLNode;

    /** @brief 아이템이 하는 일입니다. XML 에는 열거자 이름 그대로 적습니다(철자 그대로 — `ENUM()` 이름). */
    ENUM()
    enum class KartItemKind : uint8
    {
        Banana = 0, ///< 뒤에 놓는 함정이며 멈춰 있다
        GreenShell, ///< 앞으로 곧게 날아간다
        RedShell,   ///< 바로 앞 순위의 차를 따라간다(없으면 곧게 간다)
        Booster,    ///< 부스트를 건다
        Shield,     ///< 다음 한 번의 피격을 막는다
        LeaderShell ///< 1등을 쫓아가 터진다(파란 껍질). 터질 때 둘레의 차도 맞는다
    };

    /**
     * @brief 카트 아이템의 아이템 조각입니다(`<Item id="banana"><KartItem kind="Banana" projectile="kart_banana"/></Item>`, 공통 `ItemCatalog`). 종류마다 쓰는 값만 읽습니다.
     * @details 날아가거나 놓이는 아이템(바나나 · 껍질 · 1등 공격)의 속력 · 수명 · 반지름 · 유도 · 폭발 반지름은 `projectile` 이 가리키는 탄 정의(`ProjectileCatalog`)다.
     *          조각에는 맞은 뒤의 반응(회전 · 감속 · 방어막 뚫기)과 쓰는 법(종류)만 남는다. 같은 탄을 여러 아이템이 나누고 탄 변형은 탄 항목 `_base` 로 적는다.
     */
    REFLECT()
    struct SW_KIT_API KartItemFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "KartItem";

        PROPERTY( Name = "projectile" )
        CatalogKey<ProjectileDef> _projectileID{}; ///< 날아가거나 놓이는 종류의 탄 정의 id(`ProjectileCatalog`). 탄의 속력 0 은 놓인 채 남고, 수명 0 은 맞을 때까지 남는다
        PROPERTY( Name = "spinSeconds", Min = 0.0, Units = s )
        Duration _spinTime{ Duration::fromSeconds( 1.2 ) }; ///< 맞은 차가 도는 시간이다(조작 불가)
        PROPERTY( Min = 0.0 )
        float32 _hitSpeedScale{ 0.3f }; ///< 맞은 순간의 속도에 곱하는 배율
        PROPERTY( Name = "boostSeconds", Min = 0.0, Units = s )
        Duration _boostTime{ Duration::fromSeconds( 1.5 ) }; ///< Booster 의 부스트 시간
        PROPERTY( Name = "shieldSeconds", Min = 0.0, Units = s )
        Duration _shieldTime{ Duration::fromSeconds( 8 ) }; ///< Shield 가 남는 시간
        PROPERTY( Required )
        KartItemKind _kind{ KartItemKind::Banana };
        PROPERTY()
        bool _bIgnoresShield{ false }; ///< 방어막을 뚫는다

        /** @brief 스키마 칸을 읽고, 날거나 놓이는 종류가 `projectile` 을 적었는지 봅니다. 빠졌으면 오류이고 false 입니다(그 아이템이 카탈로그에서 빠진다). */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );

        /** @brief 탄으로 날거나 놓이는 종류(바나나 · 껍질 · 1등 공격)인지 나타냅니다. 이 종류는 `projectile` 을 적어야 합니다. */
        bool isProjectile() const { return _kind != KartItemKind::Booster && _kind != KartItemKind::Shield; }
    };
} // namespace sw

namespace sw
{
    /** @brief `<KartItemCatalog places="8">` 루트 속성의 스키마입니다. */
    REFLECT()
    struct KartItemsRootDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "places", Min = 0 )
        int32 _referencePlaceCount{ 0 }; ///< 순위 표가 기준으로 삼는 참가 수(0 이면 참가 수에 맞춰 순위를 늘이지 않는다)
    };
} // namespace sw

namespace sw
{
    /** @brief `<RankTable from="2" to="4">` 의 범위입니다(둘 다 적는다). */
    REFLECT()
    struct KartRankRangeDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "from", Required, Min = 1 )
        int32 _fromPlace{ 1 };
        PROPERTY( Name = "to", Required, Min = "_fromPlace" )
        int32 _toPlace{ 1 };
    };
} // namespace sw

namespace sw
{
    /** @brief `<Entry item="green" weight="40"/>` 하나입니다. */
    REFLECT()
    struct KartRankEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "item", Required )
        CatalogKey<ItemDef> _itemID{}; ///< `KartItem` 조각이 붙은 아이템 id(공통 `ItemCatalog`, 다른 파일이라 경기를 열 때 `KartRace::initialize` 가 본다)
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 순위 구간과 뽑기 테이블의 대응입니다. */
    struct KartRankTable
    {
        hashed_string _tableID{};
        int32         _fromPlace{ 1 };
        int32         _toPlace{ 1 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class KartItemCatalog
     * @brief `<KartItemCatalog places="8"><RankTable from="1" to="1"><Entry item="banana" weight="40"/></RankTable></KartItemCatalog>` 를 읽습니다.
     * @details 아이템 자체는 공통 `ItemCatalog` 의 `KartItem` 조각(`KartItemFragment`)이고, 이 카탈로그는 순위별 뽑기 표만 둔다(언리얼 Lyra 아이템 조각 자리).
     *          `places` 를 적으면 테이블은 그 인원 기준이다. 실제 인원이 다르면 순위를 그 인원에 맞춰 늘려서 고른다(4명 경기의 4등은 8명 테이블의 8등).
     *          어느 구간에도 들지 않는 순위는 가장 가까운 구간의 테이블을 쓴다.
     */
    class SW_KIT_API KartItemCatalog : public XMLCatalog<KartItemCatalog>
    {
        friend class XMLCatalog<KartItemCatalog>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<KartItemCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".kartitems.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `KartItemCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "KartItemCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        KartItemCatalog();

        /** @brief 순위 구간의 테이블을 더하고 전리품 표 인덱스를 돌려줍니다. @p listEntry 는 기반 전리품 항목(아이템과 가중치)입니다. 같은 구간을 다시 적으면 오류입니다(`AlreadyExists`). */
        [[nodiscard]] expected<int32> addRankTable( int32 fromPlace, int32 toPlace, const vector<LootEntry>& listEntry );
        /** @brief 테이블이 기준으로 삼는 인원을 정합니다. 0 이면 순위를 늘리지 않습니다. */
        void setReferencePlaceCount( int32 placeCount ) { _referencePlaceCount = placeCount; }

        /** @brief @p racerCount 명 중 @p place 등이 상자에서 받을 아이템 id 를 반환합니다. 테이블이 없거나 비어 있으면 빈 id 입니다. */
        hashed_string rollItem( int32 place, int32 racerCount, GameRandom& random ) const;
        /** @brief @p place 등이 @p itemID 를 받을 확률을 계산합니다(도움말과 밸런스 테스트용). */
        float32 computeItemChance( int32 place, int32 racerCount, const hashed_string& itemID ) const;
        /** @brief 그 순위가 쓰는 테이블을 반환합니다. 없으면 nullptr 입니다. */
        const KartRankTable* findRankTable( int32 place, int32 racerCount ) const;

        const LootCatalog& getLootCatalog() const { return _lootCatalog; }
        /** @brief 표들이 가리키는 아이템 id 입니다(겹침 없이 처음 나온 순서). 경기를 열 때 아이템 카탈로그와 대조한다(`KartRace::initialize`). */
        const vector<hashed_string>& getItemIDs() const { return _listItemID; }

    private:
        static constexpr const utf8* kXMLRootName = "KartItemCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<RankTable from to>` 하나를 읽습니다. 빈 표는 오류이고 표를 더하지 않습니다. 아이템이 있는지는 다른 파일이라 경기를 열 때 본다. */
        [[nodiscard]] bool loadRankTable( const XMLNode& node, ValidationContext& context );

    private:
        LootCatalog           _lootCatalog;
        vector<KartRankTable> _listRankTable;
        vector<hashed_string> _listItemID;
        int32                 _referencePlaceCount;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<KartItemCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, KartItemCatalog );
} // namespace sw
