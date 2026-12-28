// LoginSecretVaultTest — 연동 비밀 봉인: 형식 [머리 표 · 판][nonce][암호문 + 태그], 같은 키 · 같은 문맥(제공자 이름)에서만 풀리고, 바꾼 바이트 · 짧은 바이트 · 다른 머리 · 준비 전은 거절한다.
// 암호는 가짜 AEAD(`FakeNetSecurityProvider`, 키 · nonce · AAD 를 섞은 태그)로 본다 — 실제 AES-GCM 은 OpenSSL 제공자의 몫이다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"

SW_TEST_FILE_BEGIN( TestLoginSecretVault )

using namespace sw;

namespace
{
    struct LoginSecretVaultTestUtil
    {
        static void fillKey( uint8 ( &keys )[LoginSecretVault::kKeySize], uint8 seed )
        {
            for ( int32 index = 0; index < LoginSecretVault::kKeySize; ++index )
            {
                keys[index] = static_cast<uint8>( seed + index );
            }
        }
    };

    /** @brief 난수와 AEAD 를 켠 가짜 제공자에 키를 박은 봉인 도구입니다. */
    struct VaultFixture
    {
        test::FakeNetSecurityProvider _security{};
        LoginSecretVault              _vault{};

        explicit VaultFixture( uint8 keySeed = 7 )
        {
            _security._bRandomOk = SW_TRUE;
            _security._bAEADOk   = SW_TRUE;
            uint8 keys[LoginSecretVault::kKeySize];
            LoginSecretVaultTestUtil::fillKey( keys, keySeed );
            _vault.initialize( &_security, keys );
        }
    };
} // namespace

/** @brief [LoginSecretVaultTest] 봉인한 비밀은 같은 문맥으로 풀리고, 형식은 [머리 8][nonce 12][암호문 + 태그 16] 이며 봉인마다 nonce 가 다르다 */
SW_TEST_CASE( LoginSecretVaultTest, SealThenOpenRoundTrips )
{
    VaultFixture  fixture;
    vector<uint8> sealedList;
    SW_REQUIRE_TRUE( fixture._vault.seal( "refresh-token-abc", "apple", sealedList ) );
    SW_EXPECT_EQUAL( sealedList.size(), size_t( LoginSecretVault::kNonceOffset + NetSecurityConstant::kAEADNonceSize + 17 + NetSecurityConstant::kAEADTagSize ) );
    vector<uint8> heads;
    LoginSecretVault::kFormat.write( heads );
    SW_EXPECT_TRUE( vector<uint8>( sealedList.begin(), sealedList.begin() + static_cast<ptrdiff_t>( heads.size() ) ) == heads );

    SecretText plain;
    SW_REQUIRE_TRUE( fixture._vault.open( sealedList, "apple", plain ) );
    SW_EXPECT_TRUE( plain.reveal() == "refresh-token-abc" );
    SW_EXPECT_FALSE( fixture._vault.open( sealedList, "google", plain ) );
    SW_EXPECT_TRUE( plain.empty() ); // 실패한 풀기는 앞 값을 남기지 않는다

    vector<uint8> seconds;
    SW_REQUIRE_TRUE( fixture._vault.seal( "refresh-token-abc", "apple", seconds ) );
    SW_EXPECT_TRUE( seconds != sealedList ); // 같은 평문이라도 nonce 가 달라 봉인이 다르다
}

/** @brief [LoginSecretVaultTest] 다른 제공자 이름(문맥)이나 다른 키로는 풀리지 않는다 — 다른 제공자의 레코드를 바꿔 끼울 수 없다 */
SW_TEST_CASE( LoginSecretVaultTest, OtherContextOrKeyDoesNotOpen )
{
    VaultFixture  fixture;
    vector<uint8> sealedList;
    SW_REQUIRE_TRUE( fixture._vault.seal( "secret", "apple", sealedList ) );

    SecretText plain;
    SW_EXPECT_FALSE( fixture._vault.open( sealedList, "google", plain ) );
    VaultFixture otherKey( 99 );
    SW_EXPECT_FALSE( otherKey._vault.open( sealedList, "apple", plain ) );
    SW_EXPECT_TRUE( plain.empty() );
}

/** @brief [LoginSecretVaultTest] 바꾼 바이트, 태그보다 짧은 바이트는 거절한다 */
SW_TEST_CASE( LoginSecretVaultTest, TamperedOrShortIsRejected )
{
    VaultFixture  fixture;
    vector<uint8> sealedList;
    SW_REQUIRE_TRUE( fixture._vault.seal( "secret", "apple", sealedList ) );
    SecretText plain;

    vector<uint8> tamperedBytes = sealedList;
    tamperedBytes[LoginSecretVault::kNonceOffset + NetSecurityConstant::kAEADNonceSize] ^= 0x01; // 암호문 첫 바이트
    SW_EXPECT_FALSE( fixture._vault.open( tamperedBytes, "apple", plain ) );

    const vector<uint8> shortList( sealedList.begin(), sealedList.begin() + static_cast<ptrdiff_t>( LoginSecretVault::kNonceOffset + NetSecurityConstant::kAEADNonceSize + NetSecurityConstant::kAEADTagSize - 1 ) );
    SW_EXPECT_FALSE( fixture._vault.open( shortList, "apple", plain ) );
    SW_EXPECT_FALSE( fixture._vault.open( vector<uint8>{}, "apple", plain ) );

    vector<uint8> emptyPlainBytes; // 빈 평문도 봉인되고 태그만 남는다
    SW_REQUIRE_TRUE( fixture._vault.seal( "", "apple", emptyPlainBytes ) );
    SW_EXPECT_TRUE( fixture._vault.open( emptyPlainBytes, "apple", plain ) );
    SW_EXPECT_TRUE( plain.empty() );
}

/** @brief [LoginSecretVaultTest] 머리의 표가 다르거나 판이 다르면 태그를 보기 전에 거절한다 */
SW_TEST_CASE( LoginSecretVaultTest, WrongHeadIsRefused )
{
    VaultFixture  fixture;
    vector<uint8> sealedList;
    SW_REQUIRE_TRUE( fixture._vault.seal( "secret", "apple", sealedList ) );
    SecretText plain;
    SW_REQUIRE_TRUE( fixture._vault.open( sealedList, "apple", plain ) );

    const auto withHead = [&sealedList]( const FormatDesc& format )
    {
        vector<uint8> heads;
        format.write( heads );
        vector<uint8> bytesList = sealedList;
        std::copy( heads.begin(), heads.end(), bytesList.begin() );
        return bytesList;
    };
    SW_EXPECT_FALSE( fixture._vault.open( withHead( FormatDesc{ "NOPE" } ), "apple", plain ) );
    SW_EXPECT_FALSE( fixture._vault.open( withHead( FormatDesc{ "SWSV", LoginSecretVault::kFormat._version + 1 } ), "apple", plain ) );
    SW_EXPECT_TRUE( plain.empty() );
}

/** @brief [LoginSecretVaultTest] 준비 전 · 종료 뒤 · 난수나 AEAD 를 만들지 못하면 봉인하지 않는다 — 평문으로 저장하는 길이 없다 */
SW_TEST_CASE( LoginSecretVaultTest, NotReadyOrMissingCryptoRefuses )
{
    LoginSecretVault idle;
    vector<uint8>    sealedList;
    SecretText       plain;
    SW_EXPECT_FALSE( idle.isReady() );
    SW_EXPECT_FALSE( idle.seal( "secret", "apple", sealedList ) );
    SW_EXPECT_TRUE( sealedList.empty() );

    VaultFixture fixture;
    SW_REQUIRE_TRUE( fixture._vault.seal( "secret", "apple", sealedList ) );
    fixture._security._bRandomOk = SW_FALSE;
    vector<uint8> noRandomBytes;
    SW_EXPECT_FALSE( fixture._vault.seal( "secret", "apple", noRandomBytes ) );
    fixture._security._bAEADOk = SW_FALSE;
    SW_EXPECT_FALSE( fixture._vault.open( sealedList, "apple", plain ) );

    fixture._security._bAEADOk = SW_TRUE;
    fixture._vault.shutdown();
    SW_EXPECT_FALSE( fixture._vault.isReady() );
    SW_EXPECT_FALSE( fixture._vault.open( sealedList, "apple", plain ) );
}

SW_TEST_FILE_END()
