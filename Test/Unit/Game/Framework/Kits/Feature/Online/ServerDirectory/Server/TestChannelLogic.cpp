#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ChannelLogic.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestChannelLogic )

// ChannelLogicTest — 채널 좌석의 상한 · 대기열, 파티 함께 이동, 추방 뒤 재입장 금지, 점검 비우기(nogpu).

namespace
{
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };

    sw::ChannelPolicy makePolicy()
    {
        sw::ChannelPolicy policy;
        policy._busyPercent     = 50;
        policy._crowdedPercent  = 100;
        policy._queueCapacity   = 2;
        policy._queueTimeout    = sw::Duration::fromMilliseconds( 1000 );
        policy._operatorMaxMute = sw::Duration::fromMilliseconds( 1000 );
        policy._kickBanDuration = sw::Duration::fromMilliseconds( 1000 );
        policy._sanctionRecheck = sw::Duration::fromMilliseconds( 1000 );
        for ( uint32 number = 1; number <= 2; ++number )
        {
            sw::ChannelDef def;
            def._number            = number;
            def._capacity          = 2;
            def._experiencePercent = 100;
            policy._listChannel.push_back( def );
        }
        return policy;
    }
} // namespace

/** @brief [ChannelLogicTest] 가득 찬 채널은 대기열에 서고, 자리가 나면 먼저 선 사람이 앉는다. 대기열 상한을 넘으면 거절한다 */
SW_TEST_CASE( ChannelLogicTest, FullChannelQueuesInOrder )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    sw::int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow, position ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, position );
    SW_EXPECT_TRUE( logic.enter( { 4 }, 1, kNow, position ) == sw::ChannelResult::Queued );
    SW_EXPECT_TRUE( logic.enter( { 5 }, 1, kNow, position ) == sw::ChannelResult::Full );
    logic.leave( 1 );
    logic.update( kNow );
    SW_EXPECT_EQUAL( 1u, logic.getChannelOf( 3 ) );
    SW_EXPECT_EQUAL( 1u, logic.getQueuedChannel( 4 ) );
    logic.update( kNow + sw::Duration::fromMilliseconds( 1000 ) );
    SW_EXPECT_EQUAL( 0u, logic.getQueuedChannel( 4 ) ); // 대기 시한
}

/** @brief [ChannelLogicTest] 추방한 계정은 그 채널에만 시한까지 못 들어온다. 점검으로 닫으면 사람이 열린 채널로 옮겨지고 닫힌 채널은 받지 않는다 */
SW_TEST_CASE( ChannelLogicTest, KickAndDrain )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    sw::int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 2 ) );
    SW_EXPECT_TRUE( logic.isKicked( 2, 1, kNow ) );
    SW_EXPECT_FALSE( logic.isKicked( 2, 2, kNow ) );
    SW_EXPECT_FALSE( logic.isKicked( 2, 1, kNow + sw::Duration::fromMilliseconds( 1000 ) ) );

    logic.setClosed( 1, true );
    SW_EXPECT_EQUAL( 2u, logic.getChannelOf( 1 ) );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow, position ) == sw::ChannelResult::Closed );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 9, kNow, position ) == sw::ChannelResult::UnknownChannel );
}

/** @brief [ChannelLogicTest] 번호가 겹치거나 시한이 빠진 설정은 받지 않는다 */
SW_TEST_CASE( ChannelLogicTest, RefusesBadSettings )
{
    sw::ChannelPolicy duplicated          = makePolicy();
    duplicated._listChannel[1]._number    = 1;
    sw::ChannelPolicy noSpan              = makePolicy();
    noSpan._queueTimeout                  = sw::Duration::zero();
    sw::ChannelLogic logic;
    SW_EXPECT_FALSE( logic.initialize( duplicated ).has_value() );
    SW_EXPECT_FALSE( logic.initialize( noSpan ).has_value() );
}

SW_TEST_FILE_END()
