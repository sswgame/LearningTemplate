#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Time/RateAccumulator.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulationTestAccess.h"
#include "Unit/Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkTestRules.h"

SW_TEST_FILE_BEGIN( TestThemeParkReadState )

// ThemeParkReadStateTest — 놀이공원 상태 바이트의 신뢰 경계: 음수 · 범위 밖 값, 손님과 맞지 않는 줄과 탑승자를 거절하고 공원을 그대로 둔다.
// 꾸민 바이트의 리플렉션 칸은 공원 하나의 칸을 바꿔 코덱으로 쓰고, 입장료 · 운행 시간 · 타이머 손 본문만 `writeState` 형식을 손으로 적는다. 칸마다 맞는 값을 기본으로 두고 한 칸씩 망가뜨린다.

namespace
{
    // ThemeParkSimulation 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const char* kFieldStepCount = "_stepCount";

    sw::ParkStepCount getStepCount( const sw::ThemeParkSimulation& park )
    {
        return sw::test::ReflectedFieldRead::readReference<sw::ParkStepCount>( park, kFieldStepCount );
    }

    /** @brief 놀이기구 하나,줄 선 손님 1 번, 타고 있는 손님 2 번인 공원을 꾸밉니다. */
    struct ThemeParkFixture
    {
        sw::vector<sw::ParkRide>  _listRide{};
        sw::vector<sw::ParkGuest> _listGuest{};
        float32                   _arrival{ 0.0f };
        float32                   _runningCost{ 0.5f };
        uint64                    _stepTicks{ 40 };
        int32                     _entryFee{ 0 };
        int32                     _parkRating{ 500 };
        uint32                    _nextGuestID{ 3 };
        uint32                    _totalVisitorCount{ 2 };

        ThemeParkFixture()
        {
            sw::ParkRide ride;
            ride._id = "wheel";
            ride._listQueue.push_back( 1 );
            ride._listRider.push_back( 2 );
            _listRide.push_back( ride );

            sw::ParkGuest queuing;
            queuing._id              = 1;
            queuing._cash            = 10;
            queuing._targetRideIndex = 0;
            queuing._state           = sw::ParkGuestState::Queuing;
            queuing._needs._listValue.resize( 3 );
            queuing._needs._listValue[0]._id    = sw::ParkGuest::getHappinessName();
            queuing._needs._listValue[0]._value = 0.7f;
            queuing._needs._listValue[1]._id    = sw::ParkGuest::getNauseaName();
            queuing._needs._listValue[2]._id    = sw::ParkGuest::getEnergyName();
            queuing._needs._listValue[2]._value = 1.0f;
            _listGuest.push_back( queuing );

            sw::ParkGuest riding = queuing;
            riding._id           = 2;
            riding._state        = sw::ParkGuestState::Riding;
            _listGuest.push_back( riding );
        }

        bool readInto( sw::ThemeParkSimulation& inoutPark ) const
        {
            sw::Archive written;
            // 리플렉션 상태 칸(놀이기구 · 손님 · 경과 · 평가 · 손님 번호 · 방문 수 · 운영비 누적 · 걸음 타이머 · 난수)은 공원 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다(머리 · 칸 순서 · 열거 폭을 베끼지 않는다).
            // 그 뒤 손 본문(입장료, 도착 누적)은 리플렉션 밖이라 남긴다
            sw::ThemeParkSimulation   reflected;
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::ParkRide>>( reflected, "_listRide" )   = _listRide;
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::ParkGuest>>( reflected, "_listGuest" ) = _listGuest;
            sw::test::ReflectedFieldRead::edit<sw::ParkStepCount>( reflected, "_stepCount" )              = sw::ParkStepCount{ _stepTicks };
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_parkRating" )                    = _parkRating;
            sw::test::ReflectedFieldRead::edit<sw::IDAllocator<uint32>>( reflected, "_guestIDAllocator" ).restore( _nextGuestID );
            sw::test::ReflectedFieldRead::edit<uint32>( reflected, "_totalVisitorCount" )                  = _totalVisitorCount;
            sw::test::ReflectedFieldRead::edit<sw::RateAccumulator>( reflected, "_runningCost" )._fraction = _runningCost;
            sw::test::ReflectedFieldRead::edit<sw::DeterministicRandom32>( reflected, "_random" )          = sw::DeterministicRandom32( 9u );
            sw::StateIO io( written );
            io.reflected( reflected );
            written << _entryFee;
            written << _arrival;
            return sw::StateBytesTestUtil::readFrom( written, inoutPark );
        }
    };

    /** @brief 결정성 테스트의 판 하나입니다. 공원과 빌려 준 지갑을 함께 싣는다 — 지갑은 공원 밖이라 공원 바이트에 없다. */
    struct ThemeParkRun
    {
        sw::Wallet              _wallet{};
        sw::NavGrid             _walkGrid{}; ///< 장애물이 없는 공원
        sw::ThemeParkSimulation _park{};

        SW_DECLARE_STATE_IO( sw::StateReadMode::InPlace )
        {
            io.value( _park );
            io.value( _wallet );
        }
    };

    struct ThemeParkReadStateTest
    {
        sw::Wallet              _wallet{};
        sw::NavGrid             _walkGrid{}; ///< 장애물이 없는 공원
        sw::ThemeParkSimulation _park{};

        ThemeParkReadStateTest()
        {
            _wallet.add( sw::ThemeParkTestRules::make()._currency, 100000 );
            SW_REQUIRE_TRUE( _park.initialize( sw::ThemeParkTestRules::make(), _wallet, _walkGrid ) );
        }
    };
} // namespace

/**
 * @brief [ThemeParkReadStateTest] 돌아간 실제 공원은 왕복하고, 형식에 맞게 꾸민 공원도 읽힌다
 */
SW_TEST_CASE_F( ThemeParkReadStateTest, RealAndCraftedStatesRead )
{
    sw::ParkRide ride;
    ride._id        = "wheel";
    ride._capacity  = 2;
    ride._cycleTime = sw::Duration::fromSeconds( 4 );
    SW_REQUIRE_EQUAL( 0, _park.buildRide( ride, 10 ) );
    for ( int32 guestIndex = 0; guestIndex < 6; ++guestIndex )
    {
        SW_REQUIRE_TRUE( sw::ThemeParkSimulationTestAccess::admitGuest( _park, 50, 0.0f, 9.0f, 0.9f ) );
    }
    for ( int32 frame = 0; frame < 40; ++frame )
    {
        _park.update( sw::GameSeconds{ 0.5f } );
    }

    sw::Archive written;
    _park.writeState( written );
    sw::ThemeParkSimulation restored;
    SW_REQUIRE_TRUE( restored.initialize( sw::ThemeParkTestRules::make(), _wallet, _walkGrid ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( _park.getGuests().size(), restored.getGuests().size() );
    SW_EXPECT_EQUAL( _park.getTotalVisitorCount(), restored.getTotalVisitorCount() );

    SW_REQUIRE_TRUE( ThemeParkFixture{}.readInto( _park ) );
    SW_EXPECT_EQUAL( size_t( 2 ), _park.getGuests().size() );
}

SW_TEST_CASE( ThemeParkSimulationTest, BrokenRideStopsBoardingAndCostsRepair )
{
    sw::ThemeParkRules settings   = sw::ThemeParkTestRules::make();
    settings._rideBreakdownChance = 1.0f;
    settings._rideRepairTime      = sw::Duration::fromSeconds( 10000 );
    settings._rideRepairCost      = 100;
    ThemeParkRun run;
    run._wallet.add( settings._currency, 100000 );
    SW_REQUIRE_TRUE( run._park.initialize( settings, run._wallet, run._walkGrid ) );
    sw::ParkRide wheel;
    wheel._id        = "wheel";
    wheel._cycleTime = sw::Duration::fromSeconds( 2 );
    wheel._entrance  = sw::float3{ 10.0f, 0.0f, 0.0f };
    SW_REQUIRE_TRUE( run._park.buildRide( wheel, 0 ) == 0 );
    SW_REQUIRE_TRUE( sw::ThemeParkSimulationTestAccess::admitGuest( run._park, 50, 0.0f, 10.0f, 1.0f ) );
    for ( int32 step = 0; step < 400; ++step )
    {
        run._park.update( sw::GameSeconds{ 0.5f } );
    }

    const sw::ParkRide& ride = run._park.getRides()[0];
    SW_EXPECT_EQUAL( uint32( 1 ), ride._breakdownCount ); // 정비가 끝나기 전에는 다시 태우지 않아 한 번뿐이다
    SW_EXPECT_TRUE( ride.isBroken() );
}

/**
 * @brief [ThemeParkReadStateTest] 결정성: 놀이기구 둘에 손님 도착(난수) · 직접 입장 · 줄 · 탑승 · 가격 바꾸기 · 닫고 열기를 걸음 번호로 돌린 공원은 같은 바이트를 내고, 중간에 쓰고 읽은 공원도 같게 이어 돈다
 */
SW_TEST_CASE( ThemeParkSimulationTest, ParkDeterminism )
{
    const auto setup = []( ThemeParkRun& run )
    {
        const sw::ThemeParkRules settings = sw::ThemeParkTestRules::make();
        run._wallet.add( settings._currency, 100000 );
        return run._park.initialize( settings, run._wallet, run._walkGrid );
    };
    const auto step = []( ThemeParkRun& run, int32 stepIndex )
    {
        sw::ThemeParkSimulation& park = run._park;
        if ( stepIndex == 0 )
        {
            sw::ParkRide wheel;
            wheel._id        = "wheel";
            wheel._capacity  = 4;
            wheel._cycleTime = sw::Duration::fromSeconds( 6 );
            wheel._entrance  = sw::float3{ 10.0f, 0.0f, 0.0f };
            sw::ParkRide coaster;
            coaster._id         = "coaster";
            coaster._excitement = 7.0f;
            coaster._intensity  = 6.0f;
            coaster._nausea     = 4.0f;
            coaster._capacity   = 8;
            coaster._cycleTime  = sw::Duration::fromSeconds( 12 );
            coaster._entrance   = sw::float3{ -20.0f, 0.0f, 15.0f };
            (void)park.buildRide( wheel, 10 );
            (void)park.buildRide( coaster, 50 );
        }
        if ( stepIndex % 5 == 2 )
            (void)sw::ThemeParkSimulationTestAccess::admitGuest( park, 20 + stepIndex % 40, 0.0f, 3.0f + static_cast<float32>( stepIndex % 6 ), 0.5f );
        if ( stepIndex == 50 )
            park.setRidePrice( 1, 8 );
        if ( stepIndex == 80 )
            park.setRideOpen( 1, false );
        if ( stepIndex == 130 )
            park.setRideOpen( 1, true );
        park.update( sw::GameSeconds{ 0.5f } );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<ThemeParkRun>( setup, step, 200 ) );
}

/**
 * @brief [ThemeParkReadStateTest] 결함: 목표 없이 줄 선 손님은 `updateGuests` 가 놀이기구 표의 범위 밖을 읽었다. 없는 손님 · 겹친 손님 · 다른 놀이기구의 손님이 든 줄, 목록에 없는 탑승 손님, 정렬되지 않은 손님(이분 탐색이 깨진다)도 받았다. 거절하고 공원을 둔다
 */
SW_TEST_CASE_F( ThemeParkReadStateTest, RefusesBrokenLinks )
{
    SW_REQUIRE_TRUE( ThemeParkFixture{}.readInto( _park ) );

    ThemeParkFixture queuingNoTarget;
    queuingNoTarget._listGuest[0]._targetRideIndex = -1;
    SW_EXPECT_FALSE( queuingNoTarget.readInto( _park ) );

    ThemeParkFixture targetOutside;
    targetOutside._listGuest[0]._targetRideIndex = 1;
    SW_EXPECT_FALSE( targetOutside.readInto( _park ) );

    ThemeParkFixture queueMissing;
    queueMissing._listRide[0]._listQueue = { 7 };
    SW_EXPECT_FALSE( queueMissing.readInto( _park ) );

    ThemeParkFixture queueRepeated;
    queueRepeated._listRide[0]._listQueue = { 1, 1 };
    SW_EXPECT_FALSE( queueRepeated.readInto( _park ) );

    ThemeParkFixture queueAndRider;
    queueAndRider._listRide[0]._listQueue = { 2 };
    SW_EXPECT_FALSE( queueAndRider.readInto( _park ) );

    ThemeParkFixture notInQueue;
    notInQueue._listRide[0]._listQueue.clear();
    SW_EXPECT_FALSE( notInQueue.readInto( _park ) );

    ThemeParkFixture notRiding;
    notRiding._listRide[0]._listRider.clear();
    SW_EXPECT_FALSE( notRiding.readInto( _park ) );

    ThemeParkFixture walkingInQueue;
    walkingInQueue._listGuest[0]._state = sw::ParkGuestState::Walking;
    SW_EXPECT_FALSE( walkingInQueue.readInto( _park ) );

    ThemeParkFixture guestsUnsorted;
    guestsUnsorted._listGuest[0]._id = 2;
    guestsUnsorted._listGuest[1]._id = 1;
    SW_EXPECT_FALSE( guestsUnsorted.readInto( _park ) );

    ThemeParkFixture guestsRepeated;
    guestsRepeated._listGuest[1]._id = 1;
    SW_EXPECT_FALSE( guestsRepeated.readInto( _park ) );

    ThemeParkFixture guestAhead;
    guestAhead._nextGuestID = 2;
    SW_EXPECT_FALSE( guestAhead.readInto( _park ) );

    SW_EXPECT_EQUAL( size_t( 2 ), _park.getGuests().size() );
    SW_EXPECT_EQUAL( 0, _park.getGuests()[0]._targetRideIndex );
}

/**
 * @brief [ThemeParkReadStateTest] 결함: 놀이기구와 손님의 값 범위를 보지 않았다. 정원 0(예상 대기가 0 나누기), 음수 요금 · 운영비 · 입장료(돈이 거꾸로 간다), 정원을 넘는 탑승, 0..1 밖의 기분, 음수 돈, 뒤집힌 강도, 범위 밖 평가 · 시간 · 누적을 거절하고 공원을 둔다
 */
SW_TEST_CASE_F( ThemeParkReadStateTest, RefusesOutOfRangeValues )
{
    SW_REQUIRE_TRUE( ThemeParkFixture{}.readInto( _park ) );

    ThemeParkFixture capacityZero;
    capacityZero._listRide[0]._capacity = 0;
    SW_EXPECT_FALSE( capacityZero.readInto( _park ) );

    ThemeParkFixture ridersOver;
    ridersOver._listRide[0]._capacity = 1;
    ridersOver._listGuest[0]._state   = sw::ParkGuestState::Riding;
    ridersOver._listRide[0]._listQueue.clear();
    ridersOver._listRide[0]._listRider = { 1, 2 };
    SW_EXPECT_FALSE( ridersOver.readInto( _park ) );

    ThemeParkFixture cycleZero;
    cycleZero._listRide[0]._cycleTime = sw::Duration::zero();
    SW_EXPECT_FALSE( cycleZero.readInto( _park ) );

    ThemeParkFixture priceNegative;
    priceNegative._listRide[0]._price = -1;
    SW_EXPECT_FALSE( priceNegative.readInto( _park ) );

    ThemeParkFixture runningNegative;
    runningNegative._listRide[0]._runningCostPerMinute = -1;
    SW_EXPECT_FALSE( runningNegative.readInto( _park ) );

    ThemeParkFixture ratingNegative;
    ratingNegative._listRide[0]._excitement = -1.0f;
    SW_EXPECT_FALSE( ratingNegative.readInto( _park ) );

    ThemeParkFixture openBroken;
    openBroken._listRide[0]._bOpen = 2;
    SW_EXPECT_FALSE( openBroken.readInto( _park ) );

    ThemeParkFixture rideNoName;
    rideNoName._listRide[0]._id = sw::hashed_string{};
    SW_EXPECT_FALSE( rideNoName.readInto( _park ) );

    ThemeParkFixture feeNegative;
    feeNegative._entryFee = -1;
    SW_EXPECT_FALSE( feeNegative.readInto( _park ) );

    ThemeParkFixture cashNegative;
    cashNegative._listGuest[0]._cash = -1;
    SW_EXPECT_FALSE( cashNegative.readInto( _park ) );

    ThemeParkFixture happinessOver;
    happinessOver._listGuest[0]._needs._listValue[0]._value = 1.5f;
    SW_EXPECT_FALSE( happinessOver.readInto( _park ) );

    ThemeParkFixture nauseaNegative;
    nauseaNegative._listGuest[0]._needs._listValue[1]._value = -0.5f;
    SW_EXPECT_FALSE( nauseaNegative.readInto( _park ) );

    ThemeParkFixture energyOver;
    energyOver._listGuest[0]._needs._listValue[2]._value = 1.5f;
    SW_EXPECT_FALSE( energyOver.readInto( _park ) );

    ThemeParkFixture needMissing;
    needMissing._listGuest[0]._needs._listValue.pop_back();
    SW_EXPECT_FALSE( needMissing.readInto( _park ) );

    ThemeParkFixture intensityFlipped;
    intensityFlipped._listGuest[0]._minIntensity = 7.0f;
    SW_EXPECT_FALSE( intensityFlipped.readInto( _park ) );

    ThemeParkFixture parkRatingOver;
    parkRatingOver._parkRating = 1000;
    SW_EXPECT_FALSE( parkRatingOver.readInto( _park ) );

    ThemeParkFixture arrivalNegative;
    arrivalNegative._arrival = -1.0f;
    SW_EXPECT_FALSE( arrivalNegative.readInto( _park ) );

    ThemeParkFixture costHuge;
    costHuge._runningCost = 1.0e20f;
    SW_EXPECT_FALSE( costHuge.readInto( _park ) );

    ThemeParkFixture visitorsFewer;
    visitorsFewer._totalVisitorCount = 1;
    SW_EXPECT_FALSE( visitorsFewer.readInto( _park ) );

    SW_EXPECT_EQUAL( 500, _park.getParkRating() );
    SW_EXPECT_EQUAL( 10, _park.getGuests()[0]._cash );
    SW_EXPECT_EQUAL( uint64{ 40 }, getStepCount( _park ).getTicks() );
}

/** @brief [ThemeParkSimulationTest] 나누는 칸이 0 인 설정 · 하한이 상한보다 큰 설정은 공원을 열지 않는다 — 받으면 도착률이 NaN 이 되어 공원이 조용히 멈춘다(감사 K-4) */
SW_TEST_CASE( ThemeParkSimulationTest, RejectsZeroDivisorSettings )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" ); // 0 인 나누는 칸 · 씨앗은 Min 밖이다
    SW_EXPECT_LOG( "ThemePark.RefusedSettings" );   // 하한이 상한보다 크다
    sw::Wallet              wallet;
    const sw::NavGrid       walkGrid{};
    sw::ThemeParkSimulation park;
    sw::ThemeParkRules      zeroFee = sw::ThemeParkTestRules::make();
    zeroFee._noArrivalEntryFee      = 0.0f;
    SW_EXPECT_FALSE( park.initialize( zeroFee, wallet, walkGrid ) );
    sw::ThemeParkRules zeroScale  = sw::ThemeParkTestRules::make();
    zeroScale._arrivalRatingScale = 0.0f;
    SW_EXPECT_FALSE( park.initialize( zeroScale, wallet, walkGrid ) );
    sw::ThemeParkRules swappedCash = sw::ThemeParkTestRules::make();
    swappedCash._guestCashMin      = 100;
    swappedCash._guestCashMax      = 10;
    SW_EXPECT_FALSE( park.initialize( swappedCash, wallet, walkGrid ) );
    sw::ThemeParkRules noSeed = sw::ThemeParkTestRules::make();
    noSeed._randomSeed        = 0; // 씨앗 없는 설정 — 코드가 지어낸 씨앗으로 돌지 않는다
    SW_EXPECT_FALSE( park.initialize( noSeed, wallet, walkGrid ) );
    SW_EXPECT_TRUE( park.initialize( sw::ThemeParkTestRules::make(), wallet, walkGrid ) );
}

/** @brief [ThemeParkSimulationTest] 청소부는 내린 손님이 버린 쓰레기를 치우고, 정비공은 고장 난 놀이기구의 남은 수리 시간을 줄인다 */
SW_TEST_CASE( ThemeParkSimulationTest, StaffCleanLitterAndShortenRepair )
{
    sw::ThemeParkRules settings   = sw::ThemeParkTestRules::make();
    settings._litterChance        = 1.0f;
    settings._rideBreakdownChance = 1.0f;
    settings._rideRepairTime      = sw::Duration::fromSeconds( 1000 );
    settings._mechanicRepairScale = 0.0f;
    ThemeParkRun run;
    run._wallet.add( settings._currency, 100000 );
    SW_REQUIRE_TRUE( run._park.initialize( settings, run._wallet, run._walkGrid ) );
    sw::ParkRide wheel;
    wheel._id        = "wheel";
    wheel._cycleTime = sw::Duration::fromSeconds( 2 );
    wheel._entrance  = sw::float3{ 10.0f, 0.0f, 0.0f };
    SW_REQUIRE_TRUE( run._park.buildRide( wheel, 0 ) == 0 );
    SW_REQUIRE_TRUE( run._park.hireStaff( sw::ParkStaffRole::Handyman ) );
    SW_REQUIRE_TRUE( run._park.hireStaff( sw::ParkStaffRole::Mechanic ) );
    SW_REQUIRE_TRUE( sw::ThemeParkSimulationTestAccess::admitGuest( run._park, 50, 0.0f, 10.0f, 1.0f ) );
    for ( int32 step = 0; step < 200; ++step )
    {
        run._park.update( sw::GameSeconds{ 0.5f } );
    }
    SW_EXPECT_TRUE( run._park.getLitterCleanedCount() >= 1 );
    SW_EXPECT_TRUE( run._park.getRides()[0]._breakdownCount >= 1 );
    SW_EXPECT_FALSE( run._park.getRides()[0].isBroken() && run._park.getRides()[0]._bMechanicArrived == SW_FALSE );
}

/** @brief [ThemeParkSimulationTest] 결함: 겹침을 자리로 봐, 입구 한 점에 쌓인 쓰레기 여럿을 청소부 한 명만 맡고 나머지는 섰다. 같은 자리의 쓰레기도 청소부마다 하나씩 맡는다 */
SW_TEST_CASE( ThemeParkSimulationTest, HandymenShareLitterAtOneSpot )
{
    ThemeParkRun run;
    SW_REQUIRE_TRUE( run._park.initialize( sw::ThemeParkTestRules::make(), run._wallet, run._walkGrid ) );
    SW_REQUIRE_TRUE( run._park.hireStaff( sw::ParkStaffRole::Handyman ) );
    SW_REQUIRE_TRUE( run._park.hireStaff( sw::ParkStaffRole::Handyman ) );
    const sw::float3 gate = run._park.getSettings()._gatePosition;
    const sw::float3 spot = gate + sw::float3{ 10.0f, 0.0f, 0.0f };
    sw::test::ReflectedFieldRead::edit<sw::vector<sw::float3>>( run._park, "_listLitter" ).assign( 3, spot );

    run._park.update( sw::GameSeconds{ 0.5f } );
    SW_REQUIRE_EQUAL( size_t( 2 ), run._park.getStaff().size() );
    SW_EXPECT_TRUE( run._park.getStaff()[0]._position._x > gate._x );
    SW_EXPECT_TRUE( run._park.getStaff()[1]._position._x > gate._x );
}

/** @brief [ThemeParkSimulationTest] 결함: 정비공 · 재미꾼 · 사육사가 모두 같은 대상으로 몰렸다. 같은 일을 하는 직원은 서로 다른 놀이기구로 간다 */
SW_TEST_CASE( ThemeParkSimulationTest, SameRoleStaffSpreadOverRides )
{
    sw::ThemeParkRules settings   = sw::ThemeParkTestRules::make();
    settings._mechanicRepairScale = 1.0f;
    ThemeParkRun run;
    run._wallet.add( settings._currency, 100000 );
    SW_REQUIRE_TRUE( run._park.initialize( settings, run._wallet, run._walkGrid ) );
    sw::ParkRide east;
    east._id       = "east";
    east._entrance = settings._gatePosition + sw::float3{ 30.0f, 0.0f, 0.0f };
    sw::ParkRide west;
    west._id       = "west";
    west._entrance = settings._gatePosition + sw::float3{ -30.0f, 0.0f, 0.0f };
    SW_REQUIRE_TRUE( run._park.buildExhibit( east, sw::ParkExhibit{}, 0 ) == 0 );
    SW_REQUIRE_TRUE( run._park.buildExhibit( west, sw::ParkExhibit{}, 0 ) == 1 );
    for ( sw::ParkRide& ride : sw::test::ReflectedFieldRead::edit<sw::vector<sw::ParkRide>>( run._park, "_listRide" ) )
    {
        ride._repairTimer.start( sw::Duration::fromSeconds( 1000 ) );
    }
    for ( const sw::ParkStaffRole role : { sw::ParkStaffRole::Mechanic, sw::ParkStaffRole::Mechanic, sw::ParkStaffRole::Zookeeper, sw::ParkStaffRole::Zookeeper } )
    {
        SW_REQUIRE_TRUE( run._park.hireStaff( role ) );
    }

    run._park.update( sw::GameSeconds{ 0.5f } );
    const sw::vector<sw::ParkStaff>& listStaff = run._park.getStaff();
    SW_REQUIRE_EQUAL( size_t( 4 ), listStaff.size() );
    SW_EXPECT_TRUE( listStaff[0]._target._x * listStaff[1]._target._x < 0.0f );
    SW_EXPECT_TRUE( listStaff[2]._target._x * listStaff[3]._target._x < 0.0f );
}

/** @brief [ThemeParkSimulationTest] 결함: 정비공 없이 끝난 수리가 점검 경과를 0 으로 돌리지 않아 고친 직후 사고 판정에 걸렸다. 수리가 끝나면 점검한 것으로 센다 */
SW_TEST_CASE( ThemeParkSimulationTest, RepairWithoutMechanicCountsAsInspection )
{
    ThemeParkRun run;
    run._wallet.add( sw::ThemeParkTestRules::make()._currency, 100000 );
    SW_REQUIRE_TRUE( run._park.initialize( sw::ThemeParkTestRules::make(), run._wallet, run._walkGrid ) );
    sw::ParkRide wheel;
    wheel._id = "wheel";
    SW_REQUIRE_TRUE( run._park.buildRide( wheel, 0 ) == 0 );
    sw::ParkRide& ride    = sw::test::ReflectedFieldRead::edit<sw::vector<sw::ParkRide>>( run._park, "_listRide" )[0];
    ride._sinceInspection = 1000.0f;
    ride._repairTimer.start( sw::Duration::fromSeconds( 2 ) );
    run._park.update( sw::GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( ride.isBroken() );
    SW_EXPECT_TRUE( ride._sinceInspection > 1000.0f );
    run._park.update( sw::GameSeconds{ 2.0f } );
    SW_EXPECT_FALSE( ride.isBroken() );
    SW_EXPECT_TRUE( ride._sinceInspection <= 1.5f );
}

/** @brief [ThemeParkSimulationTest] 점검 주기를 넘긴 놀이기구는 사고가 나고, 탄 손님은 돌아가며 공원 평가가 깎인다 */
SW_TEST_CASE( ThemeParkSimulationTest, OverdueRideCrashes )
{
    sw::ThemeParkRules settings  = sw::ThemeParkTestRules::make();
    settings._inspectionInterval = sw::Duration::fromSeconds( 1 );
    settings._accidentChance     = 1.0f;
    ThemeParkRun run;
    run._wallet.add( settings._currency, 100000 );
    SW_REQUIRE_TRUE( run._park.initialize( settings, run._wallet, run._walkGrid ) );
    sw::ParkRide wheel;
    wheel._id       = "wheel";
    wheel._entrance = sw::float3{ 10.0f, 0.0f, 0.0f };
    SW_REQUIRE_TRUE( run._park.buildRide( wheel, 0 ) == 0 );
    SW_REQUIRE_TRUE( sw::ThemeParkSimulationTestAccess::admitGuest( run._park, 50, 0.0f, 10.0f, 1.0f ) );
    for ( int32 step = 0; step < 60 && run._park.getAccidentCount() == 0; ++step )
    {
        run._park.update( sw::GameSeconds{ 0.5f } );
    }
    SW_EXPECT_EQUAL( uint32( 1 ), run._park.getAccidentCount() );
    SW_EXPECT_TRUE( run._park.getRides()[0].isBroken() );
    SW_EXPECT_EQUAL( uint32( 1 ), run._park.countGuestsThinking( sw::ParkGuestThought::Accident ) );
}

/** @brief [ThemeParkSimulationTest] 좁고 어긋난 우리는 동물이 탈출하고, 돌아온다. 구성을 고치면 적합도가 오르며, 우리 · 직원이 든 상태는 왕복한다 */
SW_TEST_CASE( ThemeParkSimulationTest, PoorExhibitEscapesAndHabitatImproves )
{
    sw::ThemeParkRules settings = sw::ThemeParkTestRules::make();
    settings._welfareRate       = 1.0f;
    settings._escapeTime        = sw::Duration::fromSeconds( 5 );
    settings._escapeReturnTime  = sw::Duration::fromSeconds( 20 );
    ThemeParkRun run;
    run._wallet.add( settings._currency, 100000 );
    SW_REQUIRE_TRUE( run._park.initialize( settings, run._wallet, run._walkGrid ) );
    sw::ParkRide viewing;
    viewing._id       = "pen";
    viewing._entrance = sw::float3{ 10.0f, 0.0f, 0.0f };
    sw::ParkExhibit pen;
    pen._area              = 10.0f;
    pen._spacePerAnimal    = 20.0f;
    pen._animalCount       = 3;
    pen._preferred._grass  = 1.0f;
    pen._habitat._grass    = 0.0f;
    SW_REQUIRE_TRUE( run._park.buildExhibit( viewing, pen, 0 ) == 0 );
    const float32 poorWelfare = run._park.getExhibits()[0].computeWelfare();
    SW_REQUIRE_TRUE( run._park.improveHabitat( 0 ) );
    SW_EXPECT_TRUE( run._park.getExhibits()[0].computeWelfare() > poorWelfare );
    SW_REQUIRE_TRUE( run._park.hireStaff( sw::ParkStaffRole::Entertainer ) );
    for ( int32 step = 0; step < 16; ++step )
    {
        run._park.update( sw::GameSeconds{ 0.5f } );
    }
    SW_EXPECT_EQUAL( uint32( 1 ), run._park.getEscapeCount() );
    SW_EXPECT_EQUAL( 2, run._park.getExhibits()[0]._animalCount );
    SW_EXPECT_TRUE( run._park.getRides()[0].isStopped() );

    sw::Archive written;
    run._park.writeState( written );
    sw::ThemeParkSimulation restored;
    SW_REQUIRE_TRUE( restored.initialize( settings, run._wallet, run._walkGrid ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getExhibits().size() );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getStaff().size() );

    for ( int32 step = 0; step < 40; ++step )
    {
        run._park.update( sw::GameSeconds{ 0.5f } );
    }
    SW_EXPECT_EQUAL( 3, run._park.getExhibits()[0]._animalCount );
}

SW_TEST_FILE_END()
