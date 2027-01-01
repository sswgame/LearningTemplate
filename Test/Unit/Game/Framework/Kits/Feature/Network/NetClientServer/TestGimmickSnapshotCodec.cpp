#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestTypeTable.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickTestUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickStateSnapshot.h"

SW_TEST_FILE_BEGIN( TestGimmickSnapshotCodec )

// 기믹 상태 ↔ 스냅샷 복제 객체 — 회로 하나가 복제 객체 하나이고, 메시지 하나에 들지 않는 큰 회로도 그대로 오간다. 다른 종류 번호의 복제 객체 · 읽지 못하는 회로는 건너뛴다.
// 서버가 연 문은 루프백 복제를 거쳐 클라이언트 회로에 그대로 옮겨진다(틱을 돌려서 보며 실제 시간을 기다리지 않는다).

using namespace sw;

namespace
{
    /** @struct GimmickStateSnapshotTestAccess @brief `GimmickStateSnapshot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickStateSnapshotTestAccess
    {
        static constexpr const utf8* kMakeOwnerKey = "makeOwnerKey";

        static uint64 makeOwnerKey( const hashed_string& objectName ) { return test::ReflectedMethod<uint64( const hashed_string& )>::callStatic<GimmickStateSnapshot>( kMakeOwnerKey, objectName ); }
    };

    /** @struct GimmickSnapshotCodecTestAccess @brief `GimmickSnapshotCodec` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickSnapshotCodecTestAccess
    {
        static constexpr const utf8* kEncode = "encode";
        static constexpr const utf8* kDecode = "decode";

        static uint32 encode( ReplicationServer& server, const GimmickStateSnapshot& state, uint32 firstNetObjectID, NetObjectTypeID typeID ) { return test::ReflectedMethod<uint32( ReplicationServer&, const GimmickStateSnapshot&, uint32, NetObjectTypeID )>::callStatic<GimmickSnapshotCodec>( kEncode, server, state, firstNetObjectID, typeID ); }
        static uint32 decode( const NetSnapshot& snapshot, uint32 firstNetObjectID, NetObjectTypeID typeID, GimmickStateSnapshot& outState ) { return test::ReflectedMethod<uint32( const NetSnapshot&, uint32, NetObjectTypeID, GimmickStateSnapshot& )>::callStatic<GimmickSnapshotCodec>( kDecode, snapshot, firstNetObjectID, typeID, outState ); }
    };

    /** @struct NetSnapshotTestAccess @brief `NetSnapshot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSnapshotTestAccess
    {
        static constexpr const utf8* kSortNetObjects = "sortNetObjects";

        static void sortNetObjects( NetSnapshot& self ) { test::ReflectedMethod<void()>::call( self, kSortNetObjects ); }
    };

    struct GimmickSnapshotCodecTestInternal
    {
        static constexpr uint32          kFirstNetObjectID = 1000;
        static constexpr NetObjectTypeID kTypeID           = test::ReplicationTestTypeTable::get<test::GimmickTestNetType>();
        static constexpr NetObjectTypeID kOtherTypeID      = test::ReplicationTestTypeTable::get<test::OtherTestNetType>();

        /** @brief 노드 @p nodeCount 개짜리 회로 상태입니다. 노드마다 값이 다르다. */
        static GimmickStateEntry makeEntry( uint64 ownerKey, uint32 stepIndex, uint32 nodeCount )
        {
            GimmickStateEntry entry;
            entry._ownerKey         = ownerKey;
            entry._state._stepIndex = stepIndex;
            for ( uint32 index = 0; index < nodeCount; ++index )
            {
                GimmickNodeState node;
                node._id           = 0x1000u + index;
                node._type         = 0x2000u + index;
                node._outputBits   = index;
                node._triggerValue = static_cast<float32>( index ) * 0.5f;
                node._listIntState.push_back( static_cast<int32>( index ) );
                entry._state._listNode.push_back( node );
            }
            return entry;
        }

        /** @brief 호스트 없는 서버의 틱 하나에 묶음을 내고 그 틱의 월드 스냅샷을 돌려줍니다. */
        static NetSnapshot encodeTick( const GimmickStateSnapshot& state, NetObjectTypeID typeID )
        {
            ReplicationServer server;
            SW_EXPECT_TRUE( server.initialize( nullptr, ReplicationServerDesc{} ) );
            server.beginTick( 1 );
            SW_EXPECT_EQUAL( 0u, GimmickSnapshotCodecTestAccess::encode( server, state, kFirstNetObjectID, typeID ) );
            server.endTick();
            return test::ReplicationTestAccess::readWorld( server );
        }
    };

    /** @brief 내장 종류의 신호 → 문 회로입니다. 서버와 클라이언트가 같은 정의로 하나씩 짓는다. */
    struct GimmickDoorCircuit
    {
        GimmickNodeRegistry _registry;
        GimmickDef          _def;
        Gimmick             _circuit;
        int32               _signal{ -1 };
        int32               _door{ -1 };

        GimmickDoorCircuit()
        {
            GimmickNodeRegistry::registerBuiltinTypes( _registry );
            (void)_def.addNode( hashed_string( "signal" ), hashed_string( "Signal" ) );
            (void)_def.addNode( hashed_string( "door" ), hashed_string( "Door" ) );
            SW_REQUIRE_TRUE( _def.addWire( "signal.Active", "door.Open" ) );
            ValidationContext issues;
            SW_REQUIRE_TRUE( _circuit.populate( _def, _registry, issues ) );
            _signal = _circuit.findNode( hashed_string( "signal" ) ).value();
            _door   = _circuit.findNode( hashed_string( "door" ) ).value();
        }

        bool isOpened() const { return test::GimmickTestUtil::isOutputOn( _circuit, _door, hashed_string( "Opened" ) ); }
    };

    /** @brief 서버 하나와 클라이언트 하나를 루프백으로 잇습니다. */
    struct GimmickReplicationTestFixture : test::ReplicationTestFixture
    {
        GimmickReplicationTestFixture()
            : ReplicationTestFixture{ 13u, 4300, 4400 }
        {
        }

        /** @brief 서버 틱 하나로 묶음과 덧붙일 복제 객체를 보내고, 클라이언트가 받을 때까지 망을 돌립니다. */
        void sendTick( uint32 tick, const GimmickStateSnapshot& state, const vector<uint8>* pExtraState = nullptr )
        {
            using Internal = GimmickSnapshotCodecTestInternal;
            _server.beginTick( tick );
            SW_EXPECT_EQUAL( 0u, GimmickSnapshotCodecTestAccess::encode( _server, state, Internal::kFirstNetObjectID, Internal::kTypeID ) );
            if ( pExtraState != nullptr )
                _server.setNetObject( Internal::kFirstNetObjectID + 8u, Internal::kTypeID, *pExtraState );
            _server.endTick();
            _server.sendSnapshots();
            pollUntilDelivered();
        }
    };
} // namespace

SW_TEST_CASE( GimmickSnapshotCodecTest, SmallAndLargeCircuitsRoundTrip )
{
    using Internal = GimmickSnapshotCodecTestInternal;
    GimmickStateSnapshot state;
    state._listEntry.push_back( Internal::makeEntry( 11, 3, 1 ) );
    state._listEntry.push_back( Internal::makeEntry( 22, 9, 120 ) );

    // 망을 지나게 한다 — 둘째 회로는 스냅샷 메시지에 바로 실리지 않아 큰 상태 묶음으로 먼저 간다.
    GimmickReplicationTestFixture fixture;
    const NetSnapshot*            pLatest = nullptr;
    for ( uint32 tick = 1; tick <= 10 && ( pLatest == nullptr || pLatest->_listNetObject.size() < 2 ); ++tick )
    {
        fixture.sendTick( tick, state );
        pLatest = fixture._client.getLatest();
    }
    SW_REQUIRE_NOT_NULL( pLatest );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pLatest->_listNetObject.size() );
    SW_EXPECT_TRUE( static_cast<int32>( pLatest->_listNetObject[1]._buffer.size() ) > NetSnapshot::kMaxInlineStateBytes );

    GimmickStateSnapshot received;
    SW_EXPECT_EQUAL( 0u, GimmickSnapshotCodecTestAccess::decode( *pLatest, Internal::kFirstNetObjectID, Internal::kTypeID, received ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, received._listEntry.size() );
    SW_EXPECT_EQUAL( uint64{ 11 }, received._listEntry[0]._ownerKey );
    SW_EXPECT_EQUAL( 3u, received._listEntry[0]._state._stepIndex );
    SW_EXPECT_EQUAL( uint64{ 22 }, received._listEntry[1]._ownerKey );
    SW_EXPECT_EQUAL( 9u, received._listEntry[1]._state._stepIndex );
    SW_REQUIRE_EQUAL( size_t{ 120 }, received._listEntry[1]._state._listNode.size() );
    SW_EXPECT_EQUAL( 0x1000u + 119u, received._listEntry[1]._state._listNode[119]._id );
    SW_EXPECT_EQUAL( 119u, received._listEntry[1]._state._listNode[119]._outputBits );
}

/** @brief [GimmickSnapshotCodecTest] 회로 수에 상한이 없다 — 예전 상한(회로 4096)을 넘는 씬도 빠지는 회로 없이 왕복한다. */
SW_TEST_CASE( GimmickSnapshotCodecTest, MoreCircuitsThanTheOldCapRoundTrip )
{
    using Internal                 = GimmickSnapshotCodecTestInternal;
    constexpr uint32 kCircuitCount = 5000;
    GimmickStateSnapshot state;
    for ( uint32 index = 0; index < kCircuitCount; ++index )
    {
        state._listEntry.push_back( Internal::makeEntry( index + 1u, index, 1 ) );
    }
    const NetSnapshot snapshot = Internal::encodeTick( state, Internal::kTypeID ); // 싣지 못한 회로가 0 인지는 encodeTick 이 본다

    GimmickStateSnapshot received;
    SW_EXPECT_EQUAL( 0u, GimmickSnapshotCodecTestAccess::decode( snapshot, Internal::kFirstNetObjectID, Internal::kTypeID, received ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kCircuitCount ), received._listEntry.size() );
    SW_EXPECT_EQUAL( uint64{ kCircuitCount }, received._listEntry.back()._ownerKey );
}

/** @brief [GimmickSnapshotCodecTest] 노드 수에 상한이 없다 — 예전 상한(노드 1024)을 넘는 회로의 상태도 쓰고 읽힌다. */
SW_TEST_CASE( GimmickSnapshotCodecTest, MoreNodesThanTheOldCapRoundTrip )
{
    using Internal = GimmickSnapshotCodecTestInternal;
    GimmickStateSnapshot sent;
    sent._listEntry.push_back( Internal::makeEntry( 11, 3, 3000 ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( sent.write( bytes ) );

    GimmickStateSnapshot received;
    SW_REQUIRE_TRUE( received.read( bytes ) == LayoutReadResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 1 }, received._listEntry.size() );
    SW_REQUIRE_EQUAL( size_t{ 3000 }, received._listEntry[0]._state._listNode.size() );
    SW_EXPECT_EQUAL( sent.computeHash(), received.computeHash() );
}

SW_TEST_CASE( GimmickSnapshotCodecTest, TruncatedStateSkipsOnlyThatCircuit )
{
    using Internal = GimmickSnapshotCodecTestInternal;
    GimmickStateSnapshot state;
    state._listEntry.push_back( Internal::makeEntry( 11, 3, 1 ) );
    state._listEntry.push_back( Internal::makeEntry( 22, 9, 40 ) );
    NetSnapshot snapshot = Internal::encodeTick( state, Internal::kTypeID );
    SW_REQUIRE_EQUAL( size_t{ 2 }, snapshot._listNetObject.size() );
    snapshot._listNetObject[1]._buffer.pop_back();

    GimmickStateSnapshot received;
    SW_EXPECT_EQUAL( 1u, GimmickSnapshotCodecTestAccess::decode( snapshot, Internal::kFirstNetObjectID, Internal::kTypeID, received ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, received._listEntry.size() );
    SW_EXPECT_EQUAL( uint64{ 11 }, received._listEntry[0]._ownerKey );
}

SW_TEST_CASE( GimmickSnapshotCodecTest, OtherTypeAndOutOfRangeNetObjectsAreIgnored )
{
    using Internal = GimmickSnapshotCodecTestInternal;
    GimmickStateSnapshot state;
    state._listEntry.push_back( Internal::makeEntry( 11, 3, 1 ) );
    NetSnapshot    snapshot = Internal::encodeTick( state, Internal::kOtherTypeID );
    NetObjectState outside{ {}, Internal::kFirstNetObjectID - 1, Internal::kTypeID };
    outside._buffer.assign( 14, 0 );
    snapshot._listNetObject.push_back( outside );
    NetSnapshotTestAccess::sortNetObjects( snapshot );

    GimmickStateSnapshot received;
    SW_EXPECT_EQUAL( 0u, GimmickSnapshotCodecTestAccess::decode( snapshot, Internal::kFirstNetObjectID, Internal::kTypeID, received ) );
    SW_EXPECT_TRUE( received._listEntry.empty() );
}

/** @brief [GimmickSnapshotCodecTest] 서버 회로가 문을 열면 스냅샷 하나로 클라이언트 회로가 같은 상태가 된다. 받는 쪽은 틱이 지나도 혼자 열지 않는다. */
SW_TEST_CASE( GimmickSnapshotCodecTest, ClientDoorFollowsTheServerOverTheWire )
{
    using Internal = GimmickSnapshotCodecTestInternal;
    GimmickReplicationTestFixture fixture;
    GimmickDoorCircuit            server;
    GimmickDoorCircuit            client;
    const uint64                  ownerKey = GimmickStateSnapshotTestAccess::makeOwnerKey( hashed_string( "Door" ) );

    server._circuit.setTriggerValue( server._signal, 1.0f );
    for ( int32 step = 0; step < 1000 && server.isOpened() == false; ++step )
    {
        server._circuit.step();
        client._circuit.step(); // 클라이언트 회로도 같은 걸음을 돈다. 신호가 없으니 닫혀 있다
    }
    SW_REQUIRE_TRUE( server.isOpened() );
    SW_REQUIRE_FALSE( client.isOpened() );

    GimmickStateSnapshot state;
    GimmickStateEntry&   entry = state._listEntry.emplace_back();
    entry._ownerKey            = ownerKey;
    server._circuit.saveState( entry._state );
    fixture.sendTick( 1, state );

    const NetSnapshot* pLatest = fixture._client.getLatest();
    SW_REQUIRE_NOT_NULL( pLatest );
    GimmickStateSnapshot received;
    SW_EXPECT_EQUAL( 0u, GimmickSnapshotCodecTestAccess::decode( *pLatest, Internal::kFirstNetObjectID, Internal::kTypeID, received ) );
    const GimmickStateEntry* pReceived = received.findEntry( ownerKey );
    SW_REQUIRE_NOT_NULL( pReceived );
    SW_REQUIRE_TRUE( client._circuit.loadState( pReceived->_state, GimmickStateMatch::Exact )._bApplied );
    SW_EXPECT_TRUE( client.isOpened() );
    SW_EXPECT_EQUAL( server._circuit.computeStateHash(), client._circuit.computeStateHash() );
}

/** @brief [GimmickSnapshotCodecTest] 범위 안이지만 읽지 못하는 바이트(다른 빌드 · 범위 밖 값)는 그 회로만 거절하고 나머지 회로는 받는다. */
SW_TEST_CASE( GimmickSnapshotCodecTest, UnreadableCircuitIsRefusedOverTheWire )
{
    using Internal = GimmickSnapshotCodecTestInternal;
    GimmickReplicationTestFixture fixture;
    GimmickDoorCircuit            server;
    GimmickStateSnapshot          state;
    GimmickStateEntry&            entry = state._listEntry.emplace_back();
    entry._ownerKey                     = GimmickStateSnapshotTestAccess::makeOwnerKey( hashed_string( "Door" ) );
    server._circuit.saveState( entry._state );

    const vector<uint8> garbage( 16, uint8{ 0x55 } ); // 스키마 해시 머리(8 바이트)가 다르다
    fixture.sendTick( 1, state, &garbage );

    const NetSnapshot* pLatest = fixture._client.getLatest();
    SW_REQUIRE_NOT_NULL( pLatest );
    GimmickStateSnapshot received;
    SW_EXPECT_EQUAL( 1u, GimmickSnapshotCodecTestAccess::decode( *pLatest, Internal::kFirstNetObjectID, Internal::kTypeID, received ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, received._listEntry.size() );
    SW_EXPECT_EQUAL( entry._ownerKey, received._listEntry[0]._ownerKey );
    SW_EXPECT_NULL( received.findEntry( 0x5555555555555555ull ) );
}

SW_TEST_FILE_END()
