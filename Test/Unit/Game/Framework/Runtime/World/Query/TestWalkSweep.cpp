// WalkSweep::walkWithin · GroundWalkSettings — 점 이동 디렉터 셋(JRPG · MonsterCollector · MonsterHunt)이 옛 코드에서 글자까지 같게 적던 걸음
// `( 자리 + 걸음 ).clamped( min, max )` 와 설정 묶음이 같은 값을 낸다. 막는 바디가 없는 씬(manager 없음)에서 본다. nogpu.
#include "pch.h"

#include "Core/Math/Math.h"

#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWalkSweep )

using namespace sw;

struct WalkSweepTestInternal
{
    /** @brief 옛 세 사본의 식입니다: 걸은 만큼(막는 바디 없음 = delta)을 더해 네모로 자른다. */
    static float2 oldWalk( const float2& ground, const float2& delta, const float2& min, const float2& max ) { return ( ground + delta ).clamped( min, max ); }

    static void expectSame( const float2& expected, const float2& actual )
    {
        SW_EXPECT_EQUAL( expected._x, actual._x );
        SW_EXPECT_EQUAL( expected._y, actual._y );
    }
};

/** @brief [WalkSweepTest] 네모 안 · 밖 · 경계에서 walkWithin 이 옛 `( 자리 + 걸음 ).clamped` 와 같다 */
SW_TEST_CASE( WalkSweepTest, WalkWithinMatchesTheOldClampAfterWalk )
{
    const float2 min{ -2.0f, -3.0f };
    const float2 max{ 14.0f, 3.0f };
    struct Row
    {
        float2 _ground;
        float2 _delta;
    };
    const Row arrRow[] = {
        {  { 0.0f, 0.0f },  { 1.0f, 0.5f } }, // 안
        { { 13.5f, 0.0f },  { 2.0f, 0.0f } }, // 오른쪽 밖으로
        { { -1.5f, 0.0f }, { -2.0f, 0.0f } }, // 왼쪽 밖으로
        {  { 0.0f, 2.5f },  { 0.0f, 1.0f } }, // 위쪽 밖으로
        { { 0.0f, -2.5f }, { 0.0f, -1.0f } }, // 아래쪽 밖으로
        { { 13.0f, 0.0f },  { 1.0f, 0.0f } }, // 딱 경계
        {  { 14.0f, 3.0f }, { 0.0f, 0.0f } }, // 모서리에서 제자리
        {  { 20.0f, 9.0f }, { 0.0f, 0.0f } }, // 이미 밖에서 시작하면 안으로 끌어온다
        { { 13.0f, 2.0f },  { 4.0f, -8.0f } }, // 두 축이 함께 밖
    };
    for ( const Row& row : arrRow )
    {
        WalkSweepTestInternal::expectSame( WalkSweepTestInternal::oldWalk( row._ground, row._delta, min, max ), WalkSweep::walkWithin( nullptr, row._ground, row._delta, 0.3f, min, max ) );
    }
}

/** @brief [WalkSweepTest] 막는 바디가 없으면 몸 반지름은 걸음을 바꾸지 않는다(반지름이 자르기에 새지 않는다) */
SW_TEST_CASE( WalkSweepTest, RadiusDoesNotChangeTheWalkWithoutBlockers )
{
    const float2 min{ -8.0f, -4.0f };
    const float2 max{ 16.0f, 4.0f };
    const float2 narrow = WalkSweep::walkWithin( nullptr, float2{ 1.0f, 1.0f }, float2{ 2.0f, -1.0f }, 0.05f, min, max );
    const float2 wide   = WalkSweep::walkWithin( nullptr, float2{ 1.0f, 1.0f }, float2{ 2.0f, -1.0f }, 2.0f, min, max );
    WalkSweepTestInternal::expectSame( float2{ 3.0f, 0.0f }, narrow );
    WalkSweepTestInternal::expectSame( narrow, wide );
}

/** @brief [GroundWalkSettingsTest] 네모만 적은 집합체 초기화(세 디렉터의 칸 기본값 꼴)는 옛 기본값(빠르기 4 m/s · 반지름 0.3 m)을 받고 네모가 그대로 선다 */
SW_TEST_CASE( GroundWalkSettingsTest, AggregateInitKeepsTheOldKitValues )
{
    const GroundWalkSettings arrKit[] = {
        { { -2.0f, -3.0f }, { 14.0f, 3.0f } }, // JRPG 길
        { { -8.0f, -4.0f }, { 16.0f, 4.0f } }, // 몬스터 수집 들판
        { { -2.0f, -4.0f }, { 20.0f, 4.0f } }, // 몬스터 사냥 늪
    };
    const float2 arrMin[] = { { -2.0f, -3.0f }, { -8.0f, -4.0f }, { -2.0f, -4.0f } };
    const float2 arrMax[] = { { 14.0f, 3.0f }, { 16.0f, 4.0f }, { 20.0f, 4.0f } };
    for ( size_t index = 0; index < 3; ++index )
    {
        WalkSweepTestInternal::expectSame( arrMin[index], arrKit[index]._min );
        WalkSweepTestInternal::expectSame( arrMax[index], arrKit[index]._max );
        SW_EXPECT_EQUAL( 4.0f, arrKit[index]._moveSpeed );
        SW_EXPECT_EQUAL( 0.3f, arrKit[index]._bodyRadius );
    }
    const GroundWalkSettings defaults;
    WalkSweepTestInternal::expectSame( float2{ 0.0f, 0.0f }, defaults._min );
    WalkSweepTestInternal::expectSame( float2{ 0.0f, 0.0f }, defaults._max );
    SW_EXPECT_EQUAL( 4.0f, defaults._moveSpeed );
    SW_EXPECT_EQUAL( 0.3f, defaults._bodyRadius );
}

/** @brief [GroundWalkSettingsTest] walk 는 옛 호출 `walkWithin( ground, move * ( _moveSpeed * dt ), _bodyRadius, min, max )` 와 같은 자리를 낸다 */
SW_TEST_CASE( GroundWalkSettingsTest, WalkEqualsTheOldDirectorCall )
{
    const GroundWalkSettings settings{
        {-2.0f, -4.0f},
        {20.0f,  4.0f}
    };
    const float2  arrGround[] = { { 0.0f, 0.0f }, { 19.5f, 0.0f }, { -1.5f, 3.5f } };
    const float2  arrMove[]   = { { 1.0f, 0.0f }, { 0.0f, 1.0f }, { -1.0f, 0.0f }, { 0.0f, 0.0f } };
    const float32 deltaTime   = 0.125f; // 한 걸음이 0.5 m
    for ( const float2& ground : arrGround )
    {
        for ( const float2& move : arrMove )
        {
            const float2 walked  = settings.walk( nullptr, ground, move, deltaTime );
            const float2 oldCall = WalkSweep::walkWithin( nullptr, ground, move * ( settings._moveSpeed * deltaTime ), settings._bodyRadius, settings._min, settings._max );
            WalkSweepTestInternal::expectSame( oldCall, walked );
            WalkSweepTestInternal::expectSame( WalkSweepTestInternal::oldWalk( ground, move * 0.5f, settings._min, settings._max ), walked );
        }
    }
    // 빠르기 0 이면 제자리, 네모 밖에서 시작하면 네모로 끌어온다
    GroundWalkSettings still = settings;
    still._moveSpeed         = 0.0f;
    WalkSweepTestInternal::expectSame( float2{ 1.0f, 1.0f }, still.walk( nullptr, float2{ 1.0f, 1.0f }, float2{ 1.0f, 1.0f }, 1.0f ) );
    WalkSweepTestInternal::expectSame( float2{ 20.0f, 4.0f }, still.walk( nullptr, float2{ 30.0f, 9.0f }, float2{ 1.0f, 1.0f }, 1.0f ) );
}

SW_TEST_FILE_END()
