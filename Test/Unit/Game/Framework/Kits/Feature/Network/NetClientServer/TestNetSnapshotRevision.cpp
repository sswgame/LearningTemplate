#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestKind.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestNetSnapshotRevision )

// 복제 객체 상태 판 번호 — 서버는 바뀐 복제 객체에만 새 판을 주고, 연결별 보낸 기록은 (복제 객체, 판)만 들며, 델타는 판이 바뀐 복제 객체의 바뀐 조각만 싣는다.

using namespace sw;

namespace
{
    struct NetSnapshotRevisionTestInternal
    {
        static constexpr NetObjectTypeID kFirstType = test::ReplicationTestTypes::get<test::ReplicationTestKind::First>();

        static NetObjectState makeNetObject( uint32 netObjectID, uint8 value, uint64 revision )
        {
            NetObjectState netObject{ {}, netObjectID, kFirstType };
            netObject._buffer.assign( 4, value );
            netObject._revision = revision;
            return netObject;
        }

        static vector<uint8> makeBytes( uint8 value, size_t count ) { return vector<uint8>( count, value ); }

        static uint64 findRevision( const ReplicationServer& server, uint32 netObjectID )
        {
            const NetObjectState* pNetObject = server.getWorldSnapshot().findNetObject( netObjectID );
            return pNetObject != nullptr ? pNetObject->_revision : 0u;
        }
    };

    /** @brief 서버 하나와 클라이언트 하나를 루프백으로 잇고, 클라이언트가 받은 스냅샷 메시지의 바이트 수를 셉니다. */
    struct NetSnapshotRevisionTestRig
    {
        test::LoopbackCluster _cluster{ 11u };
        ReplicationServer     _server;
        NetClock              _worldClock;
        ReplicationClient     _client{ test::kReplicationTestTypes };
        size_t                _receivedBytes{ 0 }; ///< 마지막 `pollUntilDelivered` 동안 클라이언트가 받은 바이트

        NetSnapshotRevisionTestRig()
        {
            const NetEndpointDesc settings;
            (void)_cluster.addEndpoint( 4300, settings ); // 빈 클러스터라 포트가 겹치지 않는다
            (void)_cluster.addEndpoint( 4400, settings );
            SW_EXPECT_TRUE( _cluster.connectClients( 30 ) );
            _cluster.enterWorld();
            SW_EXPECT_TRUE( _server.initialize( &_cluster.getServer(), ReplicationServerDesc{} ) );
            SW_EXPECT_TRUE( _client.initialize( &_cluster.getClient( 0 ), _worldClock, ReplicationClientDesc{} ) );
        }

        void pollUntilDelivered()
        {
            _receivedBytes = 0;
            SecretBuffer   buffer;
            int32          connectionID = -1;
            NetChannelKind channel      = NetChannelKind::Unreliable;
            for ( int32 step = 0; step < 8; ++step )
            {
                _cluster.step();
                while ( _cluster.getServer().receiveMessage( connectionID, channel, buffer ) )
                {
                    (void)_server.handleMessage( connectionID, buffer ); // 클라이언트의 확인
                }
                while ( _cluster.getClient( 0 ).receiveMessage( connectionID, channel, buffer ) )
                {
                    _receivedBytes += buffer.size();
                    (void)_client.handleMessage( 0, buffer ); // 받은 스냅샷 — 받으면 곧 확인을 보낸다
                }
            }
        }

        /** @brief 복제 객체 열 개(id 1~10, 32 바이트)를 싣고 보냅니다. @p changedNetObjectID 만 값이 @p changedValue 입니다(0 이면 바뀐 것 없음). */
        void sendTick( uint32 tick, uint32 changedNetObjectID, uint8 changedValue )
        {
            _server.beginTick( tick );
            for ( uint32 netObjectID = 1; netObjectID <= 10; ++netObjectID )
            {
                const uint8 value = netObjectID == changedNetObjectID ? changedValue : static_cast<uint8>( netObjectID );
                _server.setNetObject( netObjectID, test::ReplicationTestTypes::get<test::ReplicationTestKind::Gimmick>(), NetSnapshotRevisionTestInternal::makeBytes( value, 32 ) );
            }
            _server.endTick();
            _server.sendSnapshots();
            pollUntilDelivered();
        }
    };
} // namespace

/** @brief [NetSnapshotRevisionTest] 종류 · 바이트가 같으면 판을 물려받고, 바뀌거나 지웠다 다시 만든 복제 객체는 겹치지 않는 새 판을 받는다. */
SW_TEST_CASE( NetSnapshotRevisionTest, EndTickRevisesOnlyChangedNetObjects )
{
    static constexpr NetObjectTypeID kFirst  = test::ReplicationTestTypes::get<test::ReplicationTestKind::First>();
    static constexpr NetObjectTypeID kSecond = test::ReplicationTestTypes::get<test::ReplicationTestKind::Second>();
    ReplicationServer                server;
    SW_REQUIRE_TRUE( server.initialize( nullptr, ReplicationServerDesc{} ) );
    const auto setTick = [&server]( uint32 tick, uint8 secondValue, NetObjectTypeID secondType, bool bWithThird )
    {
        server.beginTick( tick );
        server.setNetObject( 3, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 30, 8 ) );
        server.setNetObject( 2, secondType, NetSnapshotRevisionTestInternal::makeBytes( secondValue, 8 ) );
        if ( bWithThird )
            server.setNetObject( 1, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 10, 8 ) );
        server.endTick();
    };
    setTick( 1, 20, kFirst, true );
    const uint64 first  = NetSnapshotRevisionTestInternal::findRevision( server, 1 );
    const uint64 second = NetSnapshotRevisionTestInternal::findRevision( server, 2 );
    const uint64 third  = NetSnapshotRevisionTestInternal::findRevision( server, 3 );
    SW_EXPECT_TRUE( first != 0 && second != 0 && third != 0 );
    SW_EXPECT_TRUE( first != second && second != third && first != third );

    setTick( 2, 21, kFirst, true ); // 2 의 바이트만 바뀐다
    SW_EXPECT_EQUAL( first, NetSnapshotRevisionTestInternal::findRevision( server, 1 ) );
    SW_EXPECT_EQUAL( third, NetSnapshotRevisionTestInternal::findRevision( server, 3 ) );
    const uint64 secondChanged = NetSnapshotRevisionTestInternal::findRevision( server, 2 );
    SW_EXPECT_TRUE( secondChanged > second );

    setTick( 3, 21, kSecond, true ); // 2 의 종류만 바뀐다
    SW_EXPECT_TRUE( NetSnapshotRevisionTestInternal::findRevision( server, 2 ) > secondChanged );

    setTick( 4, 21, kSecond, false ); // 1 이 사라진다
    SW_EXPECT_TRUE( server.getWorldSnapshot().findNetObject( 1 ) == nullptr );
    setTick( 5, 21, kSecond, true ); // 같은 바이트로 다시 만들어도 옛 판과 겹치지 않는다
    SW_EXPECT_TRUE( NetSnapshotRevisionTestInternal::findRevision( server, 1 ) > first );
}

/**
 * @brief [NetSnapshotRevisionTest] 한 틱에 같은 id 를 두 번 넣으면 오류를 남기고 그 id 는 월드에 하나만 남는다
 * @details 음성 대조: 겹침을 보지 않으면 월드 목록에 같은 id 가 둘 남아 개수 기대가 진다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, DuplicateNetObjectIDKeepsOneState )
{
    static constexpr NetObjectTypeID kFirst = test::ReplicationTestTypes::get<test::ReplicationTestKind::First>();
    ReplicationServer                server;
    SW_REQUIRE_TRUE( server.initialize( nullptr, ReplicationServerDesc{} ) );
    server.beginTick( 1 );
    server.setNetObject( 7, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 10, 8 ) );
    server.setNetObject( 7, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 20, 8 ) );
    server.setNetObject( 8, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 30, 8 ) );
    SW_EXPECT_LOG( "ReplicationServer.DuplicateNetObject" );
    server.endTick();
    SW_EXPECT_EQUAL( size_t{ 2 }, server.getWorldSnapshot()._listNetObject.size() );
}

/** @brief [NetSnapshotRevisionTest] 델타는 기준과 판이 다른 복제 객체만 싣고, 기록은 (복제 객체, 판)만 들며, 받는 쪽은 같은 상태를 복원한다. */
SW_TEST_CASE( NetSnapshotRevisionTest, WriteDeltaSendsOnlyRevisedNetObjects )
{
    static_assert( std::is_trivially_copyable<NetSentObject>::value && sizeof( NetSentObject ) <= 16, "보낸 기록은 상태 바이트 없이 (복제 객체, 판)만 든다" );
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) ); // 기준과 같은 판
    listWorld.push_back( Internal::makeNetObject( 2, 22, 21 ) ); // 판이 바뀌었다
    listWorld.push_back( Internal::makeNetObject( 3, 33, 30 ) ); // 새 복제 객체
    const vector<uint32> listRelevant{ 0, 1, 2 };
    const vector<int32>  listOrder{ 0, 1, 2 };
    const NetOwnerState  ownerState;
    NetSentSnapshot      baseline;
    baseline._tick = 5;
    baseline._listNetObject.push_back( NetSentObject{ 10, 1 } );
    baseline._listNetObject.push_back( NetSentObject{ 20, 2 } );
    baseline._listNetObject.push_back( NetSentObject{ 90, 9 } ); // 사라진 복제 객체

    const NetDeltaSource source{ listWorld, listRelevant, listOrder, ownerState, 6, 0 };
    BitWriter            writer;
    NetSentSnapshot      written;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( writer, source, &baseline, 1000, written, listCurrent );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCurrent.size() );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectAlreadyCurrent, listCurrent[0] );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectWritten, listCurrent[1] );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectWritten, listCurrent[2] );
    SW_EXPECT_EQUAL( uint32{ 6 }, written._tick );
    SW_REQUIRE_EQUAL( size_t{ 3 }, written._listNetObject.size() );
    SW_EXPECT_TRUE( written._listNetObject[0]._netObjectID == 1 && written._listNetObject[0]._revision == 10 );
    SW_EXPECT_TRUE( written._listNetObject[1]._netObjectID == 2 && written._listNetObject[1]._revision == 21 );
    SW_EXPECT_TRUE( written._listNetObject[2]._netObjectID == 3 && written._listNetObject[2]._revision == 30 );

    // 받는 쪽: 기준(틱 5)의 바이트 위에 복원하면 서버 월드와 같다.
    NetSnapshot clientBaseline;
    clientBaseline._tick = 5;
    clientBaseline._listNetObject.push_back( Internal::makeNetObject( 1, 11, 0 ) );
    clientBaseline._listNetObject.push_back( Internal::makeNetObject( 2, 2, 0 ) );
    clientBaseline._listNetObject.push_back( Internal::makeNetObject( 9, 99, 0 ) );
    BitReader   reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
    NetSnapshot restored;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( reader, &clientBaseline, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_EQUAL( uint32{ 6 }, restored._tick );
    SW_REQUIRE_EQUAL( size_t{ 3 }, restored._listNetObject.size() );
    for ( size_t index = 0; index < listWorld.size(); ++index )
    {
        SW_EXPECT_EQUAL( listWorld[index]._netObjectID, restored._listNetObject[index]._netObjectID );
        SW_EXPECT_TRUE( listWorld[index]._buffer == restored._listNetObject[index]._buffer );
    }
}

/** @brief [NetSnapshotRevisionTest] 확인한 기준이 있으면 바뀐 조각만 싣고 복원이 서버와 같다 — 여러 틱을 건너뛰어도, 크기가 바뀌면 통째로 싣는다. */
SW_TEST_CASE( NetSnapshotRevisionTest, AckedBaselineCarriesOnlyChangedChunks )
{
    NetSnapshotRevisionTestRig rig;
    vector<uint8>              bytes = NetSnapshotRevisionTestInternal::makeBytes( 5, 66 ); // 마지막 조각은 2 바이트다
    const auto                 send  = [&rig, &bytes]( uint32 tick )
    {
        rig._server.beginTick( tick );
        rig._server.setNetObject( 1, test::ReplicationTestTypes::get<test::ReplicationTestKind::Gimmick>(), bytes );
        rig._server.endTick();
        rig._server.sendSnapshots();
        rig.pollUntilDelivered();
        const NetObjectState* pNetObject = rig._client.getLatest() != nullptr ? rig._client.getLatest()->findNetObject( 1 ) : nullptr;
        SW_REQUIRE_NOT_NULL( pNetObject );
        SW_EXPECT_TRUE( pNetObject->_buffer == bytes );
    };
    send( 1 );
    send( 2 );
    const size_t idleBytes = rig._receivedBytes;

    bytes[9]  = 77; // 조각 2
    bytes[65] = 78; // 마지막 조각(2 바이트)
    send( 3 );
    SW_EXPECT_TRUE( rig._receivedBytes > idleBytes );
    SW_EXPECT_TRUE( rig._receivedBytes < idleBytes + 16 ); // id + 마스크 17 비트 + 6 바이트 — 통째(66 바이트)가 아니다

    // 보내지 않은 틱 사이에 다른 조각 둘이 차례로 바뀌어도 기준 뒤에 바뀐 조각을 모두 싣는다.
    bytes[0] = 1;
    rig._server.beginTick( 4 );
    rig._server.setNetObject( 1, test::ReplicationTestTypes::get<test::ReplicationTestKind::Gimmick>(), bytes );
    rig._server.endTick();
    bytes[20] = 2;
    send( 5 );

    bytes.push_back( 3 ); // 크기가 바뀌면 조각으로 이을 수 없다
    send( 6 );
    SW_EXPECT_TRUE( rig._receivedBytes > idleBytes + 60 );
}

/** @brief [NetSnapshotRevisionTest] 기준에 없는 복제 객체를 가리키는 조각 · 잘린 조각은 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, ChunkDeltaNeedsItsBaseline )
{
    const auto writeChunkMessage = []( BitWriter& writer, uint32 netObjectID, bool bTruncated )
    {
        writer.writeVarUint( 6u ); // 틱
        writer.writeVarUint( 6u ); // 기준 틱 5
        writer.writeBool( false ); // 소유자 상태 없음
        writer.writeVarUint( 0u ); // 입력 틱
        writer.writeVarUint( 0u ); // 사라진 복제 객체 없음
        writer.writeBool( true );
        writer.writeVarUint( netObjectID );
        writer.writeBool( true ); // 조각
        writer.writeBool( true ); // 첫 조각이 바뀌었다
        if ( bTruncated == false )
            writer.writeUint32( 0x04030201u );
        writer.writeBool( false );
    };
    NetSnapshot baseline;
    baseline._tick = 5;
    baseline._listNetObject.push_back( NetSnapshotRevisionTestInternal::makeNetObject( 2, 9, 0 ) );
    const auto read = [&baseline, &writeChunkMessage]( uint32 netObjectID, bool bTruncated, NetSnapshot& outRestored )
    {
        BitWriter writer;
        writeChunkMessage( writer, netObjectID, bTruncated );
        BitReader reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
        return NetSnapshot::readDelta( reader, &baseline, test::kReplicationTestTypes, outRestored );
    };
    NetSnapshot restored;
    SW_REQUIRE_TRUE( read( 2, false, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_TRUE( restored.findNetObject( 2 )->_buffer == ( vector<uint8>{ 1, 2, 3, 4 } ) );
    SW_EXPECT_TRUE( read( 3, false, restored ) == NetSnapshot::ReadResult::BaselineMissing );
    SW_EXPECT_TRUE( read( 2, true, restored ) == NetSnapshot::ReadResult::Malformed );
}

/** @brief [NetSnapshotRevisionTest] 통째로 실린 복제 객체의 타입 번호는 받는 모음을 지나야 한다 — 표에 없는 번호 · 모음에 없는 번호는 오류와 함께 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, FullNetObjectRejectsUnknownType )
{
    const auto read = []( uint32 wireTypeID, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outRestored )
    {
        BitWriter writer;
        writer.writeVarUint( 1u ); // 틱
        writer.writeVarUint( 0u ); // 기준 없음
        writer.writeBool( false ); // 소유자 상태 없음
        writer.writeVarUint( 0u ); // 입력 틱
        writer.writeVarUint( 0u ); // 사라진 복제 객체 없음
        writer.writeBool( true );
        writer.writeVarUint( 5u ); // 복제 객체 id
        writer.writeBool( false ); // 통째
        writer.writeVarUint( wireTypeID );
        const uint8 arrByte[] = { 1, 2 };
        writer.writeBlob( arrByte, 2 );
        writer.writeBool( false );
        BitReader reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
        return NetSnapshot::readDelta( reader, nullptr, acceptedTypes, outRestored );
    };
    constexpr NetObjectTypeID kGimmick = test::ReplicationTestTypes::get<test::ReplicationTestKind::Gimmick>();
    NetSnapshot               restored;
    SW_REQUIRE_TRUE( read( static_cast<uint32>( test::ReplicationTestKind::Gimmick ), test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Ok );
    const NetObjectState* pNetObject = restored.findNetObject( 5 );
    SW_REQUIRE_NOT_NULL( pNetObject );
    SW_EXPECT_TRUE( pNetObject->_typeID == kGimmick );

    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( read( 5u, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Malformed ); // 표에 없는 번호
    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( read( static_cast<uint32>( test::ReplicationTestKind::Gimmick ), NetObjectTypeSet{ test::kArrIndexedTestType[0] }, restored ) == NetSnapshot::ReadResult::Malformed ); // 표에는 있지만 받지 않는 번호
}

/** @brief [NetSnapshotRevisionTest] 확인을 받은 뒤에는 확인한 틱의 기록이 기준이 되어 바뀐 복제 객체 하나만 싣는다. 아무것도 안 바뀌면 머리만 간다. */
SW_TEST_CASE( NetSnapshotRevisionTest, AckedBaselineCarriesOnlyChangedNetObject )
{
    NetSnapshotRevisionTestRig rig;
    rig.sendTick( 1, 0, 0 );
    const size_t fullBytes = rig._receivedBytes;
    SW_REQUIRE_TRUE( rig._client.hasSnapshot() );
    vector<int32> listConnection;
    rig._cluster.getServer().collectConnected( listConnection );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listConnection.size() );
    SW_EXPECT_EQUAL( uint32{ 1 }, rig._server.getAckedTick( listConnection.front() ) );

    rig.sendTick( 2, 4, 200 ); // 복제 객체 4 만 바뀐다
    const size_t changedBytes = rig._receivedBytes;
    rig.sendTick( 3, 4, 200 ); // 바뀐 것 없음
    const size_t idleBytes = rig._receivedBytes;
    SW_EXPECT_TRUE( changedBytes > idleBytes + 32 );             // 바뀐 복제 객체 하나의 상태가 실렸다
    SW_EXPECT_TRUE( changedBytes < idleBytes + 32 + 16 );        // 그 하나뿐이다
    SW_EXPECT_TRUE( fullBytes > idleBytes + size_t{ 10 } * 32 ); // 첫 스냅샷은 기준 없이 열 개 모두
    const NetSnapshot* pLatest = rig._client.getLatest();
    SW_REQUIRE_NOT_NULL( pLatest );
    const NetObjectState* pChanged = pLatest->findNetObject( 4 );
    SW_REQUIRE_NOT_NULL( pChanged );
    SW_EXPECT_TRUE( pChanged->_buffer == NetSnapshotRevisionTestInternal::makeBytes( 200, 32 ) );
    SW_EXPECT_EQUAL( size_t{ 10 }, pLatest->_listNetObject.size() );
}

/** @brief [NetSnapshotRevisionTest] 예산이 소유자 상태만으로 차도 우선도가 가장 높은 복제 객체 하나는 실린다 — 막힌 회선에서 남의 폰이 굶지 않는다. */
SW_TEST_CASE( NetSnapshotRevisionTest, OneNetObjectGoesEvenWhenTheOwnerStateFillsTheBudget )
{
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) );
    listWorld.push_back( Internal::makeNetObject( 2, 22, 21 ) );
    const vector<uint32> listRelevant{ 0, 1 };
    const vector<int32>  listOrder{ 1, 0 }; // 2 가 먼저다
    NetOwnerState        ownerState;
    ownerState._buffer.assign( 200, uint8{ 7 } );
    ownerState._bPresent = SW_TRUE;
    const NetDeltaSource source{ listWorld, listRelevant, listOrder, ownerState, 6, 0 };
    BitWriter            writer;
    NetSentSnapshot      written;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( writer, source, nullptr, 133, written, listCurrent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, written._listNetObject.size() );
    SW_EXPECT_EQUAL( uint32{ 2 }, written._listNetObject[0]._netObjectID );
}

SW_TEST_FILE_END()
