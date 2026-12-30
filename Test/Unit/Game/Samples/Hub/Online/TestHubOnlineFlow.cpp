// HubOnlineFlowTest — 잃은 허브에 다시 붙을지의 판정(nogpu).
#include "pch.h"

#include "Core/Base/expected.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestHubOnlineFlow )

using namespace sw;

namespace
{
    /** @struct HubOnlineFlowTestAccess @brief `HubOnlineFlow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubOnlineFlowTestAccess
    {
        static constexpr const utf8* kShouldReconnectHub = "shouldReconnectHub";

        static bool shouldReconnectHub( NetDisconnectReason reason, const optional<NetShutdownNotification>& notification ) { return test::ReflectedMethod<bool( NetDisconnectReason, const optional<NetShutdownNotification>& )>::callStatic<HubOnlineFlow>( kShouldReconnectHub, reason, notification ); }
    };
} // namespace

/** @brief [HubOnlineFlowTest] 시간 초과 · 줄 넘침 · 서버 재시작이면 다시 붙고, 점검 · 운영자 종료 · 까닭 없는 닫힘(추방 · 같은 계정의 다른 접속)이면 붙지 않는다 */
SW_TEST_CASE( HubOnlineFlowTest, ReconnectsTheHubOnlyWhenTheServerComesBack )
{
    const auto makeNotification = []( NetShutdownReason reason )
    {
        NetShutdownNotification notification;
        notification._reason = reason;
        return optional<NetShutdownNotification>{ notification };
    };
    SW_EXPECT_TRUE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::Timeout, nullopt ) );
    SW_EXPECT_TRUE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::ReceiveOverflow, nullopt ) ); // 앱이 멈춘 동안 신뢰 메시지가 넘쳤다
    SW_EXPECT_TRUE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::ReliableOverflow, nullopt ) );
    SW_EXPECT_TRUE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::ReliableTimeout, nullopt ) );
    SW_EXPECT_TRUE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::Remote, makeNotification( NetShutdownReason::ServerRestart ) ) );
    SW_EXPECT_FALSE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::Remote, nullopt ) );
    SW_EXPECT_FALSE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::Timeout, makeNotification( NetShutdownReason::Maintenance ) ) );
    SW_EXPECT_FALSE( HubOnlineFlowTestAccess::shouldReconnectHub( NetDisconnectReason::Remote, makeNotification( NetShutdownReason::ServerStopped ) ) );
}

SW_TEST_FILE_END()
