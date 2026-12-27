#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestNetSnapshotRevision )

// 복제 객체 상태 판 번호 — 서버는 바뀐 복제 객체에만 새 판을 주고, 연결별 보낸 기록은 (복제 객체, 판)만 들며, 델타는 판이 바뀐 복제 객체의 바뀐 조각만 싣는다.

using namespace sw;

namespace
{
    struct NetSnapshotRevisionTestInternal
    {
        static constexpr NetObjectTypeID kFirstType = test::ReplicationTestTypes::get<test::ReplicationTestType::First>();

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
            const NetObjectState* pNetObject = test::ReplicationTestAccess::readWorld( server ).findNetObject( netObjectID );
            return pNetObject != nullptr ? pNetObject->_revision : 0u;
        }
    };

    /** @brief 서버 하나와 클라이언트 하나를 루프백으로 잇고, 클라이언트가 받은 스냅샷 메시지의 바이트 수를 셉니다. */
    struct NetSnapshotRevisionTestFixture : test::ReplicationTestFixture
    {
        size_t _receivedBytes{ 0 }; ///< 마지막 `pollUntilDelivered` 동안 클라이언트가 받은 바이트

        NetSnapshotRevisionTestFixture()
            : ReplicationTestFixture{ 11u, 4300, 4400 }
        {
        }

        /** @brief 판의 `pollUntilDelivered` 를 가린다 — 같은 8 걸음에 클라이언트가 받은 바이트를 센다. */
        void pollUntilDelivered()
        {
            _receivedBytes = 0;
            _cluster.deliver( [this]( int32 connectionID, const SecretBuffer& buffer, NetChannelType )
            { (void)_server.handleMessage( connectionID, buffer ); }, [this]( const SecretBuffer& buffer, NetChannelType )
            {
                _receivedBytes += buffer.size();
                (void)_client.handleMessage( 0, buffer );
            }, 8 );
        }

        /** @brief 복제 객체 열 개(id 1~10, 32 바이트)를 싣고 보냅니다. @p changedNetObjectID 만 값이 @p changedValue 입니다(0 이면 바뀐 것 없음). */
        void sendTick( uint32 tick, uint32 changedNetObjectID, uint8 changedValue )
        {
            _server.beginTick( tick );
            for ( uint32 netObjectID = 1; netObjectID <= 10; ++netObjectID )
            {
                const uint8 value = netObjectID == changedNetObjectID ? changedValue : static_cast<uint8>( netObjectID );
                _server.setNetObject( netObjectID, test::ReplicationTestTypes::get<test::ReplicationTestType::Gimmick>(), NetSnapshotRevisionTestInternal::makeBytes( value, 32 ) );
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
    static constexpr NetObjectTypeID kFirst  = test::ReplicationTestTypes::get<test::ReplicationTestType::First>();
    static constexpr NetObjectTypeID kSecond = test::ReplicationTestTypes::get<test::ReplicationTestType::Second>();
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
    SW_EXPECT_TRUE( test::ReplicationTestAccess::readWorld( server ).findNetObject( 1 ) == nullptr );
    setTick( 5, 21, kSecond, true ); // 같은 바이트로 다시 만들어도 옛 판과 겹치지 않는다
    SW_EXPECT_TRUE( NetSnapshotRevisionTestInternal::findRevision( server, 1 ) > first );
}

/**
 * @brief [NetSnapshotRevisionTest] 한 틱에 같은 id 를 두 번 넣으면 오류를 남기고 그 id 는 월드에 하나만 남는다
 * @details 음성 대조: 겹침을 보지 않으면 월드 목록에 같은 id 가 둘 남아 개수 기대가 진다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, DuplicateNetObjectIDKeepsOneState )
{
    static constexpr NetObjectTypeID kFirst = test::ReplicationTestTypes::get<test::ReplicationTestType::First>();
    ReplicationServer                server;
    SW_REQUIRE_TRUE( server.initialize( nullptr, ReplicationServerDesc{} ) );
    server.beginTick( 1 );
    server.setNetObject( 7, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 10, 8 ) );
    server.setNetObject( 7, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 20, 8 ) );
    server.setNetObject( 8, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 30, 8 ) );
    SW_EXPECT_LOG( "ReplicationServer.DuplicateNetObject" );
    server.endTick();
    SW_EXPECT_EQUAL( size_t{ 2 }, test::ReplicationTestAccess::readWorld( server )._listNetObject.size() );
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
    NetSnapshotBody      body;
    NetSentSnapshot      written;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( source, &baseline, 1000, body, written, listCurrent );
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
    NetSnapshot restored;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( body, &clientBaseline, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Ok );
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
    NetSnapshotRevisionTestFixture rig;
    vector<uint8>              bytes = NetSnapshotRevisionTestInternal::makeBytes( 5, 66 ); // 마지막 조각은 2 바이트다
    const auto                 send  = [&rig, &bytes]( uint32 tick )
    {
        rig._server.beginTick( tick );
        rig._server.setNetObject( 1, test::ReplicationTestTypes::get<test::ReplicationTestType::Gimmick>(), bytes );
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
    SW_EXPECT_TRUE( rig._receivedBytes < idleBytes + 16 ); // id + 마스크 17 비트 + 6 바이트와 두 길이 칸 — 통째(66 바이트)가 아니다

    // 보내지 않은 틱 사이에 다른 조각 둘이 차례로 바뀌어도 기준 뒤에 바뀐 조각을 모두 싣는다.
    bytes[0] = 1;
    rig._server.beginTick( 4 );
    rig._server.setNetObject( 1, test::ReplicationTestTypes::get<test::ReplicationTestType::Gimmick>(), bytes );
    rig._server.endTick();
    bytes[20] = 2;
    send( 5 );

    bytes.push_back( 3 ); // 크기가 바뀌면 조각으로 이을 수 없다
    send( 6 );
    SW_EXPECT_TRUE( rig._receivedBytes > idleBytes + 60 );
}

/** @brief [NetSnapshotRevisionTest] 기준에 없는 복제 객체를 가리키는 조각은 기준을 기다리고, 기준의 크기와 맞지 않는 조각은 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, ChunkDeltaNeedsItsBaseline )
{
    NetSnapshot baseline;
    baseline._tick = 5;
    baseline._listNetObject.push_back( NetSnapshotRevisionTestInternal::makeNetObject( 2, 9, 0 ) ); // 4 바이트 — 조각 하나
    const auto read = [&baseline]( uint32 netObjectID, uint32 chunkCount, const vector<uint8>& bytes, NetSnapshot& outRestored )
    {
        NetSnapshotBody body;
        body._tick         = 6;
        body._bHasBaseline = true;
        body._baselineTick = 5;
        NetSnapshotChunkBody chunk;
        chunk._netObjectID  = netObjectID;
        chunk._changedChunk = DynamicBitset{ chunkCount };
        chunk._changedChunk.set();
        chunk._bytes = bytes;
        body._listChunk.push_back( chunk );
        return NetSnapshot::readDelta( body, &baseline, test::kReplicationTestTypes, outRestored );
    };
    const vector<uint8> bytes{ 1, 2, 3, 4 };
    NetSnapshot         restored;
    SW_REQUIRE_TRUE( read( 2, 1, bytes, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_TRUE( restored.findNetObject( 2 )->_buffer == bytes );
    SW_EXPECT_TRUE( read( 3, 1, bytes, restored ) == NetSnapshot::ReadResult::BaselineMissing );
    SW_EXPECT_TRUE( read( 2, 0, vector<uint8>{}, restored ) == NetSnapshot::ReadResult::Malformed );
    SW_EXPECT_TRUE( read( 2, 2, vector<uint8>( 8, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 조각 수가 기준보다 많다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>( 3, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 모자란다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>( 5, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 남는다
}

/** @brief [NetSnapshotRevisionTest] 스냅샷 · 입력 본문은 비어도 가득 차도 그대로 오가고, 상한을 넘으면 쓰지 못하며, 잘림 · 남는 바이트 · 틱이 감기는 입력은 거절한다. */
SW_TEST_CASE( NetSnapshotRevisionTest, BodiesAreStrict )
{
    using Message = NetClientServerMessage;
    test::NetBodyTestUtil::expectStrict<Message::Snapshot>( NetSnapshotBody{} );
    test::NetBodyTestUtil::expectStrict<Message::Input>( NetInputBody{} );
    test::NetBodyTestUtil::expectStrict<Message::SnapshotAck>( NetSnapshotAckBody{ 70000 } );
    NetSnapshotBody snapshot;
    snapshot._tick                  = 300;
    snapshot._bHasBaseline          = true;
    snapshot._baselineTick          = 299;
    snapshot._firstMissingInputTick = 1234;
    snapshot._ownerState            = NetOwnerState{ vector<uint8>( 40, uint8{ 7 } ), 1233, true };
    snapshot._listRemoved           = vector<uint32>{ 1, 200, 70000 };
    snapshot._listFull.push_back( NetSnapshotObjectBody{ 5, 2, vector<uint8>( 255, uint8{ 3 } ) } );
    NetSnapshotChunkBody chunk;
    chunk._netObjectID  = 9;
    chunk._changedChunk = DynamicBitset{ static_cast<uint32>( NetSnapshotLimit::kMaxChunkCount ) };
    chunk._changedChunk.set( 63 );
    chunk._bytes = vector<uint8>{ 1, 2, 3 };
    snapshot._listChunk.push_back( chunk );
    test::NetBodyTestUtil::expectStrict<Message::Snapshot>( snapshot );
    NetInputBody input;
    input._firstTick = 42;
    input._listInput.assign( static_cast<size_t>( NetSnapshotLimit::kMaxInputCount ), NetInputItemBody{ vector<uint8>{ 1, 2 } } );
    test::NetBodyTestUtil::expectStrict<Message::Input>( input );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    input._listInput.emplace_back();
    test::NetBodyTestUtil::expectWriteRefused<Message::Input>( input );
    input._listInput.assign( 1, NetInputItemBody{ vector<uint8>( 256, uint8{ 0 } ) } );
    test::NetBodyTestUtil::expectWriteRefused<Message::Input>( input );
    snapshot._listFull[0]._state.push_back( 0 );
    test::NetBodyTestUtil::expectWriteRefused<Message::Snapshot>( snapshot );
    snapshot._listFull.clear();
    snapshot._listRemoved.assign( static_cast<size_t>( NetSnapshotLimit::kMaxListedObjects ) + 1, 1u );
    test::NetBodyTestUtil::expectWriteRefused<Message::Snapshot>( snapshot );

    // 마지막 틱이 틱의 범위를 넘는 입력 — 값 하나하나는 범위 안이라 쓰이지만 읽는 쪽 검사가 막는다.
    NetInputBody wrapped;
    wrapped._firstTick = 0xFFFFFFFEu;
    wrapped._listInput.resize( 2 );
    const vector<uint8> bytes = test::NetBodyTestUtil::write<Message::Input>( wrapped );
    NetInputBody        received;
    SW_EXPECT_FALSE( test::NetBodyTestUtil::read<Message::Input>( bytes, bytes.size(), received ) );
}

/** @brief [NetSnapshotRevisionTest] 입력 묶음은 오래된 것부터 메시지 상한까지 담고, 확인이 오르면 나머지가 이어 실린다. */
SW_TEST_CASE( NetSnapshotRevisionTest, BundledInputsStartWithTheOldest )
{
    NetInputSendWindow window;
    window.initialize( NetClientServerMessage::kMaxInputCount, NetClientServerMessage::kInputFormat );
    const vector<uint8> big( 200, uint8{ 3 } );
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        SW_REQUIRE_TRUE( window.tryAppend( tick, big.data(), static_cast<int32>( big.size() ) ) );
    }
    uint32 sentEnd = 0;
    int32  rounds  = 0;
    for ( ; rounds < 5 && sentEnd < 10; ++rounds )
    {
        const NetInputBody body = NetInputBody::make( window );
        SW_EXPECT_EQUAL( sentEnd, body._firstTick );
        SW_REQUIRE_TRUE( 3 <= body._listInput.size() || body._firstTick + body._listInput.size() == 10u );
        const size_t messageBytes = test::NetBodyTestUtil::write<NetClientServerMessage::Input>( body ).size() + 2; // 종류 · 세대 바이트
        SW_EXPECT_TRUE( messageBytes <= static_cast<size_t>( NetConnection::kMaxSingleMessageSize ) );
        sentEnd += static_cast<uint32>( body._listInput.size() );
        window.acknowledge( sentEnd );
    }
    SW_EXPECT_EQUAL( 10u, sentEnd );
    SW_EXPECT_TRUE( rounds > 1 );
}

/** @brief [NetSnapshotRevisionTest] 통째로 실린 복제 객체의 타입 번호는 받는 모음을 지나야 한다 — 표에 없는 번호 · 모음에 없는 번호는 오류와 함께 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, FullNetObjectRejectsUnknownType )
{
    const auto read = []( uint32 wireTypeID, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outRestored )
    {
        NetSnapshotBody body;
        body._tick = 1;
        body._listFull.push_back( NetSnapshotObjectBody{ 5, wireTypeID, vector<uint8>{ 1, 2 } } );
        return NetSnapshot::readDelta( body, nullptr, acceptedTypes, outRestored );
    };
    constexpr NetObjectTypeID kGimmick = test::ReplicationTestTypes::get<test::ReplicationTestType::Gimmick>();
    NetSnapshot               restored;
    SW_REQUIRE_TRUE( read( static_cast<uint32>( test::ReplicationTestType::Gimmick ), test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Ok );
    const NetObjectState* pNetObject = restored.findNetObject( 5 );
    SW_REQUIRE_NOT_NULL( pNetObject );
    SW_EXPECT_TRUE( pNetObject->_typeID == kGimmick );

    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( read( 5u, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Malformed ); // 표에 없는 번호
    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( read( static_cast<uint32>( test::ReplicationTestType::Gimmick ), NetObjectTypeSet{ test::kArrIndexedTestType[0] }, restored ) == NetSnapshot::ReadResult::Malformed ); // 표에는 있지만 받지 않는 번호

    NetSnapshotBody twice; // 새 복제 객체 하나를 두 번 실은 메시지
    twice._listFull.assign( 2, NetSnapshotObjectBody{ 5, static_cast<uint32>( test::ReplicationTestType::Gimmick ), vector<uint8>{ 1 } } );
    SW_EXPECT_TRUE( NetSnapshot::readDelta( twice, nullptr, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Malformed );
}

/** @brief [NetSnapshotRevisionTest] 확인을 받은 뒤에는 확인한 틱의 기록이 기준이 되어 바뀐 복제 객체 하나만 싣는다. 아무것도 안 바뀌면 머리만 간다. */
SW_TEST_CASE( NetSnapshotRevisionTest, AckedBaselineCarriesOnlyChangedNetObject )
{
    NetSnapshotRevisionTestFixture rig;
    rig.sendTick( 1, 0, 0 );
    const size_t fullBytes = rig._receivedBytes;
    SW_REQUIRE_TRUE( test::ReplicationTestAccess::hasSnapshot( rig._client ) );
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
    ownerState._bPresent = true;
    const NetDeltaSource source{ listWorld, listRelevant, listOrder, ownerState, 6, 0 };
    NetSnapshotBody      body;
    NetSentSnapshot      written;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( source, nullptr, 133, body, written, listCurrent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, written._listNetObject.size() );
    SW_EXPECT_EQUAL( uint32{ 2 }, written._listNetObject[0]._netObjectID );
}

/**
 * @brief [NetSnapshotRevisionTest] 결함: 기준 없는 본문(확인이 보낸 기록의 링 버퍼보다 오래 끊긴 연결)이 예산에 밀려 일부만 실으면 받는 쪽이 목록을 비우고 실린 것만 남겨,
 *        못 실린 복제 객체가 사라졌다가 뒤 델타에 다시 섰다(그 사이 `RemotePawnTable::retainVisible` 이 몸을 거둔다).
 *        다 싣지 못한 본문은 그렇다고 알리고(`_bComplete`), 받는 쪽은 가진 것을 이어 두었다가 다 실린 본문에서 서버가 더는 보내지 않는 것만 거둔다
 * @details 서버에는 1 · 2 · 3 이 관련 있고, 받는 쪽은 1 · 2 · 9 를 가졌다(9 는 그 사이 서버에서 사라졌다). 첫 예산은 복제 객체 하나만 든다.
 *          변이: 받는 쪽이 `_bComplete` 를 보지 않고 비우면 첫 복원에 1 · 9 가 없다. 다 실린 본문에서 이어 둔 것을 거두지 않으면 9 가 끝까지 남는다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, PartialBaselinelessSnapshotKeepsWhatTheClientHas )
{
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) );
    listWorld.push_back( Internal::makeNetObject( 2, 22, 21 ) );
    listWorld.push_back( Internal::makeNetObject( 3, 33, 30 ) );
    const vector<uint32> listRelevant{ 0, 1, 2 };
    const vector<int32>  listOrder{ 1, 2, 0 }; // 2 가 먼저다
    NetOwnerState        heavyOwnerState;      // 예산을 채워 복제 객체 하나만 실린다(첫 항목 예외)
    heavyOwnerState._buffer.assign( 200, uint8{ 7 } );
    heavyOwnerState._bPresent = true;
    const NetDeltaSource source{ listWorld, listRelevant, listOrder, heavyOwnerState, 6, 0 };
    NetSnapshotBody      partial;
    NetSentSnapshot      firstRecord;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( source, nullptr, 133, partial, firstRecord, listCurrent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, firstRecord._listNetObject.size() );
    SW_EXPECT_FALSE( partial._bHasBaseline );
    SW_EXPECT_FALSE( partial._bComplete ); // 1 · 3 을 싣지 못했다

    NetSnapshot clientLatest;
    clientLatest._tick = 5;
    clientLatest._listNetObject.push_back( Internal::makeNetObject( 1, 1, 0 ) );
    clientLatest._listNetObject.push_back( Internal::makeNetObject( 2, 2, 0 ) );
    clientLatest._listNetObject.push_back( Internal::makeNetObject( 9, 99, 0 ) );
    NetSnapshot first;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( partial, &clientLatest, test::kReplicationTestTypes, first ) == NetSnapshot::ReadResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 3 }, first._listNetObject.size() ); // 1 · 2 · 9 — 못 실린 것이 남아 있다
    const NetObjectState* pCarried = first.findNetObject( 1 );
    const NetObjectState* pWritten = first.findNetObject( 2 );
    SW_REQUIRE_TRUE( pCarried != nullptr && pWritten != nullptr );
    SW_EXPECT_TRUE( pCarried->_bCarried );
    SW_EXPECT_TRUE( pCarried->_buffer == clientLatest._listNetObject[0]._buffer ); // 마지막으로 받은 값 그대로
    SW_EXPECT_FALSE( pWritten->_bCarried );
    SW_EXPECT_TRUE( pWritten->_buffer == listWorld[1]._buffer );
    NetSnapshot firstConnect; // 가진 스냅샷이 없는 받는 쪽(첫 연결)은 실린 것만 든다
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( partial, nullptr, test::kReplicationTestTypes, firstConnect ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 1 }, firstConnect._listNetObject.size() );

    // 다음 델타(기준은 첫 기록)가 나머지를 싣는다 — 관련 셋이 모두 기록에 들어 다 실린 본문이다.
    const NetOwnerState  lightOwnerState;
    const NetDeltaSource nextSource{ listWorld, listRelevant, listOrder, lightOwnerState, 7, 0 };
    NetSnapshotBody      rest;
    NetSentSnapshot      secondRecord;
    NetSnapshot::writeDelta( nextSource, &firstRecord, 1000, rest, secondRecord, listCurrent );
    SW_EXPECT_TRUE( rest._bHasBaseline );
    SW_EXPECT_TRUE( rest._bComplete );
    NetSnapshot second;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( rest, &first, test::kReplicationTestTypes, second ) == NetSnapshot::ReadResult::Ok );
    SW_REQUIRE_EQUAL( listWorld.size(), second._listNetObject.size() ); // 이어 둔 채 남은 9 는 거뒀다
    for ( size_t index = 0; index < listWorld.size(); ++index )
    {
        SW_EXPECT_EQUAL( listWorld[index]._netObjectID, second._listNetObject[index]._netObjectID );
        SW_EXPECT_TRUE( listWorld[index]._buffer == second._listNetObject[index]._buffer );
        SW_EXPECT_FALSE( second._listNetObject[index]._bCarried );
    }
}

SW_TEST_FILE_END()
