// LoginTicketMasterKeyTest · PlatformLoginProviderConfigTest — 계정 키트 서버의 설정 읽기: 티켓 주 키의 16 진 글, 외부 로그인 제공자 항목(방식별 필수 키 · 모르는 키 · 이름 규칙 · 기본 주체 경로).
// 철자가 틀린 설정이 조용히 기본값이 되지 않는지 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/IPlatformLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/PlatformLoginProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/AppleLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAccountServiceDesc )

using namespace sw;

namespace
{
    /** @struct PlatformLoginProviderConfigTestAccess @brief `PlatformLoginProviderConfig` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlatformLoginProviderConfigTestAccess
    {
        static constexpr const utf8* kCreate = "create";
        static constexpr const utf8* kIsValidSettings = "isValidSettings";

        static unique_ptr<IPlatformLoginProvider> create( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pProvider, HTTPClient* pHTTPClient ) { return test::ReflectedMethod<unique_ptr<IPlatformLoginProvider>( const PlatformLoginProviderConfig&, INetSecurityProvider*, HTTPClient* )>::callStatic<PlatformLoginProviderConfig>( kCreate, settings, pProvider, pHTTPClient ); }
        static bool                               isValidSettings( const PlatformLoginProviderConfig& settings ) { return test::ReflectedMethod<bool( const PlatformLoginProviderConfig& )>::callStatic<PlatformLoginProviderConfig>( kIsValidSettings, settings ); }
    };

    /** @struct LoginTicketAuthorityTestAccess @brief `LoginTicketAuthority` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoginTicketAuthorityTestAccess
    {
        static constexpr const utf8* kParseMasterKeyHex = "parseMasterKeyHex";

        template <typename... Args>
        static decltype( auto ) parseMasterKeyHex( Args&&... args )
        {
            return test::ReflectedMethod<bool( string_view, uint8 ( & )[LoginTicketAuthority::kMasterKeySize] )>::callStatic<LoginTicketAuthority>( kParseMasterKeyHex, std::forward<Args>( args )... );
        }
    };

    struct AccountConfigTestUtil
    {
        [[nodiscard]] static bool readProvider( string_view text, PlatformLoginProviderConfig& outSettings )
        {
            const auto [entry, bEntryRead] = JSONFields::readText<OnlineProviderEntry>( text, "entry" );
            SW_EXPECT_TRUE( bEntryRead );
            const expected<void> read = PlatformLoginProviderConfig::readEntry( entry, outSettings );
            SW_EXPECT_TRUE( read.has_value() || read.error().message().empty() == false ); // 실패면 까닭이 있다
            return read.has_value();
        }
    };
} // namespace

/** @brief [LoginTicketMasterKeyTest] 주 키는 16 진수 64 자이고 앞이 높은 자리다. 대문자 · 앞뒤 공백은 받고, 길이 · 글자가 틀리면 거절한다 */
SW_TEST_CASE( LoginTicketMasterKeyTest, ParseHex )
{
    static_assert( LoginTicketAuthority::kMasterKeySize == 32 );
    string text;
    for ( int32 index = 0; index < LoginTicketAuthority::kMasterKeySize; ++index )
    {
        static constexpr const utf8* kDigits = "0123456789abcdef";
        text.push_back( kDigits[( index >> 4 ) & 0xF] );
        text.push_back( kDigits[index & 0xF] );
    }
    uint8 arrKey[LoginTicketAuthority::kMasterKeySize]{};
    SW_REQUIRE_TRUE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( text, arrKey ) );
    for ( int32 index = 0; index < LoginTicketAuthority::kMasterKeySize; ++index )
    {
        SW_EXPECT_EQUAL( static_cast<uint8>( index ), arrKey[index] );
    }

    fixed_string<constant::buffer::kMax128> upper;
    formatstring( upper, "  %#\n", text );
    for ( utf8& character : upper )
    {
        character = CharUtil::toUpper( character );
    }
    uint8 arrUpper[LoginTicketAuthority::kMasterKeySize]{};
    SW_EXPECT_TRUE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( upper.view(), arrUpper ) );
    SW_EXPECT_EQUAL( uint8( 31 ), arrUpper[31] );

    uint8 arrBad[LoginTicketAuthority::kMasterKeySize]{};
    SW_EXPECT_FALSE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( "", arrBad ) );
    SW_EXPECT_FALSE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( text.substr( 2 ), arrBad ) );
    fixed_string<constant::buffer::kMax128> tooLong;
    formatstring( tooLong, "%#00", text );
    SW_EXPECT_FALSE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( tooLong.view(), arrBad ) );
    string notHex = text;
    notHex[10]    = 'g';
    SW_EXPECT_FALSE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( notHex, arrBad ) );

    // 뒤쪽 글자가 틀리면 앞에서 채운 바이트도 지운다 — 반쪽 키가 남지 않는다.
    string lateBad = text;
    lateBad[40]    = 'z';
    uint8 arrPartial[LoginTicketAuthority::kMasterKeySize]{};
    SW_EXPECT_FALSE( LoginTicketAuthorityTestAccess::parseMasterKeyHex( lateBad, arrPartial ) );
    for ( const uint8 value : arrPartial )
    {
        SW_EXPECT_EQUAL( uint8( 0 ), value );
    }
}

/** @brief [PlatformLoginProviderConfigTest] 방식마다 필수 키를 읽고, 주체 경로의 기본값은 OIDC 가 `sub` · 프로필이 `id` 다 */
SW_TEST_CASE( PlatformLoginProviderConfigTest, ReadsEachType )
{
    {
        PlatformLoginProviderConfig settings;
        SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"https://j","clientIds":["a","b"]})", settings ) );
        SW_EXPECT_TRUE( settings._type == PlatformLoginProviderType::OIDC );
        SW_EXPECT_EQUAL( string( "sub" ), settings._subjectPath );
        SW_EXPECT_EQUAL( size_t( 2 ), settings._listClientID.size() );
        SW_EXPECT_TRUE( settings._bRequireNonce == SW_TRUE ); // 적지 않으면 켠다 — 끄는 것은 파일에 남는다
        SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"requireNonce":false})", settings ) );
        SW_EXPECT_TRUE( settings._bRequireNonce == SW_FALSE );
    }
    {
        PlatformLoginProviderConfig settings;
        SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"kakao","type":"AccessTokenProfile","profileUrl":"https://p","subjectPath":"response.id","audiencePath":"app_id","clientIds":["1234"]})", settings ) );
        SW_EXPECT_TRUE( settings._type == PlatformLoginProviderType::AccessTokenProfile );
        SW_EXPECT_EQUAL( string( "response.id" ), settings._subjectPath );
        SW_EXPECT_EQUAL( string( "app_id" ), settings._audiencePath );
    }
    {
        PlatformLoginProviderConfig settings;
        SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"plain","type":"AccessTokenProfile","profileUrl":"https://p","audiencePath":"app_id","clientIds":["1"]})", settings ) );
        SW_EXPECT_EQUAL( string( "id" ), settings._subjectPath );
    }
    {
        PlatformLoginProviderConfig settings;
        SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"steam","type":"TicketQuery","profileUrl":"https://q","ticketParam":"ticket","keyParam":"key","keySecretEnvironment":"K","identityParam":"identity","identity":"swlogin","resultPath":"response.params.result","resultValue":"OK"})", settings ) );
        SW_EXPECT_TRUE( settings._type == PlatformLoginProviderType::TicketQuery );
    }
    {
        PlatformLoginProviderConfig settings;
        SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"apple","type":"AppleSignIn","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"teamId":"T","signingKeyId":"S","keySecretEnvironment":"K"})", settings ) );
        SW_EXPECT_TRUE( settings._type == PlatformLoginProviderType::AppleSignIn );
        SW_EXPECT_TRUE( settings._bRequireNonce == SW_TRUE );
        SW_EXPECT_EQUAL( string( "sub" ), settings._subjectPath );
    }
}

/** @brief [PlatformLoginProviderConfigTest] 모르는 키 · 다른 방식의 키 · 모르는 방식 · 빠진 필수 키 · 규칙 밖 이름 · 참거짓이 아닌 requireNonce 는 오류다 */
SW_TEST_CASE( PlatformLoginProviderConfigTest, RefusesBrokenEntries )
{
    // 방식의 구조체를 읽는 JSONFields 가 키 이름과 함께 남긴다
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    for ( const utf8* pText : {
              R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"typo":1})",
              R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"ticketParam":"ticket"})", // TicketQuery 의 키다
              R"({"name":"google","type":"saml"})",
              R"({"name":"google","type":"oidc","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"]})", // 열거자 이름은 철자 그대로다
              R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"https://j"})",
              R"({"name":"google","type":"OIDC","jwksUrl":"https://j","clientIds":["a"]})",
              R"({"name":"Google","type":"AccessTokenProfile","profileUrl":"https://p"})",
              R"({"name":"","type":"AccessTokenProfile","profileUrl":"https://p"})",
              R"({"name":"averyveryverylongname","type":"AccessTokenProfile","profileUrl":"https://p"})",
              R"({"name":"naver","type":"AccessTokenProfile"})",
              R"({"name":"naver","type":"AccessTokenProfile","profileUrl":"https://p"})",                         // 받은 앱을 확인할 길이 없다 — 토큰 치환
              R"({"name":"naver","type":"AccessTokenProfile","profileUrl":"https://p","audiencePath":"app_id"})", // 받아들일 앱 id 가 없다
              R"({"name":"naver","type":"AccessTokenProfile","profileUrl":"https://p","clientIds":["1"]})",       // 앱 id 경로가 없다
              R"({"name":"steam","type":"TicketQuery","profileUrl":"https://q","ticketParam":"ticket","keyParam":"key","identityParam":"identity","identity":"swlogin","resultPath":"r","resultValue":"OK"})",
              R"({"name":"steam","type":"TicketQuery","profileUrl":"https://q","ticketParam":"ticket","keyParam":"key","keySecretEnvironment":"K","resultPath":"r","resultValue":"OK"})",
              R"({"name":"steam","type":"TicketQuery","profileUrl":"https://q","ticketParam":"ticket","keyParam":"key","keySecretEnvironment":"K","identityParam":"identity","identity":"a&b","resultPath":"r","resultValue":"OK"})",
              R"({"name":"apple","type":"AppleSignIn","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"teamId":"T","keySecretEnvironment":"K"})",
              R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"requireNonce":"maybe"})",
          } )
    {
        PlatformLoginProviderConfig settings;
        SW_EXPECT_FALSE_MSG( AccountConfigTestUtil::readProvider( pText, settings ), pText );
    }
}

/**
 * @brief [PlatformLoginProviderConfigTest] 주소 칸 넷은 설정을 읽을 때 https 만 받는다(개발 빌드도 루프백 밖의 평문은 거절). 읽은 주소는 나눈 값으로 남아 요청마다 다시 읽지 않는다
 * @details 변이: 칸을 글로 두고 요청마다 `parseFromConfig` 하던 때는 평문 주소가 기동을 지나 요청이 빈 주소로 조용히 끝났다.
 */
SW_TEST_CASE( PlatformLoginProviderConfigTest, URLsAreCheckedWhenRead )
{
    for ( const utf8* pText : {
              R"({"name":"google","type":"OIDC","issuer":"https://i","jwksUrl":"http://j","clientIds":["a"]})",
              R"({"name":"kakao","type":"AccessTokenProfile","profileUrl":"http://p","audiencePath":"app_id","clientIds":["1"]})",
              R"({"name":"apple","type":"AppleSignIn","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"teamId":"T","signingKeyId":"S","keySecretEnvironment":"K","tokenUrl":"http://t"})",
              R"({"name":"apple","type":"AppleSignIn","issuer":"https://i","jwksUrl":"https://j","clientIds":["a"],"teamId":"T","signingKeyId":"S","keySecretEnvironment":"K","revokeUrl":"ftp://r"})",
          } )
    {
        PlatformLoginProviderConfig settings;
        SW_EXPECT_FALSE_MSG( AccountConfigTestUtil::readProvider( pText, settings ), pText );
    }
    PlatformLoginProviderConfig settings;
    SW_REQUIRE_TRUE( AccountConfigTestUtil::readProvider(
        R"({"name":"apple","type":"AppleSignIn","issuer":"https://i","jwksUrl":"https://j/keys","clientIds":["a"],"teamId":"T","signingKeyId":"S","keySecretEnvironment":"K","tokenUrl":"https://t/token"})", settings ) );
    SW_EXPECT_EQUAL( string( "j" ), settings._jwksURL.getAddress()._host );
    SW_EXPECT_EQUAL( string( "https://t/token" ), AppleLoginProvider::resolveTokenURL( settings ).str() );
    SW_EXPECT_EQUAL( string( AppleLoginProvider::kDefaultRevokeURL ), AppleLoginProvider::resolveRevokeURL( settings ).str() ); // 비우면 공식 주소
}

/** @brief [PlatformLoginProviderConfigTest] 공장은 틀린 설정이나 HTTP 클라이언트 없이는 만들지 않는다. 애플 로그인은 공장이 아니라 제공자 묶음이 만든다 */
SW_TEST_CASE( PlatformLoginProviderConfigTest, FactoryRefusesWhatItCannotBuild )
{
    PlatformLoginProviderConfig settings;
    settings._name       = "naver";
    settings._type       = PlatformLoginProviderType::AccessTokenProfile;
    settings._profileURL = SecureURL::parse( "https://p" ).value();
    SW_EXPECT_FALSE( PlatformLoginProviderConfigTestAccess::isValidSettings( settings ) ); // 받은 앱 확인이 없다
    settings._audiencePath = "app_id";
    settings._listClientID = { "1234" };
    SW_EXPECT_TRUE( PlatformLoginProviderConfigTestAccess::isValidSettings( settings ) );
    SW_EXPECT_NULL( PlatformLoginProviderConfigTestAccess::create( settings, nullptr, nullptr ) );

    settings._subjectPath.clear();
    SW_EXPECT_FALSE( PlatformLoginProviderConfigTestAccess::isValidSettings( settings ) );
}

/**
 * @brief [PlatformLoginProviderConfigTest] 받은 앱 칸을 공식 문서로 확인하지 못한 프로필 API(네이버)는 앱 id 칸을 적어도 액세스 토큰 로그인으로 세우지 않는다. 대소문자가 달라도 같은 호스트다
 * @details 변이: 호스트 확인을 빼면 `audiencePath` 를 지어내 적은 설정이 통과해, 응답에 없는 칸을 대조하는 제공자가 선다.
 */
SW_TEST_CASE( PlatformLoginProviderConfigTest, RefusesProfileHostsWithoutAppCheck )
{
    for ( const utf8* pText : {
              R"({"name":"naver","type":"AccessTokenProfile","profileUrl":"https://openapi.naver.com/v1/nid/me","subjectPath":"response.id","audiencePath":"client_id","clientIds":["1"]})",
              R"({"name":"naver","type":"AccessTokenProfile","profileUrl":"https://OpenAPI.Naver.com/v1/nid/me","subjectPath":"response.id","audiencePath":"client_id","clientIds":["1"]})",
          } )
    {
        PlatformLoginProviderConfig settings;
        SW_EXPECT_FALSE_MSG( AccountConfigTestUtil::readProvider( pText, settings ), pText );
    }
    PlatformLoginProviderConfig verified; // 앱 칸(`app_id`)을 문서로 확인한 프로필 API
    SW_EXPECT_TRUE( AccountConfigTestUtil::readProvider( R"({"name":"kakao","type":"AccessTokenProfile","profileUrl":"https://kapi.kakao.com/v1/user/access_token_info","audiencePath":"app_id","clientIds":["1"]})", verified ) );
}

SW_TEST_FILE_END()
