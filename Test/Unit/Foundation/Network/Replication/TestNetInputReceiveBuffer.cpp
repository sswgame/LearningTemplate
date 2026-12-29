#include "pch.h"

#include "Foundation/Network/Replication/NetInputReceiveBuffer.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetInputReceiveBuffer )

// 비신뢰 입력 묶음 — 확인 기반 보내는 창(확인된 다음 틱부터 · 틱이 건너뛰거나 줄 때), 받는 버퍼(창 · 빈틈없이 받은 다음 틱 · 가장 새 틱을 따르는 창), 고정 길이.
// 묶음의 바이트(예산 · 상한 · 잘림)는 메시지 본문의 테스트가 본다(`NetSnapshotRevisionTest` · `NetLockstepTest`).

using namespace sw;

namespace
{
    /** @struct NetInputReceiveBufferTestAccess @brief `NetInputReceiveBuffer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetInputReceiveBufferTestAccess
    {
        static constexpr const utf8* kWindowEndField = "_windowEnd";
        static constexpr const utf8* kFind = "find";

        static uint32               getWindowEnd( const NetInputReceiveBuffer& self ) { return test::ReflectedFieldRead::read<uint32>( self, kWindowEndField ); }
        static const NetInputEntry* find( const NetInputReceiveBuffer& self, uint32 tick ) { return test::ReflectedMethod<const NetInputEntry*( uint32 )>::call( self, kFind, tick ); }
    };

    struct NetInputReceiveBufferTestInternal
    {
        static constexpr NetInputFormat kBlobFormat{ 0, 255 };
        static constexpr NetInputFormat kButtonFormat{ 1, 1 };

        /** @brief 보내는 창의 후보를 받는 버퍼에 차례로 넣습니다. */
        static void deliver( const NetInputSendWindow& window, NetInputReceiveBuffer& buffer )
        {
            for ( int32 index = 0; index < window.getPendingCount(); ++index )
            {
                const NetInputEntry& entry = window.getEntry( window.getFirstPendingTick() + static_cast<uint32>( index ) );
                (void)buffer.store( entry._tick, entry._bytes.data(), static_cast<int32>( entry._bytes.size() ) ); // 다시 보낸 틱은 버린다
            }
        }
    };
} // namespace

/**
 * @brief [NetInputWindowTest] 보내는 창은 상대가 확인한 다음 틱부터 싣고, 확인은 늘기만 하며 아직 넣지 않은 틱은 확인할 수 없다. 같은 틱은 처음 값이 남는다
 */
SW_TEST_CASE( NetInputWindowTest, SendWindowStartsAfterTheAcknowledgedTick )
{
    NetInputSendWindow window;
    window.initialize( 32, NetInputReceiveBufferTestInternal::kBlobFormat );
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        const uint8 value = static_cast<uint8>( tick );
        SW_REQUIRE_TRUE( window.tryAppend( tick, &value, 1 ) );
    }
    window.acknowledge( 6 );
    SW_EXPECT_EQUAL( 6u, window.getFirstPendingTick() );
    SW_EXPECT_EQUAL( 4, window.getPendingCount() );

    NetInputReceiveBuffer buffer;
    buffer.initialize( 64, NetInputReceiveBufferTestInternal::kBlobFormat, NetInputWindowMode::Manual );
    NetInputReceiveBufferTestInternal::deliver( window, buffer );
    SW_EXPECT_NULL( NetInputReceiveBufferTestAccess::find( buffer, 5 ) ); // 확인된 것은 다시 싣지 않는다
    for ( uint32 tick = 6; tick < 10; ++tick )
    {
        const NetInputEntry* pEntry = NetInputReceiveBufferTestAccess::find( buffer, tick );
        SW_REQUIRE_NOT_NULL( pEntry );
        SW_EXPECT_EQUAL( static_cast<uint8>( tick ), pEntry->_bytes[0] );
    }

    window.acknowledge( 3 ); // 늦게 온 옛 확인
    SW_EXPECT_EQUAL( 4, window.getPendingCount() );
    window.acknowledge( 100 ); // 아직 넣지 않은 틱
    SW_EXPECT_EQUAL( 10u, window.getFirstPendingTick() );
    SW_EXPECT_EQUAL( 0, window.getPendingCount() );

    const uint8 other = 99;
    SW_EXPECT_FALSE( window.tryAppend( 9, &other, 1 ) ); // 이미 있다
    const uint8        tooLong[2] = { 1, 2 };
    NetInputSendWindow buttons;
    buttons.initialize( 8, NetInputReceiveBufferTestInternal::kButtonFormat );
    SW_EXPECT_FALSE( buttons.tryAppend( 0, tooLong, 2 ) ); // 고정 길이와 다르다
}

/**
 * @brief [NetInputWindowTest] 틱이 건너뛰면 그 틱부터 다시 쌓고, 틱이 줄면(새 판) 확인까지 비운다
 */
SW_TEST_CASE( NetInputWindowTest, TickGapRestartsAndTickDropResets )
{
    NetInputSendWindow window;
    window.initialize( 32, NetInputReceiveBufferTestInternal::kBlobFormat );
    const uint8 value = 1;
    for ( uint32 tick = 0; tick < 5; ++tick )
    {
        SW_REQUIRE_TRUE( window.tryAppend( tick, &value, 1 ) );
    }
    window.acknowledge( 3 );
    SW_REQUIRE_TRUE( window.tryAppend( 10, &value, 1 ) );
    SW_EXPECT_EQUAL( 10u, window.getFirstPendingTick() );
    SW_EXPECT_EQUAL( 1, window.getPendingCount() );
    SW_REQUIRE_TRUE( window.tryAppend( 2, &value, 1 ) );
    SW_EXPECT_EQUAL( 2u, window.getFirstPendingTick() );
    SW_EXPECT_EQUAL( 1, window.getPendingCount() );
}

/**
 * @brief [NetInputWindowTest] 한 방향이 25 틱 동안 모두 사라져도 받는 쪽에 빈틈이 남지 않는다 — 확인이 오를 때까지 다음 묶음이 다시 싣는다
 * @details "최근 N 개" 만 겹쳐 보내면 끊김이 끝난 첫 묶음이 마지막 N 틱만 실어, 받는 쪽의 "빈틈없이 받은 다음 틱" 이 끊김 첫 틱(20)에서 영원히 멈춘다.
 */
SW_TEST_CASE( NetInputWindowTest, BurstLossLongerThanRecentRedundancyLeavesNoGap )
{
    NetInputSendWindow window;
    window.initialize( 32, NetInputReceiveBufferTestInternal::kBlobFormat );
    NetInputReceiveBuffer buffer;
    buffer.initialize( 64, NetInputReceiveBufferTestInternal::kBlobFormat, NetInputWindowMode::FollowNewest );
    uint32 ackInFlight = 0; // 확인은 한 틱 늦게 닿는다
    for ( uint32 tick = 0; tick < 100; ++tick )
    {
        const uint8 arrValue[2] = { static_cast<uint8>( tick ), static_cast<uint8>( tick >> 8 ) };
        SW_REQUIRE_TRUE( window.tryAppend( tick, arrValue, 2 ) );
        window.acknowledge( ackInFlight );
        const bool bLost = 20u <= tick && tick < 45u;
        if ( bLost == false )
            NetInputReceiveBufferTestInternal::deliver( window, buffer );
        ackInFlight = buffer.getFirstMissingTick();
    }
    SW_EXPECT_EQUAL( 100u, buffer.getFirstMissingTick() );
    for ( uint32 tick = 36; tick < 100; ++tick ) // 고리(64)에 남은 것
    {
        const NetInputEntry* pEntry = NetInputReceiveBufferTestAccess::find( buffer, tick );
        SW_REQUIRE_NOT_NULL( pEntry );
        SW_EXPECT_EQUAL( static_cast<uint8>( tick ), pEntry->_bytes[0] );
    }
    SW_EXPECT_TRUE( window.getPendingCount() <= 1 ); // 확인이 따라와 다시 싣는 것은 거의 없다
}

/**
 * @brief [NetInputWindowTest] 받는 창 밖(아래 · 고리 한 바퀴 뒤)은 버리고, 끝은 첫 틱 + 크기로 잘리며 첫 틱은 줄지 않는다. 창 아래는 받은 것으로 친다
 */
SW_TEST_CASE( NetInputWindowTest, ReceiveWindowRejectsTicksOutsideIt )
{
    NetInputReceiveBuffer buffer;
    buffer.initialize( 16, NetInputReceiveBufferTestInternal::kButtonFormat, NetInputWindowMode::Manual );
    buffer.setWindow( 10, 1000 );
    SW_EXPECT_EQUAL( 26u, NetInputReceiveBufferTestAccess::getWindowEnd( buffer ) );
    SW_EXPECT_EQUAL( 10u, buffer.getFirstMissingTick() );
    const uint8 value = 1;
    SW_EXPECT_FALSE( buffer.store( 9, &value, 1 ) );
    SW_EXPECT_FALSE( buffer.store( 26, &value, 1 ) ); // 받아 두면 10 의 칸을 덮는다
    SW_EXPECT_TRUE( buffer.store( 10, &value, 1 ) );
    SW_EXPECT_FALSE( buffer.store( 10, &value, 1 ) ); // 이미 있다
    SW_EXPECT_EQUAL( 11u, buffer.getFirstMissingTick() );
    SW_EXPECT_TRUE( buffer.store( 12, &value, 1 ) );
    SW_EXPECT_EQUAL( 11u, buffer.getFirstMissingTick() ); // 11 이 빈다
    buffer.setWindow( 5, 30 );
    SW_EXPECT_EQUAL( 10u, buffer.getWindowFirst() );
    buffer.setWindow( 12, NetInputReceiveBuffer::kNoWindowEnd ); // 11 을 놓는다
    SW_EXPECT_EQUAL( 13u, buffer.getFirstMissingTick() );
    const NetInputEntry* pLatest = buffer.findLatestAtOrBefore( 20, buffer.getWindowFirst() );
    SW_REQUIRE_NOT_NULL( pLatest );
    SW_EXPECT_EQUAL( 12u, pLatest->_tick );
}

/**
 * @brief [NetInputWindowTest] 가장 새 틱을 따르는 창은 클라이언트 틱이 어디서 시작하든 받고, 크기보다 오래된 것은 놓는다(권위 서버)
 */
SW_TEST_CASE( NetInputWindowTest, FollowNewestWindowStartsAtTheSendersTick )
{
    NetInputReceiveBuffer buffer;
    buffer.initialize( 64, NetInputReceiveBufferTestInternal::kBlobFormat, NetInputWindowMode::FollowNewest );
    const uint8 value = 1;
    SW_EXPECT_TRUE( buffer.store( 100, &value, 1 ) );
    SW_EXPECT_EQUAL( 37u, buffer.getWindowFirst() );
    SW_EXPECT_EQUAL( 37u, buffer.getFirstMissingTick() );
    SW_EXPECT_TRUE( buffer.store( 37, &value, 1 ) );
    SW_EXPECT_EQUAL( 38u, buffer.getFirstMissingTick() );
    SW_EXPECT_TRUE( buffer.store( 200, &value, 1 ) ); // 앞의 것은 모두 창 아래로
    SW_EXPECT_EQUAL( 137u, buffer.getFirstMissingTick() );
    SW_EXPECT_FALSE( buffer.store( 100, &value, 1 ) );
}

SW_TEST_FILE_END()
