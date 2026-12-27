#include "pch.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPlatformGamepadLayout )

using namespace sw;

/** @brief [PlatformGamepadLayoutTest] W3C standard 배치의 얼굴 · 어깨 · D패드 · 가운데 버튼이 엔진 버튼으로 가고, 방아쇠 · 홈 · 범위 밖은 버튼이 없다 */
SW_TEST_CASE( PlatformGamepadLayoutTest, StandardButtonsMapToEngineButtons )
{
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 0 ) == GamepadButton::A );
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 3 ) == GamepadButton::Y );
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 5 ) == GamepadButton::RightShoulder );
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 8 ) == GamepadButton::Back );
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 9 ) == GamepadButton::Start );
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 12 ) == GamepadButton::DPadUp );
    SW_EXPECT_TRUE( PlatformGamepadLayout::mapStandardButton( 15 ) == GamepadButton::DPadRight );
    SW_EXPECT_FALSE( PlatformGamepadLayout::mapStandardButton( PlatformGamepadLayout::kStandardLeftTrigger ).has_value() );
    SW_EXPECT_FALSE( PlatformGamepadLayout::mapStandardButton( PlatformGamepadLayout::kStandardRightTrigger ).has_value() );
    SW_EXPECT_FALSE( PlatformGamepadLayout::mapStandardButton( 16 ).has_value() );
    SW_EXPECT_FALSE( PlatformGamepadLayout::mapStandardButton( 64 ).has_value() );
    // 번호마다 줄이 하나다 — 번호로 찾는 표라 겹친 줄은 뒤쪽이 죽은 줄이 된다
    uint32 mappedCount = 0;
    uint32 mappedMask  = 0;
    for ( uint32 index = 0; index < PlatformGamepadLayout::kStandardButtonCount; ++index )
    {
        const optional<GamepadButton> button = PlatformGamepadLayout::mapStandardButton( index );
        if ( button.has_value() )
        {
            ++mappedCount;
            mappedMask |= 1u << static_cast<uint32>( *button );
        }
    }
    SW_EXPECT_EQUAL( 14u, mappedCount );
    SW_EXPECT_EQUAL( ( 1u << static_cast<uint32>( GamepadButton::Count ) ) - 1u, mappedMask ); // 엔진 버튼 14 개가 모두 한 번씩 나온다
}

/** @brief [PlatformGamepadLayoutTest] 눌림 배열이 엔진 버튼 비트로 모이고, 방아쇠 · 홈의 눌림은 비트가 없다 */
SW_TEST_CASE( PlatformGamepadLayoutTest, StandardMaskSkipsTriggersAndHome )
{
    bool digitalArray[PlatformGamepadLayout::kStandardButtonCount]{};
    digitalArray[0]     = true; // A
    digitalArray[7]     = true; // 오른 방아쇠 — 축으로 간다
    digitalArray[14]    = true; // D패드 왼쪽
    digitalArray[16]    = true; // 홈 — 엔진 버튼 없음
    const uint32 mask = PlatformGamepadLayout::makeStandardButtonMask( digitalArray, PlatformGamepadLayout::kStandardButtonCount );
    SW_EXPECT_EQUAL( ( 1u << static_cast<uint32>( GamepadButton::A ) ) | ( 1u << static_cast<uint32>( GamepadButton::DPadLeft ) ), mask );
    SW_EXPECT_EQUAL( 0u, PlatformGamepadLayout::makeStandardButtonMask( nullptr, 4 ) );
}

/** @brief [PlatformGamepadLayoutTest] 플랫폼 세로축(아래 +)은 엔진 세로축(위 +)으로 뒤집히고, 해트 축은 문턱으로 두 방향을 나눈다 */
SW_TEST_CASE( PlatformGamepadLayoutTest, StickYFlipsAndHatSplits )
{
    SW_EXPECT_NEAR( 0.75f, PlatformGamepadLayout::toEngineStickY( -0.75f ), 1e-6f );
    bool bNegative = false;
    bool bPositive = false;
    PlatformGamepadLayout::splitHatAxis( -1.0f, bNegative, bPositive );
    SW_EXPECT_TRUE( bNegative );
    SW_EXPECT_FALSE( bPositive );
    PlatformGamepadLayout::splitHatAxis( 0.2f, bNegative, bPositive );
    SW_EXPECT_FALSE( bNegative );
    SW_EXPECT_FALSE( bPositive );
    PlatformGamepadLayout::splitHatAxis( 1.0f, bNegative, bPositive );
    SW_EXPECT_FALSE( bNegative );
    SW_EXPECT_TRUE( bPositive );
}

SW_TEST_FILE_END()
