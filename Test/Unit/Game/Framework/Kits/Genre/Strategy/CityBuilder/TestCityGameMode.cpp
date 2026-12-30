// CityGameModeTest — 도시 디렉터의 명령(짓기 · 허물기 · 시간 · 빨리 감기)은 판이 열린 동안만 받고, 도시 카탈로그가 없으면 판을 열지 않는다. 시계 알림으로 달 · 해를 결산한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/SharedCityGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/ICityAutoPlanner.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCityGameMode )

using namespace sw;

namespace
{
    /** @struct CityBuilderGameModeComponentTestAccess @brief `CityBuilderGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CityBuilderGameModeComponentTestAccess
    {
        static constexpr const utf8* kSettleMonths = "settleMonths";
        static constexpr const utf8* kBuildCountField = "_buildCount";
        static constexpr const utf8* kDemolishCountField = "_demolishCount";

        static const DevCounter& getBuildCount( const CityBuilderGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kBuildCountField ); }
        static const DevCounter& getDemolishCount( const CityBuilderGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kDemolishCountField ); }
        static void settleMonths( CitySimulation& city, const vector<WorldClockEvent>& listClockEvent ) { test::ReflectedMethod<void( CitySimulation&, const vector<WorldClockEvent>& )>::callStatic<CityBuilderGameModeComponent>( kSettleMonths, city, listClockEvent ); }
    };
} // namespace

/** @brief [CityGameModeTest] 결함: 공유 시계 위 도시는 날 넘김만 보고 해 넘김을 놓쳐 범람이 나지 않았다. 날 넘김 뒤에 해 넘김이 온 결산만 범람을 낸다 */
SW_TEST_CASE( CityGameModeTest, YearChangeAfterDayChangeFloods )
{
    constexpr const utf8* kCatalogXML = R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="2.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="1.5" immigrationJobMargin="4" immigrationMaxIdleRatio="0.25" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="3" wagePerWorkerPerMonth="0.5" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Service id="Tax" name="Tax" color="0.95,0.55,0.15,1" tax="true"/>
  <Good id="grain" name="Grain"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <HouseLevel name="Hut" population="5"/>
</CityCatalog>)";
    CityCatalog catalog;
    Wallet      wallet;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCatalogXML, "CityGameModeTest" ) );
    optional<CitySimulation> cityMade = CitySimulation::make( catalog, 4, 4, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    CitySimulation& city = *cityMade;
    ConsumerToken token;
    SW_REQUIRE_TRUE( city.makeEventPoller().claim( token ) );

    using Type                                   = WorldClockEvent::Type;
    const vector<WorldClockEvent> listClockEvent = {
        WorldClockEvent{1,    Type::DayChanged},
        WorldClockEvent{0, Type::SeasonChanged},
        WorldClockEvent{2,   Type::YearChanged},
        WorldClockEvent{2,    Type::DayChanged}
    };
    CityBuilderGameModeComponentTestAccess::settleMonths( city, listClockEvent );

    vector<CityEvent> listEvent;
    city.makeEventPoller().takeAll( token, listEvent );
    int32 monthCount = 0;
    int32 floodCount = 0;
    for ( const CityEvent& event : listEvent )
    {
        monthCount += event._type == CityEvent::Type::MonthEnded ? 1 : 0;
        floodCount += event._type == CityEvent::Type::Flood ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 2, monthCount );
    SW_EXPECT_EQUAL( 1, floodCount ); // 둘째 날 넘김 뒤에는 해 넘김이 없다
}

/** @brief [CityGameModeTest] 판이 열리기 전의 빨리 감기 명령은 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( CityGameModeTest, FastForwardBeforeTheTownOpensIsRefused )
{
    GameObjectManager      manager;
    SharedCityGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SharedCityGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitFastForward( true ) );
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() ); // 뷰는 맞출 배치가 없다
}

/** @brief [CityGameModeTest] 판이 열리기 전의 짓기 · 허물기 · 시간 명령은 거절한다 — 배치 판과 센 수가 그대로다 */
SW_TEST_CASE( CityGameModeTest, BuildCommandsBeforeTheTownOpensAreRefused )
{
    GameObjectManager             manager;
    CityBuilderGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SharedCityGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_TRUE( pGameMode->submitPlaceRoad( int2{ 0, 0 } ) == CityPlaceResult::OutOfBounds );
    SW_EXPECT_TRUE( pGameMode->submitPlaceBuilding( hashed_string( "house" ), int2{ 0, 0 } ) == CityPlaceResult::OutOfBounds );
    SW_EXPECT_FALSE( pGameMode->submitDemolish( int2{ 0, 0 } ) );
    SW_EXPECT_FALSE( pGameMode->submitTimeInput( GameSpeedCommand::TogglePause ) );
    SW_EXPECT_NULL( pGameMode->getOwner().findInterface<ICityAutoPlanner>() ); // 자동 계획이 없는 디렉터는 포트가 없다
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() );
    SW_EXPECT_EQUAL( uint64{ 0 }, CityBuilderGameModeComponentTestAccess::getBuildCount( *pGameMode ).get() );
    SW_EXPECT_EQUAL( uint64{ 0 }, CityBuilderGameModeComponentTestAccess::getDemolishCount( *pGameMode ).get() );
    SW_EXPECT_NULL( pGameMode->findCityWallet() ); // 플레이어 상태를 가리키지 않았다
}

/** @brief [CityGameModeTest] 씬이 도시 카탈로그를 적지 않았으면 오류를 남기고 판을 열지 않는다 — C++ 기본값으로 열지 않는다 */
SW_TEST_CASE( CityGameModeTest, TownWithoutCityDataDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 랜드마크 건물(필수 칸)도 적지 않은 씬이다
    GameObjectManager      manager;
    SharedCityGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SharedCityGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    SW_EXPECT_FALSE( pGameMode->submitFastForward( true ) );
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() );
    manager.endPlay();
}

SW_TEST_FILE_END()
