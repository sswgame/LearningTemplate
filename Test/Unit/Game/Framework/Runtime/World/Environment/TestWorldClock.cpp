#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/World/Environment/WorldClockTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestWorldClock )

using namespace sw;

namespace
{
    struct WorldClockTestUtil
    {
        /** @brief 하루 24 초(1 초 = 1 시간), 계절 둘, 계절마다 2 일인 시계 설정입니다. */
        static WorldClockRules makeSettings()
        {
            WorldClockRules settings;
            settings._listSeason    = { hashed_string( "Spring" ), hashed_string( "Summer" ) };
            settings._dayLength     = Duration::fromSeconds( 24 );
            settings._startHour     = 0.0f;
            settings._daysPerSeason = 2;
            return settings;
        }

        static uint32 countEvents( const vector<WorldClockEvent>& listEvent, WorldClockEvent::Type type )
        {
            uint32 count = 0;
            for ( const WorldClockEvent& event : listEvent )
            {
                count += event._type == type ? 1u : 0u;
            }
            return count;
        }
    };
} // namespace

// 틀린 설정은 고쳐 쓰지 않고 거절한다.
SW_TEST_CASE( WorldClockTest, RefusesSettingsOutOfRange )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    WorldClockRules settings = WorldClockTestUtil::makeSettings();
    settings._dayLength      = Duration::zero();
    WorldClock clock;
    SW_EXPECT_FALSE( clock.initialize( settings ) );
}

SW_TEST_CASE( WorldClockTest, RefusesBadTimeAndNegativeScale )
{
    SW_EXPECT_LOG( "WorldClock.WorldClockRefusedTimeDay" );
    SW_EXPECT_LOG( "WorldClock.WorldClockRefusedTimeScale" );
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_EXPECT_FALSE( WorldClockTestAccess::setTime( clock, 0, 24.0f ) );
    SW_EXPECT_FALSE( clock.setTimeScale( -1.0f ) );
}

/**
 * @brief [WorldClockTest] 무한대 · NaN 인 배율 · 시각 · 걸음은 거절하고 시계는 그대로다
 * @details 결함: NaN 은 `< 0` · `>= 24` 비교를 모두 지나 `setTime` 이 시각을 NaN 으로 두었다. 무한 배율 · 걸음은 `advanceGameSeconds` 의 반복이
 *          남은 시간을 줄이지 못해 시 경계를 끝없이 넘으며 알림을 쌓았다(멈추지 않음).
 */
SW_TEST_CASE( WorldClockTest, RefusesNonFiniteTimeScaleAndStep )
{
    SW_EXPECT_LOG( "WorldClock.WorldClockRefusedTimeDay" );
    SW_EXPECT_LOG( "WorldClock.WorldClockRefusedTimeScale" );
    SW_EXPECT_LOG( "WorldClock.NonFiniteAdvance" );
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( clock, 0, 5.0f ) );
    const float32 kNaN      = std::numeric_limits<float32>::quiet_NaN();
    const float32 kInfinity = std::numeric_limits<float32>::infinity();
    SW_EXPECT_FALSE( WorldClockTestAccess::setTime( clock, 0, kNaN ) );
    SW_EXPECT_FALSE( clock.setTimeScale( kInfinity ) );
    SW_EXPECT_FALSE( clock.setTimeScale( kNaN ) );
    clock.update( 1.0f ); // 배율은 1 그대로 — 한 시간
    clock.advanceMinutes( kInfinity );
    SW_EXPECT_NEAR( 6.0f, clock.getHour(), 0.001f );
    SW_EXPECT_EQUAL( 0, clock.getDay() );
}

/**
 * @brief [WorldClockTest] 한 걸음이 3650 일을 넘으면 거절하고 시계는 그대로다
 * @details 결함: 반복이 시마다 한 번 돌아 유한하지만 큰 배율(1e30)의 한 프레임이 사실상 멈추지 않았고, 날 수(int32)도 넘쳤다.
 */
SW_TEST_CASE( WorldClockTest, RefusesAStepLongerThanTheLimit )
{
    SW_EXPECT_LOG( "WorldClock.StepTooLong" );
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( clock, 0, 5.0f ) );
    SW_REQUIRE_TRUE( clock.setTimeScale( 1.0e30f ) );
    clock.update( 1.0f );
    SW_EXPECT_NEAR( 5.0f, clock.getHour(), 0.001f );
    SW_EXPECT_EQUAL( 0, clock.getDay() );

    SW_REQUIRE_TRUE( clock.setTimeScale( 1.0f ) );
    clock.advanceMinutes( 60.0f * 24.0f * 10.0f ); // 한도 안의 열흘은 그대로 흐른다
    SW_EXPECT_EQUAL( 10, clock.getDay() );
    SW_EXPECT_NEAR( 5.0f, clock.getHour(), 0.001f );
}

/**
 * @brief [WorldClockTest] 설정을 받지 않은 시계는 날을 넘겨도 나누기 0 없이 오류로 거절하고 그대로다(계절 목록이 비어 계절 · 해 계산의 나눗수가 0 이었다)
 */
SW_TEST_CASE( WorldClockTest, RefusesToRunBeforeInitialize )
{
    SW_EXPECT_LOG( "WorldClock.NotInitialized" );
    WorldClock clock;
    SW_EXPECT_FALSE( clock.isInitialized() );
    clock.update( 10000.0f );
    clock.advanceMinutes( 60.0f * 48.0f );
    clock.advanceToHour( 5.0f );
    SW_EXPECT_FALSE( WorldClockTestAccess::setTime( clock, 3, 6.0f ) );
    SW_EXPECT_EQUAL( 0, clock.getDay() );
    SW_EXPECT_EQUAL( 0, clock.getSeasonIndex() );
    SW_EXPECT_TRUE( clock.getSeasonName().empty() );
    SW_EXPECT_EQUAL( 1, clock.getYear() );
    vector<WorldClockEvent> listEvent;
    clock.pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );

    // 설정을 받으면 그때부터 흐른다.
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_EXPECT_TRUE( clock.isInitialized() );
    clock.advanceMinutes( 60.0f * 24.0f );
    SW_EXPECT_EQUAL( 1, clock.getDay() );
}

SW_TEST_CASE( WorldClockTest, EmptySeasonListBecomesOneDefaultSeason )
{
    WorldClockRules settings = WorldClockTestUtil::makeSettings();
    settings._listSeason.clear();
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( settings ) );
    SW_EXPECT_TRUE( clock.getSeasonName() == hashed_string( "Default" ) );
}

// 계절 날 수를 넘기면 다음 계절로, 계절을 다 돌면 다음 해로 넘어간다.
SW_TEST_CASE( WorldClockTest, DaysRollIntoSeasonsAndYears )
{
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_EXPECT_EQUAL( 0, clock.getSeasonIndex() );
    SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( clock, 2, 1.0f ) );
    SW_EXPECT_EQUAL( 1, clock.getSeasonIndex() );
    SW_EXPECT_TRUE( clock.getSeasonName() == hashed_string( "Summer" ) );
    const int32 firstYear = clock.getYear();
    SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( clock, 4, 1.0f ) );
    SW_EXPECT_EQUAL( 0, clock.getSeasonIndex() );
    SW_EXPECT_EQUAL( firstYear + 1, clock.getYear() );
}

// 시간을 흘리면 넘은 경계마다 사건이 나온다.
SW_TEST_CASE( WorldClockTest, CrossingADayRaisesItsEvents )
{
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    vector<WorldClockEvent> listEvent;
    clock.pollEvents( listEvent );
    listEvent.clear();
    clock.update( 25.0f ); // 하루 하고 한 시간
    clock.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1u, WorldClockTestUtil::countEvents( listEvent, WorldClockEvent::Type::DayChanged ) );
    SW_EXPECT_TRUE( WorldClockTestUtil::countEvents( listEvent, WorldClockEvent::Type::HourChanged ) >= 1u );
    SW_EXPECT_NEAR( 1.0f, clock.getHour(), 0.01f );
}

// 멈춘 배율에서는 흐르지 않고, 배율만큼 빨리 흐른다.
SW_TEST_CASE( WorldClockTest, TimeScaleControlsTheFlow )
{
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( clock.setTimeScale( 0.0f ) );
    clock.update( 5.0f );
    SW_EXPECT_NEAR( 0.0f, clock.getHour(), 0.001f );
    SW_REQUIRE_TRUE( clock.setTimeScale( 2.0f ) );
    clock.update( 1.0f );
    SW_EXPECT_NEAR( 2.0f, clock.getHour(), 0.001f );
}

// 지난 시각으로 건너뛰면 다음 날의 그 시각이다(되돌아가지 않는다).
SW_TEST_CASE( WorldClockTest, AdvanceToAPastHourGoesToTheNextDay )
{
    WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( WorldClockTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( clock, 0, 10.0f ) );
    clock.advanceToHour( 8.0f );
    SW_EXPECT_NEAR( 8.0f, clock.getHour(), 0.01f );
    SW_EXPECT_EQUAL( 1, clock.getDay() );
}

SW_TEST_CASE( WorldClockTest, PhasesFollowTheConfiguredHours )
{
    const WorldClockRules settings;
    SW_EXPECT_TRUE( WorldClock::computePhaseAt( settings, 3.0f ) == DayPhase::Night );
    SW_EXPECT_TRUE( WorldClock::computePhaseAt( settings, 6.0f ) == DayPhase::Dawn );
    SW_EXPECT_TRUE( WorldClock::computePhaseAt( settings, 12.0f ) == DayPhase::Day );
    SW_EXPECT_TRUE( WorldClock::computePhaseAt( settings, 19.0f ) == DayPhase::Dusk );
    SW_EXPECT_TRUE( WorldClock::computePhaseAt( settings, 22.0f ) == DayPhase::Night );
}

/**
 * @brief [WorldClockTest] 어떤 하루 길이에서도 하루를 걸으면 시 경계 24 개를 모두 지나 다음 날이 된다(감사 G-2)
 * @details 하루 3500 · 5000 · 7000 · 10000 · 20000 초에서 시 경계에 올려놓은 시각이 N 바로 아래로 반올림되어 걸음이 1e-4 로 고정됐고,
 *          2048 초를 넘은 시각에서는 그 걸음이 float 에 더해지지 않아 시계가 영구히 멈췄다. 1 분씩 하루를 흘린다.
 */
SW_TEST_CASE( WorldClockTest, AdvancesAcrossEveryHourForAnyDayLength )
{
    for ( const float32 secondsPerDay : { 1440.0f, 3500.0f, 5000.0f, 7000.0f, 10000.0f, 20000.0f, 86400.0f } )
    {
        WorldClockRules settings = WorldClockTestUtil::makeSettings();
        settings._dayLength      = Duration::fromSeconds( secondsPerDay );
        WorldClock clock;
        SW_REQUIRE_TRUE( clock.initialize( settings ) );
        for ( int32 minute = 0; minute < 24 * 60; ++minute )
        {
            clock.advanceMinutes( 1.0f );
        }
        vector<WorldClockEvent> listEvent;
        clock.pollEvents( listEvent );
        SW_EXPECT_EQUAL( 24u, WorldClockTestUtil::countEvents( listEvent, WorldClockEvent::Type::HourChanged ) );
        SW_EXPECT_EQUAL( 1u, WorldClockTestUtil::countEvents( listEvent, WorldClockEvent::Type::DayChanged ) );
    }
}

SW_TEST_FILE_END()
