// PadClaimTrackerTest — 패드 칸들이 XInput 사용자 · HID 장치를 나눠 쥐는 규칙(nogpu): 한 패드는 한 칸, 쥔 패드는 뽑힐 때까지 그 칸, 답 없는 장치는 한동안 건너뛰기, 가장 낮은 빈 칸만 찾기.
// 실제 XInput 읽기(`XInputGamepadBackend::poll`)와 HID 열기(`HidGamepad::open`)는 장치가 있어야 해 이 테스트가 보지 못한다.
#include "pch.h"

#include "Engine/Platform/Input/Windows/HidGamepad.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPadClaimTracker )

using namespace sw;

/** @brief [PadClaimTrackerTest] 쥔 장치는 다른 칸에 보이지 않고, 놓으면 다시 보인다 */
SW_TEST_CASE( PadClaimTrackerTest, ClaimedDeviceIsHiddenUntilReleased )
{
    PadClaimTracker tracker;
    const wstring   first{ L"\\\\?\\hid#vid_054c&pid_0ce6#1" };
    const wstring   second{ L"\\\\?\\hid#vid_054c&pid_0ce6#2" };
    SW_EXPECT_TRUE( tracker.isAvailable( first ) );

    tracker.addClaim( first );
    SW_EXPECT_FALSE( tracker.isAvailable( first ) );
    SW_EXPECT_TRUE( tracker.isAvailable( second ) ); // 같은 모델의 다른 패드는 다음 칸이 연다

    tracker.removeClaim( 0, first );
    SW_EXPECT_TRUE( tracker.isAvailable( first ) );
}

/** @brief [PadClaimTrackerTest] 답하지 않은 장치는 정해진 훑기 수만큼 건너뛴 뒤 다시 열어 본다 */
SW_TEST_CASE( PadClaimTrackerTest, RejectedDeviceIsSkippedForSomeScans )
{
    PadClaimTracker tracker;
    const wstring   emptyGripSlot{ L"\\\\?\\hid#vid_057e&pid_200e&mi_01#1" };
    tracker.addRejected( emptyGripSlot );
    for ( uint32 scan = 0; scan + 1 < PadClaimTracker::kRejectedScanCount; ++scan )
    {
        SW_EXPECT_TRUE( tracker.startScan( 0 ) );
        SW_EXPECT_FALSE( tracker.isAvailable( emptyGripSlot ) );
    }
    SW_EXPECT_TRUE( tracker.startScan( 0 ) );
    SW_EXPECT_TRUE( tracker.isAvailable( emptyGripSlot ) );
}

/** @brief [PadClaimTrackerTest] 패드를 찾는 칸은 한 번에 하나이고 낮은 칸이 먼저다. 패드를 얻으면 다음 칸으로 넘어간다 */
SW_TEST_CASE( PadClaimTrackerTest, LowestEmptySlotScans )
{
    PadClaimTracker tracker;
    SW_EXPECT_TRUE( tracker.startScan( 1 ) );
    SW_EXPECT_FALSE( tracker.startScan( 2 ) ); // 1 번 칸이 찾는 중이다
    SW_EXPECT_TRUE( tracker.startScan( 0 ) );  // 더 낮은 칸이 비면 그 칸이 찾는다
    SW_EXPECT_FALSE( tracker.startScan( 1 ) );

    tracker.stopSeeking( 1 ); // 찾는 칸이 아닌 칸의 알림은 자리를 바꾸지 않는다
    SW_EXPECT_FALSE( tracker.startScan( 1 ) );
    tracker.stopSeeking( 0 ); // 0 번 칸이 패드를 얻었다
    SW_EXPECT_TRUE( tracker.startScan( 1 ) );
}

/** @brief [PadClaimTrackerTest] XInput 사용자 번호는 한 칸만 쥐고, 꽂힌 것 가운데 낮은 번호부터 나간다. 놓은 번호는 다시 쥘 수 있다 */
SW_TEST_CASE( PadClaimTrackerTest, XInputUserGoesToOneSlot )
{
    PadClaimTracker tracker;
    const uint32    secondAndFourth = ( 1u << 1 ) | ( 1u << 3 );
    SW_EXPECT_FALSE( tracker.claimXInputUser( 0u ).has_value() ); // 꽂힌 패드가 없다

    const optional<uint32> first = tracker.claimXInputUser( secondAndFourth );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_EQUAL( 1u, *first );
    const optional<uint32> second = tracker.claimXInputUser( secondAndFourth );
    SW_REQUIRE_TRUE( second.has_value() );
    SW_EXPECT_EQUAL( 3u, *second );
    SW_EXPECT_FALSE( tracker.claimXInputUser( secondAndFourth ).has_value() ); // 둘 다 쥐였다

    tracker.releaseXInputUser( 0, 1 ); // 뽑혔다가 다시 꽂혔다
    const optional<uint32> again = tracker.claimXInputUser( secondAndFourth );
    SW_REQUIRE_TRUE( again.has_value() );
    SW_EXPECT_EQUAL( 1u, *again );
}

/**
 * @brief [PadClaimTrackerTest] HID 패드가 쥔 칸과 같은 번호의 XInput 패드가 나중에 꽂혀도 HID 패드는 제 칸에 남고, XInput 패드는 그때 빈 가장 낮은 칸이 쥔다
 * @details 회귀: 칸 번호가 XInput 사용자 번호였을 때 0 번 칸의 DualSense 는 XInput 사용자 0 이 꽂히면 닫히고 1 번 칸에 다시 열려 패드 번호가 바뀌었다.
 *          칸마다의 차례(`XInputGamepadBackend::poll`)를 그대로 따라 부른다 — 패드를 쥔 칸은 찾지 않는다.
 */
SW_TEST_CASE( PadClaimTrackerTest, LateXInputPadDoesNotMoveHeldPad )
{
    PadClaimTracker tracker;
    const wstring   dualSense{ L"\\\\?\\hid#vid_054c&pid_0ce6#1" };
    const uint32    noXInputPad = 0u;
    const uint32    xInputUser0 = 1u << 0;

    // 0 번 칸: XInput 패드가 없어 DualSense 를 HID 로 쥔다
    SW_REQUIRE_TRUE( tracker.startScan( 0 ) );
    SW_EXPECT_FALSE( tracker.claimXInputUser( noXInputPad ).has_value() );
    tracker.addClaim( dualSense );
    tracker.stopSeeking( 0 );

    // XInput 패드가 사용자 0 으로 꽂혔다. 0 번 칸은 패드를 쥐고 있어 찾지 않고, 1 번 칸이 찾는다
    SW_REQUIRE_TRUE( tracker.startScan( 1 ) );
    const optional<uint32> claimed = tracker.claimXInputUser( xInputUser0 );
    SW_REQUIRE_TRUE( claimed.has_value() );
    SW_EXPECT_EQUAL( 0u, *claimed ); // 1 번 칸이 XInput 사용자 0 을 쥔다
    tracker.stopSeeking( 1 );
    SW_EXPECT_FALSE( tracker.isAvailable( dualSense ) ); // DualSense 는 0 번 칸에 그대로다

    // 다음 빈 칸은 이미 쥔 XInput 사용자 0 도, DualSense 도 받지 못한다
    SW_REQUIRE_TRUE( tracker.startScan( 2 ) );
    SW_EXPECT_FALSE( tracker.claimXInputUser( xInputUser0 ).has_value() );
    SW_EXPECT_FALSE( tracker.isAvailable( dualSense ) );
}

/**
 * @brief [PadClaimTrackerTest] 패드를 놓은 칸이 다시 찾는 칸이 된다. 위의 빈 칸이 찾던 중이어도 잠깐 끊긴 패드는 제 칸으로 돌아온다
 * @details 회귀: 0 번 칸의 무선 패드가 1 초 안에 다시 붙으면 찾던 1 번 칸이 쥐어 패드 번호가 바뀌고, 혼자 하는 판의 조작이 끊겼다.
 */
SW_TEST_CASE( PadClaimTrackerTest, ReleasingSlotSeeksBeforeHigherSlots )
{
    PadClaimTracker tracker;
    const wstring   dualSense{ L"\\\\?\\hid#vid_054c&pid_0ce6#1" };
    const uint32    xInputUser0 = 1u << 0;
    for ( const bool bXInput : { true, false } )
    {
        SW_REQUIRE_TRUE( tracker.startScan( 0 ) );
        if ( bXInput )
            (void)tracker.claimXInputUser( xInputUser0 );
        else
            tracker.addClaim( dualSense );
        tracker.stopSeeking( 0 );
        SW_REQUIRE_TRUE( tracker.startScan( 1 ) ); // 1 번 칸이 찾는 중이다

        if ( bXInput )
            tracker.releaseXInputUser( 0, 0 );
        else
            tracker.removeClaim( 0, dualSense );
        SW_EXPECT_FALSE( tracker.startScan( 1 ) );
        SW_EXPECT_TRUE( tracker.startScan( 0 ) );
    }

    // 더 낮은 칸이 찾는 중이면 위 칸이 놓아도 자리가 올라가지 않는다
    tracker.removeClaim( 2, dualSense );
    SW_EXPECT_FALSE( tracker.startScan( 2 ) );
}

SW_TEST_FILE_END()
