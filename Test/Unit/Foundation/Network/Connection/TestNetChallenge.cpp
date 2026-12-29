#include "pch.h"

#include "Core/Time/TimePointFwd.h"

#include "Foundation/Network/Connection/NetChallenge.h"
#include "Foundation/Network/NetAddress.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetChallenge )

// NetChallenge — 같은 시드는 같은 솔트 수열과 같은 챌린지 값을 낸다. 값은 주소 · 클라이언트 솔트 · 시간 윈도우에 묶이고,
// 만든 윈도우와 그다음 윈도우에서만 유효하며 0 이 되지 않는다.

using namespace sw;

namespace
{
    /** @struct NetChallengeTestAccess @brief `NetChallenge` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetChallengeTestAccess
    {
        static constexpr const utf8* kComputeTimeStep = "computeTimeStep";

        static int64 computeTimeStep( MonotonicNanoseconds now ) { return test::ReflectedMethod<int64( MonotonicNanoseconds )>::callStatic<NetChallenge>( kComputeTimeStep, now ); }
    };

    constexpr MonotonicNanoseconds kStart{}; ///< 테스트 시계의 기준점
} // namespace

SW_TEST_CASE( NetChallengeTest, SameSeedGivesSameSaltsAndTokens )
{
    NetChallenge first;
    NetChallenge second;
    SW_REQUIRE_TRUE( first.initialize( 1234, true ) );
    SW_REQUIRE_TRUE( second.initialize( 1234, true ) );
    const NetAddress address = NetAddress::makeLoopback( 4000 );
    SW_EXPECT_EQUAL( first.makeToken( address, 77, kStart + Duration::fromSeconds( 1 ) ), second.makeToken( address, 77, kStart + Duration::fromSeconds( 1 ) ) );
    SW_EXPECT_EQUAL( first.nextSalt(), second.nextSalt() );

    NetChallenge other;
    SW_REQUIRE_TRUE( other.initialize( 4321, true ) );
    SW_EXPECT_TRUE( other.makeToken( address, 77, kStart + Duration::fromSeconds( 1 ) ) != first.makeToken( address, 77, kStart + Duration::fromSeconds( 1 ) ) ); // 비밀 키가 다르다
}

SW_TEST_CASE( NetChallengeTest, TokenIsBoundToAddressSaltAndWindow )
{
    NetChallenge challenge;
    SW_REQUIRE_TRUE( challenge.initialize( 99, true ) );
    const NetAddress           address = NetAddress::makeLoopback( 4000 );
    const MonotonicNanoseconds now     = kStart + Duration::fromSeconds( 12 );
    const uint64               token   = challenge.makeToken( address, 5, now );
    SW_EXPECT_TRUE( ( token & 1u ) != 0 ); // 0 은 "챌린지를 아직 받지 못했다" 라 쓰지 않는다
    SW_EXPECT_TRUE( challenge.isTokenValid( address, 5, token, now ) );
    SW_EXPECT_FALSE( challenge.isTokenValid( NetAddress::makeLoopback( 4001 ), 5, token, now ) );
    SW_EXPECT_FALSE( challenge.isTokenValid( address, 6, token, now ) );

    // 만든 윈도우의 다음 윈도우까지만 유효하다.
    SW_EXPECT_TRUE( challenge.isTokenValid( address, 5, token, now + NetChallenge::kTimeStep ) );
    SW_EXPECT_FALSE( challenge.isTokenValid( address, 5, token, now + NetChallenge::kTimeStep * 2 ) );
    SW_EXPECT_FALSE( challenge.isTokenValid( address, 5, token, now - NetChallenge::kTimeStep ) );
    SW_EXPECT_EQUAL( static_cast<int64>( 2 ), NetChallengeTestAccess::computeTimeStep( now ) );
}

SW_TEST_CASE( NetChallengeTest, ZeroSeedDrawsAnUnpredictableSecret )
{
    NetChallenge first;
    NetChallenge second;
    SW_REQUIRE_TRUE( first.initialize( 0, true ) );
    SW_REQUIRE_TRUE( second.initialize( 0, true ) );
    const NetAddress address = NetAddress::makeLoopback( 4000 );
    SW_EXPECT_TRUE( first.makeToken( address, 1, kStart ) != second.makeToken( address, 1, kStart ) );
}

/**
 * @brief [NetChallengeTest] 값은 IPv6 주소 전체에 묶인다 — 같은 /64 의 다른 상대 · 같은 바이트의 IPv4 주소로는 통과하지 못한다(감사 N-14)
 */
SW_TEST_CASE( NetChallengeTest, TokenIsBoundToTheWholeIpv6Address )
{
    NetChallenge challenge;
    SW_REQUIRE_TRUE( challenge.initialize( 99, true ) );
    constexpr uint8  kArrHost[NetAddress::kByteCount]      = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };
    constexpr uint8  kArrNeighbour[NetAddress::kByteCount] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02 };
    const NetAddress address                               = NetAddress::makeIpv6( kArrHost, 4000 );
    const uint64     token                                 = challenge.makeToken( address, 5, kStart + Duration::fromSeconds( 12 ) );
    SW_EXPECT_TRUE( challenge.isTokenValid( address, 5, token, kStart + Duration::fromSeconds( 12 ) ) );
    SW_EXPECT_FALSE( challenge.isTokenValid( NetAddress::makeIpv6( kArrNeighbour, 4000 ), 5, token, kStart + Duration::fromSeconds( 12 ) ) );
    SW_EXPECT_FALSE( challenge.isTokenValid( NetAddress::make( 0x20, 0x01, 0x0d, 0xb8, 4000 ), 5, token, kStart + Duration::fromSeconds( 12 ) ) ); // 앞 4 바이트가 같은 IPv4
}

SW_TEST_FILE_END()
