#include "pch.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetSendBudget.h"
#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNetSendBudget )

// 보내기 예산 — 메시지 상한으로 자르기, 키트 틱 예산이 연결 상한을 따름.

using namespace sw;

namespace
{
    /** @brief 예산의 개발 구성 칸(`PROPERTY( Transient )`)을 읽는 테스트 창구입니다. */
    struct NetSendBudgetTestAccess
    {
        static constexpr const utf8* kMaxBitsField  = "_maxBits";
        static constexpr const utf8* kUsedBitsField = "_usedBits";

        static int32 getMaxBits( const NetSendBudget& budget ) { return test::ReflectedFieldRead::read<int32>( budget, kMaxBitsField ); }
        static int32 getUsedBits( const NetSendBudget& budget ) { return test::ReflectedFieldRead::read<int32>( budget, kUsedBitsField ); }
        static int32 getRemainingBits( const NetSendBudget& budget ) { return getMaxBits( budget ) > getUsedBits( budget ) ? getMaxBits( budget ) - getUsedBits( budget ) : 0; }
        static bool  hasExceeded( const NetSendBudget& budget ) { return getUsedBits( budget ) > getMaxBits( budget ); }
    };
} // namespace

/**
 * @brief [NetSendBudgetTest] 보내기 예산은 메시지 상한으로 잘리고, 안 들어가는 항목은 세지 않아 작은 다음 항목이 들어갈 수 있다
 */
SW_TEST_CASE( NetSendBudgetTest, SendBudgetClampsToMessageLimit )
{
    using Access = NetSendBudgetTestAccess;
    NetSendBudget budget( 4000 );
    SW_EXPECT_EQUAL( NetConnection::kMaxSingleMessageSize * 8, Access::getMaxBits( budget ) );
    budget.reserveBits( 8 );
    SW_EXPECT_FALSE( budget.tryReserveBits( NetConnection::kMaxSingleMessageSize * 8 ) );
    SW_EXPECT_EQUAL( 8, Access::getUsedBits( budget ) );
    SW_EXPECT_TRUE( budget.tryReserveBits( NetConnection::kMaxSingleMessageSize * 8 - 8 ) );
    SW_EXPECT_EQUAL( 0, Access::getRemainingBits( budget ) );
    SW_EXPECT_FALSE( budget.tryReserveBits( 1 ) );
    SW_EXPECT_FALSE( Access::hasExceeded( budget ) );
    budget.reserveBits( 1 );
    SW_EXPECT_TRUE( Access::hasExceeded( budget ) );

    // 신뢰 순서 메시지 하나에 묶는 예산 — 상한 인자를 준 만큼, 그래도 신뢰 상한(64 KB)을 넘지 않는다.
    const NetSendBudget reliable( 100000, NetConnection::kMaxReliableMessageSize );
    SW_EXPECT_EQUAL( NetConnection::kMaxReliableMessageSize * 8, Access::getMaxBits( reliable ) );
    const NetSendBudget beyond( 100000, 1 << 20 );
    SW_EXPECT_EQUAL( NetConnection::kMaxReliableMessageSize * 8, Access::getMaxBits( beyond ) );
    SW_EXPECT_EQUAL( 0, Access::getMaxBits( NetSendBudget( -5 ) ) );
}

/** @brief [NetSendBudgetTest] 예산보다 큰 첫 항목은 채널 상한 안에서 실린다 — 막으면 막힌 회선에서 큰 항목이 영영 나가지 못한다 */
SW_TEST_CASE( NetSendBudgetTest, FirstItemLargerThanTheBudgetStillGoes )
{
    NetSendBudget budget( 100 );
    budget.reserveBits( 16 );
    SW_EXPECT_FALSE( budget.tryReserveBits( NetConnection::kMaxSingleMessageSize * 8 ) ); // 채널 상한은 넘지 못한다
    SW_EXPECT_TRUE( budget.tryReserveBits( 300 * 8 ) );
    SW_EXPECT_FALSE( budget.tryReserveBits( 1 ) ); // 둘째부터는 예산이다
}

/**
 * @brief [NetSendBudgetTest] 키트 틱 예산은 설정과 연결 상한의 몫(초당 바이트 × 틱 간격 × 0.5) 중 작은 것이다 — 상한 · 간격을 모르면 설정 그대로
 */
SW_TEST_CASE( NetSendBudgetTest, KitTickBudgetFollowsTheConnectionCap )
{
    SW_EXPECT_EQUAL( 1000, NetSendBudget::computeTickBudget( 1000, NetEndpointDesc{}._maxBytesPerSecond, Duration::fromSeconds( 1.0 / 30.0 ) ) ); // 몫 1666 — 설정이 작다
    SW_EXPECT_EQUAL( 333, NetSendBudget::computeTickBudget( 1000, 20000, Duration::fromSeconds( 1.0 / 30.0 ) ) );
    SW_EXPECT_EQUAL( 1000, NetSendBudget::computeTickBudget( 1000, 0, Duration::fromSeconds( 1.0 / 30.0 ) ) );
    SW_EXPECT_EQUAL( 1000, NetSendBudget::computeTickBudget( 1000, 20000, Duration::zero() ) );
    SW_EXPECT_EQUAL( 600, NetSendBudget::computeTickBudget( 600, 100000, Duration::fromSeconds( 1.0 / 60.0 ) ) ); // MMO 기본 · 60 Hz — 몫 833
}

SW_TEST_FILE_END()
