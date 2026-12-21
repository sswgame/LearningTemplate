// CacheEndpointTest — RESP 엔드포인트 문자열의 해석(기본값 · 인자 · 거절)을 본다. 숫자 주소만 써 이름 해석기를 부르지 않는다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/CacheEndpoint.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCacheEndpoint )

using namespace sw;

/** @brief [CacheEndpointTest] 포트 · 인자를 적지 않으면 기본 포트 · 시한 · TLS 끔이다 */
SW_TEST_CASE( CacheEndpointTest, AddressOnlyUsesDefaults )
{
    CacheEndpoint endpoint;
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "127.0.0.7", endpoint ).has_value() );
    SW_EXPECT_TRUE( endpoint._address == NetAddress::make( 127, 0, 0, 7, CacheEndpoint::kDefaultRESPPort ) );
    SW_EXPECT_EQUAL( string( "127.0.0.7" ), endpoint._host );
    SW_EXPECT_TRUE( endpoint._bTLS == SW_FALSE );
    SW_EXPECT_TRUE( CacheEndpoint{}._timeout == endpoint._timeout );
}

/** @brief [CacheEndpointTest] 적은 인자가 모두 읽힌다. 다시 해석하면 앞의 값이 남지 않는다 */
SW_TEST_CASE( CacheEndpointTest, ReadsEveryArgumentAndStartsClean )
{
    CacheEndpoint endpoint;
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?prefix=game1:&timeout=500&tls=1&ca=Certificates/cache.pem&user=game", endpoint ).has_value() );
    SW_EXPECT_TRUE( endpoint._address == NetAddress::make( 10, 0, 0, 7, 7000 ) );
    SW_EXPECT_EQUAL( string( "game1:" ), endpoint._keyPrefix );
    SW_EXPECT_TRUE( endpoint._timeout == Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_TRUE( endpoint._bTLS == SW_TRUE );
    SW_EXPECT_EQUAL( string( "Certificates/cache.pem" ), endpoint._trustFile );
    SW_EXPECT_EQUAL( string( "game" ), endpoint._userName );
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "127.0.0.1:7001", endpoint ).has_value() );
    SW_EXPECT_TRUE( endpoint._keyPrefix.empty() && endpoint._trustFile.empty() && endpoint._userName.empty() );
    SW_EXPECT_TRUE( endpoint._bTLS == SW_FALSE );
}

/** @brief [CacheEndpointTest] 주소가 없거나, 모르는 인자 · 깨진 값 · 이름 없는 인자는 거절한다 — TLS 를 잘못 적은 설정이 평문으로 붙지 않는다 */
SW_TEST_CASE( CacheEndpointTest, RejectsBrokenEndpoints )
{
    CacheEndpoint endpoint;
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( ":6379", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:70000", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?tls=maybe", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?TLS=1", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?timeout=0", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?timeout=-1", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?timeout=soon", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?prefix", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?password=admin", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "127.0.0.1:7000?ca=Certificates/cache.pem", endpoint ).has_value() ); // 신뢰 파일은 TLS 에서만 쓰인다
    // 같은 인자를 두 번 적으면 뒤가 말없이 이겼다 — 앞 값이 평문 · 다른 접두어를 가린다
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "127.0.0.1:7000?tls=1&tls=0", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "127.0.0.1:7000?prefix=a:&timeout=500&prefix=b:", endpoint ).has_value() );
}

/** @brief [CacheEndpointTest] 이 기계 밖 host 는 TLS 없이 받지 않는다. 평문 AUTH 가 망에 비밀번호를 싣는다(Postgres 의 verify-full 과 같은 판정) */
SW_TEST_CASE( CacheEndpointTest, RemoteHostNeedsTLS )
{
    CacheEndpoint endpoint;
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000", endpoint ).has_value() );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "[a::1]:7000?tls=0", endpoint ).has_value() );
    SW_EXPECT_TRUE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?tls=1", endpoint ).has_value() );
    SW_EXPECT_TRUE( CacheEndpoint::parseEndpoint( "[::1]:7000", endpoint ).has_value() );
}

/** @brief [CacheEndpointTest] 이 기계 밖 host 는 AUTH 비밀번호 없이 받지 않는다(TLS 가 있어도). 루프백 개발 흐름은 비밀번호 없이 붙는다 */
SW_TEST_CASE( CacheEndpointTest, RemoteHostNeedsPassword )
{
    CacheEndpoint remote;
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "10.0.0.7:7000?tls=1", remote ).has_value() );
    SW_EXPECT_FALSE( remote.validateSecret( "" ).has_value() );
    SW_EXPECT_TRUE( remote.validateSecret( "s3cret" ).has_value() );
    CacheEndpoint remoteWithUser;
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "[2001:db8::7]:7000?tls=1&user=game", remoteWithUser ).has_value() );
    SW_EXPECT_FALSE( remoteWithUser.validateSecret( "" ).has_value() ); // ACL 사용자 이름만으로는 인증이 아니다
    CacheEndpoint loopback;
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "127.0.0.1:7000", loopback ).has_value() );
    SW_EXPECT_TRUE( loopback.validateSecret( "" ).has_value() );
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "[::1]:7000", loopback ).has_value() );
    SW_EXPECT_TRUE( loopback.validateSecret( "" ).has_value() );
}

/** @brief [CacheEndpointTest] IPv6 주소는 대괄호 없이 호스트(TLS 서버 이름)가 되고 포트는 대괄호 뒤에서만 읽는다 */
SW_TEST_CASE( CacheEndpointTest, ReadsIpv6Addresses )
{
    CacheEndpoint endpoint;
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "[2001:db8::7]:7000?tls=1", endpoint ).has_value() );
    SW_EXPECT_EQUAL( string( "2001:db8::7" ), endpoint._host );
    SW_EXPECT_TRUE( endpoint._address._port == 7000 && endpoint._bTLS == SW_TRUE );
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "[2001:db8::7]?tls=1", endpoint ).has_value() );
    SW_EXPECT_EQUAL( string( "2001:db8::7" ), endpoint._host );
    SW_EXPECT_TRUE( endpoint._address._port == CacheEndpoint::kDefaultRESPPort );
    SW_REQUIRE_TRUE( CacheEndpoint::parseEndpoint( "2001:db8::7?tls=1", endpoint ).has_value() );
    SW_EXPECT_EQUAL( string( "2001:db8::7" ), endpoint._host );
    SW_EXPECT_TRUE( endpoint._address._port == CacheEndpoint::kDefaultRESPPort );
    SW_EXPECT_FALSE( CacheEndpoint::parseEndpoint( "[2001:db8::7", endpoint ).has_value() );
}

SW_TEST_FILE_END()
