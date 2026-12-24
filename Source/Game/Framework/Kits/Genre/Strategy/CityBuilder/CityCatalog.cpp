#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CityCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    CityCatalog::CityCatalog()
        : _terrainCatalog{}
        , _serviceCatalog{}
        , _buildingCatalog{}
        , _goodCatalog{}
        , _tradeCatalog{}
        , _zoneCatalog{}
        , _utilityCatalog{}
        , _disasterCatalog{}
        , _listHouseLevel{}
        , _roadCost{ CityCatalogRootDef{}._roadCost }
        , _rules{}
    {
    }

    const CityBuildingDef* CityCatalog::findHouseBuilding() const
    {
        return _buildingCatalog.findIf( []( const CityBuildingDef& def )
        { return def._kind == CityBuildingKind::House; } );
    }

    const CityHouseLevelDef* CityCatalog::findHouseLevel( int32 level ) const
    {
        return VectorUtil::findAt( _listHouseLevel, level );
    }

    XMLElementReadResult CityCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류이며 파일째 실패다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<CityCatalogRootDef>( context );
        if ( bRootDefRead )
            _roadCost = rootDef._roadCost;
        _listHouseLevel.clear();
        using Element                          = XMLCatalogElement<CityCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CityCatalog::_terrainCatalog>( "Terrain" ).uncounted(),
            Element::of<&CityCatalog::_serviceCatalog>( "Service" ).uncounted(),
            Element::of<&CityCatalog::_goodCatalog>( "Good" ).uncounted(),
            Element::of<&CityCatalog::loadTrade>( "Trade" ).uncounted(),
            Element::of<&CityCatalog::_utilityCatalog>( "Utility" ).uncounted(),
            Element::of<&CityCatalog::loadDisaster>( "Disaster" ).uncounted(),
            Element::of<&CityCatalog::loadBuilding>( "Building" ),
            Element::of<&CityCatalog::loadZone>( "Zone" ).uncounted(),
            Element::of<&CityCatalog::loadHouseLevel>( "HouseLevel" ).uncounted(),
            Element::of<&CityCatalog::_rules>( "Rules" ).uncounted().required(), // 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement ); // 건물 · 집 단계가 땅 · 서비스의 행을 찾는다

        // 땅이 없으면 칸이 무엇인지 모른다 — 기본 땅을 지어내지 않고 로드 실패로 본다(첫 행이 새 도시의 땅이다).
        const size_t terrainCount = _terrainCatalog.getCount();
        if ( terrainCount == 0 || terrainCount > kMaxTerrainCount )
        {
            context.addError( "CityCatalog.TerrainCount", "%# <Terrain> entries - a city needs 1..%# (the first one is the ground of a new city)", terrainCount, kMaxTerrainCount );
            return XMLElementReadResult::makeFailed();
        }
        // 집 단계가 없으면 집이 자랄 곳이 없다 — 기본 단계를 지어내지 않고 로드 실패로 본다.
        if ( _listHouseLevel.empty() )
        {
            context.addError( "CityCatalog.NoHouseLevelEntriesHouses", "no <HouseLevel> entries - houses have no level to live at" );
            return XMLElementReadResult::makeFailed();
        }
        if ( findHouseBuilding() == nullptr )
            context.addError( "CityCatalog.NoBuildingKindHouse", "no building has kind=\"House\" - nobody can live in this city" );
        // 틀린 행 하나(빠진 필수 색 · 모르는 땅)는 파일째 실패다 — 그 행만 빼고 열면 건물 하나가 조용히 사라진 도시가 선다. 까닭은 행 읽기가 이미 남겼다.
        return result;
    }

    bool CityCatalog::loadTrade( const XMLNode& node, ValidationContext& context )
    {
        auto [trade, bValid] = XMLFields::readProperties<CityTradeDef>( node, context );
        if ( bValid && _goodCatalog.find( trade._good ) == nullptr )
        {
            context.addError( "CityCatalog.TradeNeedsUnknownGood", "trade '%#' needs an unknown good '%#'", trade._id.c_str(), trade._good.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( trade, context, _tradeCatalog );
    }

    bool CityCatalog::loadZone( const XMLNode& node, ValidationContext& context )
    {
        auto [zone, bValid] = XMLFields::readProperties<CityZoneDef>( node, context );
        if ( bValid && _buildingCatalog.find( zone._building ) == nullptr )
        {
            context.addError( "CityCatalog.ZoneNeedsUnknownBuilding", "zone '%#' grows an unknown building '%#'", zone._id.c_str(), zone._building.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( zone, context, _zoneCatalog );
    }

    bool CityCatalog::loadDisaster( const XMLNode& node, ValidationContext& context )
    {
        auto [disaster, bValid] = XMLFields::readProperties<CityDisasterDef>( node, context );
        if ( bValid && disaster._preventedBy.empty() == false )
        {
            const optional<int32> service = _serviceCatalog.findIndex( disaster._preventedBy );
            if ( service.has_value() == false )
            {
                context.addError( "CityCatalog.DisasterNeedsUnknownService", "disaster '%#' is prevented by an unknown service '%#'", disaster._id.c_str(), disaster._preventedBy.c_str() );
                bValid = false;
            }
            disaster._preventedServiceIndex = service.value_or( constant::invalid_index::kInt32 );
        }
        return bValid && GameDataXML::addUnique( disaster, context, _disasterCatalog );
    }

    bool CityCatalog::loadBuilding( const XMLNode& node, ValidationContext& context )
    {
        auto [building, bValid] = XMLFields::readProperties<CityBuildingDef>( node, context );
        // 땅 조건 · 서비스는 적었을 때만 있다. 없는 행의 이름은 오류다.
        if ( building._requiredTerrain.empty() == false )
        {
            const optional<int32> terrain = _terrainCatalog.findIndex( building._requiredTerrain );
            if ( terrain.has_value() == false )
            {
                context.addError( "CityCatalog.BuildingNeedsUnknownTerrain", "building '%#' needs an unknown terrain '%#'", building._id.c_str(), building._requiredTerrain.c_str() );
                bValid = false;
            }
            building._terrainIndex = terrain.value_or( constant::invalid_index::kInt32 );
        }
        if ( building._service.empty() == false )
        {
            const optional<int32> service = _serviceCatalog.findIndex( building._service );
            if ( service.has_value() == false )
            {
                context.addError( "CityCatalog.BuildingGivesUnknownService", "building '%#' gives an unknown service '%#'", building._id.c_str(), building._service.c_str() );
                bValid = false;
            }
            building._serviceIndex = service.value_or( constant::invalid_index::kInt32 );
        }
        if ( building._utility.empty() == false )
        {
            const optional<int32> utility = _utilityCatalog.findIndex( building._utility );
            if ( utility.has_value() == false )
            {
                context.addError( "CityCatalog.BuildingSuppliesUnknownUtility", "building '%#' supplies an unknown utility '%#'", building._id.c_str(), building._utility.c_str() );
                bValid = false;
            }
            building._utilityIndex = utility.value_or( constant::invalid_index::kInt32 );
        }
        const bool bServiceWithoutService = building._kind == CityBuildingKind::Service && building._service.empty();
        if ( bServiceWithoutService )
        {
            context.addError( "CityCatalog.ServiceBuildingNeedsService", "service building '%#' needs service=\"...\"", building._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( building, context, _buildingCatalog );
    }

    bool CityCatalog::loadHouseLevel( const XMLNode& node, ValidationContext& context )
    {
        auto [level, bValid] = XMLFields::readProperties<CityHouseLevelDef>( node, context );
        for ( const hashed_string& serviceID : level._listRequiredService )
        {
            if ( const optional<int32> service = _serviceCatalog.findIndex( serviceID ) )
            {
                level._listServiceIndex.push_back( *service );
            }
            else
            {
                context.addError( "CityCatalog.HouseLevelNeedsUnknown", "house level '%#' needs an unknown service '%#'", level._name.c_str(), serviceID.c_str() );
                bValid = false;
            }
        }
        for ( const hashed_string& utilityID : level._listRequiredUtility )
        {
            if ( const optional<int32> utility = _utilityCatalog.findIndex( utilityID ) )
            {
                level._listUtilityIndex.push_back( *utility );
            }
            else
            {
                context.addError( "CityCatalog.HouseLevelNeedsUnknownUtility", "house level '%#' needs an unknown utility '%#'", level._name.c_str(), utilityID.c_str() );
                bValid = false;
            }
        }
        if ( bValid )
            _listHouseLevel.push_back( level ); // 적힌 순서가 단계다(0 = 처음 짓는 집)
        return bValid;
    }
} // namespace sw

namespace sw
{
    /** @brief `CityCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( City, CityCatalog, SW_KIT_API, CityCatalog::kAssetType.withLoader( AssetTypeLoader::of<CityCatalog>( MemoryTag::Game ) ) );
} // namespace sw
