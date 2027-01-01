#include "pch.h"

#include "Core/Serialization/JSONWriter.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/UnverifiedJWT.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestJSONWebToken )

// JSONWebTokenTest — 신뢰 경계: 서명 · 클레임(iss · aud · exp) 확인을 통과해야 본문을 읽는다. 바꾼 본문 · 다른 키 · 지난 토큰 · 알고리즘 none 을 거절하는지 본다(nogpu).

namespace
{
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };
    constexpr const utf8*          kIssuer   = "https://issuer.test";
    constexpr const utf8*          kAudience = "game-client";

    /** @brief 발급자 · 대상이 맞고 `exp` · (있으면) `iat` 를 실수로 쓴 본문입니다. 경계 값 테스트가 씁니다. */
    sw::JSONText makeNumberPayload( float64 expSeconds, sw::optional<float64> issuedAtSeconds )
    {
        sw::JSONWriter writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( kIssuer );
        writer.key( "aud" );
        writer.valueString( kAudience );
        writer.key( "exp" );
        writer.valueFloat( expSeconds );
        if ( issuedAtSeconds.has_value() )
        {
            writer.key( "iat" );
            writer.valueFloat( *issuedAtSeconds );
        }
        writer.endObject();
        sw::optional<sw::JSONText> text = writer.finish();
        SW_EXPECT_TRUE( text.has_value() );
        return std::move( *text );
    }

    /** @brief 발급자 · `exp` 가 맞고 `aud` 가 배열 @p listAudience, (있으면) `nbf` 가 @p notBeforeSeconds 인 본문입니다. */
    sw::JSONText makeAudiencePayload( const sw::vector<sw::string>& listAudience, sw::optional<float64> notBeforeSeconds )
    {
        sw::JSONWriter writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( kIssuer );
        writer.key( "aud" );
        writer.beginArray();
        for ( const sw::string& audience : listAudience )
        {
            writer.valueString( audience );
        }
        writer.endArray();
        writer.key( "exp" );
        writer.valueInt( kNow.toSeconds() + 3600 );
        if ( notBeforeSeconds.has_value() )
        {
            writer.key( "nbf" );
            writer.valueFloat( *notBeforeSeconds );
        }
        writer.endObject();
        sw::optional<sw::JSONText> text = writer.finish();
        SW_EXPECT_TRUE( text.has_value() );
        return std::move( *text );
    }

    struct SigningKey
    {
        sw::string       _privateKeyPEM{};
        sw::NetPublicKey _publicKey{};
    };

    SigningKey makeKey( sw::INetSecurityProvider& provider )
    {
        SigningKey key;
        SW_EXPECT_TRUE( provider.tryMakeSigningKeyPair( sw::NetSignatureAlgorithm::EcdsaP256Sha256, key._privateKeyPEM, key._publicKey ) );
        return key;
    }

    sw::string sign( sw::INetSecurityProvider& provider, const SigningKey& key, const sw::JSONText& payload )
    {
        sw::string compact;
        SW_EXPECT_TRUE( sw::JWTUtil::tryMakeSigned( provider, sw::NetSignatureAlgorithm::EcdsaP256Sha256, "kid-1", payload, key._privateKeyPEM, compact ) );
        return compact;
    }

    /** @brief 발급 시각이 `kNow` 이고 `kNow` 로부터 @p expiresInSeconds 초 뒤에 끝나는 토큰(`sub` = player-7)입니다. 운영 발급과 같은 `JWTClaims::trySign` 으로 서명한다. */
    sw::string signClaims( sw::INetSecurityProvider& provider, const SigningKey& key, sw::string_view issuer, sw::string_view audience, int64 expiresInSeconds )
    {
        const sw::JWTClaims claims{ issuer, kNow, kNow + sw::Duration::fromSeconds( expiresInSeconds ), audience, "sub", "player-7" };
        sw::string          compact;
        SW_EXPECT_TRUE( claims.trySign( provider, sw::NetSignatureAlgorithm::EcdsaP256Sha256, "kid-1", key._privateKeyPEM, compact ) );
        return compact;
    }

    /** @brief 읽고 ID 토큰 규칙으로 확인합니다. 읽기부터 틀리면 비어 있습니다. */
    sw::optional<sw::JWTVerified> verifyIDToken( sw::INetSecurityProvider& provider, sw::string_view compact, const sw::NetPublicKey& publicKey )
    {
        static const sw::vector<sw::string> s_listAudience{ kAudience };
        sw::UnverifiedJWT                   token;
        if ( token.parse( compact ) == false )
            return sw::nullopt;
        return std::move( token ).verify( provider, publicKey, sw::UnverifiedJWT::ClaimRule::makeIDToken( kIssuer, s_listAudience, kNow, sw::Duration::fromMilliseconds( 60000 ) ) );
    }
} // namespace

/**
 * @brief [JSONWebTokenTest] 맞게 서명한 토큰은 확인을 통과해 클레임을 읽는다
 */
SW_TEST_CASE( JSONWebTokenTest, AcceptsAValidToken )
{
    sw::INetSecurityProvider& provider = sw::GameInstanceSubsystem::getSubsystem<sw::INetSecurityProvider>(); // 키트는 공급자 구현을 모르므로 게임 범위의 공급자      provider = sw::GameInstanceSubsystem::getSubsystem<sw::INetSecurityProvider>(); // 키트는 공급자 구현을 모른다 — 게임 범위의 공급자를 쓴다
    const SigningKey          key      = makeKey( provider );
    const sw::string          compact  = signClaims( provider, key, kIssuer, kAudience, 3600 );

    const sw::optional<sw::JWTVerified> verified = verifyIDToken( provider, compact, key._publicKey );
    SW_REQUIRE_TRUE( verified.has_value() );
    sw::string subject;
    SW_EXPECT_TRUE( verified->getClaims().tryGetPathText( "sub", subject ) );
    SW_EXPECT_EQUAL( sw::string( "player-7" ), subject );
    SW_EXPECT_TRUE( verified->hasOnlyAudiencesIn( { kAudience } ) );
}

/**
 * @brief [JSONWebTokenTest] 다른 키 · 바꾼 본문 · 다른 발급자 · 다른 대상 · 지난 토큰은 모두 거절한다
 */
SW_TEST_CASE( JSONWebTokenTest, RejectsCraftedOrStaleTokens )
{
    sw::INetSecurityProvider& provider = sw::GameInstanceSubsystem::getSubsystem<sw::INetSecurityProvider>(); // 키트는 공급자 구현을 모르므로 게임 범위의 공급자      provider = sw::GameInstanceSubsystem::getSubsystem<sw::INetSecurityProvider>(); // 키트는 공급자 구현을 모른다 — 게임 범위의 공급자를 쓴다
    const SigningKey          key      = makeKey( provider );
    const SigningKey          other    = makeKey( provider );
    const sw::string          valid    = signClaims( provider, key, kIssuer, kAudience, 3600 );

    SW_EXPECT_FALSE( verifyIDToken( provider, valid, other._publicKey ).has_value() );

    // 본문을 다른 토큰의 본문으로 바꿔 끼운다(서명은 그대로) — 서명이 본문을 덮지 않으면 통과한다.
    const sw::string                                  otherBody = signClaims( provider, key, kIssuer, kAudience, 7200 );
    const size_t                                      firstDot  = valid.find( '.' );
    const size_t                                      lastDot   = valid.rfind( '.' );
    const sw::string_view                             validView( valid );
    const sw::string_view                             otherView( otherBody );
    sw::StringBuilder<sw::constant::buffer::kMax2048> swappedBuilder;
    swappedBuilder.appendFormat( "%#%#%#", validView.substr( 0, firstDot ), otherView.substr( otherView.find( '.' ), otherView.rfind( '.' ) - otherView.find( '.' ) ), validView.substr( lastDot ) );
    const sw::string swapped( swappedBuilder.view() );
    SW_EXPECT_FALSE( verifyIDToken( provider, swapped, key._publicKey ).has_value() );

    SW_EXPECT_FALSE( verifyIDToken( provider, signClaims( provider, key, "https://evil.test", kAudience, 3600 ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, signClaims( provider, key, kIssuer, "other-client", 3600 ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, signClaims( provider, key, kIssuer, kAudience, -3600 ), key._publicKey ).has_value() );
}

/**
 * @brief [JSONWebTokenTest] 시각 클레임의 경계 — exp · iat 가 ±1e19 처럼 int64 밀리초로 옮길 수 없으면 서명이 맞아도 거절하고, 소수 초 exp 는 받는다
 */
SW_TEST_CASE( JSONWebTokenTest, RejectsOutOfRangeNumericClaims )
{
    sw::INetSecurityProvider&   provider = sw::GameInstanceSubsystem::getSubsystem<sw::INetSecurityProvider>();
    const SigningKey            key      = makeKey( provider );
    const float64               validExp = static_cast<float64>( kNow.toSeconds() + 3600 );
    const sw::optional<float64> noIssued = sw::nullopt;

    SW_EXPECT_TRUE( verifyIDToken( provider, sign( provider, key, makeNumberPayload( validExp + 0.5, noIssued ) ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeNumberPayload( 1e19, noIssued ) ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeNumberPayload( -1e19, noIssued ) ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeNumberPayload( 1.5, noIssued ) ), key._publicKey ).has_value() );   // 1970 년 — 지났다
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeNumberPayload( validExp, -1e19 ) ), key._publicKey ).has_value() ); // 있는 iat 가 범위 밖
    SW_EXPECT_TRUE( verifyIDToken( provider, sign( provider, key, makeNumberPayload( validExp, static_cast<float64>( kNow.toSeconds() ) ) ), key._publicKey ).has_value() );
}

/**
 * @brief [JSONWebTokenTest] `nbf` 가 허용 오차를 넘는 미래이거나 숫자 범위 밖이면 거절하고, 믿지 않는 대상이 섞이거나 빈 `aud` 배열도 거절한다
 */
SW_TEST_CASE( JSONWebTokenTest, RejectsNotYetValidAndForeignAudiences )
{
    sw::INetSecurityProvider&   provider = sw::GameInstanceSubsystem::getSubsystem<sw::INetSecurityProvider>();
    const SigningKey            key      = makeKey( provider );
    const float64               now      = static_cast<float64>( kNow.toSeconds() );
    const sw::optional<float64> noLimit  = sw::nullopt;

    SW_EXPECT_TRUE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( { kAudience }, now ) ), key._publicKey ).has_value() );
    SW_EXPECT_TRUE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( { kAudience }, now + 30.0 ) ), key._publicKey ).has_value() ); // 허용 오차(60 초) 안
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( { kAudience }, now + 120.0 ) ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( { kAudience }, 1e19 ) ), key._publicKey ).has_value() );

    SW_EXPECT_TRUE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( { kAudience }, noLimit ) ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( { kAudience, "other-client" }, noLimit ) ), key._publicKey ).has_value() );
    SW_EXPECT_FALSE( verifyIDToken( provider, sign( provider, key, makeAudiencePayload( {}, noLimit ) ), key._publicKey ).has_value() );
}

/**
 * @brief [JSONWebTokenTest] 머리에 `crit` 이 있으면 읽지 않는다 — 이해하지 못하는 필수 확장이 걸린 서명을 그냥 받지 않는다
 */
SW_TEST_CASE( JSONWebTokenTest, RejectsCriticalHeaderExtensions )
{
    // {"alg":"ES256"} 와 {"alg":"ES256","crit":["b64"]} 에 같은 본문 {"sub":"a"} · 서명을 붙였다
    sw::UnverifiedJWT plain;
    SW_EXPECT_TRUE( plain.parse( "eyJhbGciOiJFUzI1NiJ9.eyJzdWIiOiJhIn0.c2ln" ) );
    sw::UnverifiedJWT critical;
    SW_EXPECT_FALSE( critical.parse( "eyJhbGciOiJFUzI1NiIsImNyaXQiOlsiYjY0Il19.eyJzdWIiOiJhIn0.c2ln" ) );
}

/**
 * @brief [JSONWebTokenTest] 알고리즘 none(서명 없는 토큰)과 깨진 형식은 읽기에서 거절한다 — 알고리즘 바꿔치기 공격
 */
SW_TEST_CASE( JSONWebTokenTest, RejectsAlgorithmNoneAndMalformed )
{
    // {"alg":"none","typ":"JWT"} . {"sub":"admin"} . (빈 서명)
    sw::UnverifiedJWT none;
    SW_EXPECT_FALSE( none.parse( "eyJhbGciOiJub25lIiwidHlwIjoiSldUIn0.eyJzdWIiOiJhZG1pbiJ9." ) );
    sw::UnverifiedJWT hs256; // {"alg":"HS256","typ":"JWT"}
    SW_EXPECT_FALSE( hs256.parse( "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiJhZG1pbiJ9.c2ln" ) );
    sw::UnverifiedJWT malformed;
    SW_EXPECT_FALSE( malformed.parse( "not-a-token" ) );
    sw::UnverifiedJWT twoParts;
    SW_EXPECT_FALSE( twoParts.parse( "eyJhbGciOiJFUzI1NiJ9.eyJzdWIiOiJhIn0" ) );
}

SW_TEST_FILE_END()
