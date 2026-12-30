#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleFlightPath.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"
#include "Game/Framework/Runtime/Character/Movement/SkydiveBody.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Kits/Genre/Action/BattleRoyale/AllowAllTerrain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestBattleRoyaleZone )
using namespace sw;

namespace
{
    /** @struct BattleRoyaleFlightPathTestAccess @brief `BattleRoyaleFlightPath` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BattleRoyaleFlightPathTestAccess
    {
        static constexpr const utf8* kComputeLength = "computeLength";
        static constexpr const utf8* kComputeDuration = "computeDuration";

        static float32  computeLength( const BattleRoyaleFlightPath& self ) { return test::ReflectedMethod<float32()>::call( self, kComputeLength ); }
        static Duration computeDuration( const BattleRoyaleFlightPath& self ) { return test::ReflectedMethod<Duration()>::call( self, kComputeDuration ); }
    };
} // namespace

// BattleRoyaleZoneTest — 자기장: 기다림 → 줄어듦 → 다음 단계의 시간 흐름과 보간, 한 번에 긴 시간, 다음 원이 지금 원 · 맵 안에 드는지, 지형 콜백, 경계 피해, 왕복.
// 결함: 네트워크 · 세이브로 받은 음수 남은 시간 · 음수 반지름 · 없는 단계를 받아들였다.
// BattleRoyaleDropTest — 비행 경로와 낙하: 맵 경계에서 자른 경로, 뛰어내리는 창, 낙하 단계 경계, 착지 예측과 실제의 일치(결함은 없었다). 키트 Game_BattleRoyale(nogpu).

namespace
{
    constexpr float32 kZoneTolerance = 1.0e-2f;
    constexpr float32 kMapSize       = 1000.0f;

    const sw::AllowAllTerrain kOpenTerrain{};

    class DenyAllTerrain final : public sw::IBattleRoyaleZoneQuery
    {
    public:
        bool isZoneCenterAllowed( const sw::float2& ) const override { return false; }
    };

    class RightSideTerrain final : public sw::IBattleRoyaleZoneQuery
    {
    public:
        bool isZoneCenterAllowed( const sw::float2& position ) const override { return position._x > 500.0f; }
    };

    struct BattleRoyaleZoneTestUtil
    {
        static sw::BattleRoyaleZoneDef makeSettings( int32 phaseCount, float32 wait = 2.0f, float32 shrink = 2.0f )
        {
            sw::BattleRoyaleZoneDef settings;
            settings._startRadius = 400.0f;
            for ( int32 phaseIndex = 0; phaseIndex < phaseCount; ++phaseIndex )
            {
                sw::BattleRoyaleZonePhaseDef phase;
                phase._waitTime        = sw::Duration::fromSeconds( wait );
                phase._shrinkTime      = sw::Duration::fromSeconds( shrink );
                phase._radiusRatio     = 0.5f;
                phase._damagePerSecond = 3.0f + static_cast<float32>( phaseIndex );
                settings._listPhase.push_back( phase );
            }
            return settings;
        }

        /** @brief 받은 원 상태를 @p target 에 덮고 결과를 돌려줍니다. 나머지 칸은 멀쩡한 값입니다. */
        static bool applyCrafted( sw::BattleRoyaleZone& target, int32 phase, sw::BattleRoyaleZonePhase stage, float32 remaining, float32 centerX = 500.0f, float32 radius = 100.0f )
        {
            sw::BattleRoyaleZoneState state;
            state._phaseIndex                = phase;
            state._stage                     = stage;
            state._stageRemaining._remaining = remaining;
            state._center                    = sw::float2{ centerX, 500.0f };
            state._radius                    = radius;
            state._fromCenter                = sw::float2{ 500.0f, 500.0f };
            state._fromRadius                = 100.0f;
            state._nextCenter                = sw::float2{ 500.0f, 500.0f };
            state._nextRadius                = 50.0f;
            return target.applyState( state );
        }
    };
} // namespace

/**
 * @brief [BattleRoyaleZoneTest] 맵 크기가 1 미만이면 거절한다. 단계가 없으면 맵을 덮는 원에서 바로 마지막이고 피해가 없다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, InitializeHandlesBadMapAndNoPhases )
{
    SW_EXPECT_LOG( "BattleRoyaleZone.BattleRoyaleZoneRefusedMapSize" );
    sw::BattleRoyaleZone zone;
    SW_EXPECT_FALSE( zone.initialize( sw::BattleRoyaleZoneDef{}, 0.5f, 1, kOpenTerrain ) );

    SW_REQUIRE_TRUE( zone.initialize( sw::BattleRoyaleZoneDef{}, kMapSize, 1, kOpenTerrain ) );
    SW_EXPECT_TRUE( zone.getPhase() == sw::BattleRoyaleZonePhase::Final );
    SW_EXPECT_NEAR( 500.0f * 1.41421356f, zone.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( 0.0f, zone.computeDamagePerSecond( sw::float2{ -5000.0f, 0.0f } ), kZoneTolerance );
    zone.update( 100.0f );
    SW_EXPECT_TRUE( zone.getPhase() == sw::BattleRoyaleZonePhase::Final );
}

/**
 * @brief [BattleRoyaleZoneTest] 기다림 → 줄어듦 → 다음 단계 순서로 흐르고, 줄어드는 동안 선형 보간하며, 알림이 순서대로 나온다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, StagesFlowAndInterpolate )
{
    sw::BattleRoyaleZone zone;
    SW_REQUIRE_TRUE( zone.initialize( BattleRoyaleZoneTestUtil::makeSettings( 1 ), kMapSize, 7, kOpenTerrain ) );
    SW_EXPECT_TRUE( zone.getPhase() == sw::BattleRoyaleZonePhase::Waiting );
    SW_EXPECT_NEAR( 500.0f, zone.getCenter()._x, kZoneTolerance );
    SW_EXPECT_NEAR( 400.0f, zone.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( 200.0f, zone.getNextRadius(), kZoneTolerance );
    const sw::float2 nextCenter = zone.getNextCenter();

    zone.update( 0.0f );
    zone.update( -5.0f );
    SW_EXPECT_NEAR( 2.0f, zone.getPhaseRemaining(), kZoneTolerance );

    zone.update( 1.0f );
    SW_EXPECT_NEAR( 1.0f, zone.getPhaseRemaining(), kZoneTolerance );
    zone.update( 1.0f );
    SW_EXPECT_TRUE( zone.getPhase() == sw::BattleRoyaleZonePhase::Shrinking );
    SW_EXPECT_NEAR( 2.0f, zone.getPhaseRemaining(), kZoneTolerance );
    SW_EXPECT_NEAR( 400.0f, zone.getRadius(), kZoneTolerance );

    zone.update( 1.0f );
    SW_EXPECT_NEAR( 300.0f, zone.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( ( 500.0f + nextCenter._x ) * 0.5f, zone.getCenter()._x, kZoneTolerance );

    zone.update( 1.0f );
    SW_EXPECT_TRUE( zone.getPhase() == sw::BattleRoyaleZonePhase::Final );
    SW_EXPECT_NEAR( 200.0f, zone.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( nextCenter._x, zone.getCenter()._x, kZoneTolerance );
    SW_EXPECT_EQUAL( 1, zone.getState()._phaseIndex );

    sw::vector<sw::BattleRoyaleZoneEvent> listEvent;
    zone.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 3 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == sw::BattleRoyaleZoneEvent::Type::NextZoneRevealed );
    SW_EXPECT_NEAR( 200.0f, listEvent[0]._radius, kZoneTolerance );
    SW_EXPECT_TRUE( listEvent[1]._type == sw::BattleRoyaleZoneEvent::Type::ShrinkStarted );
    SW_EXPECT_TRUE( listEvent[2]._type == sw::BattleRoyaleZoneEvent::Type::FinalZone );
    SW_EXPECT_EQUAL( 1, listEvent[2]._phase );
}

/**
 * @brief [BattleRoyaleZoneTest] 한 번에 긴 시간을 넘겨도 나눠 넘긴 것과 같은 곳에 닿고, 기다림 · 줄어듦이 0 인 단계도 지나간다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, LongStepsMatchShortSteps )
{
    const sw::BattleRoyaleZoneDef settings = BattleRoyaleZoneTestUtil::makeSettings( 3 );
    sw::BattleRoyaleZone          whole;
    SW_REQUIRE_TRUE( whole.initialize( settings, kMapSize, 11, kOpenTerrain ) );
    whole.update( 100.0f );
    sw::BattleRoyaleZone stepped;
    SW_REQUIRE_TRUE( stepped.initialize( settings, kMapSize, 11, kOpenTerrain ) );
    for ( int32 step = 0; step < 16; ++step )
    {
        stepped.update( 1.0f );
    }
    SW_EXPECT_TRUE( whole.getPhase() == sw::BattleRoyaleZonePhase::Final );
    SW_EXPECT_TRUE( stepped.getPhase() == sw::BattleRoyaleZonePhase::Final );
    SW_EXPECT_NEAR( 50.0f, whole.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( whole.getRadius(), stepped.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( whole.getCenter()._x, stepped.getCenter()._x, kZoneTolerance );
    SW_EXPECT_NEAR( whole.getCenter()._y, stepped.getCenter()._y, kZoneTolerance );

    sw::BattleRoyaleZone instant;
    SW_REQUIRE_TRUE( instant.initialize( BattleRoyaleZoneTestUtil::makeSettings( 2, 0.0f, 0.0f ), kMapSize, 3, kOpenTerrain ) );
    instant.update( 0.0625f );
    SW_EXPECT_TRUE( instant.getPhase() == sw::BattleRoyaleZonePhase::Final );
    SW_EXPECT_NEAR( 100.0f, instant.getRadius(), kZoneTolerance );
}

/**
 * @brief [BattleRoyaleZoneTest] 어떤 시드에서도 다음 원은 지금 원 안에 통째로 들고 맵을 벗어나지 않는다. 같은 시드는 같은 원이다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, NextCircleStaysInsideCurrentAndMap )
{
    const sw::BattleRoyaleZoneDef settings = BattleRoyaleZoneTestUtil::makeSettings( 4 );
    for ( uint32 seed = 1; seed <= 20; ++seed )
    {
        sw::BattleRoyaleZone zone;
        SW_REQUIRE_TRUE( zone.initialize( settings, kMapSize, seed, kOpenTerrain ) );
        sw::BattleRoyaleZone twin;
        SW_REQUIRE_TRUE( twin.initialize( settings, kMapSize, seed, kOpenTerrain ) );
        for ( int32 phase = 0; phase < 4; ++phase )
        {
            const float32 distance = sw::float2::getDistance( zone.getCenter(), zone.getNextCenter() );
            SW_EXPECT_TRUE( distance + zone.getNextRadius() <= zone.getRadius() + kZoneTolerance );
            SW_EXPECT_TRUE( zone.getNextCenter()._x - zone.getNextRadius() >= -kZoneTolerance );
            SW_EXPECT_TRUE( zone.getNextCenter()._y - zone.getNextRadius() >= -kZoneTolerance );
            SW_EXPECT_TRUE( zone.getNextCenter()._x + zone.getNextRadius() <= kMapSize + kZoneTolerance );
            SW_EXPECT_TRUE( zone.getNextCenter()._y + zone.getNextRadius() <= kMapSize + kZoneTolerance );
            SW_EXPECT_NEAR( zone.getNextCenter()._x, twin.getNextCenter()._x, kZoneTolerance );
            zone.update( 4.0f );
            twin.update( 4.0f );
        }
    }
}

/**
 * @brief [BattleRoyaleZoneTest] 지형이 모두 막으면 중심이 그대로이고 보급 위치는 못 찾았다고 답한다. 일부만 허락하면 그 안에서 고른다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, TerrainDecidesTheCenter )
{
    const DenyAllTerrain denyAll{};
    sw::BattleRoyaleZone blocked;
    SW_REQUIRE_TRUE( blocked.initialize( BattleRoyaleZoneTestUtil::makeSettings( 1 ), kMapSize, 5, denyAll ) );
    SW_EXPECT_NEAR( 500.0f, blocked.getNextCenter()._x, kZoneTolerance );
    SW_EXPECT_NEAR( 500.0f, blocked.getNextCenter()._y, kZoneTolerance );
    sw::DeterministicRandom32 random{ 9u };
    sw::float2                point{ 1.0f, 1.0f };
    SW_EXPECT_FALSE( blocked.pickPointInside( random, point ) );
    SW_EXPECT_NEAR( 500.0f, point._x, kZoneTolerance );

    const RightSideTerrain rightSide{};
    for ( uint32 seed = 1; seed <= 10; ++seed )
    {
        sw::BattleRoyaleZone zone;
        SW_REQUIRE_TRUE( zone.initialize( BattleRoyaleZoneTestUtil::makeSettings( 1 ), kMapSize, seed, rightSide ) );
        SW_EXPECT_TRUE( zone.getNextCenter()._x > 500.0f );
        SW_EXPECT_TRUE( zone.pickPointInside( random, point ) );
        SW_EXPECT_TRUE( point._x > 500.0f );
        SW_EXPECT_TRUE( zone.isInside( point ) );
    }
}

/**
 * @brief [BattleRoyaleZoneTest] 원 위는 안이라 피해가 없고, 밖에서는 지금 단계의 피해를 받는다. 다 줄어든 뒤에는 마지막 단계의 피해가 이어진다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, DamageAppliesOutsideOnly )
{
    sw::BattleRoyaleZone zone;
    SW_REQUIRE_TRUE( zone.initialize( BattleRoyaleZoneTestUtil::makeSettings( 2 ), kMapSize, 7, kOpenTerrain ) );
    const sw::float2 onEdge{ 900.0f, 500.0f };
    const sw::float2 beyond{ 901.0f, 500.0f };
    SW_EXPECT_TRUE( zone.isInside( onEdge ) );
    SW_EXPECT_NEAR( 0.0f, zone.computeDamagePerSecond( onEdge ), kZoneTolerance );
    SW_EXPECT_NEAR( 0.0f, zone.computeDistanceOutside( onEdge ), kZoneTolerance );
    SW_EXPECT_FALSE( zone.isInside( beyond ) );
    SW_EXPECT_NEAR( 3.0f, zone.computeDamagePerSecond( beyond ), kZoneTolerance );
    SW_EXPECT_NEAR( 1.0f, zone.computeDistanceOutside( beyond ), kZoneTolerance );

    zone.update( 4.0f ); // 둘째 단계
    const sw::float2 farAway{ -5000.0f, -5000.0f };
    SW_EXPECT_NEAR( 4.0f, zone.computeDamagePerSecond( farAway ), kZoneTolerance );
    zone.update( 100.0f );
    SW_EXPECT_TRUE( zone.getPhase() == sw::BattleRoyaleZonePhase::Final );
    SW_EXPECT_NEAR( 4.0f, zone.computeDamagePerSecond( farAway ), kZoneTolerance );
}

/**
 * @brief [BattleRoyaleZoneTest] 세이브로 쓰고 읽으면 난수까지 이어져 다음 원도 원본과 같고, 읽으면 알림을 비운다. 잘린 바이트는 거절한다
 */
SW_TEST_CASE( BattleRoyaleZoneTest, ArchiveRoundTripResumes )
{
    const sw::BattleRoyaleZoneDef settings = BattleRoyaleZoneTestUtil::makeSettings( 3 );
    sw::BattleRoyaleZone          original;
    SW_REQUIRE_TRUE( original.initialize( settings, kMapSize, 21, kOpenTerrain ) );
    original.update( 3.0f ); // 첫 단계가 줄어드는 중

    sw::Archive written;
    original.writeState( written );
    sw::BattleRoyaleZone restored;
    SW_REQUIRE_TRUE( restored.initialize( settings, kMapSize, 999, kOpenTerrain ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    sw::vector<sw::BattleRoyaleZoneEvent> listEvent;
    restored.pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );
    SW_EXPECT_TRUE( restored.getPhase() == sw::BattleRoyaleZonePhase::Shrinking );
    SW_EXPECT_NEAR( original.getRadius(), restored.getRadius(), kZoneTolerance );

    for ( int32 step = 0; step < 12; ++step )
    {
        original.update( 1.0f );
        restored.update( 1.0f );
        SW_EXPECT_NEAR( original.getNextCenter()._x, restored.getNextCenter()._x, kZoneTolerance );
        SW_EXPECT_NEAR( original.getRadius(), restored.getRadius(), kZoneTolerance );
    }

    sw::BattleRoyaleZone truncatedTarget;
    SW_REQUIRE_TRUE( truncatedTarget.initialize( settings, kMapSize, 1, kOpenTerrain ) );
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( truncatedTarget.readState( truncated ) );
    SW_EXPECT_NEAR( 400.0f, truncatedTarget.getRadius(), kZoneTolerance );
}

/**
 * @brief [BattleRoyaleZoneTest] 결함: 받은 음수 남은 시간(시간을 늘린다) · 없는 단계를 받아들였다. 무한 · NaN 과 함께 거절하고 상태를 그대로 둔다. 반지름 · 자리의 범위는 본문 선언이 본다(`ZoneBodyIsStrict`)
 */
SW_TEST_CASE( BattleRoyaleZoneTest, AppliedStateMustFitTheSettings )
{
    sw::BattleRoyaleZone zone;
    SW_REQUIRE_TRUE( zone.initialize( BattleRoyaleZoneTestUtil::makeSettings( 1 ), kMapSize, 2, kOpenTerrain ) );
    using Stage        = sw::BattleRoyaleZonePhase;
    const float32 nan  = std::numeric_limits<float32>::quiet_NaN();
    const float32 huge = std::numeric_limits<float32>::infinity();
    using Util         = BattleRoyaleZoneTestUtil;

    SW_EXPECT_FALSE( Util::applyCrafted( zone, 0, Stage::Waiting, -1.0f ) );
    SW_EXPECT_FALSE( Util::applyCrafted( zone, 1, Stage::Waiting, 1.0f ) ); // 정의가 없는 단계를 기다린다
    SW_EXPECT_FALSE( Util::applyCrafted( zone, 2, Stage::Final, 0.0f ) );
    SW_EXPECT_FALSE( Util::applyCrafted( zone, 0, Stage::Waiting, nan ) );
    SW_EXPECT_FALSE( Util::applyCrafted( zone, 0, Stage::Waiting, huge ) );
    SW_EXPECT_NEAR( 400.0f, zone.getRadius(), kZoneTolerance );
    SW_EXPECT_EQUAL( 0, zone.getState()._phaseIndex );

    SW_EXPECT_TRUE( Util::applyCrafted( zone, 1, Stage::Final, 0.0f, 450.0f, 100.0f ) ); // 다 줄어든 마지막 단계
    SW_EXPECT_NEAR( 100.0f, zone.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( 450.0f, zone.getCenter()._x, kZoneTolerance );

    // 원 상태를 받은 쪽은 같은 원이다
    sw::BattleRoyaleZone remote;
    SW_REQUIRE_TRUE( remote.initialize( BattleRoyaleZoneTestUtil::makeSettings( 1 ), kMapSize, 9, kOpenTerrain ) );
    SW_REQUIRE_TRUE( remote.applyState( zone.getState() ) );
    SW_EXPECT_EQUAL( zone.getState()._phaseIndex, remote.getState()._phaseIndex );
    SW_EXPECT_TRUE( remote.getPhase() == Stage::Final );
    SW_EXPECT_NEAR( zone.getRadius(), remote.getRadius(), kZoneTolerance );
    SW_EXPECT_NEAR( zone.getNextRadius(), remote.getNextRadius(), kZoneTolerance );
}

/** @brief [BattleRoyaleZoneTest] 자기장 상태의 바이트는 그대로 돌아오고 잘린 바이트 · 남는 바이트를 거절하며, 음수 반지름 · 단계 상한 초과 · 유한하지 않은 자리는 쓰지 않는다 */
SW_TEST_CASE( BattleRoyaleZoneTest, ZoneBodyIsStrict )
{
    using Util        = test::NetBodyTestUtil;
    using ZoneMessage = Util::MessageOf<BattleRoyaleZoneState>;

    BattleRoyaleZoneState state;
    state._phaseIndex = 2;
    state._stage      = BattleRoyaleZonePhase::Shrinking;
    state._center     = float2{ 450.0f, 512.5f };
    state._radius     = 100.0f;
    state._nextRadius = 50.0f;
    Util::expectStrict<ZoneMessage>( state );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    BattleRoyaleZoneState negative = state;
    negative._radius               = -1.0f;
    Util::expectWriteRefused<ZoneMessage>( negative );
    BattleRoyaleZoneState late = state;
    late._phaseIndex           = 2000;
    Util::expectWriteRefused<ZoneMessage>( late );
    BattleRoyaleZoneState nowhere = state;
    nowhere._center._x            = std::numeric_limits<float32>::infinity();
    Util::expectWriteRefused<ZoneMessage>( nowhere );
}

/**
 * @brief [BattleRoyaleDropTest] 범위 밖 비행 설정 · 맵 크기는 거절하고 결과를 건드리지 않는다
 */
SW_TEST_CASE( BattleRoyaleDropTest, MakeRandomRefusesBadSettings )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    SW_EXPECT_LOG( "BattleRoyaleDrop.BattleRoyaleFlightPathRefusedMapSize" );
    sw::BattleRoyaleFlightPath path;
    path._speed = 77.0f;

    sw::BattleRoyaleFlightDef reversed;
    reversed._jumpStartRatio = 0.5f;
    reversed._jumpEndRatio   = 0.25f;
    SW_EXPECT_FALSE( sw::BattleRoyaleFlightPath::tryMakeRandom( reversed, kMapSize, 1, path ) );
    SW_EXPECT_FALSE( sw::BattleRoyaleFlightPath::tryMakeRandom( sw::BattleRoyaleFlightDef{}, 0.5f, 1, path ) );
    SW_EXPECT_NEAR( 77.0f, path._speed, kZoneTolerance );
}

/**
 * @brief [BattleRoyaleDropTest] 어떤 시드에서도 경로는 맵 경계의 두 점을 잇는 직선이고, 같은 시드는 같은 경로다
 */
SW_TEST_CASE( BattleRoyaleDropTest, RandomPathsCrossTheMap )
{
    const sw::BattleRoyaleFlightDef settings{};
    for ( uint32 seed = 1; seed <= 50; ++seed )
    {
        sw::BattleRoyaleFlightPath path;
        SW_REQUIRE_TRUE( sw::BattleRoyaleFlightPath::tryMakeRandom( settings, kMapSize, seed, path ) );
        const sw::float2 arrEnd[] = { path._start, path._end };
        for ( const sw::float2& point : arrEnd )
        {
            SW_EXPECT_TRUE( -kZoneTolerance <= point._x && point._x <= kMapSize + kZoneTolerance );
            SW_EXPECT_TRUE( -kZoneTolerance <= point._y && point._y <= kMapSize + kZoneTolerance );
            const float32 toEdge = sw::MathUtil::min( sw::MathUtil::min( point._x, kMapSize - point._x ), sw::MathUtil::min( point._y, kMapSize - point._y ) );
            SW_EXPECT_TRUE( sw::MathUtil::abs( toEdge ) <= 0.1f );
        }
        SW_EXPECT_TRUE( BattleRoyaleFlightPathTestAccess::computeLength( path ) > 1.0f );
        sw::BattleRoyaleFlightPath twin;
        SW_REQUIRE_TRUE( sw::BattleRoyaleFlightPath::tryMakeRandom( settings, kMapSize, seed, twin ) );
        SW_EXPECT_NEAR( path._start._x, twin._start._x, kZoneTolerance );
        SW_EXPECT_NEAR( path._end._y, twin._end._y, kZoneTolerance );
    }
}

/**
 * @brief [BattleRoyaleDropTest] 위치는 시간 밖에서 양 끝에 머물고, 뛰어내리는 창은 양 끝을 포함한다. 길이 0 인 경로도 깨지지 않는다
 */
SW_TEST_CASE( BattleRoyaleDropTest, PathTimingBoundaries )
{
    sw::BattleRoyaleFlightPath path;
    path._start          = sw::float2{ 0.0f, 0.0f };
    path._end            = sw::float2{ 100.0f, 0.0f };
    path._speed          = 10.0f;
    path._jumpStartRatio = 0.25f;
    path._jumpEndRatio   = 0.75f;
    SW_EXPECT_NEAR( 100.0f, BattleRoyaleFlightPathTestAccess::computeLength( path ), kZoneTolerance );
    SW_EXPECT_NEAR( 10.0f, BattleRoyaleFlightPathTestAccess::computeDuration( path ).toSecondsFloat32(), kZoneTolerance );
    SW_EXPECT_NEAR( 50.0f, path.computePosition( 5.0f )._x, kZoneTolerance );
    SW_EXPECT_NEAR( 0.0f, path.computePosition( -3.0f )._x, kZoneTolerance );
    SW_EXPECT_NEAR( 100.0f, path.computePosition( 30.0f )._x, kZoneTolerance );
    SW_EXPECT_FALSE( path.canJump( 2.25f ) );
    SW_EXPECT_TRUE( path.canJump( 2.5f ) );
    SW_EXPECT_TRUE( path.canJump( 7.5f ) );
    SW_EXPECT_FALSE( path.canJump( 7.75f ) );

    sw::BattleRoyaleFlightPath still;
    still._start = sw::float2{ 3.0f, 4.0f };
    still._end   = still._start;
    SW_EXPECT_NEAR( 0.0f, BattleRoyaleFlightPathTestAccess::computeDuration( still ).toSecondsFloat32(), kZoneTolerance );
    SW_EXPECT_NEAR( 3.0f, still.computePosition( 1.0f )._x, kZoneTolerance );
}

/**
 * @brief [BattleRoyaleDropTest] 시작 높이가 단계를 정한다: 땅 이하는 착지, 자동 펼침 높이 이하는 낙하산, 그 위는 자유 낙하다. 손으로는 자유 낙하 중에 한 번만 편다
 */
SW_TEST_CASE( BattleRoyaleDropTest, SkydiverStartsInTheRightStage )
{
    const sw::SkydiveDef settings{};
    sw::SkydiveBody      diver;
    SW_EXPECT_TRUE( diver.isLanded() ); // 초기화 전

    diver.initialize( settings, sw::float3{ 0.0f, 149.0f, 0.0f }, 50.0f ); // 땅 위 99
    SW_EXPECT_TRUE( diver.getStage() == sw::SkydivePhase::Parachute );
    SW_EXPECT_FALSE( diver.tryOpenParachute() );
    diver.initialize( settings, sw::float3{ 0.0f, 150.0f, 0.0f }, 50.0f ); // 정확히 100
    SW_EXPECT_TRUE( diver.getStage() == sw::SkydivePhase::Parachute );
    diver.initialize( settings, sw::float3{ 0.0f, 151.0f, 0.0f }, 50.0f );
    SW_EXPECT_TRUE( diver.getStage() == sw::SkydivePhase::FreeFall );
    SW_EXPECT_TRUE( diver.tryOpenParachute() );
    SW_EXPECT_FALSE( diver.tryOpenParachute() );
    diver.initialize( settings, sw::float3{ 0.0f, 50.0f, 0.0f }, 50.0f );
    SW_EXPECT_TRUE( diver.isLanded() );
    diver.initialize( settings, sw::float3{ 0.0f, 10.0f, 0.0f }, 50.0f );
    SW_EXPECT_TRUE( diver.isLanded() );
    diver.update( 1.0f, sw::float2{ 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.0f, diver.getPosition()._x, kZoneTolerance );
    SW_EXPECT_NEAR( 10.0f, diver.predictLanding( sw::float2{ 1.0f, 0.0f } )._y, kZoneTolerance ); // 내린 사람의 예측은 제자리다
}

/**
 * @brief [BattleRoyaleDropTest] 자유 낙하 → 자동 펼침 → 착지로 이어지고 예측한 곳에 내린다. 긴 걸음이 경계를 넘어도, 작은 걸음을 쌓아도 같다. 조종은 길이 1 로 자른다
 */
SW_TEST_CASE( BattleRoyaleDropTest, FallMatchesPrediction )
{
    const sw::SkydiveDef settings{}; // 자유 50 · 수평 20, 낙하산 5 · 수평 8, 자동 펼침 100
    const sw::float2              right{ 1.0f, 0.0f };

    sw::SkydiveBody diver;
    diver.initialize( settings, sw::float3{ 0.0f, 600.0f, 0.0f }, 0.0f );
    diver.update( 0.0f, right );
    diver.update( -3.0f, right );
    SW_EXPECT_NEAR( 600.0f, diver.getPosition()._y, kZoneTolerance );
    diver.update( 5.0f, right );
    SW_EXPECT_NEAR( 350.0f, diver.getPosition()._y, kZoneTolerance );
    SW_EXPECT_NEAR( 100.0f, diver.getPosition()._x, kZoneTolerance );
    SW_EXPECT_NEAR( 360.0f, diver.predictLanding( right )._x, kZoneTolerance );
    SW_EXPECT_NEAR( 0.0f, diver.predictLanding( right )._y, kZoneTolerance );

    diver.update( 5.0f, right ); // 정확히 자동 펼침 높이
    SW_EXPECT_TRUE( diver.getStage() == sw::SkydivePhase::Parachute );
    diver.update( 1000.0f, right );
    SW_EXPECT_TRUE( diver.isLanded() );
    SW_EXPECT_NEAR( 360.0f, diver.getPosition()._x, kZoneTolerance );
    SW_EXPECT_NEAR( 0.0f, diver.getPosition()._y, kZoneTolerance );

    sw::SkydiveBody clamped;
    clamped.initialize( settings, sw::float3{ 0.0f, 600.0f, 0.0f }, 0.0f );
    clamped.update( 1.0f, sw::float2{ 3.0f, 4.0f } );
    SW_EXPECT_NEAR( 12.0f, clamped.getPosition()._x, kZoneTolerance );
    SW_EXPECT_NEAR( 16.0f, clamped.getPosition()._z, kZoneTolerance );

    sw::SkydiveBody opened;
    opened.initialize( settings, sw::float3{ 0.0f, 600.0f, 0.0f }, 0.0f );
    SW_REQUIRE_TRUE( opened.tryOpenParachute() );
    SW_EXPECT_NEAR( 960.0f, opened.predictLanding( right )._x, kZoneTolerance ); // 120 초 × 8

    const sw::float2         half{ 0.0f, 0.5f };
    sw::SkydiveBody stepped;
    stepped.initialize( settings, sw::float3{ 5.0f, 300.0f, 7.0f }, 20.0f );
    const sw::float3 predicted = stepped.predictLanding( half );
    for ( int32 frame = 0; frame < 4000 && stepped.isLanded() == false; ++frame )
    {
        stepped.update( 1.0f / 60.0f, half );
    }
    SW_EXPECT_TRUE( stepped.isLanded() );
    SW_EXPECT_NEAR( predicted._x, stepped.getPosition()._x, kZoneTolerance );
    SW_EXPECT_NEAR( predicted._z, stepped.getPosition()._z, 0.05f );
    SW_EXPECT_NEAR( 20.0f, stepped.getPosition()._y, kZoneTolerance );
}

SW_TEST_FILE_END()
