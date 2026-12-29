// NetLiveItemListTest — 시작 · 끝 메시지로 복제하는 서버(시퀀스 · 짝 애니메이션)가 함께 쓰는 늦은 참가 차례다.
// 끝난 항목의 끝 → 들어온 연결에만 살아 있는 항목의 시작 → 새 항목의 시작(모두에게) 차례이고, 들어온 연결은 같은 시작을 두 번 받지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Foundation/Network/Message/NetLiveItemList.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/Message/NetNumberBody.h"

SW_TEST_FILE_BEGIN( TestNetLiveItemList )

using namespace sw;

namespace
{
    struct LiveTestMessage
    {
        using Table = NetWorldMessageTable<NetMessageRange::kGame,
                                           test::NetNumberMessageDesc<struct LiveTestStartMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered>,
                                           test::NetNumberMessageDesc<struct LiveTestEndMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered>>;
    };

    /** @brief 받은 메시지 하나입니다(시작이면 true, 항목 번호). */
    struct LiveTestReceived
    {
        uint64 _item{ 0 };
        uint8  _bStart{ SW_FALSE };
    };

    /** @brief 항목이 `uint32` 번호인 서버 하나입니다. 살아 있는 항목은 `_listPlaying` 이 정하고, `_listNew` 는 다음 갱신에 시작할 항목입니다. */
    struct LiveTestServer
    {
        test::FakeNetPeers      _peers{ NetPeerRole::Server };
        NetMessageWriter        _writer{};
        NetLiveItemList<uint32> _live{};
        vector<uint32>          _listPlaying{};
        vector<uint32>          _listNew{};
        uint32                  _skipJoinItem{ 0 }; ///< 0 이 아니면 그 항목은 들어온 연결에 보내지 않는다(한 플레이어만의 재생)

        NetLateJoinSendCount update()
        {
            return _live.update(
                _writer, _peers,
                [this]( uint32 item )
            { return VectorUtil::contains( _listPlaying, item ); },
                [this]( uint32 item )
            {
                if ( _writer.writeMessage<LiveTestMessage::Table, LiveTestEndMessage>( test::NetNumberBody{ item } ) )
                    (void)_writer.send( _peers, NetSendTarget::all() );
            },
                [this]( uint32 item )
            {
                if ( item == _skipJoinItem )
                    return false;
                return _writer.writeMessage<LiveTestMessage::Table, LiveTestStartMessage>( test::NetNumberBody{ item } );
            },
                [this]()
            {
                for ( const uint32 item : _listNew )
                {
                    if ( _writer.writeMessage<LiveTestMessage::Table, LiveTestStartMessage>( test::NetNumberBody{ item } ) )
                        (void)_writer.send( _peers, NetSendTarget::all() );
                    _live.add( item );
                    _listPlaying.push_back( item );
                }
                _listNew.clear();
            } );
        }

        /** @brief 연결 @p connectionID 가 받은 메시지를 차례대로 꺼냅니다(다른 연결의 것은 버린다). */
        vector<LiveTestReceived> takeReceived( int32 connectionID )
        {
            vector<LiveTestReceived> listReceived;
            for ( const test::FakeNetPeers::Sent& sent : _peers.takeSent() )
            {
                if ( sent._connectionID != connectionID )
                    continue;
                BitReader    reader( sent._bytes.data(), static_cast<int32>( sent._bytes.size() ) );
                const uint32 type = reader.readBits( 8 );
                (void)reader.readBits( 8 ); // 월드 세대
                LiveTestReceived received;
                received._bStart = type == LiveTestMessage::Table::getTypeOf<LiveTestStartMessage>() ? SW_TRUE : SW_FALSE;
                received._item   = reader.readVarUint();
                listReceived.push_back( received );
            }
            return listReceived;
        }
    };
} // namespace

/** @brief [NetLiveItemListTest] 들어온 연결은 끝난 항목의 끝 뒤에 살아 있는 항목의 시작을 한 번 받고, 같은 갱신의 새 항목은 모두에게 보내기로 한 번만 받는다. */
SW_TEST_CASE( NetLiveItemListTest, LateJoinerGetsLiveItemsOnceAfterEnds )
{
    LiveTestServer server;
    server._peers.connectInWorld( 0 );
    server._listNew = { 1, 2 };
    SW_EXPECT_EQUAL( 0u, server.update()._sentCount );
    (void)server.takeReceived( 0 );

    server._peers.connectInWorld( 1 );
    server._live.onPeerEnteredWorld( 1 );
    server._live.onPeerEnteredWorld( 1 );      // 같은 연결은 한 번만 든다
    server._listPlaying               = { 2 }; // 1 이 끝났다
    server._listNew                   = { 3 };
    const NetLateJoinSendCount joined = server.update();
    SW_EXPECT_EQUAL( 1u, joined._sentCount );
    SW_EXPECT_EQUAL( 0u, joined._rejectedCount );

    const vector<LiveTestReceived> listReceived = server.takeReceived( 1 );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0]._bStart == SW_FALSE && listReceived[0]._item == 1 ); // 끝이 먼저
    SW_EXPECT_TRUE( listReceived[1]._bStart == SW_TRUE && listReceived[1]._item == 2 );  // 늦은 참가
    SW_EXPECT_TRUE( listReceived[2]._bStart == SW_TRUE && listReceived[2]._item == 3 );  // 새 항목(모두에게)
    SW_EXPECT_EQUAL( size_t{ 2 }, server._live.getItems().size() );

    // 다음 갱신은 들어온 연결을 잊었다 — 다시 보내지 않는다.
    SW_EXPECT_EQUAL( 0u, server.update()._sentCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, server.takeReceived( 1 ).size() );
}

/** @brief [NetLiveItemListTest] 갱신 전에 떠난 연결과 늦은 참가에서 빠지는 항목(한 플레이어만의 재생)은 보내지 않는다. 떠난 연결에 보내다 거절되면 거절로 센다. */
SW_TEST_CASE( NetLiveItemListTest, LeftPeerAndExcludedItemGetNothing )
{
    LiveTestServer server;
    server._listNew = { 5, 6 };
    (void)server.update();
    server._skipJoinItem = 5;

    server._peers.connectInWorld( 2 );
    server._live.onPeerEnteredWorld( 2 );
    server._peers.connectInWorld( 3 );
    server._live.onPeerEnteredWorld( 3 );
    server._live.onPeerLeftWorld( 3 );
    server._peers.drop( 3 );
    server._live.onPeerEnteredWorld( 4 ); // 라우터 사건은 왔지만 연결은 이미 없다
    const NetLateJoinSendCount joined = server.update();
    SW_EXPECT_EQUAL( 1u, joined._sentCount );
    SW_EXPECT_EQUAL( 1u, joined._rejectedCount );

    const vector<LiveTestReceived> listReceived = server.takeReceived( 2 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0]._bStart == SW_TRUE && listReceived[0]._item == 6 );
}

/** @brief [NetLiveItemListTest] 붙은 채 늦은 참가 시작을 거절한 연결은 목록에 남아 다음 갱신에 받는다 — 거절된 연결까지 지우면 살아 있는 항목을 영영 모른다. */
SW_TEST_CASE( NetLiveItemListTest, RefusedLateJoinerGetsLiveItemsNextUpdate )
{
    LiveTestServer server;
    server._listNew = { 7 };
    (void)server.update();

    server._peers.connectInWorld( 2 );
    server._live.onPeerEnteredWorld( 2 );
    server._peers._listRejected = { 2 };
    const NetLateJoinSendCount refused = server.update();
    SW_EXPECT_EQUAL( 0u, refused._sentCount );
    SW_EXPECT_EQUAL( 1u, refused._rejectedCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, server.takeReceived( 2 ).size() );

    server._peers._listRejected.clear();
    const NetLateJoinSendCount retried = server.update();
    SW_EXPECT_EQUAL( 1u, retried._sentCount );
    const vector<LiveTestReceived> listReceived = server.takeReceived( 2 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0]._bStart == SW_TRUE && listReceived[0]._item == 7 );
    SW_EXPECT_EQUAL( 0u, server.update()._sentCount ); // 받은 뒤에는 목록에서 빠진다
}

/** @brief [NetLiveItemListTest] 연결 상태 표는 켤 때 한 번만 처음 값을 채우고, 끈 칸 · 범위 밖 · 음수 번호는 없는 칸이다. */
SW_TEST_CASE( NetLiveItemListTest, ConnectionTableActivatesOnceAndForgetsReset )
{
    struct Slot
    {
        int32 _initCount{ 0 };
        uint8 _bActive{ SW_FALSE };
    };
    NetConnectionTable<Slot> table;
    auto                     activate = []( Slot& slot )
    { ++slot._initCount; };
    SW_EXPECT_TRUE( table.getOrCreate( -1, activate ) == nullptr );
    SW_EXPECT_TRUE( table.find( 3 ) == nullptr );
    SW_REQUIRE_TRUE( table.getOrCreate( 3, activate ) != nullptr );
    SW_EXPECT_EQUAL( 1, table.getOrCreate( 3, activate )->_initCount ); // 이미 켜진 칸은 다시 채우지 않는다
    SW_EXPECT_EQUAL( size_t{ 4 }, table.getSlots().size() );
    SW_EXPECT_TRUE( table.find( 1 ) == nullptr ); // 늘리며 생긴 칸은 꺼져 있다

    table.reset( 3 );
    table.reset( 99 );
    SW_EXPECT_TRUE( table.find( 3 ) == nullptr );
    SW_EXPECT_EQUAL( 1, table.getOrCreate( 3, activate )->_initCount ); // 다시 켜면 기본값에서 한 번 채운다
}

/** @brief [NetLiveItemListTest] 참가자 배리어는 모두 답하면 지나가고, 답하지 않는 연결이 있어도 시한에 지나간다. 늦게 더한 연결도 기다린다. */
SW_TEST_CASE( NetLiveItemListTest, PeerBarrierPassesWhenAllAnswerOrAtDeadline )
{
    constexpr MonotonicNanoseconds kStart{};
    const MonotonicNanoseconds     deadline = kStart + Duration::fromSeconds( 1 );
    NetPeerBarrier                 barrier{ deadline };
    SW_EXPECT_TRUE( barrier.isPassed( kStart ) ); // 기다리는 연결이 없다
    barrier.add( 0 );
    barrier.add( 1 );
    barrier.add( 1 ); // 같은 연결은 한 번만 든다
    SW_EXPECT_EQUAL( size_t{ 2 }, barrier.getWaitingCount() );
    SW_EXPECT_TRUE( barrier.remove( 0 ) );
    SW_EXPECT_FALSE( barrier.remove( 0 ) );
    barrier.add( 2 );
    SW_EXPECT_TRUE( barrier.remove( 1 ) );
    SW_EXPECT_FALSE( barrier.isPassed( kStart ) );
    SW_EXPECT_TRUE( barrier.isPassed( deadline ) );
    SW_EXPECT_TRUE( barrier.remove( 2 ) );
    SW_EXPECT_TRUE( barrier.isPassed( kStart ) );
}

SW_TEST_FILE_END()
