// SeaCrewInputTest — 선원 조작을 다시 보낼지 가리는 축 판정(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSeaCrewInput )

using namespace sw;

/** @brief [SeaCrewInputTest] 축은 실리는 양자화 칸으로 견준다 — 한 칸 안의 떨림은 같은 입력이고, 칸 경계를 넘으면 차이가 작아도 다른 입력이다 */
SW_TEST_CASE( SeaCrewInputTest, SticksCompareByTheirQuantizedStep )
{
    SeaCrewInput sent;
    sent._walkX = 0.26f; // 칸 5(0.25)
    SeaCrewInput jitter;
    jitter._walkX = 0.27f; // 같은 칸
    SW_EXPECT_FALSE( jitter.hasDifferentStick( sent ) );

    SeaCrewInput below;
    below._helmY = 0.2748f; // 칸 5
    SeaCrewInput above;
    above._helmY = 0.2752f; // 칸 6 — 날 값의 차이는 0.0004 다
    SW_EXPECT_TRUE( above.hasDifferentStick( below ) );
}

SW_TEST_FILE_END()
