#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/IngredientStock.h"
#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRestaurantReadState )

// RestaurantReadStateTest — 식당 상태 바이트의 신뢰 경계: 음수 값, 없는 손님 · 요리 · 직원, 겹친 줄과 자리, 규칙으로 나올 수 없는 주문을 거절하고 상태를 그대로 둔다.
// 꾸민 바이트의 리플렉션 칸은 식당 하나의 칸을 바꿔 코덱으로 쓰고, 메뉴 손 본문만 `writeState` 형식을 손으로 적는다. 칸마다 맞는 값을 기본으로 두고 한 칸씩 망가뜨린다. 키트 Game_Restaurant(nogpu).

namespace
{
    // RestaurantSimulation 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kMinutesField = "_minutes";

    constexpr const utf8* kCatalogXML = R"(<RestaurantCatalog open="11" close="21" window="2">
  <Dish id="ramen" name="Ramen" recipe="ramen" price="40" quality="1,3"/>
  <Dish id="soup" name="Soup" recipe="soup" price="20"/>
  <Customer id="student" patience="30"/>
</RestaurantCatalog>)";

    /** @brief 디렉터가 가게의 통화를 넣는 자리를 대신해 통화를 채운 기본 규칙입니다. */
    sw::RestaurantRules makeRules()
    {
        sw::RestaurantRules rules;
        rules._currency = "Gold";
        return rules;
    }

    /** @brief 요리사 하나, 앉아 요리를 기다리는 손님 하나, 조리 중인 주문 하나인 식당을 꾸밉니다. */
    struct RestaurantFixture
    {
        sw::vector<sw::StaffMember>                       _listStaff{};
        sw::vector<sw::RestaurantCustomer>                _listCustomer{};
        sw::vector<sw::KitchenOrder>                      _listOrder{};
        sw::vector<sw::MenuEntry>                         _listMenu{};
        sw::vector<sw::RestaurantSimulation::StationSlot> _listStation{};
        sw::vector<float32>                               _listSatisfaction{ 0.5f };
        sw::vector<sw::IngredientBatch>                   _listBatch{};
        sw::RestaurantDaySummary                          _today{};
        float32                                           _minutes{ 5.0f };
        int64                                             _pendingSpoilageCost{ 0 };
        uint32                                            _nextCustomerID{ 2 };

        RestaurantFixture()
        {
            sw::StaffMember cook;
            cook._name         = "cook";
            cook._busyMinutes  = 3.0f;
            cook._dailyWage    = 10;
            cook._taskCustomer = 1;
            _listStaff.push_back( cook );

            sw::RestaurantCustomer customer;
            customer._typeID = "student";
            customer._dishID = "ramen";
            customer._price  = 40;
            customer._id     = 1;
            customer._seat   = 0;
            customer._state  = sw::CustomerState::WaitingFood;
            _listCustomer.push_back( customer );

            sw::KitchenOrder order;
            order._dishID     = "ramen";
            order._remaining  = 3.0f;
            order._customerID = 1;
            order._cook       = 0;
            order._quality    = 1;
            _listOrder.push_back( order );

            _listMenu.push_back( sw::MenuEntry{ "ramen", 40, SW_TRUE } );
            _listMenu.push_back( sw::MenuEntry{ "soup", 20, SW_TRUE } );
            sw::RestaurantSimulation::StationSlot station;
            station._station = "stove";
            station._count   = 1;
            _listStation.push_back( station );

            sw::IngredientBatch batch;
            batch._itemID   = "noodle";
            batch._unitCost = 1;
            batch._count    = 1;
            batch._daysLeft = 2;
            _listBatch.push_back( batch );
        }

        void write( sw::Archive& outArchive ) const
        {
            // 리플렉션 상태 칸(직원 · 손님 · 주문 · 스테이션 · 만족도 · 오늘 결산 · 날씨 · 분 · 폐기비 · 손님 번호 · 영업 중)은 식당 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다.
            // 머리 · 칸 순서 · 열거 폭을 베끼지 않는다. 조리 · 시장은 빈 새 값이다(테스트 식당의 가게 카탈로그가 비었다). 그 뒤 손 본문(메뉴)은 리플렉션 밖이라 남긴다
            sw::RestaurantCatalog     catalog;
            sw::RecipeCatalog         recipes;
            sw::ItemCatalog           items;
            sw::ShopCatalog           shops;
            sw::Wallet                wallet;
            sw::ReputationState       reputation{ sw::ReputationCatalog::getEmpty() };
            sw::WorldClock            clock;
            sw::Inventory             pantry{ items, 0 };
            sw::RestaurantSimulation  reflected{ catalog, recipes, items, shops, wallet, reputation, clock, pantry, makeRules() };
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::StaffMember>>( reflected, "_listStaff" )                         = _listStaff;
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::RestaurantCustomer>>( reflected, "_listCustomer" )               = _listCustomer;
            sw::test::ReflectedFieldRead::edit<sw::deque<sw::KitchenOrder>>( reflected, "_listOrder" )                         = sw::deque<sw::KitchenOrder>( _listOrder.begin(), _listOrder.end() );
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::RestaurantSimulation::StationSlot>>( reflected, "_listStation" ) = _listStation;
            sw::test::ReflectedFieldRead::edit<sw::vector<float32>>( reflected, "_listSatisfaction" )                          = _listSatisfaction;
            sw::test::ReflectedFieldRead::edit<sw::RestaurantDaySummary>( reflected, "_today" )                                = _today;
            sw::test::ReflectedFieldRead::edit<sw::hashed_string>( reflected, "_weatherID" )                                   = sw::hashed_string( "rain" );
            sw::test::ReflectedFieldRead::edit<float32>( reflected, "_minutes" )                                               = _minutes;
            sw::test::ReflectedFieldRead::edit<int64>( reflected, "_pendingSpoilageCost" )                                     = _pendingSpoilageCost;
            sw::test::ReflectedFieldRead::edit<uint32>( reflected, "_nextCustomerID" )                                         = _nextCustomerID;
            sw::test::ReflectedFieldRead::edit<uint8>( reflected, "_bOpen" )                                                   = SW_TRUE;
            sw::test::ReflectedFieldRead::edit<sw::DeterministicRandom32>( reflected, "_random" )                              = sw::DeterministicRandom32( 9u );
            // 재고(`IngredientStock`)도 배치 칸 하나뿐인 리플렉션 상태라 그 칸을 바꾼다. 걸음 타이머 · 도착 누적은 새 식당의 값이다
            sw::IngredientStock& stock                                                                                                   = sw::test::ReflectedFieldRead::edit<sw::IngredientStock>( reflected, "_stock" );
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::IngredientBatch>>( stock, "_listBatch" ) = _listBatch;
            sw::StateIO io( outArchive );
            io.reflected( reflected );

            outArchive << static_cast<uint32>( _listMenu.size() );
            for ( const sw::MenuEntry& entry : _listMenu )
            {
                sw::StateIO::writeName( outArchive, entry._dishID );
                outArchive << entry._price;
                outArchive << entry._bOnMenu;
            }
        }
    };

    /** @brief 결정성 테스트가 쓰는 요리법입니다. 라면은 화덕에서, 국은 스테이션 없이 만든다. */
    constexpr const utf8* kDeterminismRecipeXML = R"(<RecipeCatalog>
  <Recipe id="ramen" station="stove" time="4"><In item="noodle"/><Out item="ramen"/></Recipe>
  <Recipe id="soup" time="2"><In item="broth"/><Out item="soup"/></Recipe>
</RecipeCatalog>)";

    /** @brief 결정성 테스트의 판 하나입니다. 식당과 빌려 준 창고 · 지갑을 함께 싣는다 — 창고와 지갑은 식당 밖이라 식당 바이트에 없다. 창고를 먼저 읽어 재고가 가리킬 물건이 먼저 선다. */
    struct RestaurantRun
    {
        sw::ItemCatalog                        _items{};
        sw::Inventory                          _pantry{ _items, 64 }; ///< 빈 아이템 카탈로그는 겹침 수가 1 이라 재료 하나가 한 칸을 쓴다
        sw::Wallet                             _wallet{};
        sw::ReputationState                    _reputation{ sw::ReputationCatalog::getEmpty() };
        sw::optional<sw::RestaurantSimulation> _simulation{}; ///< 식당은 기본 생성자가 없어 `setup` 이 연다

        SW_DECLARE_STATE_IO( sw::StateReadMode::InPlace )
        {
            io.value( _pantry );
            io.value( _wallet );
            io.value( _reputation );
            io.value( *_simulation );
        }
    };

    /** @brief 식당이 빌리는 카탈로그와 빌린 것들입니다. 생성자에서 카탈로그를 읽는다. */
    struct RestaurantReadStateBase
    {
        sw::RestaurantCatalog _catalog{};
        sw::RecipeCatalog     _recipes{};
        sw::ItemCatalog       _items{};
        sw::ShopCatalog       _shops{};
        sw::Wallet            _wallet{};
        sw::ReputationState   _reputation{ sw::ReputationCatalog::getEmpty() };
        sw::WorldClock        _clock{};
        sw::Inventory         _pantry{ _items, 0 };

        RestaurantReadStateBase()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kCatalogXML, "RestaurantReadStateTest" ) );
        }
    };

    struct RestaurantReadStateTest : RestaurantReadStateBase
    {
        sw::RestaurantSimulation _simulation{ _catalog, _recipes, _items, _shops, _wallet, _reputation, _clock, _pantry, makeRules() };

        bool read( const RestaurantFixture& fixture )
        {
            sw::Archive written;
            fixture.write( written );
            return sw::StateBytesTestUtil::readFrom( written, _simulation );
        }
    };
} // namespace

/**
 * @brief [RestaurantReadStateTest] 실제 식당은 왕복하고, 형식에 맞게 꾸민 식당도 읽힌다
 */
SW_TEST_CASE_F( RestaurantReadStateTest, RealAndCraftedStatesRead )
{
    (void)_simulation.hireStaff( "cook", sw::StaffRole::Cook, 10 );
    _simulation.setStationCount( "stove", 2 );
    SW_EXPECT_TRUE( _simulation.setMenuPrice( "ramen", 55 ) );
    _simulation.openDay( "rain" );
    const sw::optional<uint32> customerID = _simulation.admitCustomer( "student" );
    SW_REQUIRE_TRUE( customerID == 1u );

    sw::Archive written;
    _simulation.writeState( written );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( _simulation.readState( reading ) );
    SW_EXPECT_EQUAL( size_t( 1 ), _simulation.getCustomers().size() );
    SW_EXPECT_EQUAL( int64( 55 ), _simulation.getMenuPrice( "ramen" ) );

    SW_REQUIRE_TRUE( read( RestaurantFixture{} ) );
    SW_EXPECT_EQUAL( size_t( 1 ), _simulation.getOrders().size() );
    SW_EXPECT_EQUAL( 1, _simulation.countOccupiedSeats() );
}

/**
 * @brief [RestaurantReadStateTest] 결정성: 고용 · 재료 · 손님 · 조리 · 서빙 · 계산 · 가격 바꾸기 · 마감과 다음 날을 걸음 번호로 돌린 식당은 같은 바이트를 내고, 중간에 쓰고 읽은 식당도 같게 이어 돈다
 */
SW_TEST_CASE_F( RestaurantReadStateTest, RestaurantDeterminism )
{
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( kDeterminismRecipeXML, "RestaurantReadStateTest" ) );
    const auto setup = [this, &recipes]( RestaurantRun& run )
    {
        run._wallet.add( makeRules()._currency, 1000 );
        run._simulation.emplace( _catalog, recipes, run._items, _shops, run._wallet, run._reputation, _clock, run._pantry, makeRules() );
        return true;
    };
    const auto step = []( RestaurantRun& run, int32 stepIndex )
    {
        sw::RestaurantSimulation& simulation = *run._simulation;
        if ( stepIndex == 0 )
        {
            (void)simulation.hireStaff( "cook", sw::StaffRole::Cook, 10 );
            (void)simulation.hireStaff( "server", sw::StaffRole::Server, 8 );
            simulation.setStationCount( "stove", 1 );
            (void)simulation.addIngredient( "noodle", 20, 2 );
            (void)simulation.addIngredient( "broth", 10, 1 );
            simulation.openDay( "sunny" );
        }
        if ( stepIndex % 9 == 4 )
            (void)simulation.admitCustomer( "student" );
        if ( stepIndex == 60 )
            (void)simulation.setMenuPrice( "ramen", 60 );
        if ( stepIndex == 110 )
        {
            sw::RestaurantDaySummary summary;
            simulation.closeDay( summary );
            simulation.advanceDay();
            (void)simulation.addIngredient( "noodle", 10, 3 );
            simulation.openDay( "rain" );
        }
        simulation.update( sw::GameSeconds{ 3.0f }, 1.0f ); // 3 분
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<RestaurantRun>( setup, step, 200 ) );
}

/**
 * @brief [RestaurantReadStateTest] 결함: 계산한 손님과 떠난 손님이 하루 끝까지 목록에 남아 걸음 비용이 누적 손님 수를 따랐다. 나간 손님은 그 걸음 끝에 빠지고 결산은 그대로 센다
 */
SW_TEST_CASE_F( RestaurantReadStateTest, GoneCustomersLeaveTheList )
{
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( kDeterminismRecipeXML, "RestaurantReadStateTest" ) );
    RestaurantRun run;
    run._simulation.emplace( _catalog, recipes, run._items, _shops, run._wallet, run._reputation, _clock, run._pantry, makeRules() );
    sw::RestaurantSimulation& simulation = *run._simulation;
    SW_REQUIRE_EQUAL( 1, simulation.addIngredient( "broth", 1, 1 ) ); // 국 하나 몫 — 둘째 손님은 시킬 것이 없어 나간다
    (void)simulation.hireStaff( "cook", sw::StaffRole::Cook, 10 );
    (void)simulation.hireStaff( "server", sw::StaffRole::Server, 8 );
    simulation.openDay( "sunny" );
    SW_REQUIRE_TRUE( simulation.admitCustomer( "student" ).has_value() );
    SW_REQUIRE_TRUE( simulation.admitCustomer( "student" ).has_value() );

    simulation.update( sw::GameSeconds{ 1.0f }, 1.0f );
    SW_EXPECT_EQUAL( 1, simulation.getToday()._noChoice );
    SW_REQUIRE_EQUAL( size_t( 1 ), simulation.getCustomers().size() );
    SW_EXPECT_EQUAL( 1u, simulation.getCustomers()[0]._id );

    const int64 ingredientCost = simulation.getToday()._ingredientCost;
    for ( int32 minute = 0; minute < 120 && simulation.getToday()._served == 0; ++minute )
    {
        simulation.update( sw::GameSeconds{ 1.0f }, 1.0f );
    }
    SW_EXPECT_EQUAL( 1, simulation.getToday()._served );
    SW_EXPECT_TRUE( simulation.getCustomers().empty() );
    SW_EXPECT_EQUAL( ingredientCost, simulation.getToday()._ingredientCost );
}

/**
 * @brief [RestaurantReadStateTest] 결함: 음수 임금(`trySpend` 가 돈을 만든다), 음수 가격, 음수 시간 · 양, 범위 밖 만족도와 별점을 받았다. 거절하고 식당을 둔다
 */
SW_TEST_CASE_F( RestaurantReadStateTest, RefusesNegativeValues )
{
    SW_REQUIRE_TRUE( read( RestaurantFixture{} ) );

    RestaurantFixture wage;
    wage._listStaff[0]._dailyWage = -1;
    SW_EXPECT_FALSE( read( wage ) );

    RestaurantFixture busy;
    busy._listStaff[0]._busyMinutes = -1.0f;
    SW_EXPECT_FALSE( read( busy ) );

    RestaurantFixture customerPrice;
    customerPrice._listCustomer[0]._price = -1;
    SW_EXPECT_FALSE( read( customerPrice ) );

    RestaurantFixture waited;
    waited._listCustomer[0]._wait._waited = -1.0f;
    SW_EXPECT_FALSE( read( waited ) );

    RestaurantFixture patience;
    patience._listCustomer[0]._patience = -1.0f;
    SW_EXPECT_FALSE( read( patience ) );

    RestaurantFixture menuPrice;
    menuPrice._listMenu[0]._price = 0;
    SW_EXPECT_FALSE( read( menuPrice ) );

    RestaurantFixture stationCount;
    stationCount._listStation[0]._count = -1;
    SW_EXPECT_FALSE( read( stationCount ) );

    RestaurantFixture stationName;
    stationName._listStation[0]._station = sw::hashed_string{};
    SW_EXPECT_FALSE( read( stationName ) );

    RestaurantFixture satisfactionOver;
    satisfactionOver._listSatisfaction[0] = 1.5f;
    SW_EXPECT_FALSE( read( satisfactionOver ) );

    RestaurantFixture satisfactionNegative;
    satisfactionNegative._listSatisfaction[0] = -0.5f;
    SW_EXPECT_FALSE( read( satisfactionNegative ) );

    RestaurantFixture satisfactionLong;
    satisfactionLong._listSatisfaction = { 0.5f, 0.5f, 0.5f }; // 별점 창은 둘이다
    SW_EXPECT_FALSE( read( satisfactionLong ) );

    RestaurantFixture revenue;
    revenue._today._revenue = -1;
    SW_EXPECT_FALSE( read( revenue ) );

    RestaurantFixture arrivals;
    arrivals._today._arrivals = -1;
    SW_EXPECT_FALSE( read( arrivals ) );

    RestaurantFixture rating;
    rating._today._rating = 6.0f;
    SW_EXPECT_FALSE( read( rating ) );

    RestaurantFixture minutes;
    minutes._minutes = -1.0f;
    SW_EXPECT_FALSE( read( minutes ) );

    RestaurantFixture pending;
    pending._pendingSpoilageCost = -1;
    SW_EXPECT_FALSE( read( pending ) );

    RestaurantFixture nextID;
    nextID._nextCustomerID = 0;
    SW_EXPECT_FALSE( read( nextID ) );

    SW_EXPECT_NEAR( 5.0f, sw::test::ReflectedFieldRead::read<float32>( _simulation, kMinutesField ), 1.0e-5f );
    SW_EXPECT_EQUAL( int64( 10 ), _simulation.getStaff()[0]._dailyWage );
    SW_EXPECT_EQUAL( int64( 40 ), _simulation.getCustomers()[0]._price );
}

/**
 * @brief [RestaurantReadStateTest] 결함: 손님과 주문이 서로와 카탈로그에 맞는지 보지 않았다. 겹친 id · 자리, 없는 성향 · 요리, 자리 없이 앉은 손님, 다음 번호를 넘는 id, 최대를 넘는 품질, 요리를 기다리지 않는 손님의 주문(나르면 또 계산한다), 요리사 아닌 직원의 주문을 거절하고 식당을 둔다
 */
SW_TEST_CASE_F( RestaurantReadStateTest, RefusesBrokenLinks )
{
    SW_REQUIRE_TRUE( read( RestaurantFixture{} ) );

    RestaurantFixture idRepeated;
    idRepeated._listCustomer.push_back( idRepeated._listCustomer[0] );
    idRepeated._listCustomer[1]._seat = 1;
    SW_EXPECT_FALSE( read( idRepeated ) );

    RestaurantFixture seatRepeated;
    seatRepeated._listCustomer.push_back( seatRepeated._listCustomer[0] );
    seatRepeated._listCustomer[1]._id = 2;
    seatRepeated._nextCustomerID      = 3;
    SW_EXPECT_FALSE( read( seatRepeated ) );

    RestaurantFixture seatOutside;
    seatOutside._listCustomer[0]._seat = 4; // 설정의 자리는 넷이다
    SW_EXPECT_FALSE( read( seatOutside ) );

    RestaurantFixture seatedNowhere;
    seatedNowhere._listCustomer[0]._seat = -1;
    SW_EXPECT_FALSE( read( seatedNowhere ) );

    RestaurantFixture queuedOnSeat;
    queuedOnSeat._listOrder.clear();
    queuedOnSeat._listStaff[0]._taskCustomer = sw::RestaurantCustomer::kNoCustomer;
    queuedOnSeat._listCustomer[0]._state     = sw::CustomerState::Queued;
    SW_EXPECT_FALSE( read( queuedOnSeat ) );

    RestaurantFixture typeUnknown;
    typeUnknown._listCustomer[0]._typeID = "ghost";
    SW_EXPECT_FALSE( read( typeUnknown ) );

    RestaurantFixture dishUnknown;
    dishUnknown._listCustomer[0]._dishID = "stone";
    SW_EXPECT_FALSE( read( dishUnknown ) );

    RestaurantFixture idAhead;
    idAhead._nextCustomerID = 1;
    SW_EXPECT_FALSE( read( idAhead ) );

    RestaurantFixture qualityOver;
    qualityOver._listCustomer[0]._quality = 3; // 라멘의 품질은 둘까지다
    SW_EXPECT_FALSE( read( qualityOver ) );

    RestaurantFixture taskMissing;
    taskMissing._listStaff[0]._taskCustomer = 7;
    SW_EXPECT_FALSE( read( taskMissing ) );

    RestaurantFixture firedWorking;
    firedWorking._listStaff[0]._bHired = SW_FALSE;
    SW_EXPECT_FALSE( read( firedWorking ) );

    RestaurantFixture orderMissing;
    orderMissing._listOrder[0]._customerID = 7;
    SW_EXPECT_FALSE( read( orderMissing ) );

    RestaurantFixture orderOfPaid;
    orderOfPaid._listCustomer[0]._state = sw::CustomerState::Paid;
    orderOfPaid._listCustomer[0]._seat  = -1;
    SW_EXPECT_FALSE( read( orderOfPaid ) );

    RestaurantFixture orderDish;
    orderDish._listOrder[0]._dishID = "stone";
    SW_EXPECT_FALSE( read( orderDish ) );

    RestaurantFixture orderQuality;
    orderQuality._listOrder[0]._quality = 3;
    SW_EXPECT_FALSE( read( orderQuality ) );

    RestaurantFixture orderCookOutside;
    orderCookOutside._listOrder[0]._cook = 1;
    SW_EXPECT_FALSE( read( orderCookOutside ) );

    RestaurantFixture orderServer;
    orderServer._listStaff[0]._role = sw::StaffRole::Server;
    SW_EXPECT_FALSE( read( orderServer ) );

    RestaurantFixture orderReadyCooking;
    orderReadyCooking._listOrder[0]._bReady = SW_TRUE;
    SW_EXPECT_FALSE( read( orderReadyCooking ) );

    RestaurantFixture orderRemaining;
    orderRemaining._listOrder[0]._remaining = -1.0f;
    SW_EXPECT_FALSE( read( orderRemaining ) );

    // 카탈로그에 없는 요리의 메뉴 항목은 빠진 요리의 설정이다 — 버리고 읽는다(감사 A-6, 메뉴는 요리 id 로 짝짓는다)
    RestaurantFixture menuUnknown;
    menuUnknown._listMenu[1]._dishID = "stone";
    SW_EXPECT_TRUE( read( menuUnknown ) );

    RestaurantFixture menuRepeated;
    menuRepeated._listMenu[1]._dishID = "ramen";
    SW_EXPECT_FALSE( read( menuRepeated ) );

    RestaurantFixture stationRepeated;
    stationRepeated._listStation.push_back( stationRepeated._listStation[0] );
    SW_EXPECT_FALSE( read( stationRepeated ) );

    SW_EXPECT_EQUAL( 1u, _simulation.getCustomers()[0]._id );
    SW_EXPECT_EQUAL( size_t( 1 ), _simulation.getOrders().size() );
    SW_EXPECT_EQUAL( 0, _simulation.getOrders()[0]._cook );
}

/**
 * @brief [RestaurantReadStateTest] 결함: 재료 배치가 빈 이름, 음수 원가(먹이면 원가가 줄어든다), 남은 날 0 · -2(하루 지나면 상하지 않는 배치가 된다)를 받았다. 거절하고 재고를 둔다
 */
SW_TEST_CASE_F( RestaurantReadStateTest, RefusesBrokenBatches )
{
    SW_REQUIRE_TRUE( read( RestaurantFixture{} ) );

    RestaurantFixture nameEmpty;
    nameEmpty._listBatch[0]._itemID = sw::hashed_string{};
    SW_EXPECT_FALSE( read( nameEmpty ) );

    RestaurantFixture costNegative;
    costNegative._listBatch[0]._unitCost = -1;
    SW_EXPECT_FALSE( read( costNegative ) );

    RestaurantFixture countNegative;
    countNegative._listBatch[0]._count = -1;
    SW_EXPECT_FALSE( read( countNegative ) );

    RestaurantFixture daysZero;
    daysZero._listBatch[0]._daysLeft = 0;
    SW_EXPECT_FALSE( read( daysZero ) );

    RestaurantFixture daysBroken;
    daysBroken._listBatch[0]._daysLeft = -2;
    SW_EXPECT_FALSE( read( daysBroken ) );

    RestaurantFixture neverSpoils;
    neverSpoils._listBatch[0]._daysLeft = -1;
    SW_REQUIRE_TRUE( read( neverSpoils ) );
    SW_EXPECT_FALSE( _simulation.getStock().findEarliestExpiry( "noodle" ).has_value() );
}

/**
 * @brief [RestaurantReadStateTest] 결함: 시장이 음수 배율(`setPriceModifier` 는 거절한다)과 음수 날을 받았다. 기반 `ShopManager` 가 거절하고 상태를 둔다
 */
SW_TEST_CASE( RestaurantReadStateTestShop, ShopStateRefusesNegativePrices )
{
    const auto readFixture = []( float32 sellFactor, float32 buyModifier, float32 sellModifier, int32 daysSinceRestock, int32 dayCount )
    {
        sw::Archive written;
        written.writeFormatHeader( sw::ShopManager::kStateFormat );
        written << static_cast<uint32>( 1 );
        sw::StateIO::writeName( written, "market" );
        written << static_cast<uint32>( 0 ); // 재고
        written << static_cast<uint32>( 1 ); // 포화 품목
        sw::StateIO::writeName( written, "noodle" );
        written << sellFactor;
        written << static_cast<uint32>( 0 ); // 거절 분류
        written << buyModifier;
        written << sellModifier;
        written << daysSinceRestock;
        written << dayCount;
        written << static_cast<uint32>( 0 ); // 되사기
        const sw::ShopCatalog noShop{};
        const sw::ItemCatalog noItem{};
        sw::ShopManager       state{ noShop, noItem };
        return sw::StateBytesTestUtil::readFrom( written, state );
    };
    SW_EXPECT_TRUE( readFixture( 1.0f, 1.0f, 1.0f, 0, 0 ) ); // 형식은 맞다(모르는 가게는 버린다)
    SW_EXPECT_FALSE( readFixture( -1.0f, 1.0f, 1.0f, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 1.0f, -1.0f, 1.0f, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 1.0f, 1.0f, -1.0f, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 1.0f, 1.0f, 1.0f, -1, 0 ) );
    SW_EXPECT_FALSE( readFixture( 1.0f, 1.0f, 1.0f, 0, -1 ) );
}

/** @brief [RestaurantReadStateTest] 조리 중인 주문 수는 요리사가 맡았고 아직 덜 된 주문만 센다. 메뉴에 올리고 내리는 것은 메뉴에 있는 요리만 된다. */
SW_TEST_CASE_F( RestaurantReadStateTest, CountsCookingOrdersAndTogglesKnownDishes )
{
    SW_EXPECT_EQUAL( 0, _simulation.countCooking() ); // 빈 식당
    SW_REQUIRE_TRUE( read( RestaurantFixture{} ) );
    SW_EXPECT_EQUAL( 1, _simulation.countCooking() ); // 요리사가 맡은 주문 하나

    SW_EXPECT_TRUE( _simulation.setDishOnMenu( "soup", false ) );
    SW_EXPECT_TRUE( _simulation.setDishOnMenu( "soup", true ) );
    SW_EXPECT_FALSE( _simulation.setDishOnMenu( "pizza", false ) ); // 메뉴에 없는 요리
}

SW_TEST_FILE_END()
