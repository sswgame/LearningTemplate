// HidPadClaimTrackerTest — 패드 칸들이 HID 장치를 나눠 여는 규칙(nogpu): 한 장치는 한 칸, 답 없는 장치는 한동안 건너뛰기, 가장 낮은 빈 칸만 훑기.
// 실제 HID 열기(`HidGamepad::open`)는 장치가 있어야 해 이 테스트가 보지 못한다.
#include "pch.h"

#include "Engine/Platform/Input/Windows/HidGamepad.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHidPadClaimTracker )

using namespace sw;

/** @brief [HidPadClaimTrackerTest] 쥔 장치는 다른 칸에 보이지 않고, 놓으면 다시 보인다 */
SW_TEST_CASE( HidPadClaimTrackerTest, ClaimedDeviceIsHiddenUntilReleased )
{
    HidPadClaimTracker tracker;
    const wstring      first{ L"\\\\?\\hid#vid_054c&pid_0ce6#1" };
    const wstring      second{ L"\\\\?\\hid#vid_054c&pid_0ce6#2" };
    SW_EXPECT_TRUE( tracker.isAvailable( first ) );

    tracker.addClaim( first );
    SW_EXPECT_FALSE( tracker.isAvailable( first ) );
    SW_EXPECT_TRUE( tracker.isAvailable( second ) ); // 같은 모델의 다른 패드는 다음 칸이 연다

    tracker.removeClaim( first );
    SW_EXPECT_TRUE( tracker.isAvailable( first ) );
}

/** @brief [HidPadClaimTrackerTest] 답하지 않은 장치는 정해진 훑기 수만큼 건너뛴 뒤 다시 열어 본다 */
SW_TEST_CASE( HidPadClaimTrackerTest, RejectedDeviceIsSkippedForSomeScans )
{
    HidPadClaimTracker tracker;
    const wstring      emptyGripSlot{ L"\\\\?\\hid#vid_057e&pid_200e&mi_01#1" };
    tracker.addRejected( emptyGripSlot );
    for ( uint32 scan = 0; scan + 1 < HidPadClaimTracker::kRejectedScanCount; ++scan )
    {
        SW_EXPECT_TRUE( tracker.startScan( 0 ) );
        SW_EXPECT_FALSE( tracker.isAvailable( emptyGripSlot ) );
    }
    SW_EXPECT_TRUE( tracker.startScan( 0 ) );
    SW_EXPECT_TRUE( tracker.isAvailable( emptyGripSlot ) );
}

/** @brief [HidPadClaimTrackerTest] 패드를 찾는 칸은 한 번에 하나이고 낮은 칸이 먼저다. 패드를 얻으면 다음 칸으로 넘어간다 */
SW_TEST_CASE( HidPadClaimTrackerTest, LowestEmptySlotScans )
{
    HidPadClaimTracker tracker;
    SW_EXPECT_TRUE( tracker.startScan( 1 ) );
    SW_EXPECT_FALSE( tracker.startScan( 2 ) ); // 1 번 칸이 찾는 중이다
    SW_EXPECT_TRUE( tracker.startScan( 0 ) );  // 더 낮은 칸이 비면 그 칸이 찾는다
    SW_EXPECT_FALSE( tracker.startScan( 1 ) );

    tracker.stopSeeking( 1 ); // 찾는 칸이 아닌 칸의 알림은 자리를 바꾸지 않는다
    SW_EXPECT_FALSE( tracker.startScan( 1 ) );
    tracker.stopSeeking( 0 ); // 0 번 칸이 패드를 얻었다
    SW_EXPECT_TRUE( tracker.startScan( 1 ) );
}

SW_TEST_FILE_END()
