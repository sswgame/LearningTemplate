/**
 * @file KartItemCatalog.h
 * @brief 카트 아이템을 정의합니다. 아이템 조각(바나나, 녹색 껍질, 빨간 껍질, 부스터, 방어막, 1등 공격, 공통 `ItemCatalog` 에 붙는다)과, 뒤처질수록 강한 아이템이 나오는 순위별 뽑기 테이블을 다룹니다.
 * @details 뽑기는 기반 `LootCatalog` 를 쓴다. 순위 구간마다 테이블 하나(`<RankTable from="1" to="2"><Entry item="banana" weight="30"/>`)를 등록하고,
 *          상자를 먹은 차의 순위로 테이블을 골라 한 번 굴린다. 난수는 호출하는 쪽의 `DeterministicRandom32` 이므로 시드가 같으면 같은 아이템이 나온다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;
    struct ItemDef;
    struct ProjectileDef;
    class ValidationContext;
    class XMLNode;

    /** @brief 아이템이 하는 일입니다. XML 에는 열거자 이름 그대로 적습니다(철자 그대로 — `ENUM()` 이름). 값은 `KartItemTraits` 의 칸 차례(탄, 뒤에 놓기, 앞차 쫓기, 1등 쫓기, 부스트, 방어막)입니다. */
    ENUM( Data = "KartItemTraits" )
    enum class KartItemType : uint8
    {
        Banana      ENUMERATOR( Data = { true, true, false, false, false, false } ) = 0, ///< 뒤에 놓는 함정이며 멈춰 있다
        GreenShell  ENUMERATOR( Data = { true, false, false, false, false, false } ),    ///< 앞으로 곧게 날아간다
        RedShell    ENUMERATOR( Data = { true, false, true, false, false, false } ),     ///< 바로 앞 순위의 차를 따라간다(없으면 곧게 간다)
        Booster     ENUMERATOR( Data = { false, false, false, false, true, false } ),    ///< 부스트를 건다
        Shield      ENUMERATOR( Data = { false, false, false, false, false, true } ),    ///< 다음 한 번의 피격을 막는다
        LeaderShell ENUMERATOR( Data = { true, false, false, true, false, false } ),     ///< 1등을 쫓아가 터진다(파란 껍질). 터질 때 둘레의 차도 맞는다
        Count,
    };

    /** @brief 아이템 종류 하나의 성질입니다. 쓰기 · 막기 · 맞음 · AI 의 판단이 모두 이 줄을 읽고, 종류를 직접 견주지 않습니다. */
    struct SW_KIT_API KartItemTraits
    {
        bool _bProjectile;   ///< 탄으로 날거나 놓인다. `projectile` 을 적어야 한다
        bool _bDropsBehind;  ///< 탄을 뒤에 놓는다(아니면 앞으로 날린다)
        bool _bChasesAhead;  ///< 쏠 때 앞쪽 원뿔의 차를 골라 따라간다
        bool _bChasesLeader; ///< 늘 지금의 1등을 쫓고, 그 차만 맞으며 맞으면 터진다. 뒤에 들고 막지 못한다
        bool _bBoosts;       ///< 쓰면 부스트를 건다
        bool _bShields;      ///< 쓰면 방어막을 두른다

        static const KartItemTraits& get( KartItemType type );
    };

    /**
     * @brief 카트 아이템의 아이템 조각입니다(`<Item id="banana"><KartItem type="Banana" projectile="kart_banana"/></Item>`, 공통 `ItemCatalog`). 종류마다 쓰는 값만 읽습니다.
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
        PROPERTY( Name = "spin", Min = 0.0, Units = s )
        Duration _spinTime{ Duration::fromSeconds( 1.2 ) }; ///< 맞은 차가 도는 시간이다(조작 불가)
        PROPERTY( Name = "boost", Min = 0.0, Units = s )
        Duration _boostTime{ Duration::fromSeconds( 1.5 ) }; ///< Booster 의 부스트 시간
        PROPERTY( Name = "shield", Min = 0.0, Units = s )
        Duration _shieldTime{ Duration::fromSeconds( 8 ) }; ///< Shield 가 남는 시간
        PROPERTY( Required )
        KartItemType _type{ KartItemType::Banana };
        PROPERTY()
        bool _bIgnoresShield{ false }; ///< 방어막을 뚫는다
        PROPERTY( Min = 0.0 )
        float32 _hitSpeedScale{ 0.3f }; ///< 맞은 순간의 속도에 곱하는 배율

        /** @brief 스키마 칸을 읽고, 날거나 놓이는 종류가 `projectile` 을 적었는지 봅니다. 빠졌으면 오류이고 false 입니다(그 아이템이 카탈로그에서 빠진다). */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );

        /** @brief 탄으로 날거나 놓이는 종류(바나나 · 껍질 · 1등 공격)인지 나타냅니다. 이 종류는 `projectile` 을 적어야 합니다. */
        bool isProjectile() const { return KartItemTraits::get( _type )._bProjectile; }
    };

    /** @brief `<KartItemCatalog places="8">` 루트 속성의 스키마입니다. */
    REFLECT()
    struct KartItemsRootDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "places", Min = 0 )
        int32 _referencePlaceCount{ 0 }; ///< 순위 표가 기준으로 삼는 참가 수(0 이면 참가 수에 맞춰 순위를 늘이지 않는다)
    };

    /** @brief `<RankTable from="2" to="4">` 의 범위와 뽑기 줄입니다(범위는 둘 다 적는다). */
    REFLECT()
    struct KartRankRangeDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "from", Required, Min = 1 )
        int32 _fromPlace{ 1 };
        PROPERTY( Name = "to", Required, Min = "_fromPlace" )
        int32 _toPlace{ 1 };
        PROPERTY( XMLForm = Repeated, Name = "Entry" )
        vector<WeightedItemParams> _listEntry{};
    };

    /** @brief 순위 구간과 뽑기 테이블의 대응입니다. */
    struct KartRankTable
    {
        hashed_string _tableID{};
        int32         _fromPlace{ 1 };
        int32         _toPlace{ 1 };
    };

    /**
     * @class KartItemCatalog
     * @brief `<KartItemCatalog places="8"><RankTable from="1" to="1"><Entry item="banana" weight="40"/></RankTable></KartItemCatalog>` 를 읽습니다.
     * @details 아이템 자체는 공통 `ItemCatalog` 의 `KartItem` 조각(`KartItemFragment`)이고, 이 카탈로그는 순위별 뽑기 표만 둔다(언리얼 Lyra 아이템 조각 자리).
     *          `places` 를 적으면 테이블은 그 인원 기준이다. 실제 인원이 다르면 순위를 그 인원에 맞춰 늘려서 고른다(4명 경기의 4등은 8명 테이블의 8등).
     *          어느 구간에도 들지 않는 순위는 가장 가까운 구간의 테이블을 쓴다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API KartItemCatalog : public XMLCatalog<KartItemCatalog>
    {
        friend class XMLCatalog<KartItemCatalog>;

    public:
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kRankTableElement = "RankTable";

        REFLECT_BODY( DevReflect );
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<KartItemCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".kartitems.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `KartItemCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "KartItemCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        KartItemCatalog();

        /** @brief @p racerCount 명 중 @p place 등이 상자에서 받을 아이템 id 를 반환합니다. 테이블이 없거나 비어 있으면 빈 id 입니다. */
        hashed_string rollItem( int32 place, int32 racerCount, DeterministicRandom32& random ) const;
        /** @brief @p place 등이 @p itemID 를 받을 확률을 계산합니다(도움말과 밸런스 테스트용). */
        float32 computeItemChance( int32 place, int32 racerCount, const hashed_string& itemID ) const;
        /** @brief 순위 구간 표입니다(읽은 순서 = 문서 순서). 아이템 표 편집기가 구간마다 줄의 확률을 보인다. */
        const vector<KartRankTable>& getRankTables() const { return _listRankTable; }
        /** @brief 구간 @p rank 의 표를 한 번 굴릴 때 @p itemID 가 나올 확률입니다(`computeItemChance` 가 순위로 구간을 고른 뒤 부르는 값). */
        float32 computeTableChance( const KartRankTable& rank, const hashed_string& itemID ) const;

        /** @brief 표들이 가리키는 아이템 id 입니다(겹침 없이 처음 나온 순서). 경기를 열 때 아이템 카탈로그와 대조한다(`KartRace::initialize`). */
        const vector<hashed_string>& getItemIDs() const { return _listItemID; }

    private:
        /** @brief 순위 구간의 테이블을 더하고 전리품 표 인덱스를 돌려줍니다. @p listEntry 는 기반 전리품 항목(아이템과 가중치)입니다. 같은 구간을 다시 적으면 오류입니다(`AlreadyExists`). */
        [[nodiscard]] FUNCTION( TestCallable )
        expected<int32> addRankTable( int32 fromPlace, int32 toPlace, const vector<LootEntry>& listEntry );
        /** @brief 그 순위가 쓰는 테이블을 반환합니다. 없으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        const KartRankTable* findRankTable( int32 place, int32 racerCount ) const;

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

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<KartItemCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, KartItemCatalog );
} // namespace sw
