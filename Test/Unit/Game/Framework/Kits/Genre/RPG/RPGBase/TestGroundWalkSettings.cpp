// GroundWalkSettings — 걸음이 `WalkSweep::walkWithin` 과 같은 자리를 내는지 본다. 막는 바디가 없는 씬(manager 없음)이다. 키트 Game_RPGBase(nogpu).
#include "pch.h"

#include "Core/Math/Math.h"

#include "Game/Framework/Kits/Genre/RPG/RPGBase/GroundWalkSettings.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGroundWalkSettings )

using namespace sw;

namespace
{
    void expectSame( const float2& expected, const float2& actual )
    {
        SW_EXPECT_EQUAL( expected._x, actual._x );
        SW_EXPECT_EQUAL( expected._y, actual._y );
    }
} // namespace

/** @brief [GroundWalkSettingsTest] walk 는 옛 호출 `walkWithin( ground, move * ( _moveSpeed * dt ), _bodyRadius, min, max )` 와 같은 자리를 낸다 */
SW_TEST_CASE( GroundWalkSettingsTest, WalkEqualsTheOldDirectorCall )
{
    const GroundWalkSettings settings{
        {-2.0f, -4.0f},
        {20.0f,  4.0f}
    };
    const float2 arrGround[] = {
        { 0.0f, 0.0f},
        {19.5f, 0.0f},
        {-1.5f, 3.5f}
    };
    const float2 arrMove[] = {
        { 1.0f, 0.0f},
        { 0.0f, 1.0f},
        {-1.0f, 0.0f},
        { 0.0f, 0.0f}
    };
    const float32 deltaTime = 0.125f; // 한 걸음이 0.5 m
    for ( const float2& ground : arrGround )
    {
        for ( const float2& move : arrMove )
        {
            const float2 walked  = settings.walk( nullptr, ground, move, deltaTime );
            const float2 oldCall = WalkSweep::walkWithin( nullptr, ground, move * ( settings._moveSpeed * deltaTime ), settings._bodyRadius, settings._min, settings._max );
            expectSame( oldCall, walked );
            expectSame( ( ground + move * 0.5f ).clamped( settings._min, settings._max ), walked );
        }
    }
    // 빠르기 0 이면 제자리, 네모 밖에서 시작하면 네모로 끌어온다
    GroundWalkSettings still = settings;
    still._moveSpeed         = 0.0f;
    expectSame( float2{ 1.0f, 1.0f }, still.walk( nullptr, float2{ 1.0f, 1.0f }, float2{ 1.0f, 1.0f }, 1.0f ) );
    expectSame( float2{ 20.0f, 4.0f }, still.walk( nullptr, float2{ 30.0f, 9.0f }, float2{ 1.0f, 1.0f }, 1.0f ) );
}

SW_TEST_FILE_END()
