// HubMatchSessionTest — 잃은 허브에 다시 붙을지의 판정(nogpu).
#include "pch.h"

#include "Core/Base/expected.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Samples/Hub/Online/HubMatchSession.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestHubMatchSession )

using namespace sw;

namespace
{
    /** @struct HubMatchSessionTestAccess @brief `HubMatchSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubMatchSessionTestAccess
    {
        static constexpr const utf8* kShouldReconnectHub = "shouldReconnectHub";

        static bool shouldReconnectHub( NetDisconnectReason reason, const optional<NetShutdownNotification>& notification ) { return test::ReflectedMethod<bool( NetDisconnectReason, const optional<NetShutdownNotification>& )>::callStatic<HubMatchSession>( kShouldReconnectHub, reason, notification ); }
    };
} // namespace

/** @brief [HubMatchSessionTest] 시간 초과 · 줄 넘침 · 서버 재시작이면 다시 붙고, 점검 · 운영자 종료 · 까닭 없는 닫힘(추방 · 같은 계정의 다른 접속)이면 붙지 않는다 */
SW_TEST_CASE( HubMatchSessionTest, ReconnectsTheHubOnlyWhenTheServerComesBack )
{
    const auto makeNotification = []( NetShutdownReason reason )
    {
        NetShutdownNotification notification;
        notification._reason = reason;
        return optional<NetShutdownNotification>{ notification };
    };
    SW_EXPECT_TRUE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::Timeout, nullopt ) );
    SW_EXPECT_TRUE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::ReceiveOverflow, nullopt ) ); // 앱이 멈춘 동안 신뢰 메시지가 넘쳤다
    SW_EXPECT_TRUE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::ReliableOverflow, nullopt ) );
    SW_EXPECT_TRUE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::ReliableTimeout, nullopt ) );
    SW_EXPECT_TRUE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::Remote, makeNotification( NetShutdownReason::ServerRestart ) ) );
    SW_EXPECT_FALSE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::Remote, nullopt ) );
    SW_EXPECT_FALSE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::Timeout, makeNotification( NetShutdownReason::Maintenance ) ) );
    SW_EXPECT_FALSE( HubMatchSessionTestAccess::shouldReconnectHub( NetDisconnectReason::Remote, makeNotification( NetShutdownReason::ServerStopped ) ) );
}

SW_TEST_FILE_END()
