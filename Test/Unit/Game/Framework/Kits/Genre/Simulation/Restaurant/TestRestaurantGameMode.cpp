// RestaurantGameModeTest — 식당 디렉터: 명령은 판이 열린 동안만 받고, 씬 데이터가 비었으면 판을 열지 않으며, 장보기 → 영업 → 결산 → 다음 날 → 목표 판정과 상태 왕복(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/Component/RestaurantGameModeComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestRestaurantGameMode )

using namespace sw;

namespace
{
    /** @struct RestaurantGameModeComponentTestAccess @brief `RestaurantGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct RestaurantGameModeComponentTestAccess
    {
        static constexpr const utf8* kSimulationField = "_simulation";
        static constexpr const utf8* kCatalogField = "_pCatalog";
        static constexpr const utf8* kFindDishStation = "findDishStation";

        static optional<int32> findBestCookLevel( const RestaurantGameModeComponent& self )
        { return test::ReflectedFieldRead::readReference<optional<RestaurantSimulation>>( self, kSimulationField ).transform( &RestaurantSimulation::findBestCookLevel ); }
        static optional<int32> findReputation( const RestaurantGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<optional<RestaurantSimulation>>( self, kSimulationField ).transform( &RestaurantSimulation::getReputation ); }
        static optional<int32> findServed( const RestaurantGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<RestaurantSimulation>>( self, kSimulationField ).transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._served; } );
        }
        static int32 getFirstMenuPrice( const RestaurantGameModeComponent& self )
        {
            if ( self.isStarted() == false || test::ReflectedFieldRead::readReference<BoundAssetRef<RestaurantCatalog>>( self, kCatalogField )->getDishes().empty() )
                return 0;
            return static_cast<int32>( self.getSimulation().getMenuPrice( test::ReflectedFieldRead::readReference<BoundAssetRef<RestaurantCatalog>>( self, kCatalogField )->getDishes().front()._id ) );
        }
        static int32 getFirstStationCount( const RestaurantGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<RestaurantSimulation>>( self, kSimulationField ).has_value() ? test::ReflectedFieldRead::readReference<optional<RestaurantSimulation>>( self, kSimulationField )->countStations( test::ReflectedMethod<hashed_string( int32 )>::call( self, kFindDishStation, 0 ) ) : 0;
        }
    };

    // 한 시간 영업에 손님은 2 분에 하나(시간당 30) — 재료가 떨어지면 시키지 않고 나간다. 팁 0 이라 이익 = 낸 손님 × 40 - 재료 5 - 급여다.
    constexpr const utf8* kRestaurantGameModeXML = R"(<RestaurantCatalog open="11" close="12" window="10">
  <Dish id="bowl" name="Bowl" recipe="bowl" price="40"/>
  <Customer id="porter" patience="60" budget="1.2" tipRate="0" eat="2"/>
  <Arrival hour="11" rate="30"/>
  <ExperienceCurve base="20" exponent="0" maxLevel="5"/>
</RestaurantCatalog>)";

    constexpr const utf8* kRestaurantRecipeXML = R"(<RecipeCatalog><Recipe id="bowl" station="Stove" time="1"><In item="noodle"/><Out item="bowl"/></Recipe></RecipeCatalog>)";

    constexpr const utf8* kRestaurantItemXML = R"(<ItemCatalog><Item id="noodle" maxStack="10"/></ItemCatalog>)";

    constexpr const utf8* kRestaurantShopXML = R"(<ShopCatalog><Shop id="market" currency="Gold" buybackLimit="0"><Stock item="noodle" price="5"/></Shop></ShopCatalog>)";

    constexpr float32 kRestaurantFrame = 0.125f; ///< 분당 8 초 설정이면 한 프레임이 1 분이다

    /** @brief 카탈로그를 건 게임 범위와 씬 데이터를 읽은 디렉터입니다. 가게는 임시 도메인의 파일이다. 테스트 본문이 범위를 `ScopedGameScope` 로 겁니다. */
    struct RestaurantGameModeFixture
    {
        RestaurantCatalog            _catalog;
        RecipeCatalog                _recipes;
        ItemCatalog                  _items;
        RecordingSoundPlayer         _soundPlayer{};
        SubsystemCollection          _scope;
        GameObjectManager            _manager;
        RestaurantGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool initialize( const test::ScopedScratchDomain& domain, int32 dayCount, int32 targetProfit )
        {
            (void)domain.makeDiskFolder( "diner" ); // 폴더만 만든다
            if ( FileUtil::writeFile( domain.makeDiskPath( "diner/market.shops.xml" ), kRestaurantShopXML ).has_value() == false )
                return false;
            const bool bCatalogs = _catalog.loadFromDetachedText( kRestaurantGameModeXML, "RestaurantGameModeTest" ) && _recipes.loadFromDetachedText( kRestaurantRecipeXML, "RestaurantGameModeTest" ) &&
                                   _items.loadFromDetachedText( kRestaurantItemXML, "RestaurantGameModeTest" );
            const bool bCatalogsBound = bCatalogs && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const ItemCatalog>( &_items ) && _scope.registerBorrowed<const RestaurantCatalog>( &_catalog ) &&
                                        _scope.registerBorrowed<const RecipeCatalog>( &_recipes );
            if ( bCatalogsBound == false )
                return false;
            StringBuilder<constant::buffer::kMax2048> sceneText;
            sceneText.appendFormat( "<RestaurantGameModeComponent _shops=\"%#\" _shop=\"market\" _buyCount=\"5\" _pantrySlotCount=\"20\" _startGold=\"100\" _dailyWage=\"10\" _priceStep=\"4\" "
                                    "_minutesPerSecond=\"8\" _dayCount=\"%#\" _targetProfit=\"%#\" _stationPrice=\"15\" _buySound=\"RestaurantBuy\" _stationSound=\"RestaurantStation\" _openSound=\"RestaurantOpen\" _closeSound=\"RestaurantClose\" _wonSound=\"RestaurantWon\" _lostSound=\"RestaurantLost\">"
                                    "<_arrEventSound><entry key=\"CustomerArrived\">RestaurantArrived</entry><entry key=\"OrderPlaced\">RestaurantOrder</entry><entry key=\"DishCooked\">RestaurantCooked</entry><entry key=\"CustomerPaid\">RestaurantPaid</entry><entry key=\"CustomerLeft\">RestaurantLeft</entry><entry key=\"StaffLevelUp\">RestaurantLevelUp</entry><entry key=\"IngredientSpoiled\">RestaurantSpoiled</entry></_arrEventSound><_listIngredient><item>noodle</item></_listIngredient><_listStation><item>Stove</item></_listStation>"
                                    "<_settings _marketVolatility=\"0\"/></RestaurantGameModeComponent>",
                                    test::ScopedScratchDomain::makeID( "diner/market.shops.xml" ).str(), dayCount, targetProfit );
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<RestaurantGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *RestaurantGameModeComponent::StaticType(), sceneText.view() ).isRead();
        }

        /** @brief 판을 열고 빈 프레임 하나를 돌립니다(첫 프레임은 틱 그룹을 옮기는 일이 든다). */
        void beginPlay()
        {
            _manager.beginPlay();
            _manager.update( GameSeconds{ kRestaurantFrame } );
        }

        /** @brief 문을 닫을 때까지(많아도 @p maxFrameCount 프레임) 시간을 흘립니다. */
        void runUntilClosed( int32 maxFrameCount )
        {
            for ( int32 frame = 0; frame < maxFrameCount && _pGameMode->getPhase() == RestaurantPhase::Open; ++frame )
            {
                _manager.update( GameSeconds{ kRestaurantFrame } );
            }
        }
    };
} // namespace

/** @brief [RestaurantGameModeTest] 판이 열리기 전의 명령은 모두 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( RestaurantGameModeTest, CommandsBeforeTheRestaurantOpensAreRefused )
{
    GameObjectManager            manager;
    RestaurantGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<RestaurantGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitBuy( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitPriceChange( 0, 1 ) );
    SW_EXPECT_FALSE( pGameMode->submitAddStation( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitToggleDish( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitHire() );
    SW_EXPECT_FALSE( pGameMode->submitFire() );
    SW_EXPECT_FALSE( pGameMode->submitReserve( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitSupply( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitOpen() );
    SW_EXPECT_FALSE( pGameMode->submitNextDay() );
    SW_EXPECT_EQUAL( 0, RestaurantGameModeComponentTestAccess::getFirstMenuPrice( *pGameMode ) );
}

/** @brief [RestaurantGameModeTest] 씬이 가게 카탈로그를 적지 않았으면 오류를 남기고 판을 열지 않는다 — C++ 기본값으로 열지 않는다 */
SW_TEST_CASE( RestaurantGameModeTest, RestaurantWithoutShopsDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    RestaurantCatalog   catalog;
    RecipeCatalog       recipes;
    ItemCatalog         items;
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRestaurantGameModeXML, "RestaurantGameModeTest" ) && recipes.loadFromDetachedText( kRestaurantRecipeXML, "RestaurantGameModeTest" ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<const RestaurantCatalog>( &catalog ) && scope.registerBorrowed<const RecipeCatalog>( &recipes ) && scope.registerBorrowed<const ItemCatalog>( &items ) );
    game::ScopedGameScope        scopedScope( scope );
    GameObjectManager            manager;
    RestaurantGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<RestaurantGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_buySound" )     = hashed_string( "RestaurantBuy" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_stationSound" ) = hashed_string( "RestaurantStation" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_openSound" )    = hashed_string( "RestaurantOpen" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_closeSound" )   = hashed_string( "RestaurantClose" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_wonSound" )  = hashed_string( "RestaurantWon" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_lostSound" ) = hashed_string( "RestaurantLost" );
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 요리의 레시피에 태그 재료가 있으면 오류를 남기고 열지 않는다 — 원가 장부가 id 로만 빼므로 열면 그 재료 없이 요리가 나간다 */
SW_TEST_CASE( RestaurantGameModeTest, DishWithATagInputDoesNotOpen )
{
    SW_EXPECT_LOG( "Restaurant.TagInputUnsupported" );
    (void)test::TestRunner::declareTestTag( "Test.Produce" );
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, 2, 100 ) );
    SW_REQUIRE_TRUE( fixture._recipes.loadFromDetachedText( R"(<RecipeCatalog><Recipe id="bowl" station="Stove" time="1"><InTag tag="Test.Produce"/><Out item="bowl"/></Recipe></RecipeCatalog>)", "RestaurantGameModeTest" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->isStarted() );
    fixture._manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 산 재료만큼 손님을 받고, 결산 뒤 다음 날로 넘어가며, 마지막 날의 이익 합이 목표 이상이면 승리다 */
SW_TEST_CASE( RestaurantGameModeTest, TwoDaysOfBusinessReachTheTarget )
{
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, 2, 100 ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitBuy( 1 ) ); // 없는 줄
    SW_REQUIRE_TRUE( fixture._pGameMode->submitBuy( 0 ) );
    SW_EXPECT_EQUAL( 75, fixture._pGameMode->getGold() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitPriceChange( 0, 1 ) );
    SW_EXPECT_EQUAL( 44, RestaurantGameModeComponentTestAccess::getFirstMenuPrice( *fixture._pGameMode ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitPriceChange( 0, -1 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOpen() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitPriceChange( 0, 1 ) ); // 영업 중에는 메뉴를 바꾸지 않는다
    fixture.runUntilClosed( 200 );
    SW_REQUIRE_EQUAL( RestaurantPhase::Closed, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 5, RestaurantGameModeComponentTestAccess::findServed( *fixture._pGameMode ).value_or( -1 ) );
    SW_EXPECT_TRUE( fixture._soundPlayer.countPosted( "RestaurantOrder" ) >= 5 ); // 낸 손님은 모두 시켰다
    SW_EXPECT_EQUAL( 155, fixture._pGameMode->getTotalProfit() );                 // 5 × 40 - 5 × 5 - 급여 20
    SW_EXPECT_EQUAL( 255, fixture._pGameMode->getGold() );                        // 75 + 200 - 20

    SW_REQUIRE_TRUE( fixture._pGameMode->submitNextDay() );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getDay() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOpen() ); // 재료 없이 연다 — 손님은 시키지 않고 나간다
    fixture.runUntilClosed( 200 );
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 0, RestaurantGameModeComponentTestAccess::findServed( *fixture._pGameMode ).value_or( -1 ) );
    SW_EXPECT_EQUAL( 135, fixture._pGameMode->getTotalProfit() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitBuy( 0 ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitNextDay() ); // 마지막 날을 닫은 판은 다음 날이 없다
    fixture._manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 마지막 날의 이익 합이 목표에 못 미치면 패배다 */
SW_TEST_CASE( RestaurantGameModeTest, MissingTheTargetIsADefeat )
{
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, 1, 100 ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOpen() );
    fixture.runUntilClosed( 200 );
    SW_EXPECT_EQUAL( MatchResult::Lose, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( -20, fixture._pGameMode->getTotalProfit() );
    fixture._manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 메뉴가 비면 손님이 오지 않고, 산 재료는 다음 날 상해 그날의 결산에서 원가만큼 빠져 목표에 못 미친 판이 진다 */
SW_TEST_CASE( RestaurantGameModeTest, EmptyMenuDrawsNobodyAndSpoiledStockIsPaidFor )
{
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, 2, 100 ) );
    SW_REQUIRE_TRUE( fixture._items.loadFromDetachedText( R"(<ItemCatalog><Item id="noodle" maxStack="10"><RestaurantIngredient shelfLife="1"/></Item></ItemCatalog>)", "RestaurantGameModeTest" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitToggleDish( 0 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitBuy( 0 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOpen() );
    fixture.runUntilClosed( 200 );
    SW_REQUIRE_EQUAL( RestaurantPhase::Closed, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getSimulation().getToday()._arrivals );
    SW_EXPECT_EQUAL( -20, fixture._pGameMode->getTotalProfit() ); // 급여뿐이다. 쓰지 않은 재료는 아직 비용이 아니다
    SW_EXPECT_EQUAL( 55, fixture._pGameMode->getGold() );         // 100 - 25 - 20
    SW_EXPECT_EQUAL( 0, fixture._soundPlayer.countPosted( "RestaurantSpoiled" ) );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitNextDay() );
    fixture._manager.update( GameSeconds{ kRestaurantFrame } ); // 명령이 쌓은 소리를 낸다
    SW_EXPECT_EQUAL( 1, fixture._soundPlayer.countPosted( "RestaurantSpoiled" ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOpen() );
    fixture.runUntilClosed( 200 );
    SW_EXPECT_EQUAL( MatchResult::Lose, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( -65, fixture._pGameMode->getTotalProfit() ); // -20 - 20 - 상한 재료 25
    fixture._manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 영업 중의 상태를 새 디렉터에 복원하면 같은 결산으로 이어지고, 잘린 바이트는 거절해 판이 그대로다 */
SW_TEST_CASE( RestaurantGameModeTest, OpenDaySurvivesARoundTrip )
{
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       source;
    SW_REQUIRE_TRUE( source.initialize( domain, 2, 100 ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    SW_REQUIRE_TRUE( source._pGameMode->submitBuy( 0 ) );
    SW_REQUIRE_TRUE( source._pGameMode->submitOpen() );
    for ( int32 frame = 0; frame < 10; ++frame )
    {
        source._manager.update( GameSeconds{ kRestaurantFrame } );
    }
    SW_REQUIRE_EQUAL( RestaurantPhase::Open, source._pGameMode->getPhase() );
    Archive state;
    source._pGameMode->writeState( state );
    vector<uint8> bytes( state.getData(), state.getData() + state.getSize() );
    source.runUntilClosed( 200 );

    RestaurantGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain, 2, 100 ) );
    restored.beginPlay();
    vector<uint8> truncated( bytes.begin(), bytes.end() - 4 );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( truncated ) );
    SW_EXPECT_EQUAL( RestaurantPhase::Prepare, restored._pGameMode->getPhase() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( bytes ) );
    SW_REQUIRE_EQUAL( RestaurantPhase::Open, restored._pGameMode->getPhase() );
    restored.runUntilClosed( 200 );
    SW_EXPECT_EQUAL( RestaurantPhase::Closed, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( source._pGameMode->getTotalProfit(), restored._pGameMode->getTotalProfit() );
    SW_EXPECT_EQUAL( source._pGameMode->getGold(), restored._pGameMode->getGold() );
    SW_EXPECT_EQUAL( RestaurantGameModeComponentTestAccess::findReputation( *source._pGameMode ).value_or( -1 ), RestaurantGameModeComponentTestAccess::findReputation( *restored._pGameMode ).value_or( -2 ) );
    SW_EXPECT_EQUAL( RestaurantGameModeComponentTestAccess::findBestCookLevel( *source._pGameMode ).value_or( -1 ), RestaurantGameModeComponentTestAccess::findBestCookLevel( *restored._pGameMode ).value_or( -2 ) );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 준비 중에 들인 조리 스테이션은 돈과 이익에서 빠지고, 요리한 만큼 요리사가 자라며 만족한 손님이 평판을 올린다 */
SW_TEST_CASE( RestaurantGameModeTest, StationsStaffAndReputationGrow )
{
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, 2, 100 ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_EQUAL( 1, RestaurantGameModeComponentTestAccess::getFirstStationCount( *fixture._pGameMode ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitAddStation( 1 ) ); // 없는 요리
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAddStation( 0 ) );
    SW_EXPECT_EQUAL( 2, RestaurantGameModeComponentTestAccess::getFirstStationCount( *fixture._pGameMode ) );
    SW_EXPECT_EQUAL( 85, fixture._pGameMode->getGold() );
    SW_EXPECT_EQUAL( -15, fixture._pGameMode->getTotalProfit() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitBuy( 0 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOpen() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitAddStation( 0 ) ); // 영업 중에는 들이지 않는다
    fixture.runUntilClosed( 200 );
    SW_EXPECT_EQUAL( 140, fixture._pGameMode->getTotalProfit() ); // 5 × 40 - 5 × 5 - 급여 20 - 15
    SW_EXPECT_EQUAL( 3, RestaurantGameModeComponentTestAccess::findBestCookLevel( *fixture._pGameMode ).value_or( -1 ) ); // 요리 다섯 × 경험치 10 = 50, 레벨마다 20
    SW_EXPECT_TRUE( RestaurantGameModeComponentTestAccess::findReputation( *fixture._pGameMode ).value_or( 0 ) > 0 );
    fixture._manager.endPlay();
}

/** @brief [RestaurantGameModeTest] 준비 중 메뉴 토글 · 채용 · 해고 · 보급 보급이 규칙대로 돈다(보급은 하루 한 번, 마지막 한 명은 해고하지 않는다) */
SW_TEST_CASE( RestaurantGameModeTest, MenuStaffAndSupplyCommandsFollowTheirRules )
{
    const test::ScopedScratchDomain domain;
    RestaurantGameModeFixture       fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, 2, 100 ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_TRUE( fixture._pGameMode->submitToggleDish( 0 ) );
    SW_EXPECT_TRUE( fixture._pGameMode->submitToggleDish( 0 ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitToggleDish( 99 ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitReserve( 0 ) ); // 영업 중에만
    SW_EXPECT_TRUE( fixture._pGameMode->submitSupply( 0 ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitSupply( 0 ) ); // 하루 한 번
    SW_EXPECT_FALSE( fixture._pGameMode->submitSupply( 99 ) );
    const int32 goldBefore = fixture._pGameMode->getGold();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitHire() );
    SW_EXPECT_TRUE( fixture._pGameMode->getGold() <= goldBefore );
    SW_EXPECT_TRUE( fixture._pGameMode->submitFire() );
    fixture._manager.endPlay();
}

SW_TEST_FILE_END()
