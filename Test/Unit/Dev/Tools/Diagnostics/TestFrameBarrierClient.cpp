// FrameBarrierClientTest — 프레임 장벽 참가자의 이름 검사(nogpu). 이름은 조정자 프로토콜의 공백으로 나눈 한 칸이라 붙기 전에 거른다.
// 보내기 · `go` 받기 · 끊김은 조정자(`Scripts/network_sessions/frame_barrier.py`)와 맞물린 여러 프로세스 세션이 본다 — 소켓 유틸에 듣는 쪽이 없어 여기서 상대를 세우지 않는다.
#include "pch.h"

#include "Dev/Tools/Diagnostics/FrameBarrierClient.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameBarrierClient )

using namespace sw;

/** @brief [FrameBarrierClientTest] 빈 이름 · 공백이나 줄바꿈이 든 이름 · 64 자를 넘는 이름은 붙지 않고 거절한다 — 보고 줄(`done <이름> <ns>`)의 칸이 어긋나지 않는다 */
SW_TEST_CASE( FrameBarrierClientTest, InvalidNamesAreRejectedBeforeConnecting )
{
    // 주소는 읽히지 않는다 — 이름 검사가 먼저라 소켓을 열지 않는다.
    constexpr const utf8* kAddress = "127.0.0.1:1";
    FrameBarrierClient    client;
    SW_EXPECT_FALSE( client.initialize( kAddress, "" ) );
    SW_EXPECT_FALSE( client.initialize( kAddress, "client one" ) );
    SW_EXPECT_FALSE( client.initialize( kAddress, "client\none" ) );
    SW_EXPECT_FALSE( client.initialize( kAddress, string( 65, 'a' ) ) );
}

SW_TEST_FILE_END()
