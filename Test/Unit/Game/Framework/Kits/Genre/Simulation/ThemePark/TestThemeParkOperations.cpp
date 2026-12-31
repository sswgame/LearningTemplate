// ThemeParkOperationsTest — 재미꾼 · 고장 · 사고 뒤의 평가와 수리 · 줄과 표값 · 번식(nogpu, 에셋 없음). 시나리오 theme_park_* 가 게임 시간 수 분을 돌려 보던 규칙이다.
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulationTestAccess.h"
#include "Unit/Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkTestRules.h"

SW_TEST_FILE_BEGIN( TestThemeParkOperations )

using namespace sw;

namespace
{
    constexpr float32 kThemeParkOperationsStep         = 0.25f; ///< 규칙 줄의 fixedStep 과 같다
    constexpr int32   kThemeParkOperationsStepsPerTime = 4;     ///< 1 초의 걸음 수
    constexpr int64   kThemeParkOperationsCash         = 100000;

    /** @brief 정문에서 10 m 떨어진 곳에 놀이기구를 짓는 빈 공원입니다. */
    struct ThemeParkOperationsPark
    {
        Wallet              _wallet{};
        NavGrid             _walkGrid{}; ///< 장애물이 없는 공원
        ThemeParkSimulation _park{};

        explicit ThemeParkOperationsPark( const ThemeParkRules& settings )
        {
            _wallet.add( settings._currency, kThemeParkOperationsCash );
            SW_REQUIRE_TRUE( _park.initialize( settings, _wallet, _walkGrid ) );
        }

        static ParkRide makeRide( int32 capacity, int64 cycleSeconds )
        {
            ParkRide ride;
            ride._id        = hashed_string( "carousel" );
            ride._capacity  = capacity;
            ride._cycleTime = Duration::fromSeconds( cycleSeconds );
            ride._entrance  = float3{ 10.0f, 0.0f, 0.0f };
            return ride;
        }

        void admit( int32 guestCount )
        {
            for ( int32 guest = 0; guest < guestCount; ++guest )
            {
                SW_REQUIRE_TRUE( ThemeParkSimulationTestAccess::admitGuest( _park, 50, 0.0f, 10.0f, 1.0f ) );
            }
        }

        void step() { _park.update( GameSeconds{ kThemeParkOperationsStep } ); }

        void run( int32 seconds )
        {
            for ( int32 stepIndex = 0; stepIndex < seconds * kThemeParkOperationsStepsPerTime; ++stepIndex )
            {
                step();
            }
        }

        size_t getQueueLength() const { return _park.getRides()[0]._listQueue.size(); }
    };

    ThemeParkRules makeRulesWithoutArrivals()
    {
        ThemeParkRules settings         = ThemeParkTestRules::make();
        settings._guestArrivalPerMinute = 0.0f;
        return settings;
    }

    /** @brief 손님 열이 한 줄에 선 공원을 1 분 돌린 뒤의 평균 기분을 @p outHappiness 에 적습니다. */
    void measureQueueHappiness( bool bEntertainer, float32& outHappiness )
    {
        ThemeParkOperationsPark test( makeRulesWithoutArrivals() );
        SW_REQUIRE_TRUE( test._park.buildRide( ThemeParkOperationsPark::makeRide( 1, 1000 ), 0 ) == 0 ); // 한 명이 타면 나머지는 줄에 남는다
        if ( bEntertainer )
            SW_REQUIRE_TRUE( test._park.hireStaff( ParkStaffRole::Entertainer ) );
        SW_EXPECT_EQUAL( bEntertainer ? size_t( 1 ) : size_t( 0 ), test._park.getStaff().size() );
        test.admit( 10 );
        test.run( 60 );
        SW_EXPECT_TRUE( test._park.getGuestCount() >= 5 );
        outHappiness = test._park.getAverageHappiness();
    }
} // namespace

/** @brief [ThemeParkOperationsTest] 재미꾼이 줄을 돋운 공원의 평균 기분은 재미꾼 없는 같은 공원보다 높다 */
SW_TEST_CASE( ThemeParkOperationsTest, EntertainerLiftsTheQueue )
{
    float32 plain           = 1.0f;
    float32 withEntertainer = 0.0f;
    measureQueueHappiness( false, plain );
    measureQueueHappiness( true, withEntertainer );
    SW_EXPECT_TRUE( withEntertainer >= plain + 0.01f );
}

/** @brief [ThemeParkOperationsTest] 걷기 · 줄 · 줄 포기 · 재미꾼 · 평가는 한 스레드로 돌든 워커로 나누든 상태 바이트가 같다 */
SW_TEST_CASE( ThemeParkOperationsTest, WorkersGiveTheSameStateBytes )
{
    ThemeParkRules settings = ThemeParkTestRules::make();
    settings._queuePatience = 8.0f;
    ThemeParkOperationsPark serial( settings );
    ThemeParkOperationsPark worker( settings );
    for ( ThemeParkOperationsPark* pTest : { &serial, &worker } )
    {
        ParkRide far  = ThemeParkOperationsPark::makeRide( 4, 5 );
        far._entrance = float3{ -14.0f, 0.0f, 6.0f };
        SW_REQUIRE_TRUE( pTest->_park.buildRide( ThemeParkOperationsPark::makeRide( 2, 6 ), 0 ) == 0 );
        SW_REQUIRE_TRUE( pTest->_park.buildRide( far, 0 ) == 1 );
        SW_REQUIRE_TRUE( pTest->_park.hireStaff( ParkStaffRole::Entertainer ) );
        pTest->admit( 100 );
    }
    bool bQueued = false;
    for ( int32 stepIndex = 0; stepIndex < 30 * kThemeParkOperationsStepsPerTime; ++stepIndex )
    {
        serial.step();
        {
            const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
            worker.step();
        }
        bQueued = bQueued || serial.getQueueLength() > 0;
        SW_REQUIRE_TRUE( StateBytesTestUtil::hasSameState( serial._park, worker._park ) );
    }
    SW_EXPECT_TRUE( bQueued );
}

/** @brief [ThemeParkOperationsTest] 한 바퀴 고장 확률이 10% 인 공원은 손님이 이어서 오면 게임 시간 20 분 안에 고장이 난다 */
SW_TEST_CASE( ThemeParkOperationsTest, OccasionalBreakdownHappens )
{
    constexpr int32 kStepLimit    = 20 * 60 * kThemeParkOperationsStepsPerTime;
    ThemeParkRules  settings      = ThemeParkTestRules::make();
    settings._rideBreakdownChance = 0.1f;
    ThemeParkOperationsPark test( settings );
    SW_REQUIRE_TRUE( test._park.buildRide( ThemeParkOperationsPark::makeRide( 8, 5 ), 0 ) == 0 );
    for ( int32 stepIndex = 0; stepIndex < kStepLimit && test._park.getRides()[0]._breakdownCount == 0; ++stepIndex )
    {
        test.step();
    }
    SW_EXPECT_TRUE( test._park.getRides()[0]._breakdownCount >= 1 );
}

/** @brief [ThemeParkOperationsTest] 사고는 평가를 크게 깎고 고장으로 남으며, 뒤에 고용한 정비공이 닿아야 정비공의 수리로 센다 */
SW_TEST_CASE( ThemeParkOperationsTest, AccidentDropsTheRatingUntilAMechanicRepairs )
{
    ThemeParkRules settings      = makeRulesWithoutArrivals();
    settings._inspectionInterval = Duration::fromSeconds( 1 );
    settings._accidentChance     = 1.0f;
    ThemeParkOperationsPark test( settings );
    SW_REQUIRE_TRUE( test._park.buildRide( ThemeParkOperationsPark::makeRide( 16, 40 ), 0 ) == 0 );
    test.admit( 1 );
    test.step();
    SW_EXPECT_EQUAL( uint32( 0 ), test._park.getAccidentCount() );
    SW_EXPECT_TRUE( test._park.getParkRating() >= 600 ); // 바탕 200 + 기분 0.7 x 600 + 놀이기구 25

    for ( int32 stepIndex = 0; stepIndex < 30 * kThemeParkOperationsStepsPerTime && test._park.getAccidentCount() == 0; ++stepIndex )
    {
        test.step();
    }
    SW_REQUIRE_EQUAL( uint32( 1 ), test._park.getAccidentCount() );
    SW_EXPECT_TRUE( test._park.getParkRating() <= 450 );
    SW_EXPECT_TRUE( test._park.getRides()[0]._breakdownCount >= 1 );
    SW_EXPECT_EQUAL( uint32( 0 ), test._park.getMechanicRepairCount() );

    SW_REQUIRE_TRUE( test._park.hireStaff( ParkStaffRole::Mechanic ) );
    test.run( 10 ); // 정문에서 10 m 를 3 m/s 로 걷는다
    SW_EXPECT_EQUAL( uint32( 1 ), test._park.getMechanicRepairCount() );
}

/** @brief [ThemeParkOperationsTest] 모두 닫힌 공원의 손님은 탈 것이 없다고 생각하고, 열면 운행하는 동안 줄이 섰다가 다음 운행이 정원만큼 태워 표값을 벌며, 줄이 있을 때 닫으면 줄이 흩어진다 */
SW_TEST_CASE( ThemeParkOperationsTest, QueueFormsBoardsAndScatters )
{
    constexpr int32         kStepLimit = 120 * kThemeParkOperationsStepsPerTime;
    const ThemeParkRules    settings   = makeRulesWithoutArrivals();
    ThemeParkOperationsPark test( settings );
    ParkRide                ride = ThemeParkOperationsPark::makeRide( 16, 40 );
    ride._price                  = 4;
    ride._runningCostPerMinute   = 0;
    SW_REQUIRE_TRUE( test._park.buildRide( ride, 0 ) == 0 );
    test._park.setRideOpen( 0, false );
    test.admit( 1 );
    test.step();
    SW_EXPECT_EQUAL( uint32( 1 ), test._park.countGuestsThinking( ParkGuestThought::NothingToRide ) );
    SW_EXPECT_EQUAL( size_t( 0 ), test.getQueueLength() );

    const int64 cashBefore = test._wallet.getBalance( settings._currency );
    test._park.setRideOpen( 0, true );
    for ( int32 stepIndex = 0; stepIndex < kStepLimit && test._park.getRides()[0]._listRider.empty(); ++stepIndex )
    {
        test.step();
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), test._park.getRides()[0]._listRider.size() );
    test.admit( 7 );
    test.run( 10 );
    SW_EXPECT_EQUAL( size_t( 7 ), test.getQueueLength() ); // 40 초 운행 동안 줄이 선다
    for ( int32 stepIndex = 0; stepIndex < kStepLimit && test._park.getRides()[0]._listRider.size() < 7; ++stepIndex )
    {
        test.step();
    }
    SW_EXPECT_EQUAL( size_t( 7 ), test._park.getRides()[0]._listRider.size() ); // 정원 16 이라 다음 운행이 모두 태운다
    SW_EXPECT_EQUAL( cashBefore + 8 * 4, test._wallet.getBalance( settings._currency ) );

    test.run( 10 ); // 먼저 내린 손님이 다시 줄 선다
    SW_REQUIRE_TRUE( test.getQueueLength() >= 1 );
    test._park.setRideOpen( 0, false );
    SW_EXPECT_EQUAL( size_t( 0 ), test.getQueueLength() );
}

/** @brief [ThemeParkOperationsTest] 넓은 우리를 손보고 사육사를 두면 동물이 늘고 탈출하지 않는다 */
SW_TEST_CASE( ThemeParkOperationsTest, TendedExhibitBreeds )
{
    ThemeParkRules settings = makeRulesWithoutArrivals();
    settings._breedTime     = Duration::fromSeconds( 20 );
    settings._escapeTime    = Duration::fromSeconds( 45 );
    settings._welfareRate   = 0.03f;
    ThemeParkOperationsPark test( settings );
    ParkExhibit             meadow;
    meadow._area             = 168.0f;
    meadow._spacePerAnimal   = 30.0f;
    meadow._animalCount      = 2;
    meadow._maxAnimals       = 5;
    meadow._habitat._water   = 0.1f;
    meadow._preferred._water = 0.3f;
    SW_REQUIRE_TRUE( test._park.buildExhibit( ThemeParkOperationsPark::makeRide( 16, 30 ), meadow, 0 ) == 0 );
    const int64 cashBefore = test._wallet.getBalance( settings._currency );
    SW_REQUIRE_TRUE( test._park.improveHabitat( 0 ) );
    SW_EXPECT_EQUAL( cashBefore - settings._habitatImproveCost, test._wallet.getBalance( settings._currency ) );
    SW_REQUIRE_TRUE( test._park.hireStaff( ParkStaffRole::Zookeeper ) );
    test.run( 60 );
    SW_EXPECT_TRUE( test._park.getBirthCount() >= 1 );
    SW_EXPECT_TRUE( test._park.getExhibits()[0]._animalCount >= 3 );
    SW_EXPECT_EQUAL( uint32( 0 ), test._park.getEscapeCount() );
}

SW_TEST_FILE_END()
