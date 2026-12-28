/**
 * @file SeaVoyageCatalog.h
 * @brief 항해 키트의 배 · 지점(항구 · 난파선) 정의입니다. `seavoyage.xml` 에서 읽습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 배 한 종류입니다(선체 칸 피해 · 침수, 함포, 선원). */
    REFLECT()
    struct SeaShipDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Min = 0.0, Tooltip = "Water a fully broken hull section takes in per second (0..1 of the section)" )
        float32 _leakRate{ 0.08f };
        PROPERTY( Min = 0.0, Tooltip = "Water one crew member bails per second" )
        float32 _bailRate{ 0.05f };
        PROPERTY( Min = 0.0, Tooltip = "Section damage one crew member repairs per second" )
        float32 _repairRate{ 0.08f };
        PROPERTY( Min = 0.01, Max = 1.0, Tooltip = "Average section water at which the ship sinks" )
        float32 _sinkRatio{ 0.6f };
        PROPERTY( Min = 0 )
        int32 _cannonsPerSide{ 2 };
        PROPERTY( Min = 0.1, Units = s, Tooltip = "Time to reload one broadside with a full gun crew" )
        Duration _reloadTime{ Duration::fromSeconds( 5 ) };
        PROPERTY( Min = 0.0, Tooltip = "Section damage of one ball (1 = the section is broken)" )
        float32 _cannonDamage{ 0.3f };
        PROPERTY( Min = 1.0, Units = m )
        float32 _cannonRange{ 40.0f };
        PROPERTY( Min = 1.0, Units = "m/s" )
        float32 _ballSpeed{ 30.0f };
        PROPERTY( Min = 0 )
        int32 _crewCount{ 4 };
        PROPERTY( Min = 1.0 )
        float32 _crewHealth{ 30.0f };
        PROPERTY( Min = 0.0, Tooltip = "Damage one fighter deals per second in a boarding fight" )
        float32 _crewDamage{ 5.0f };
        PROPERTY( Min = 0.1, Units = m, Tooltip = "Half width of the deck people walk on" )
        float32 _deckHalfWidth{ 0.9f };
        PROPERTY( Min = 0.1, Units = m, Tooltip = "Half length of the deck people walk on" )
        float32 _deckHalfLength{ 2.8f };
        PROPERTY( Min = 0.1, Units = m, Tooltip = "The hull touches the sea floor where the water is shallower than this" )
        float32 _draft{ 1.2f };
        PROPERTY( Min = 0.1, Units = s, Tooltip = "Time in a fight before an enemy of this type stops holding its broadside and closes in to board" )
        Duration _closeInDelay{ Duration::fromSeconds( 60 ) };
    };

    /** @brief 섬 하나 — 물가(수심 0)에서 바깥으로 갈수록 깊어진다. 해안 · 수심 · 좌초 · 닻 · 잠수가 이 값에서 나온다. */
    REFLECT()
    struct SeaIslandDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Radius of the shore line" )
        float32 _radius{ 10.0f };
        PROPERTY( Min = 0.01, Tooltip = "Metres of depth gained per metre away from the shore" )
        float32 _slope{ 0.5f };
    };

    /** @brief 항구에서 골드로 사는 배 강화 하나입니다. 카탈로그에 적은 순서대로 하나씩 산다. */
    REFLECT()
    struct SeaUpgradeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Min = 1, Tooltip = "Gold the harbor asks" )
        int32 _cost{ 1 };
        PROPERTY( Min = 0.0, Tooltip = "Added to the section damage of one cannon ball" )
        float32 _cannonDamage{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Multiplies the water a broken section takes in (1: no change)" )
        float32 _leakScale{ 1.0f };
        PROPERTY( Min = 0, Max = 16, Tooltip = "Crew hired into the ship" )
        int32 _crew{ 0 };
    };

    /** @brief 해도의 한 지점입니다. 보물이 있으면 잠수하는 난파선, 없으면 항구입니다. */
    REFLECT()
    struct SeaSiteDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _z{ 0.0f };
        PROPERTY( Min = 1.0, Units = m, Tooltip = "Radius the ship has to be in; the site is charted from six times as far" )
        float32 _radius{ 12.0f };
        PROPERTY( Min = 0, Tooltip = "Gold in the wreck (0: a port)" )
        int32 _treasure{ 0 };
    };

    /** @brief `<SeaVoyageCatalog>` 루트의 속성입니다. */
    REFLECT()
    struct SeaVoyageCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 보물과 항구 강화 값의 통화
    };

    /**
     * @class SeaVoyageCatalog
     * @brief `<SeaVoyageCatalog currency="Gold"><Ship id=".." name=".."/><Site id=".." name=".." x=".."/></SeaVoyageCatalog>` 를 읽습니다.
     */
    class SW_KIT_API SeaVoyageCatalog : public XMLCatalog<SeaVoyageCatalog>
    {
        friend class XMLCatalog<SeaVoyageCatalog>;

    public:
        static constexpr const utf8* kDataType = "seavoyage"; ///< 데이터 종류 이름(팩 데이터 경로 · 게임 기능 `registerCatalog`)
        /** @brief 이 데이터 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). 파일은 게임 팩 매니페스트의 `<Data type="seavoyage" asset="<guid>"/>` 줄이 선언한다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        SeaVoyageCatalog();

        const SeaShipDef*            findShip( const hashed_string& id ) const { return _ships.find( CatalogKey<SeaShipDef>( id ) ); }
        const vector<SeaSiteDef>&    getSites() const { return _sites.getAll(); }
        const vector<SeaIslandDef>&  getIslands() const { return _islands.getAll(); }
        const vector<SeaUpgradeDef>& getUpgrades() const { return _upgrades.getAll(); }
        /** @brief 보물과 항구 강화 값의 통화입니다(루트 `currency`). */
        const hashed_string& getCurrency() const { return _currency; }

    private:
        static constexpr const utf8* kXMLRootName = "SeaVoyageCatalog"; ///< 루트 요소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<SeaVoyageCatalog> _elementRows{};
        GameCatalog<SeaShipDef>               _ships{ _elementRows.add<&SeaVoyageCatalog::_ships>( "Ship" ) };
        GameCatalog<SeaSiteDef>               _sites{ _elementRows.add<&SeaVoyageCatalog::_sites>( "Site" ) };
        GameCatalog<SeaIslandDef>             _islands{ _elementRows.add<&SeaVoyageCatalog::_islands>( "Island" ) };
        GameCatalog<SeaUpgradeDef>            _upgrades{ _elementRows.add<&SeaVoyageCatalog::_upgrades>( "Upgrade" ) };
        hashed_string                         _currency;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 `SharedAssetCache<SeaVoyageCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, SeaVoyageCatalog );
} // namespace sw
