/**
 * @file ExtractionRaidCatalog.h
 * @brief 출격 · 탈출 판(`*.extractionraid.xml`)의 데이터입니다 — 규칙 수치(장비 칸 · 거점 가게 포함), 탄(관통 등급 · 출혈), 방어구 · 총 등급, 치료, 보급, 기지 · 탈출구 · 벽 · 상자 · 봇의 자리.
 * @details 아이템의 이름 · 겹침 수 · 값은 디렉터가 씬 참조로 받는 `ItemCatalog` 에 있다. `<Ammo>` · `<Armor>` · `<Weapon>` · `<Heal>` 의 id 와 `<Supply>` · `<Crate>` · `<Bot loot>` 의 아이템은 그 카탈로그의 id 이고,
 *          다른 파일이라 판을 열 때 `validateItems` 가 본다. 봇이 쏘는 탄(`<Bot ammo>`)은 같은 파일의 `<Ammo>` 다(참조 표 `data_catalog_references.xml`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ItemCatalog;
    struct ExtractionRaidCounter;
    struct ItemDef;

    /** @brief 규칙 수치(`<Rules>`)입니다. 값은 데이터에만 있다(없는 파일은 읽기 실패). */
    REFLECT()
    struct ExtractionRaidRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0, Units = s )
        Duration _raidTime{ Duration::fromSeconds( 180 ) }; ///< 기지를 나선 뒤 탈출까지 주어진 시간
        PROPERTY( Min = 1.0 )
        float32 _playerHealth{ 100.0f };
        PROPERTY( Min = 0.1 )
        float32 _playerSpeed{ 5.0f };
        PROPERTY( Min = 1, Max = 64 )
        int32 _bagSlots{ 8 };
        PROPERTY( Min = 1, Max = 256 )
        int32 _stashSlots{ 24 };
        PROPERTY( DefaultName )
        hashed_string _armorSlot{ "Body" }; ///< 방어구 장비 칸의 이름이자 그 칸이 받는 종류(`ItemDef::_equipSlot`). `<Armor>` 는 이 칸에 낀 동안만 판정에 든다
        PROPERTY()
        hashed_string _weaponSlot{}; ///< 총 장비 칸의 이름이자 종류. 비면 총 칸이 없고 `fireRange` · `fireInterval` 의 총 하나로 쏜다
        PROPERTY()
        hashed_string _shop{}; ///< 거점 창구가 쓰는 가게 id(`*.shops.xml`). 씬이 가게를 주는 판에만 적는다
        PROPERTY( Min = 0.1 )
        float32 _visionRange{ 16.0f };
        PROPERTY( Min = 1.0, Max = 180.0 )
        Radians _visionHalfAngle{ Radians::fromDegrees( 55.0f ) };
        PROPERTY( Min = 0.0 )
        float32 _visionNearRadius{ 2.5f }; ///< 이 안은 등 뒤여도 기척으로 안다
        PROPERTY( Min = 0.1 )
        float32 _fireRange{ 14.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _fireInterval{ Duration::fromMilliseconds( 400 ) };
        PROPERTY( Min = 0.1 )
        float32 _interactRange{ 1.5f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _extractTime{ Duration::fromSeconds( 3 ) }; ///< 탈출구 안에서 버텨야 하는 시간
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _bluntScale{ 0.35f }; ///< 한 등급 모자란 탄이 방어구 너머로 넘기는 둔상의 비율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _tierFalloff{ 0.5f }; ///< 모자란 등급이 하나 늘 때마다 둔상에 곱하는 비율
        PROPERTY( Min = 0.0 )
        float32 _bleedDamage{ 2.0f }; ///< 출혈 한 겹이 틱마다 깎는 체력(방어구를 거치지 않는다)
        PROPERTY( Min = 0.05, Units = s )
        Duration _bleedInterval{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 1 )
        int32 _maxBleedCount{ 3 };

        /** @brief 장비 칸 구성(`Equipment` 의 slotLayout)입니다 — 방어구 칸과, 있으면 총 칸. */
        string makeGearLayout() const;
    };

    /** @brief 한 발이 맞은 결과입니다. */
    struct ExtractionRaidHit
    {
        float32 _damage{ 0.0f };
        bool    _bBlocked{ false }; ///< 방어구가 막았다. 둔상만 들어가고 출혈은 없다
    };

    /** @brief 탄 한 종류입니다. id 는 아이템 id 다. */
    REFLECT()
    struct ExtractionRaidAmmoDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _id{}; ///< 아이템 id 다. 키 칸이라 쿠커가 그 아이템을 팩에 담는다
        PROPERTY( Min = 0.0 )
        float32 _damage{ 20.0f };
        PROPERTY( Min = 0, Max = 6 )
        int32 _penetration{ 0 }; ///< 관통 등급. 방어구 등급 이상이면 뚫는다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _bleedChance{ 0.0f }; ///< 뚫은 한 발이 출혈 한 겹을 더할 확률

        /**
         * @brief 등급 @p armorTier 방어구(0 은 맨몸)를 입은 몸에 맞은 결과입니다.
         * @details 관통 등급이 방어구 등급 이상이면 피해를 다 준다. 모자라면 막혀 둔상만 넘어가고, 한 등급 더 모자랄 때마다 `tierFalloff` 를 곱한다(타르코프류의 관통 등급 대 방어 등급).
         */
        ExtractionRaidHit computeHit( const ExtractionRaidRules& rules, int32 armorTier ) const
        {
            if ( _penetration >= armorTier )
                return ExtractionRaidHit{ _damage, false };
            float32 scale = rules._bluntScale;
            for ( int32 tier = _penetration + 1; tier < armorTier; ++tier )
            {
                scale *= rules._tierFalloff;
            }
            return ExtractionRaidHit{ _damage * scale, true };
        }
    };

    /** @brief 방어구 한 종류입니다. id 는 아이템 id 다. 장비 칸(`ExtractionRaidRules::_armorSlot`)에 낀 동안만 그 등급으로 막고, 가방에 든 것은 짐이다(타르코프류의 방어구 칸). */
    REFLECT()
    struct ExtractionRaidArmorDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _id{};
        PROPERTY( Min = 1, Max = 6 )
        int32 _tier{ 1 };
    };

    /** @brief 총 한 종류입니다. id 는 아이템 id 다. 총 칸(`ExtractionRaidRules::_weaponSlot`)에 낀 동안 `<Rules>` 의 사거리 · 연사 간격 대신 이 값으로 쏜다. */
    REFLECT()
    struct ExtractionRaidWeaponDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _id{};
        PROPERTY( Min = 1, Max = 6 )
        int32 _tier{ 1 }; ///< 낀 것보다 높으면 장비 명령이 바꿔 낀다
        PROPERTY( Min = 0.1 )
        float32 _fireRange{ 14.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _fireInterval{ Duration::fromMilliseconds( 400 ) };
    };

    /** @brief 치료 아이템 한 종류입니다. id 는 아이템 id 다. */
    REFLECT()
    struct ExtractionRaidHealDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _id{};
        PROPERTY( Min = 0.0 )
        float32 _amount{ 0.0f }; ///< 쓰면 차는 체력
        PROPERTY()
        bool _bStopsBleed{ false };
    };

    /** @brief 기지가 판마다 채워 주는 보급 한 줄입니다. 보관함에 이 수보다 적으면 그만큼 채운다(다 잃은 플레이어도 다시 나설 수 있게). */
    REFLECT()
    struct ExtractionRaidSupplyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };

    /** @brief 기지(안전 구역)입니다. 플레이어가 여기서 시작하고, 보관함은 이 안에서만 열리며, 봇은 안의 플레이어를 보지 못한다. 나서면 출격이다. */
    REFLECT()
    struct ExtractionRaidBaseDef
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0.5 )
        float32 _radius{ 5.0f };
    };

    /** @brief 탈출구 하나입니다. 안에서 `extractTime` 을 버티면 탈출한다. */
    REFLECT()
    struct ExtractionRaidExitDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0.5 )
        float32 _radius{ 2.0f };
    };

    /** @brief 벽 · 엄폐물 하나입니다(축에 나란한 직사각형, 자리는 가운데). 시야와 탄, 플레이어의 걸음을 막는다. */
    REFLECT()
    struct SW_KIT_API ExtractionRaidWallDef
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0.1 )
        float32 _sizeX{ 1.0f };
        PROPERTY( Min = 0.1 )
        float32 _sizeZ{ 1.0f };

        /** @brief 선분 @p from → @p to 가 이 벽을 지나면 true 입니다. 가장자리에 닿아도 지난 것이고, 길이가 없는 선분은 그 점이 벽 안인지입니다. */
        bool isCrossedBy( const float2& from, const float2& to ) const;
        /** @brief 네 모서리에서 @p margin 만큼 밖으로 나간 점을 @p inoutCorners 에 더합니다(벽을 돌아가는 길의 마디). */
        void appendCorners( float32 margin, vector<float2>& inoutCorners ) const;
    };

    /** @brief 뒤질 수 있는 상자 하나입니다. */
    REFLECT()
    struct ExtractionRaidCrateDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
    };

    /** @brief 봇 하나입니다(정의와 자리를 한 줄에 둔다). 시야 원뿔 안의 플레이어를 보면 쫓아와 쏜다. */
    REFLECT()
    struct ExtractionRaidBotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _ammo{}; ///< 쏘는 탄(`<Ammo>` id — 아이템 id 다)
        PROPERTY()
        CatalogKey<ItemDef> _loot{}; ///< 쓰러지면 남기는 아이템(비면 없다)
        PROPERTY( Min = 1 )
        int32 _lootCount{ 1 };
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY()
        float32 _facingX{ 0.0f }; ///< 서서 바라보는 방향(길이는 보지 않는다)
        PROPERTY()
        float32 _facingZ{ -1.0f };
        PROPERTY( Min = 1.0 )
        float32 _health{ 60.0f };
        PROPERTY( Min = 0, Max = 6 )
        int32 _armorTier{ 0 };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 3.0f };
        PROPERTY( Min = 0.1 )
        float32 _sightRange{ 12.0f };
        PROPERTY( Min = 1.0, Max = 180.0 )
        Radians _sightHalfAngle{ Radians::fromDegrees( 60.0f ) };
        PROPERTY( Min = 0.0 )
        float32 _hearRadius{ 2.0f }; ///< 이 안은 등 뒤여도 알아챈다
        PROPERTY( Min = 0.1 )
        float32 _fireRange{ 10.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _fireInterval{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _accuracy{ 0.6f }; ///< 한 발이 맞을 확률
    };

    /**
     * @class ExtractionRaidCatalog
     * @brief `<ExtractionRaidCatalog><Rules raidTime="180" …/><Base x="0" z="0" radius="5"/><Ammo id="round_soft" damage="22" penetration="1" bleedChance="0.3"/>
     *        <Armor id="vest_plate" tier="2"/><Weapon id="rail_carbine" tier="1" fireRange="14" fireInterval="0.3"/><Heal id="field_wrap" amount="15" stopsBleed="true"/><Supply item="round_soft" count="12"/><Exit id="north" x="0" z="20"/>
     *        <Wall x="3" z="12" sizeX="1" sizeZ="6"/><Crate id="locker" item="copper_coil" count="2" x="6" z="9"/><Bot id="guard" ammo="round_soft" x="4" z="14" armorTier="1"/></ExtractionRaidCatalog>` 를 읽습니다.
     * @details `<Rules>` · `<Base>` 는 꼭 한 번, `<Ammo>` · `<Exit>` 는 하나 이상 있어야 한다(쏠 탄이 없거나 나갈 곳이 없는 판은 끝나지 않는다).
     *          기지 · 탈출구 · 상자 · 봇의 자리가 `<Wall>` 안이면 읽기 오류다(닿을 수도 볼 수도 없다).
     *          `<Armor>` 의 아이템은 `<Rules armorSlot>` 칸에, `<Weapon>` 의 아이템은 `<Rules weaponSlot>` 칸에 낄 수 있어야 한다(아이템의 `slot` 이 그 칸의 종류). 아이템이 다른 파일이라 `validateItems` 가 본다.
     */
    class SW_KIT_API ExtractionRaidCatalog : public XMLCatalog<ExtractionRaidCatalog>
    {
        friend class XMLCatalog<ExtractionRaidCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.extractionraid.xml` 을 미니게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        static constexpr const utf8* kDataType = "extractionraid";
        /** @brief 이 에셋 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). 파일은 게임 팩 매니페스트의 `<Data type="extractionraid">` 줄이 선언한다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        ExtractionRaidCatalog();

        const ExtractionRaidRules&             getRules() const { return _rules; }
        const ExtractionRaidBaseDef&           getBase() const { return _base; }
        const vector<ExtractionRaidSupplyDef>& getSupplies() const { return _supplies; }
        const vector<ExtractionRaidExitDef>&   getExits() const { return _exitCatalog.getAll(); }
        const vector<ExtractionRaidWallDef>&   getWallDefs() const { return _walls; }
        const vector<ExtractionRaidCrateDef>&  getCrateDefs() const { return _crateCatalog.getAll(); }
        const vector<ExtractionRaidBotDef>&    getBots() const { return _botCatalog.getAll(); }
        const ExtractionRaidAmmoDef*           findAmmo( const hashed_string& itemID ) const { return _ammoCatalog.find( CatalogKey<ItemDef>{ itemID } ); }
        const ExtractionRaidArmorDef*          findArmor( const hashed_string& itemID ) const { return _armorCatalog.find( CatalogKey<ItemDef>{ itemID } ); }
        const ExtractionRaidWeaponDef*         findWeapon( const hashed_string& itemID ) const { return _weaponCatalog.find( CatalogKey<ItemDef>{ itemID } ); }
        const ExtractionRaidHealDef*           findHeal( const hashed_string& itemID ) const { return _healCatalog.find( CatalogKey<ItemDef>{ itemID } ); }
        /** @brief 선분 @p from → @p to 사이에 벽이 있으면 true 입니다. 시야 · 탄 · 걸음이 함께 쓰는 하나뿐인 가림 판정입니다. */
        bool isBlocked( const float2& from, const float2& to ) const;
        /** @brief 탄 · 방어구 · 총 · 치료 · 보급 · 상자 · 봇 전리품이 가리키는 아이템이 @p items 에 있는지, 방어구 · 총을 장비 칸에 낄 수 있는지 봅니다. 어긋난 것마다 오류 로그를 남기고 false 입니다(판을 열지 않는다). */
        [[nodiscard]] bool validateItems( const ItemCatalog& items ) const;
        /** @brief 창구 데이터 @p counter 가 이 판에서 되는 것인지 봅니다(가게 id, 재고 · 잠금이 없는 진열, 바로 만들 수 있는 제작법, 셀 수 있는 의뢰 목표와 줄 수 있는 보상). 어긋난 것마다 오류 로그를 남기고 false 입니다. */
        [[nodiscard]] bool validateCounter( const ExtractionRaidCounter& counter, const ItemCatalog& items ) const;

    private:
        static constexpr const utf8* kXMLRootName = "ExtractionRaidCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief 원소 @p pElement '@p pID' 의 자리 (@p x, @p z)가 벽 밖이면 true 입니다. 벽 안이면 오류를 더하고 false 입니다. */
        bool validateOutsideWall( ValidationContext& context, const utf8* pElement, const utf8* pID, float32 x, float32 z ) const;

    private:
        XMLCatalogFieldList<ExtractionRaidCatalog> _elementRows{};
        ExtractionRaidRules                        _rules{ _elementRows.addRequired<&ExtractionRaidCatalog::_rules>( "Rules" ) };
        ExtractionRaidBaseDef                      _base{ _elementRows.addRequired<&ExtractionRaidCatalog::_base>( "Base" ) };
        GameCatalog<ExtractionRaidAmmoDef>         _ammoCatalog{ _elementRows.add<&ExtractionRaidCatalog::_ammoCatalog>( "Ammo" ) };
        GameCatalog<ExtractionRaidArmorDef>        _armorCatalog{ _elementRows.add<&ExtractionRaidCatalog::_armorCatalog>( "Armor" ) };
        GameCatalog<ExtractionRaidWeaponDef>       _weaponCatalog{ _elementRows.add<&ExtractionRaidCatalog::_weaponCatalog>( "Weapon" ) };
        GameCatalog<ExtractionRaidHealDef>         _healCatalog{ _elementRows.add<&ExtractionRaidCatalog::_healCatalog>( "Heal" ) };
        vector<ExtractionRaidSupplyDef>            _supplies{ _elementRows.add<&ExtractionRaidCatalog::_supplies>( "Supply" ) };
        GameCatalog<ExtractionRaidExitDef>         _exitCatalog{ _elementRows.add<&ExtractionRaidCatalog::_exitCatalog>( "Exit" ) };
        vector<ExtractionRaidWallDef>              _walls{ _elementRows.add<&ExtractionRaidCatalog::_walls>( "Wall" ) };
        GameCatalog<ExtractionRaidCrateDef>        _crateCatalog{ _elementRows.add<&ExtractionRaidCatalog::_crateCatalog>( "Crate" ) };
        GameCatalog<ExtractionRaidBotDef>          _botCatalog{ _elementRows.add<&ExtractionRaidCatalog::_botCatalog>( "Bot" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 `SharedAssetCache<ExtractionRaidCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, ExtractionRaidCatalog );
} // namespace sw
