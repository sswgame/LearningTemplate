// NetStrangerRoadSessionTest — 낯선 동행의 신호 · 상태 본문의 왕복 · 잘림 · 범위(nogpu).
#include "pch.h"

#include "Game/Samples/Hub/MatchNet/NetStrangerRoadSessionComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"

SW_TEST_FILE_BEGIN( TestNetStrangerRoadSession )

using namespace sw;

/** @brief [NetStrangerRoadSessionTest] 두 본문은 왕복하고 잘리거나 남으면 거절된다. 상한을 넘거나 음수인 에너지는 쓰지 않는다 */
SW_TEST_CASE( NetStrangerRoadSessionTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    test::NetBodyTestUtil::expectStrict<NetStrangerRoadMessage::Table::MessageOf<NetStrangerRoadPingMessage>>( StrangerPingBody{} );
    StrangerPartnerView view;
    view._myEnergy      = 1000000;
    view._partnerEnergy = 40;
    view._pingCount     = 3;
    view._bPaired       = true;
    test::NetBodyTestUtil::expectStrict<NetStrangerRoadMessage::Table::MessageOf<NetStrangerRoadStateMessage>>( view );

    view._myEnergy = 1000001;
    test::NetBodyTestUtil::expectWriteRefused<NetStrangerRoadMessage::Table::MessageOf<NetStrangerRoadStateMessage>>( view );
    view._myEnergy = -1;
    test::NetBodyTestUtil::expectWriteRefused<NetStrangerRoadMessage::Table::MessageOf<NetStrangerRoadStateMessage>>( view );
}

SW_TEST_FILE_END()
