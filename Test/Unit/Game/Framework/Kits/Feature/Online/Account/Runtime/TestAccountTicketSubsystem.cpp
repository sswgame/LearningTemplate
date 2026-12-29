// AccountTicketSubsystemTest — 접속 티켓 받기 도우미(`AccountTicketSubsystem`)의 입구 검사: 빈 칸 · 0 이하 시한 · `host:port` 가 아닌 주소는 연결을 열기 전에 이유와 함께 거절하고,
// 자격 없이 붙는 길로 대신하지 않는다. 로그인 → 티켓의 성공 길은 로그인 서버 두 프로세스 시나리오(`net.ticketconnect`)가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTicketSubsystem.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestAccountTicketSubsystem )

using namespace sw;

// 비밀번호 칸은 평문 글로 꺼내지지 않는다(로그 서식 · 문자열 칸으로 넘길 수 없다)
static_assert( std::is_same_v<decltype( AccountTicketSubsystem::Params::_password ), SecretText> );
static_assert( std::is_convertible_v<decltype( AccountTicketSubsystem::Params::_password ), string_view> == false );

namespace
{
    struct TicketConnectTestUtil
    {
        static AccountTicketSubsystem::Params makeRequest()
        {
            AccountTicketSubsystem::Params request;
            request._loginAddress = "127.0.0.1:7000";
            request._loginName    = "alice";
            request._password     = "secret";
            request._serverID     = "game-1";
            request._gameBuild    = "1.0.0";
            request._platform     = "windows";
            request._timeout      = Duration::fromMilliseconds( 1000 );
            return request;
        }

        /** @brief @p request 가 연결 전에 거절되고 이유가 @p pExpectedPart 를 담는지 봅니다. */
        static void expectRefused( AccountTicketSubsystem::Params request, const utf8* pExpectedPart )
        {
            AccountTicketSubsystem connector;
            NetConnectCredentials  credentials;
            const expected<void>   failed1 = connector.requestTicket( std::move( request ), credentials );
            SW_REQUIRE_FALSE( failed1.has_value() );
            StringBuilder<constant::buffer::kMax512> error1Builder;
            error1Builder.appendFormat( "%#", failed1.error() );
            const sw::string error1( error1Builder.view() );
            SW_EXPECT_TRUE( error1.find( pExpectedPart ) != string::npos );
        }
    };
    using Util = TicketConnectTestUtil;
} // namespace

/** @brief [AccountTicketSubsystemTest] 필수 칸 하나라도 비면 연결을 열지 않고 거절한다(빈 값으로 조용히 시도하지 않는다) */
SW_TEST_CASE( AccountTicketSubsystemTest, IncompleteRequestIsRefused )
{
    const utf8* const kNeeds = "needs the login address";
    {
        AccountTicketSubsystem::Params request = Util::makeRequest();
        request._loginAddress.clear();
        Util::expectRefused( std::move( request ), kNeeds );
    }
    {
        AccountTicketSubsystem::Params request = Util::makeRequest();
        request._loginName.clear();
        Util::expectRefused( std::move( request ), kNeeds );
    }
    {
        AccountTicketSubsystem::Params request = Util::makeRequest();
        request._password.secureZero();
        Util::expectRefused( std::move( request ), kNeeds );
    }
    {
        AccountTicketSubsystem::Params request = Util::makeRequest();
        request._serverID.clear();
        Util::expectRefused( std::move( request ), kNeeds );
    }
    {
        AccountTicketSubsystem::Params request = Util::makeRequest();
        request._timeout                       = Duration::zero();
        Util::expectRefused( std::move( request ), kNeeds );
    }
}

/** @brief [AccountTicketSubsystemTest] 로그인 주소는 host:port 여야 한다 — 포트 없는 주소는 이유를 적고 거절한다 */
SW_TEST_CASE( AccountTicketSubsystemTest, AddressWithoutPortIsRefused )
{
    AccountTicketSubsystem::Params request = Util::makeRequest();
    request._loginAddress                  = "not an address";
    Util::expectRefused( std::move( request ), "needs host:port" );
}

/**
 * @brief [AccountTicketSubsystemTest] 요청을 옮겨도 비밀번호는 복사된다. 옮긴 원본이 값을 쥔 채 사라질 때 지우므로 버퍼에 평문이 남지 않는다
 * @details 변이: 칸이 `string` 이면 옮긴 원본은 빈 글로 보이지만 작은 글 버퍼에 비밀번호 바이트가 남는다(이 기대가 진다).
 */
SW_TEST_CASE( AccountTicketSubsystemTest, MovedRequestKeepsItsOwnPasswordCopyToWipe )
{
    AccountTicketSubsystem::Params source = Util::makeRequest();
    AccountTicketSubsystem::Params moved  = std::move( source );
    SW_EXPECT_TRUE( moved._password.reveal() == "secret" );
    SW_EXPECT_TRUE( source._password.reveal() == "secret" ); // NOLINT(bugprone-use-after-move) — 옮긴 뒤 원본이 제 사본을 쥐고 있어야 지운다
    source._password.secureZero();
    SW_EXPECT_TRUE( source._password.empty() );
    SW_EXPECT_TRUE( moved._password.reveal() == "secret" );
}

/** @brief [AccountTicketSubsystemTest] 거절된 뒤에도 닫기는 몇 번이든 된다(연결이 없다) */
SW_TEST_CASE( AccountTicketSubsystemTest, ShutdownWithoutConnectionIsSafe )
{
    AccountTicketSubsystem         connector;
    NetConnectCredentials          credentials;
    AccountTicketSubsystem::Params request = Util::makeRequest();
    request._password.secureZero();
    const expected<void> acquired = connector.requestTicket( std::move( request ), credentials );
    connector.shutdown();
    connector.shutdown();
    SW_REQUIRE_FALSE( acquired.has_value() );
    SW_EXPECT_FALSE( acquired.error().message().empty() );
}

SW_TEST_FILE_END()
