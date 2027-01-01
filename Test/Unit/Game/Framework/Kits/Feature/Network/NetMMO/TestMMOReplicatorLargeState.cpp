#include "pch.h"

#define SW_TEST_INTERNAL // 상태 상한 가드(`ScopedNetStateLimit`)가 넷 세션의 상한을 직접 바꾼다

#include "Core/Serialization/BitWriter.h"

#include "Engine/Network/Session/NetStateDelta.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"

#include "Foundation/Network/NetProtocol.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetMMO/MMOTestTypeTable.h"

SW_TEST_FILE_BEGIN( TestMMOReplicatorLargeState )

// 비신뢰 메시지 하나에 들지 않는 복제 객체 상태(장비칸 · 목록이 늘어난 것)가 버려지지 않고 서버에서 보기까지 그대로 가는가 —
// 바뀐 몫만 실리고, 잃음 · 늦은 도착 · 찬 창에도 같은 상태로 모이고, 거짓 조각은 앞 항목까지 통째로 거절하는지 본다.

using namespace sw;

namespace
{
    struct MMOReplicatorLargeStateTestInternal
    {
        static constexpr uint32  kObserverID   = 1000;
        static constexpr uint32  kNetObjectID  = 42;
        static constexpr uint32  kOtherID      = 43;
        static constexpr float32 kTickStep     = 1.0f / 20.0f;
        static constexpr size_t  kChangeOffset = 300;
        static constexpr int32   kDrainTicks  = 40; ///< 상한 크기를 통째로 보낸 빚(16 KB ÷ 틱 예산 600 B)을 갚고도 남는 틱 수

        /** @brief 서버 복제기 하나와 보기 하나를 잇습니다. 메시지마다 잃거나 늦출 수 있다. */
        class Link
        {
        public:
            vector<test::FakeNetPeers::Sent> _listDelayed;
            test::FakeNetPeers               _peers;
            MMOReplicator                    _server;
            MMOClientView                    _view;
            MMONetObject                     _netObject;

            Link()
                : _listDelayed{}
                , _peers{ NetPeerRole::Server }
                , _server{}
                , _view{ test::kMMOTestTypes }
                , _netObject{ test::kMMOAvatarType }
            {
                _peers.connectInWorld( 0 );
                StreamingCellGridDef cellGridDef;
                cellGridDef._cellSize      = 32.0f;
                cellGridDef._loadingRadius = 100.0f;
                StreamingCellGrid cellGrid;
                SW_EXPECT_TRUE( StreamingCellGrid::tryCreate( cellGridDef, cellGrid ) );
                SW_EXPECT_TRUE( _server.initialize( &_peers, MMOReplicatorDesc{}, cellGrid, nullptr ) );
                MMONetObject observer{ test::kMMOAvatarType };
                observer._netObjectID = kObserverID;
                _server.setNetObject( observer );
                _server.setObserver( 0, kObserverID );
                _netObject._netObjectID = kNetObjectID;
            }

            void setState( const vector<uint8>& state )
            {
                _netObject._listState = state;
                _server.setNetObject( _netObject );
            }
            /** @brief 한 틱 돌려 모두 전달하고 이번 틱의 큰 상태 메시지 바이트 수를 반환합니다(없으면 0). */
            int32 step()
            {
                int32 largeStateBytes = 0;
                _server.update( kTickStep );
                for ( const test::FakeNetPeers::Sent& sent : _peers.takeSent() )
                {
                    if ( sent._bytes[0] == NetMMOMessage::Table::getTypeOf<NetMMOLargeStateMessage>() )
                        largeStateBytes += static_cast<int32>( sent._bytes.size() );
                    deliver( sent );
                }
                return largeStateBytes;
            }
            void deliver( const test::FakeNetPeers::Sent& sent )
            {
                SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( _view, 0, sent._bytes, sent._channel ) );
            }
            /** @brief 늦춘 신뢰 메시지를 보낸 차례대로 모두 전달합니다. */
            void flushDelayed()
            {
                for ( const test::FakeNetPeers::Sent& sent : _listDelayed )
                {
                    deliver( sent );
                }
                _listDelayed.clear();
            }
            /** @brief 보기의 상태가 서버의 것과 같으면 true 입니다. */
            bool hasServerState() const
            {
                const MMONetObject* const pNetObject = _view.findNetObject( kNetObjectID );
                return pNetObject != nullptr && pNetObject->_listState == _netObject._listState;
            }
        };

        /** @brief 보기에 복제 객체 둘을 상태 @p state 로 보이게 합니다(틱 7). */
        static void enterTwo( MMOClientView& view, const vector<uint8>& state )
        {
            MMOEnterBody body;
            body._tick = 7;
            for ( const uint32 netObjectID : { kNetObjectID, kOtherID } )
            {
                MMONetObjectEnterEntry entry;
                entry._update._placement._netObjectID = netObjectID;
                entry._update._listState              = state;
                entry._typeID                         = test::kMMOAvatarType.getValue();
                body._listNetObject.push_back( entry );
            }
            SW_EXPECT_TRUE( NetHandleResult::Handled == dispatch<NetMMOEnterMessage>( view, body ) );
        }
        template <typename TKey>
        static NetHandleResult dispatch( MMOClientView& view, const typename NetMMOMessage::Table::MessageOf<TKey>::Body& body )
        {
            BitWriter writer;
            writer.writeBits( NetMMOMessage::Table::getTypeOf<TKey>(), 8 );
            writer.writeBits( 0, 8 ); // 월드 세대
            SW_EXPECT_TRUE( NetMMOMessage::Table::MessageOf<TKey>::writeBody( body, writer ) );
            return test::NetTestUtil::dispatchTo( view, 0, writer.getBytes() );
        }
        /** @brief @p oldState 에서 @p newState 로 가는 조각입니다. */
        static NetStateDelta computeDelta( const vector<uint8>& oldState, const vector<uint8>& newState )
        {
            NetStateHistory previous;
            previous.reset( oldState.size(), 1 );
            NetStateHistory history;
            history.advance( previous, oldState, newState, 2 );
            NetStateDelta delta;
            SW_EXPECT_TRUE( history.tryFillDelta( newState, 1, delta ) );
            return delta;
        }
    };
} // namespace

/** @brief [MMOReplicatorLargeStateTest] 비신뢰 메시지 하나를 넘는 상태가 상한까지 보기에 그대로 닿고, 한 칸 바뀜 · 가운데 빠짐은 바뀐 몫만 실린다 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, StatesUpToTheLimitRoundTripAndOnlyChangesAreSent )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    constexpr int32 kMaxDeltaMessageBytes = 128; // 상한 크기의 묶음 마스크(64 B)와 머리 · 바뀐 조각 몇 개
    for ( const int32 stateBytes : { 600, 5000, NetStateDelta::getMaxStateBytes() } )
    {
        Internal::Link link;
        vector<uint8>  state = test::NetTestUtil::makePatternMessage( 1u, stateBytes );
        link.setState( state );
        (void)link.step();
        SW_EXPECT_TRUE( link.hasServerState() );
        SW_EXPECT_EQUAL( 0, link.step() ); // 바뀐 것이 없으면 싣지 않는다

        state[Internal::kChangeOffset] ^= 0xFF;
        link.setState( state );
        const int32 changedBytes = link.step();
        SW_EXPECT_TRUE( 0 < changedBytes && changedBytes < kMaxDeltaMessageBytes );
        SW_EXPECT_TRUE( link.hasServerState() );

        const auto removeBegin = state.begin() + static_cast<ptrdiff_t>( Internal::kChangeOffset );
        state.erase( removeBegin, removeBegin + 20 );
        link.setState( state );
        const int32 removedBytes = link.step();
        SW_EXPECT_TRUE( 0 < removedBytes && removedBytes < kMaxDeltaMessageBytes );
        SW_EXPECT_TRUE( link.hasServerState() );
    }
}

/** @brief [MMOReplicatorLargeStateTest] 통째로 보낸 큰 상태의 몫을 틱 예산으로 갚기 전에는 다음 것을 보내지 않고, 갚으면 그때의 상태로 모인다 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, FullStatesArePacedByTheTickBudget )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    Internal::Link link;
    link.setState( test::NetTestUtil::makePatternMessage( 1u, NetStateDelta::getMaxStateBytes() ) );
    (void)link.step();
    link.setState( test::NetTestUtil::makePatternMessage( 2u, NetStateDelta::getMaxStateBytes() ) );
    SW_EXPECT_TRUE( link.step() > NetStateDelta::getMaxStateBytes() ); // 바이트가 모두 달라 통째다
    SW_EXPECT_TRUE( link.hasServerState() );

    link.setState( test::NetTestUtil::makePatternMessage( 3u, NetStateDelta::getMaxStateBytes() ) );
    SW_EXPECT_EQUAL( 0, link.step() );
    SW_EXPECT_FALSE( link.hasServerState() );
    for ( int32 tick = 0; tick < Internal::kDrainTicks; ++tick )
    {
        (void)link.step();
    }
    SW_EXPECT_TRUE( link.hasServerState() );
}

/**
 * @brief [MMOReplicatorLargeStateTest] 상태가 작아졌다 커지고 길이가 바뀌는 동안 비신뢰 갱신을 잃고 신뢰 메시지가 늦게 닿아도 깨진 메시지가 없고 끝 상태가 같다
 * @details 변이: 비신뢰로 다른 판을 보낸 뒤에도 기준(`_baselineRevision`)을 그대로 두면 받는 쪽에 없는 상태 위에 조각을 입혀 깨진 메시지가 나오거나 상태가 어긋난다.
 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, LossDelayAndResizingConverge )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    constexpr int32 kStepCount   = 200;
    constexpr int32 kChangeTypeCount = 5;
    Internal::Link  link;
    vector<uint8>   state = test::NetTestUtil::makePatternMessage( 1u, 1500 );
    link.setState( state );
    (void)link.step();
    SW_EXPECT_TRUE( link.hasServerState() );
    for ( int32 index = 0; index < kStepCount; ++index )
    {
        const uint32 seed   = static_cast<uint32>( index ) + 2u;
        const size_t middle = state.size() / 2;
        switch ( index % kChangeTypeCount )
        {
        case 0:
            state[middle] = static_cast<uint8>( state[middle] + 1 );
            break;
        case 1:
            state.insert( state.begin() + static_cast<ptrdiff_t>( middle ), size_t{ 30 }, static_cast<uint8>( seed ) );
            break;
        case 2:
            if ( index % 2 == 0 )
                state = test::NetTestUtil::makePatternMessage( seed, 200 ); // 비신뢰로 바로 실리는 크기
            break;
        case 3:
            state.resize( 1500, static_cast<uint8>( seed ) );
            break;
        default:
            break; // 그대로인 틱
        }
        link.setState( state );
        link._server.update( Internal::kTickStep );
        for ( const test::FakeNetPeers::Sent& sent : link._peers.takeSent() )
        {
            if ( NetProtocol::isReliable( sent._channel ) )
                link._listDelayed.push_back( sent );
            else if ( index % 3 != 0 )
                link.deliver( sent );
        }
        if ( index % 4 == 3 )
            link.flushDelayed();
    }
    link.flushDelayed();
    for ( int32 tick = 0; tick < Internal::kDrainTicks; ++tick )
    {
        (void)link.step();
    }
    SW_EXPECT_TRUE( link.hasServerState() );
}

/** @brief [MMOReplicatorLargeStateTest] 신뢰 창이 차 거절된 큰 상태는 보낸 것으로 적지 않아 창이 비면 다시 가고, 그동안 자리는 계속 간다 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, FullWindowRetriesLater )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    Internal::Link link;
    vector<uint8>  state = test::NetTestUtil::makePatternMessage( 1u, 2000 );
    link.setState( state );
    (void)link.step();
    link._peers._heldFragmentCount = NetConnection::kReliableWindow;
    state[Internal::kChangeOffset] ^= 0xFF;
    link._netObject._position = AbsolutePosition{ float3{ 5.0f, 0.0f, 0.0f } };
    link.setState( state );
    SW_EXPECT_EQUAL( 0, link.step() );
    SW_EXPECT_FALSE( link.hasServerState() );
    const MMONetObject* const pNetObject = link._view.findNetObject( Internal::kNetObjectID );
    SW_REQUIRE_TRUE( pNetObject != nullptr );
    SW_EXPECT_EQUAL( 5.0f, pNetObject->_position._value._x );

    link._peers._heldFragmentCount = 0;
    SW_EXPECT_TRUE( link.step() > 0 );
    SW_EXPECT_TRUE( link.hasServerState() );
}

/** @brief [MMOReplicatorLargeStateTest] 상한을 넘는 상태는 서버가 오류와 함께 받지 않아 지난 상태가 남고, 메시지로도 쓸 수 없다 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, StatesOverTheLimitAreRefused )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    Internal::Link      link;
    const vector<uint8> state = test::NetTestUtil::makePatternMessage( 1u, 1000 );
    link.setState( state );
    (void)link.step();
    SW_EXPECT_LOG( "MMOReplicator.MMOReplicatorNetObjectStateBytes" );
    link.setState( vector<uint8>( static_cast<size_t>( NetStateDelta::getMaxStateBytes() ) + 1, uint8{ 1 } ) );
    (void)link.step();
    const MMONetObject* const pNetObject = link._view.findNetObject( Internal::kNetObjectID );
    SW_REQUIRE_TRUE( pNetObject != nullptr );
    SW_EXPECT_TRUE( pNetObject->_listState == state );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    MMOLargeStateBody body;
    body._listFull.push_back( MMOLargeStateEntry{ Internal::kNetObjectID, vector<uint8>( static_cast<size_t>( NetStateDelta::kMaxWireStateBytes ) + 1, uint8{ 1 } ) } );
    test::NetBodyTestUtil::expectWriteRefused<NetMMOMessage::Table::MessageOf<NetMMOLargeStateMessage>>( body );
}

/**
 * @brief [MMOReplicatorLargeStateTest] 상태 하나의 상한은 설정을 따른다 — 올리면 와이어의 상한까지 오가고 바뀐 몫만 이어지며, 내리면 서버도 보기도 그 값에서 거절한다
 * @details 변이: 보내는 쪽이나 받는 쪽 하나가 상수를 읽으면 올린 값의 왕복이나 내린 값의 거절이 진다.
 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, StateLimitFollowsTheEngineConfig )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    constexpr int32           kLowLimit = 2048;
    test::ScopedNetStateLimit limit{ NetStateDelta::kMaxWireStateBytes };
    Internal::Link            link;
    vector<uint8>             state = test::NetTestUtil::makePatternMessage( 1u, NetStateDelta::kMaxWireStateBytes );
    link.setState( state );
    (void)link.step();
    SW_EXPECT_TRUE( link.hasServerState() );
    state[Internal::kChangeOffset] ^= 0xFF;
    link.setState( state );
    const int32 changedBytes = link.step();
    SW_EXPECT_TRUE( 0 < changedBytes && changedBytes < NetConnection::kMaxSingleMessageSize );
    SW_EXPECT_TRUE( link.hasServerState() );

    limit.set( kLowLimit );
    SW_EXPECT_LOG( "MMOReplicator.MMOReplicatorNetObjectStateBytes" );
    Internal::Link lowLink;
    lowLink.setState( vector<uint8>( static_cast<size_t>( kLowLimit ) + 1, uint8{ 1 } ) );
    (void)lowLink.step();
    SW_EXPECT_TRUE( lowLink._view.findNetObject( Internal::kNetObjectID ) == nullptr );
    lowLink.setState( vector<uint8>( static_cast<size_t>( kLowLimit ), uint8{ 1 } ) );
    (void)lowLink.step();
    SW_EXPECT_TRUE( lowLink.hasServerState() );

    // 설정이 다른(또는 거짓말하는) 서버가 보낸 것 — 와이어에는 실리지만 보기가 거절하고 가진 상태를 지킨다.
    const vector<uint8> oversized( static_cast<size_t>( kLowLimit ) + 1, uint8{ 2 } );
    const vector<uint8> full( static_cast<size_t>( kLowLimit ), uint8{ 3 } );
    MMOClientView       view{ test::kMMOTestTypes };
    MMOEnterBody        enter;
    enter._tick = 7;
    enter._listNetObject.resize( 1 );
    MMONetObjectEnterEntry& entry                 = enter._listNetObject[0];
    entry._typeID                                 = test::kMMOAvatarType.getValue();
    entry._update._placement._netObjectID         = Internal::kNetObjectID;
    entry._update._listState                      = oversized;
    SW_EXPECT_TRUE( NetHandleResult::Malformed == Internal::dispatch<NetMMOEnterMessage>( view, enter ) );
    Internal::enterTwo( view, full );
    MMOLargeStateBody large;
    large._tick = 8;
    large._listFull.push_back( MMOLargeStateEntry{ Internal::kNetObjectID, oversized } );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == Internal::dispatch<NetMMOLargeStateMessage>( view, large ) );
    vector<uint8> grown = full;
    grown.insert( grown.end(), size_t{ 4 }, uint8{ 9 } );
    large._listFull.clear();
    large._listDelta.push_back( MMOLargeStateDeltaEntry{ Internal::kNetObjectID, Internal::computeDelta( full, grown ) } );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == Internal::dispatch<NetMMOLargeStateMessage>( view, large ) );
    SW_EXPECT_TRUE( view.findNetObject( Internal::kNetObjectID )->_listState == full );
}

/** @brief [MMOReplicatorLargeStateTest] 큰 상태 메시지는 잘림 · 남는 바이트를 거절하고, 기준과 맞지 않는 거짓 조각 하나가 있으면 앞 항목도 적용하지 않는다. 옛 틱은 버린다 */
SW_TEST_CASE( MMOReplicatorLargeStateTest, CorruptDeltasAreRefusedAsAWhole )
{
    using Internal = MMOReplicatorLargeStateTestInternal;

    const vector<uint8> oldState = test::NetTestUtil::makePatternMessage( 1u, 600 );
    vector<uint8>       newState = oldState;
    newState[Internal::kChangeOffset] ^= 0xFF;
    const NetStateDelta valid = Internal::computeDelta( oldState, newState );

    MMOLargeStateBody body;
    body._tick = 8;
    body._listFull.push_back( MMOLargeStateEntry{ Internal::kNetObjectID, oldState } );
    body._listDelta.push_back( MMOLargeStateDeltaEntry{ Internal::kOtherID, valid } );
    test::NetBodyTestUtil::expectStrict<NetMMOMessage::Table::MessageOf<NetMMOLargeStateMessage>>( body );

    vector<NetStateDelta> listCorrupt( 6, valid );
    listCorrupt[0]._changedGroup = DynamicBitset{ valid._changedGroup.size() + 1 };  // 묶음 수가 기준과 다르다
    listCorrupt[1]._bytes[0]     = 0;                                                // 바뀐 것이 없다는 묶음
    listCorrupt[2]._bytes.pop_back();                                                // 조각이 모자란다
    listCorrupt[3]._bytes.push_back( 0 );                                            // 조각이 남는다
    listCorrupt[4]._listSplice.push_back( NetStateSplice{ 601u, 4 } );               // 상태 밖의 자리
    listCorrupt[5]._listSplice.push_back( NetStateSplice{ 0u, NetStateDelta::getMaxStateBytes() } ); // 받은 바이트 없이 상한을 넘겨 자란다

    MMOClientView view{ test::kMMOTestTypes };
    Internal::enterTwo( view, oldState );
    for ( const NetStateDelta& corrupt : listCorrupt )
    {
        MMOLargeStateBody corruptBody;
        corruptBody._tick = 8;
        corruptBody._listDelta.push_back( MMOLargeStateDeltaEntry{ Internal::kNetObjectID, valid } );
        corruptBody._listDelta.push_back( MMOLargeStateDeltaEntry{ Internal::kOtherID, corrupt } );
        SW_EXPECT_TRUE( NetHandleResult::Malformed == Internal::dispatch<NetMMOLargeStateMessage>( view, corruptBody ) );
        SW_EXPECT_TRUE( view.findNetObject( Internal::kNetObjectID )->_listState == oldState );
        SW_EXPECT_TRUE( view.findNetObject( Internal::kOtherID )->_listState == oldState );
    }

    MMOLargeStateBody received;
    received._tick = 6; // 새로 보임(7)보다 옛 틱
    received._listDelta.push_back( MMOLargeStateDeltaEntry{ Internal::kNetObjectID, valid } );
    SW_EXPECT_TRUE( NetHandleResult::Handled == Internal::dispatch<NetMMOLargeStateMessage>( view, received ) );
    SW_EXPECT_TRUE( view.findNetObject( Internal::kNetObjectID )->_listState == oldState );
    received._tick = 8;
    SW_EXPECT_TRUE( NetHandleResult::Handled == Internal::dispatch<NetMMOLargeStateMessage>( view, received ) );
    SW_EXPECT_TRUE( view.findNetObject( Internal::kNetObjectID )->_listState == newState );
}

SW_TEST_FILE_END()
