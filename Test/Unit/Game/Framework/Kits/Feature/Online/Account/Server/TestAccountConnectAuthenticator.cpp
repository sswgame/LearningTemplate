// AccountConnectAuthenticatorTest — 게임 서버의 접속 티켓 확인: 로그인 서버가 발급한 티켓은 그 서버 · 시한 안에서만 맞고, 맞으면 티켓 비밀과 계정을 돌려주며,
// 바꾼 바이트 · 길이 · 다른 키 · 받아들이기 정책 밖 계정은 거절한다. 암호는 결정적인 가짜(FNV)로 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Hash/Hash.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountConnectAuthenticator.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IConnectAdmission.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Account/Server/FakeLoginCrypto.h"

SW_TEST_FILE_BEGIN( TestAccountConnectAuthenticator )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr UnixMilliseconds kExpires = kNow + Duration::fromMilliseconds( 60000 );
    constexpr uint64           kAccount = 42;
    constexpr uint64           kSession = 7;

    const span<const IConnectAdmission* const> kListAcceptAll{}; ///< 받아들이기 정책이 없는 서버다(티켓이 맞는 계정은 모두 받는다)

    /** @brief 계정 하나만 받아들이는 정책입니다(매칭 배정 모양). */
    class AllowOneAccount final : public IConnectAdmission
    {
    public:
        explicit AllowOneAccount( AccountID accountID )
            : _accountID{ accountID }
        {
        }

        bool isAccepted( AccountID accountID ) const override { return accountID == _accountID; }

    private:
        AccountID _accountID;
    };

    struct AccountConnectAuthenticatorTestUtil
    {
        static void fillKey( uint8 ( &arrKey )[LoginTicketAuthority::kMasterKeySize], uint8 seed )
        {
            for ( int32 index = 0; index < LoginTicketAuthority::kMasterKeySize; ++index )
            {
                arrKey[index] = static_cast<uint8>( seed + index );
            }
        }
    };

    /** @brief 로그인 서버(발급)와 게임 서버(확인)가 같은 마스터 키를 나눈 모양입니다. */
    struct TicketFixture
    {
        test::FakeLoginCrypto     _crypto{};
        LoginTicketAuthority _authority{};
        NetGameTicket        _ticket{};

        explicit TicketFixture( uint8 keySeed = 3 )
        {
            uint8 arrKey[LoginTicketAuthority::kMasterKeySize];
            AccountConnectAuthenticatorTestUtil::fillKey( arrKey, keySeed );
            _authority.initialize( &_crypto, arrKey );
        }

        bool issue( const utf8* pServerID ) { return _authority.issueTicket( kAccount, kSession, hashed_string( pServerID ), kExpires, _ticket ); }
    };
} // namespace

/** @brief [AccountConnectAuthenticatorTest] 그 서버에 발급한 티켓은 시한 안에 맞고, 티켓 비밀(키 유도 솔트)과 계정을 돌려준다 */
SW_TEST_CASE( AccountConnectAuthenticatorTest, IssuedTicketFindsSecretAndAccount )
{
    TicketFixture fixture;
    SW_REQUIRE_TRUE( fixture.issue( "game-1" ) );
    AccountConnectAuthenticator authenticator( &fixture._authority, hashed_string( "game-1" ), kListAcceptAll );
    authenticator.setNow( kNow );

    NetSessionSecret secret;
    uint64           principalID = 0;
    SW_REQUIRE_TRUE( authenticator.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( kAccount, principalID );
    for ( int32 index = 0; index < NetGameTicket::kSecretSize; ++index )
    {
        SW_EXPECT_EQUAL( fixture._ticket._secret.reveal()[index], secret._arrByte[index] );
    }
}

/** @brief [AccountConnectAuthenticatorTest] 시한이 지났거나, 다른 서버의 티켓이거나, 다른 마스터 키로 발급했으면 거절한다 */
SW_TEST_CASE( AccountConnectAuthenticatorTest, ExpiredOtherServerOrOtherKeyIsRejected )
{
    TicketFixture fixture;
    SW_REQUIRE_TRUE( fixture.issue( "game-1" ) );
    NetSessionSecret secret;
    uint64           principalID = 0;

    AccountConnectAuthenticator expired( &fixture._authority, hashed_string( "game-1" ), kListAcceptAll );
    expired.setNow( kExpires ); // 시한과 같은 시각부터 지난 것이다
    SW_EXPECT_FALSE( expired.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );

    AccountConnectAuthenticator otherServer( &fixture._authority, hashed_string( "game-2" ), kListAcceptAll );
    otherServer.setNow( kNow );
    SW_EXPECT_FALSE( otherServer.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );

    TicketFixture               otherKey( 77 );
    AccountConnectAuthenticator otherKeyServer( &otherKey._authority, hashed_string( "game-1" ), kListAcceptAll );
    otherKeyServer.setNow( kNow );
    SW_EXPECT_FALSE( otherKeyServer.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( uint64( 0 ), principalID );
}

/** @brief [AccountConnectAuthenticatorTest] 본문을 바꾼 티켓(계정 바꿔치기), 길이가 다른 토큰, 확인기 없는 서버는 거절한다 */
SW_TEST_CASE( AccountConnectAuthenticatorTest, TamperedOrMisSizedTokenIsRejected )
{
    TicketFixture fixture;
    SW_REQUIRE_TRUE( fixture.issue( "game-1" ) );
    AccountConnectAuthenticator authenticator( &fixture._authority, hashed_string( "game-1" ), kListAcceptAll );
    authenticator.setNow( kNow );
    NetSessionSecret secret;
    uint64           principalID = 0;

    NetGameTicket tampered = fixture._ticket;
    tampered._arrToken[0] ^= 0x01; // 계정 id 의 낮은 바이트
    SW_EXPECT_FALSE( authenticator.tryGetSessionSecret( tampered._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_FALSE( authenticator.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize - 1, secret, principalID ) );
    SW_EXPECT_FALSE( authenticator.tryGetSessionSecret( nullptr, NetGameTicket::kTokenSize, secret, principalID ) );

    AccountConnectAuthenticator noAuthority( nullptr, hashed_string( "game-1" ), kListAcceptAll );
    noAuthority.setNow( kNow );
    SW_EXPECT_FALSE( noAuthority.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( uint64( 0 ), principalID );
}

/** @brief [AccountConnectAuthenticatorTest] 티켓이 맞아도 받아들이기 정책 밖 계정(매칭 배정 밖)은 거절하고, 배정된 계정은 받는다 */
SW_TEST_CASE( AccountConnectAuthenticatorTest, AdmissionPolicyAcceptsValidTickets )
{
    TicketFixture fixture;
    SW_REQUIRE_TRUE( fixture.issue( "game-1" ) );
    NetSessionSecret secret;
    uint64           principalID = 0;

    const AllowOneAccount          acceptOther( kAccount + 1 );
    const IConnectAdmission* const arrOther[] = { &acceptOther };
    AccountConnectAuthenticator    closed( &fixture._authority, hashed_string( "game-1" ), arrOther );
    closed.setNow( kNow );
    SW_EXPECT_FALSE( closed.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( uint64( 0 ), principalID );

    const AllowOneAccount          acceptThis( kAccount );
    const IConnectAdmission* const arrThis[] = { &acceptThis };
    AccountConnectAuthenticator    open( &fixture._authority, hashed_string( "game-1" ), arrThis );
    open.setNow( kNow );
    SW_EXPECT_TRUE( open.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( kAccount, principalID );
}

/** @brief [AccountConnectAuthenticatorTest] 정책이 여럿이면(매칭 배정 + 점검) 모두 받아야 받는다 — 배정받았어도 다른 정책(점검)이 거절하면 거절한다 */
SW_TEST_CASE( AccountConnectAuthenticatorTest, EveryAdmissionPolicyMustAccept )
{
    TicketFixture fixture;
    SW_REQUIRE_TRUE( fixture.issue( "game-1" ) );
    NetSessionSecret secret;
    uint64           principalID = 0;

    const AllowOneAccount          assigned( kAccount );
    const AllowOneAccount          maintenanceAllowsOther( kAccount + 1 );
    const IConnectAdmission* const arrBoth[] = { &assigned, &maintenanceAllowsOther };
    AccountConnectAuthenticator    blocked( &fixture._authority, hashed_string( "game-1" ), arrBoth );
    blocked.setNow( kNow );
    SW_EXPECT_FALSE( blocked.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( uint64( 0 ), principalID );

    const AllowOneAccount          maintenanceAllowsThis( kAccount );
    const IConnectAdmission* const arrOpen[] = { &assigned, &maintenanceAllowsThis };
    AccountConnectAuthenticator    open( &fixture._authority, hashed_string( "game-1" ), arrOpen );
    open.setNow( kNow );
    SW_EXPECT_TRUE( open.tryGetSessionSecret( fixture._ticket._arrToken, NetGameTicket::kTokenSize, secret, principalID ) );
    SW_EXPECT_EQUAL( kAccount, principalID );
}

SW_TEST_FILE_END()
