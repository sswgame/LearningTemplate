// HubOnlineFlowTest — 잃은 허브에 다시 붙을지의 판정(nogpu).
#include "pch.h"

#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHubOnlineFlow )

using namespace sw;

/** @brief [HubOnlineFlowTest] 시간 초과 · 줄 넘침 · 서버 재시작이면 다시 붙고, 점검 · 운영자 종료 · 까닭 없는 닫힘(추방 · 같은 계정의 다른 접속)이면 붙지 않는다 */
SW_TEST_CASE( HubOnlineFlowTest, ReconnectsTheHubOnlyWhenTheServerComesBack )
{
    const auto makeNotification = []( GameShutdownReason reason )
    {
        GameShutdownNotification notification;
        notification._reason = reason;
        return optional<GameShutdownNotification>{ notification };
    };
    SW_EXPECT_TRUE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::Timeout, nullopt ) );
    SW_EXPECT_TRUE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::ReceiveOverflow, nullopt ) ); // 앱이 멈춘 동안 신뢰 메시지가 넘쳤다
    SW_EXPECT_TRUE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::ReliableOverflow, nullopt ) );
    SW_EXPECT_TRUE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::ReliableTimeout, nullopt ) );
    SW_EXPECT_TRUE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::Remote, makeNotification( GameShutdownReason::ServerRestart ) ) );
    SW_EXPECT_FALSE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::Remote, nullopt ) );
    SW_EXPECT_FALSE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::Timeout, makeNotification( GameShutdownReason::Maintenance ) ) );
    SW_EXPECT_FALSE( HubOnlineFlow::shouldReconnectHub( NetDisconnectReason::Remote, makeNotification( GameShutdownReason::ServerStopped ) ) );
}

SW_TEST_FILE_END()
