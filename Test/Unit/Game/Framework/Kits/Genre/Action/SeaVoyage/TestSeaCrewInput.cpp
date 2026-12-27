// SeaCrewInputTest — 선원 조작을 다시 보낼지 가리는 축 판정(nogpu).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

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

/**
 * @brief [SeaCrewInputTest] 호스트가 읽는 축은 `NetStickAxis::toReceived` 가 말한 값과 비트까지 같다 — 예측이 걷는 값(`computeWalk`)과 호스트가 걷는 값이 한 식이다
 * @details 결함: 키트가 `round( v / step ) * step` 을 따로 적어 직렬화의 `min + 칸 * step` 과 끝 비트가 달랐고(0.05 와 -1 + 21 * 0.05), 범위 밖 값은 자르지 않았다.
 */
SW_TEST_CASE( SeaCrewInputTest, SticksArriveAsNetStickAxisSays )
{
    for ( float32 value = -1.3f; value <= 1.3f; value += 0.013f )
    {
        SeaCrewInput sent;
        sent._walkX = value;
        sent._helmY = -value;
        BitWriter writer;
        SW_REQUIRE_TRUE( LayoutSerializer::write( sent, writer ) );
        const vector<uint8> bytes = writer.getBytes();
        SeaCrewInput        received;
        SW_REQUIRE_TRUE( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), received ) == LayoutReadResult::Ok );
        SW_EXPECT_TRUE( received._walkX == NetStickAxis::toReceived( value ) );
        SW_EXPECT_TRUE( received._helmY == NetStickAxis::toReceived( -value ) );
        SW_EXPECT_FALSE( received.hasDifferentStick( sent ) ); // 받은 값과 보낸 값은 같은 칸이다
    }
}

SW_TEST_FILE_END()
