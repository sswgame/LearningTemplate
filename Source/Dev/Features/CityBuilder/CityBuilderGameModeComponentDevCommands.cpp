/**
 * @file CityBuilderGameModeComponentDevCommands.cpp
 * @brief `CityBuilderGameModeComponent` 의 개발 명령과 도시를 세는 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details 타일 좌표를 손으로 읽고 대상 없이 이 씬의 디렉터를 찾아, 첫 낱말이 대상 이름인 `FUNCTION( DevCommand )` 꼴에 맞지 않는다.
 *          짓기 · 허물기 · 칠하기는 입력과 같은 `submit…` 명령이라 돈 · 땅 규칙을 그대로 지난다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CityCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct CityBuilderGameModeComponentDevCommandsInternal
        {
            static constexpr int32 kMaxCoord = 1 << 16; ///< 읽는 좌표의 상한(도시 안인지는 짓는 규칙이 본다)

            /** @brief 열린 도시의 디렉터를 찾습니다. */
            [[nodiscard]] static expected<CityBuilderGameModeComponent*, DevCommandFailure> findDirector()
            {
                GameObjectManager* const            pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
                CityBuilderGameModeComponent* const pGameMode = pManager != nullptr ? pManager->getComponentRegistry().findUnique<CityBuilderGameModeComponent>() : nullptr;
                if ( pGameMode == nullptr || pGameMode->isStarted() == false )
                    return DevCommandFailure::make( "city: no open city in the active scene" );
                return pGameMode;
            }

            /** @brief @p first 자리부터 `<x> <z>` 를 읽습니다. */
            [[nodiscard]] static bool readTile( const vector<string>& listArgument, size_t first, int2& outTile )
            {
                return DevCommandRegistrySubsystem::readIntArgument( listArgument[first], 0, kMaxCoord, outTile._x ) &&
                       DevCommandRegistrySubsystem::readIntArgument( listArgument[first + 1], 0, kMaxCoord, outTile._y );
            }

            [[nodiscard]] static DevCommandResult makeReply( CityPlaceResult result, const int2& tile )
            {
                if ( result != CityPlaceResult::Ok )
                    return DevCommandFailure::make( EnumNameCache::getEnumName( result ) );
                return DevCommandReply::okFormat( "city: placed at (%#, %#)", tile._x, tile._y );
            }

            static DevCommandResult runBuild( const vector<string>& listArgument )
            {
                int2 tile{};
                if ( readTile( listArgument, 1, tile ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                return makeReply( ( *director )->submitPlaceBuilding( hashed_string( listArgument[0].c_str() ), tile ), tile );
            }

            /** @brief 두 끝이 만드는 상자의 칸마다 @p place 를 부르고 첫 거절에서 멈춥니다. */
            template <typename TPlace>
            [[nodiscard]] static DevCommandResult placeBox( const int2& first, const int2& last, const TPlace& place )
            {
                for ( int32 z = first._y; z <= last._y; ++z )
                {
                    for ( int32 x = first._x; x <= last._x; ++x )
                    {
                        const CityPlaceResult result = place( int2{ x, z } );
                        if ( result != CityPlaceResult::Ok )
                            return makeReply( result, int2{ x, z } );
                    }
                }
                return makeReply( CityPlaceResult::Ok, last );
            }

            static DevCommandResult runRoad( const vector<string>& listArgument )
            {
                int2       first{};
                int2       last{};
                const bool bRead = readTile( listArgument, 0, first ) && readTile( listArgument, 2, last );
                if ( bRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                return placeBox( first, last, [&director]( const int2& tile )
                { return ( *director )->submitPlaceRoad( tile ); } );
            }

            static DevCommandResult runZone( const vector<string>& listArgument )
            {
                int2       first{};
                int2       last{};
                const bool bRead = readTile( listArgument, 1, first ) && readTile( listArgument, 3, last );
                if ( bRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const hashed_string zoneID( listArgument[0].c_str() );
                return placeBox( first, last, [&director, &zoneID]( const int2& tile )
                { return ( *director )->submitPlaceZone( zoneID, tile ); } );
            }

            static DevCommandResult runDemolish( const vector<string>& listArgument )
            {
                int2 tile{};
                if ( readTile( listArgument, 0, tile ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->submitDemolish( tile ) == false )
                    return DevCommandFailure::make( "city: nothing to demolish there" );
                return DevCommandReply::okFormat( "city: demolished (%#, %#)", tile._x, tile._y );
            }

            static DevCommandResult runClear( const vector<string>& /*listArgument*/ )
            {
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const CitySimulation& city         = ( *director )->getCity();
                uint32                clearedCount = 0;
                for ( int32 z = 0; z < city.getHeight(); ++z )
                {
                    for ( int32 x = 0; x < city.getWidth(); ++x )
                    {
                        while ( ( *director )->submitDemolish( int2{ x, z } ) ) // 건물 · 도로 밑에 구역 칠이 남는다
                        {
                            ++clearedCount;
                        }
                    }
                }
                return DevCommandReply::okFormat( "city: demolished %# buildings, roads and zones", clearedCount );
            }

            static DevCommandResult runDisaster( const vector<string>& listArgument )
            {
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->submitDisaster( hashed_string( listArgument[0].c_str() ) ) == false )
                    return DevCommandFailure::make( "city: no such disaster in the city catalog, or nothing is built" );
                return DevCommandReply::okFormat( "city: %# struck", listArgument[0].c_str() );
            }

            [[nodiscard]] static bool tryGetZoneBuildingCount( const CityBuilderGameModeComponent& gameMode, float64& outValue )
            {
                if ( gameMode.isStarted() == false )
                    return false;
                const CitySimulation& city = gameMode.getCity();
                outValue                   = 0.0;
                for ( const CitySimulation::Building& building : city.getBuildings() )
                {
                    if ( building._bAlive == SW_TRUE && city.findTile( building._origin._x, building._origin._y )->_zone != 0 )
                        outValue += 1.0;
                }
                return true;
            }

            [[nodiscard]] static bool tryGetMonthlyBalance( const CityBuilderGameModeComponent& gameMode, float64& outValue )
            {
                if ( gameMode.isStarted() == false )
                    return false;
                outValue = static_cast<float64>( gameMode.getCity().getMonthIncome() );
                return true;
            }

            [[nodiscard]] static bool tryGetCultureScore( const CityBuilderGameModeComponent& gameMode, float64& outValue )
            {
                if ( gameMode.isStarted() == false )
                    return false;
                outValue = static_cast<float64>( gameMode.getCity().computeCultureCoverage() ) * constant::ratio::kPercent<float64>;
                return true;
            }

            [[nodiscard]] static bool tryGetActiveWorkerCount( const CityBuilderGameModeComponent& gameMode, float64& outValue )
            {
                if ( gameMode.isStarted() == false )
                    return false;
                outValue = static_cast<float64>( gameMode.getCity().getWalkers().size() );
                return true;
            }

            [[nodiscard]] static bool readBuildingCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return false;
                const hashed_string buildingID( query._key );
                int32               count = 0;
                for ( const CitySimulation::Building& building : ( *director )->getCity().getBuildings() )
                {
                    count += building._bAlive == SW_TRUE && building._pDef->_id == buildingID ? 1 : 0;
                }
                outValue.setNumber( static_cast<float64>( count ) );
                return true;
            }

            /** @brief 창고에 든 물자 `query._key` 의 합입니다. */
            [[nodiscard]] static bool readStock( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return false;
                const hashed_string good( query._key );
                int32               count = 0;
                for ( const CitySimulation::Building& building : ( *director )->getCity().getBuildings() )
                {
                    const bool bStorage = building._bAlive == SW_TRUE && building._pDef->_type == CityBuildingType::Storage;
                    count += bStorage ? building._stock.getItemCount( good ) : 0;
                }
                outValue.setNumber( static_cast<float64>( count ) );
                return true;
            }

            [[nodiscard]] static bool readDesirability( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const expected<CityBuilderGameModeComponent*, DevCommandFailure> director = findDirector();
                const vector<string_view>                                        listPart = StringUtil::split( query._key, "," );
                if ( director.has_value() == false || listPart.size() != 2 )
                    return false;
                int2 tile{};
                if ( readTile( { string( listPart[0] ), string( listPart[1] ) }, 0, tile ) == false )
                    return false;
                const CitySimulation::Tile* const pTile = ( *director )->getCity().findTile( tile._x, tile._y );
                if ( pTile == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pTile->_desirability ) );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( CityBuild, "city.build", "city.build <building> <x> <z>", "Build one building with its lower left corner on the tile, paid from the treasury",
                    &CityBuilderGameModeComponentDevCommandsInternal::runBuild );
    SW_DEV_COMMAND( CityRoad, "city.road", "city.road <x> <z> <x> <z>", "Lay road on every tile of the box between two tiles (lower corner first)",
                    &CityBuilderGameModeComponentDevCommandsInternal::runRoad );
    SW_DEV_COMMAND( CityZone, "city.zone", "city.zone <zone> <x> <z> <x> <z>", "Paint a zone on every tile of the box between two tiles (lower corner first)",
                    &CityBuilderGameModeComponentDevCommandsInternal::runZone );
    SW_DEV_COMMAND( CityDemolish, "city.demolish", "city.demolish <x> <z>", "Demolish what stands on the tile", &CityBuilderGameModeComponentDevCommandsInternal::runDemolish );
    SW_DEV_COMMAND( CityClear, "city.clear", "city.clear", "Demolish every building, road and zone of the city", &CityBuilderGameModeComponentDevCommandsInternal::runClear );
    SW_DEV_COMMAND( CityDisaster, "city.disaster", "city.disaster <disaster>", "Strike a disaster of the city catalog at a random building", &CityBuilderGameModeComponentDevCommandsInternal::runDisaster );

    SW_AUTOMATION_COMPONENT_WATCH( cityZoneBuildingCount, "City.ZoneBuildingCount", "Buildings standing on zoned tiles", CityBuilderGameModeComponent,
                                   &CityBuilderGameModeComponentDevCommandsInternal::tryGetZoneBuildingCount, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( cityMonthlyBalance, "City.MonthlyBalance", "Taxes and trade minus wages of the last settled month", CityBuilderGameModeComponent,
                                   &CityBuilderGameModeComponentDevCommandsInternal::tryGetMonthlyBalance, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( cityCultureScore, "City.CultureScore", "Percent of the people reached by every culture service", CityBuilderGameModeComponent,
                                   &CityBuilderGameModeComponentDevCommandsInternal::tryGetCultureScore, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( cityWalkerCount, "City.WalkerCount", "Service walkers, traders and carts on the roads", CityBuilderGameModeComponent,
                                   &CityBuilderGameModeComponentDevCommandsInternal::tryGetActiveWorkerCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cityBuildingCount, "City.BuildingCount", "Standing buildings of the id key", &CityBuilderGameModeComponentDevCommandsInternal::readBuildingCount, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cityStock, "City.Stock", "Units of the good key held by the storages", &CityBuilderGameModeComponentDevCommandsInternal::readStock, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cityDesirability, "City.Desirability", "Desirability of the tile key (\"x,z\")", &CityBuilderGameModeComponentDevCommandsInternal::readDesirability, false, true, Simulation );
} // namespace sw
