// RadialMenuTest: 휠 화면의 스틱 방향 → 칸 판정(nogpu, 화면을 열지 않는다).
#include "pch.h"

#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRadialMenu )

using namespace sw;

namespace
{
    /** @struct RadialMenuScreenTestAccess @brief `RadialMenuScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RadialMenuScreenTestAccess
    {
        static constexpr const utf8* kComputeSlotOffset = "computeSlotOffset";
        static constexpr const utf8* kFindStickSlot = "findStickSlot";

        static float2          computeSlotOffset( int32 index, int32 count, float32 radius ) { return test::ReflectedMethod<float2( int32, int32, float32 )>::callStatic<RadialMenuScreen>( kComputeSlotOffset, index, count, radius ); }
        static optional<int32> findStickSlot( const float2& stick, int32 count, float32 deadZone ) { return test::ReflectedMethod<optional<int32>( const float2&, int32, float32 )>::callStatic<RadialMenuScreen>( kFindStickSlot, stick, count, deadZone ); }
    };
} // namespace

/** @brief [RadialMenuTest] 위가 0 번이고 시계 방향이며, 단추 자리(`computeSlotOffset`)와 같은 칸을 가리킨다(화면 y 는 아래가 +) */
SW_TEST_CASE( RadialMenuTest, StickPointsAtTheSlotDrawnInThatDirection )
{
    SW_EXPECT_TRUE( RadialMenuScreenTestAccess::findStickSlot( float2{ 0.0f, 1.0f }, 8, 0.5f ) == 0 );
    SW_EXPECT_TRUE( RadialMenuScreenTestAccess::findStickSlot( float2{ 1.0f, 0.0f }, 8, 0.5f ) == 2 );
    SW_EXPECT_TRUE( RadialMenuScreenTestAccess::findStickSlot( float2{ 0.0f, -1.0f }, 8, 0.5f ) == 4 );
    SW_EXPECT_TRUE( RadialMenuScreenTestAccess::findStickSlot( float2{ -1.0f, 0.0f }, 8, 0.5f ) == 6 );
    for ( int32 index = 0; index < 8; ++index )
    {
        const float2 offset = RadialMenuScreenTestAccess::computeSlotOffset( index, 8, 1.0f );
        SW_EXPECT_TRUE( RadialMenuScreenTestAccess::findStickSlot( float2{ offset._x, -offset._y }, 8, 0.5f ) == index );
    }
}

/** @brief [RadialMenuTest] 0 번 바로 왼쪽은 마지막 칸과의 경계를 넘어 0 번으로 감긴다 */
SW_TEST_CASE( RadialMenuTest, SlightlyLeftOfUpWrapsToTheFirstSlot )
{
    SW_EXPECT_TRUE( RadialMenuScreenTestAccess::findStickSlot( float2{ -0.1f, 1.0f }, 8, 0.5f ) == 0 );
}

/** @brief [RadialMenuTest] 데드존 안 기울기와 빈 휠은 고르지 않는다 */
SW_TEST_CASE( RadialMenuTest, DeadZoneAndEmptyWheelPickNothing )
{
    SW_EXPECT_FALSE( RadialMenuScreenTestAccess::findStickSlot( float2{ 0.3f, 0.3f }, 8, 0.5f ).has_value() );
    SW_EXPECT_FALSE( RadialMenuScreenTestAccess::findStickSlot( float2{ 1.0f, 0.0f }, 0, 0.5f ).has_value() );
}

SW_TEST_FILE_END()
