#include "pch.h"

#include "Core/Container/deque.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Clock.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/RESPCacheStore.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamTransportPair.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreTestAccess.h"

SW_TEST_FILE_BEGIN( TestRESPCacheStore )

using namespace sw;

namespace
{
    /** @brief 받은 명령을 기억하고, 맡긴 답을 차례로 돌려주는 RESP 서버입니다. 답이 비면 말없이 기다립니다. */
    class FakeRESPServer final : public IStreamHandler
    {
    public:
        static constexpr uint16 kPort = 6379;

        struct Peer
        {
            StreamConnectionHandle _handle{};
            RESPParser             _parser{};
        };

        unique_ptr<IStreamTransport> _transport{};
        vector<unique_ptr<Peer>>     _listPeer{};
        vector<vector<string>>       _listCommand{};
        deque<string>                _listReply{};
        StreamConnectionHandle       _lastHandle{};
        int32                        _openedCount{ 0 };

        void start( LoopbackStreamNetwork& network ) { test::StreamTransportTestUtil::listenLoopback( network, *this, kPort, _transport ); }

        void pushAll( std::initializer_list<const utf8*> listReply )
        {
            for ( const utf8* pReply : listReply )
            {
                _listReply.emplace_back( pReply );
            }
        }

        void send( StreamConnectionHandle handle, string_view text ) const { (void)_transport->send( handle, reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) ); }

        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            unique_ptr<Peer> peer = make_unique<Peer>();
            peer->_handle         = handle;
            _listPeer.push_back( std::move( peer ) );
            _lastHandle = handle;
            ++_openedCount;
        }

        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            for ( const unique_ptr<Peer>& peer : _listPeer )
            {
                if ( peer->_handle != handle )
                    continue;
                peer->_parser.append( pData, static_cast<size_t>( size ) );
                RESPValue value;
                while ( peer->_parser.next( value ) == StreamParseResult::Complete )
                {
                    vector<string>& listArgument = _listCommand.emplace_back();
                    for ( const RESPValue& element : value._listElement )
                    {
                        listArgument.emplace_back( element.getText() );
                    }
                    if ( _listReply.empty() == false )
                    {
                        const string reply = _listReply.front();
                        _listReply.pop_front();
                        send( handle, reply );
                    }
                }
            }
        }

        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            (void)reason;
        }
    };

    /** @brief 저장소와 가짜 서버를 한 망에 잇습니다. 접두어는 `g:` 입니다. */
    struct RESPStoreTest
    {
        ManualClock           _clock;
        LoopbackStreamNetwork _network;
        FakeRESPServer        _server;
        RESPCacheStore        _store;

        RESPStoreTest()
            : _clock{ MonotonicMilliseconds{ 1000 } }
            , _network{}
            , _server{}
            , _store{ _clock }
        {
            _server.start( _network );
        }

        void start( RESPCacheStore::Desc config = RESPCacheStore::Desc{} )
        {
            config._endpoint._keyPrefix = "g:";
            config._endpoint._address   = NetAddress::makeLoopback( FakeRESPServer::kPort );
            StreamTransportDesc settings;
            settings._ioThreadCount = 0;
            string error;
            SW_REQUIRE_TRUE( _store.initialize( _network.createTransport(), settings, config, nullptr ) );
        }

        /** @brief 양쪽을 충분히 돌리고 나온 답을 모읍니다. */
        vector<CacheReply> poll()
        {
            vector<CacheReply> listReply;
            for ( int32 round = 0; round < 16; ++round )
            {
                (void)_server._transport->pollIO( 0 );
                (void)_store.pollReplies( listReply );
            }
            return listReply;
        }

        vector<CacheMessage> collectMessages()
        {
            vector<CacheMessage> listMessage;
            for ( int32 round = 0; round < 16; ++round )
            {
                (void)_server._transport->pollIO( 0 );
                (void)_store.pollMessages( listMessage );
            }
            return listMessage;
        }

        /** @brief 요청 하나를 맡기고 답을 받습니다. */
        CacheReply run( const CacheRequest& request )
        {
            (void)_store.submit( request );
            vector<CacheReply> listReply = poll();
            SW_EXPECT_EQUAL( listReply.size(), size_t{ 1 } );
            return listReply.empty() ? CacheReply{} : std::move( listReply.back() );
        }

        [[nodiscard]] static string join( const vector<string>& listArgument )
        {
            StringBuilder<constant::buffer::kMax256> text;
            for ( const string& argument : listArgument )
            {
                if ( text.size() > 0 )
                    text.append( ' ' );
                text.append( argument );
            }
            return text.toString();
        }

        /** @brief 받은 명령들을 ` | ` 로 이은 글을 돌려주고 비웁니다. */
        [[nodiscard]] string takeCommands()
        {
            StringBuilder<constant::buffer::kMax256> text;
            for ( const vector<string>& listCommand : _server._listCommand )
            {
                if ( text.size() > 0 )
                    text.append( " | " );
                text.append( join( listCommand ) );
            }
            _server._listCommand.clear();
            return text.toString();
        }

        [[nodiscard]] static vector<uint8> bytes( string_view text ) { return vector<uint8>( text.begin(), text.end() ); }
    };

    /** @brief 구독 연결 하나를 루프백 전송에 잇습니다. */
    class SubscribePeer final : public IStreamHandler
    {
    public:
        RESPConnection               _connection;
        unique_ptr<IStreamTransport> _transport;

        explicit SubscribePeer( const IClock& clock )
            : _connection{ true, clock }
            , _transport{}
        {
        }

        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ ) override { (void)_connection.handleOpened( *_transport, handle ); }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override { (void)_connection.handleReceived( *_transport, handle, pData, size ); }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override { (void)_connection.handleClosed( handle, reason ); }
    };
} // namespace

// 값 읽기: 있음 · 없음 · 다른 종류의 키 · 이상한 답.
SW_TEST_CASE_F( RESPStoreTest, GetMapsReplies )
{
    start();
    _server.pushAll( { "$1\r\nv\r\n", "$-1\r\n", "-WRONGTYPE x\r\n", ":1\r\n" } );
    const CacheReply found = run( CacheRequest::makeGet( "k" ) );
    SW_EXPECT_TRUE( found._result == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::CacheStoreTestAccess::getBytes( found ) == bytes( "v" ) );
    SW_EXPECT_EQUAL( takeCommands(), string( "GET g:k" ) ); // 접두어가 붙는다

    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "k" ) )._result == ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "k" ) )._result == ServiceStoreResult::NotFound ); // 정렬 집합 키는 값으로는 없는 것
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "k" ) )._result == ServiceStoreResult::Invalid );
}

SW_TEST_CASE_F( RESPStoreTest, SetCarriesParamsAndMapsReplies )
{
    start();
    _server.pushAll( { "+OK\r\n", "$-1\r\n", "+OK\r\n", "-ERR\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeSet( "k", CacheStoreTestAccess::makeTextValue( "v" ), sw::Duration::fromMilliseconds( 500 ), CacheCondition::IfAbsent ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( takeCommands(), string( "SET g:k v PX 500 NX" ) );
    SW_EXPECT_TRUE( run( CacheRequest::makeSet( "k", CacheStoreTestAccess::makeTextValue( "v" ), sw::Duration::zero(), CacheCondition::IfPresent ) )._result == ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( takeCommands(), string( "SET g:k v XX" ) );
    SW_EXPECT_TRUE( run( CacheRequest::makeSet( "k", CacheStoreTestAccess::makeTextValue( "v" ), sw::Duration::zero() ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( takeCommands(), string( "SET g:k v" ) );
    SW_EXPECT_TRUE( run( CacheRequest::makeSet( "k", CacheStoreTestAccess::makeTextValue( "v" ), sw::Duration::zero() ) )._result == ServiceStoreResult::Invalid );
}

SW_TEST_CASE_F( RESPStoreTest, EraseAndExpire )
{
    start();
    _server.pushAll( { ":1\r\n", ":0\r\n", ":1\r\n", ":1\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeErase( "k" ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( run( CacheRequest::makeErase( "k" ) )._result == ServiceStoreResult::NotFound );
    SW_EXPECT_EQUAL( takeCommands(), string( "DEL g:k | DEL g:k" ) );
    SW_EXPECT_TRUE( run( CacheRequest::makeExpire( "k", sw::Duration::fromMilliseconds( 300 ) ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( run( CacheRequest::makeExpire( "k", sw::Duration::zero() ) )._result == ServiceStoreResult::Ok ); // 시간 0 은 지우기다
    SW_EXPECT_EQUAL( takeCommands(), string( "PEXPIRE g:k 300 | DEL g:k" ) );
}

// 비교 후 쓰기: 값이 맞으면 트랜잭션, 다르면 UNWATCH 와 충돌, 그 사이 바뀌면 EXEC 널로 충돌이다.
SW_TEST_CASE_F( RESPStoreTest, CompareAndSetUsesWatchAndExec )
{
    start();
    _server.pushAll( { "+OK\r\n", "$1\r\na\r\n", "+OK\r\n", "+QUEUED\r\n", "*1\r\n+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndSet( "k", CacheStoreTestAccess::makeTextValue( "a" ), CacheStoreTestAccess::makeTextValue( "b" ), sw::Duration::fromMilliseconds( 200 ) ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | MULTI | SET g:k b PX 200 | EXEC" ) );

    _server.pushAll( { "+OK\r\n", "$1\r\nz\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndSet( "k", CacheStoreTestAccess::makeTextValue( "a" ), CacheStoreTestAccess::makeTextValue( "b" ), sw::Duration::zero() ) )._result == ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | UNWATCH" ) );

    _server.pushAll( { "+OK\r\n", "$1\r\na\r\n", "+OK\r\n", "+QUEUED\r\n", "*-1\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndErase( "k", CacheStoreTestAccess::makeTextValue( "a" ) ) )._result == ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | MULTI | DEL g:k | EXEC" ) );

    _server.pushAll( { "+OK\r\n", "$-1\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndErase( "k", CacheStoreTestAccess::makeTextValue( "a" ) ) )._result == ServiceStoreResult::Conflict ); // 없는 키
}

// 결함: WATCH 가 거절돼도(권한 · 프록시) 비교 후 쓰기를 이어 가, 지켜보지 않은 채 쓴 값을 Ok 로 답했다. EXEC 안의 쓰기 오류도 Ok 였다.
SW_TEST_CASE_F( RESPStoreTest, CompareWithoutWatchDoesNotWrite )
{
    start();
    _server.pushAll( { "-NOPERM no WATCH\r\n", "$1\r\na\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndSet( "k", CacheStoreTestAccess::makeTextValue( "a" ), CacheStoreTestAccess::makeTextValue( "b" ), sw::Duration::zero() ) )._result == ServiceStoreResult::Invalid );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | UNWATCH" ) );

    _server.pushAll( { "+OK\r\n", "$1\r\na\r\n", "+OK\r\n", "+QUEUED\r\n", "*1\r\n-ERR write failed\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndSet( "k", CacheStoreTestAccess::makeTextValue( "a" ), CacheStoreTestAccess::makeTextValue( "b" ), sw::Duration::zero() ) )._result == ServiceStoreResult::Invalid );

    _server.pushAll( { "$1\r\nv\r\n" } ); // 뒤 요청은 막히지 않는다
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "later" ) )._result == ServiceStoreResult::Ok );
}

// 결함: GET 이 오류로 답해도(읽는 중 · 권한) 비교 후 쓰기 · 지우기가 Conflict 로 답해, 부른 쪽이 장애를 남이 값을 바꾼 것으로 알았다. 정렬 집합 키는 메모리 구현처럼 Conflict 다.
SW_TEST_CASE_F( RESPStoreTest, CompareReadErrorIsNotAConflict )
{
    start();
    _server.pushAll( { "+OK\r\n", "-LOADING dataset\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndSet( "k", CacheStoreTestAccess::makeTextValue( "a" ), CacheStoreTestAccess::makeTextValue( "b" ), sw::Duration::zero() ) )._result == ServiceStoreResult::Invalid );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | UNWATCH" ) );

    _server.pushAll( { "+OK\r\n", "-NOPERM no GET\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndErase( "k", CacheStoreTestAccess::makeTextValue( "a" ) ) )._result == ServiceStoreResult::Invalid );

    _server.pushAll( { "+OK\r\n", "-WRONGTYPE x\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeCompareAndErase( "k", CacheStoreTestAccess::makeTextValue( "a" ) ) )._result == ServiceStoreResult::Conflict );
}

// WATCH 사이에는 다른 명령이 끼지 않는다 - 뒤 요청은 GET 답을 본 뒤에 나가고, 답은 맡긴 순서다.
SW_TEST_CASE_F( RESPStoreTest, RequestsWaitBehindACompare )
{
    start();
    const uint64 compareID = _store.submit( CacheRequest::makeCompareAndSet( "k", CacheStoreTestAccess::makeTextValue( "a" ), CacheStoreTestAccess::makeTextValue( "b" ), sw::Duration::zero() ) );
    const uint64 getID     = _store.submit( CacheRequest::makeGet( "later" ) );
    SW_EXPECT_TRUE( poll().empty() );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k" ) );

    // 서버가 앞의 두 답을 이제 준다 - 뒤 명령의 답도 맡겨 둔다.
    _server.pushAll( { "+OK\r\n", "+QUEUED\r\n", "*1\r\n+OK\r\n", "$1\r\nv\r\n" } );
    _server.send( _server._lastHandle, "+OK\r\n$1\r\na\r\n" );
    const vector<CacheReply> listReply = poll();
    SW_EXPECT_EQUAL( takeCommands(), string( "MULTI | SET g:k b | EXEC | GET g:later" ) );
    SW_REQUIRE_EQUAL( listReply.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( listReply[0]._requestID, compareID );
    SW_EXPECT_EQUAL( listReply[1]._requestID, getID );
    SW_EXPECT_TRUE( sw::CacheStoreTestAccess::getBytes( listReply[1] ) == bytes( "v" ) );
}

// 더하기: 만료 없으면 INCRBY 하나, 있으면 새 키에만 만료를 거는 트랜잭션이다.
SW_TEST_CASE_F( RESPStoreTest, IncrementWithAndWithoutExpiry )
{
    start();
    _server.pushAll( { ":5\r\n", "-ERR not int\r\n" } );
    CacheReply reply = run( CacheRequest::makeIncrement( "k", 2, sw::Duration::zero() ) );
    SW_EXPECT_EQUAL( reply._integer, int64{ 5 } );
    SW_EXPECT_EQUAL( takeCommands(), string( "INCRBY g:k 2" ) );
    SW_EXPECT_TRUE( run( CacheRequest::makeIncrement( "k", 2, sw::Duration::zero() ) )._result == ServiceStoreResult::Invalid );
    (void)takeCommands();

    _server.pushAll( { "+OK\r\n", "+QUEUED\r\n", "+QUEUED\r\n", "*2\r\n$-1\r\n:9\r\n" } );
    reply = run( CacheRequest::makeIncrement( "k", 3, sw::Duration::fromMilliseconds( 700 ) ) );
    SW_EXPECT_TRUE( reply._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( reply._integer, int64{ 9 } );
    SW_EXPECT_EQUAL( takeCommands(), string( "MULTI | SET g:k 0 PX 700 NX | INCRBY g:k 3 | EXEC" ) );

    _server.pushAll( { "+OK\r\n", "+QUEUED\r\n", "+QUEUED\r\n", "*2\r\n+OK\r\n-ERR range\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeIncrement( "k", 3, sw::Duration::fromMilliseconds( 700 ) ) )._result == ServiceStoreResult::Invalid );
}

// 0 아래로 내리지 않는 감소: 지켜본 셈에 남은 만큼만 INCRBY 로 빼고, 없는 키 · 0 인 셈은 쓰지 않으며, 그 사이 바뀌면 EXEC 널로 충돌이다.
SW_TEST_CASE_F( RESPStoreTest, DecrementClampedTakesOnlyWhatIsLeft )
{
    start();
    _server.pushAll( { "+OK\r\n", "$1\r\n2\r\n", "+OK\r\n", "+QUEUED\r\n", "*1\r\n:0\r\n" } );
    CacheReply reply = run( CacheRequest::makeDecrementClamped( "k", 5 ) );
    SW_EXPECT_TRUE( reply._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( reply._integer, int64{ 0 } );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | MULTI | INCRBY g:k -2 | EXEC" ) ); // 5 가 아니라 남은 2 만 뺀다

    _server.pushAll( { "+OK\r\n", "$-1\r\n", "+OK\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeDecrementClamped( "k", 5 ) )._result == ServiceStoreResult::NotFound ); // 없는 키는 만들지 않는다
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | UNWATCH" ) );

    _server.pushAll( { "+OK\r\n", "$1\r\n0\r\n", "+OK\r\n" } );
    reply = run( CacheRequest::makeDecrementClamped( "k", 1 ) );
    SW_EXPECT_TRUE( reply._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( reply._integer, int64{ 0 } );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | UNWATCH" ) );

    _server.pushAll( { "+OK\r\n", "$1\r\n4\r\n", "+OK\r\n", "+QUEUED\r\n", "*-1\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeDecrementClamped( "k", 1 ) )._result == ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( takeCommands(), string( "WATCH g:k | GET g:k | MULTI | INCRBY g:k -1 | EXEC" ) );

    _server.pushAll( { "+OK\r\n", "$1\r\nv\r\n", "+OK\r\n", "$1\r\nv\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeDecrementClamped( "k", 1 ) )._result == ServiceStoreResult::Invalid ); // 정수가 아닌 값
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "later" ) )._result == ServiceStoreResult::Ok );                   // 뒤 요청은 막히지 않는다
}

// 점수: 설정 · 더하기(실수 글로 온 점수) · 순위 · 범위 · 지우기.
SW_TEST_CASE_F( RESPStoreTest, ScoreOperations )
{
    start();
    _server.pushAll( { ":1\r\n", "-WRONGTYPE\r\n", "$4\r\n12.0\r\n", "$3\r\n2.5\r\n", ":0\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeScoreSet( "z", "m", 10 ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( run( CacheRequest::makeScoreSet( "z", "m", 10 ) )._result == ServiceStoreResult::Invalid );
    const CacheReply added = run( CacheRequest::makeScoreAdd( "z", "m", 2 ) );
    SW_EXPECT_EQUAL( added._score, int64{ 12 } );
    SW_EXPECT_TRUE( run( CacheRequest::makeScoreAdd( "z", "m", 2 ) )._result == ServiceStoreResult::Invalid ); // 소수 점수
    SW_EXPECT_TRUE( run( CacheRequest::makeScoreRemove( "z", "m" ) )._result == ServiceStoreResult::NotFound );
    SW_EXPECT_EQUAL( takeCommands(), string( "ZADD g:z 10 m | ZADD g:z 10 m | ZINCRBY g:z 2 m | ZINCRBY g:z 2 m | ZREM g:z m" ) );

    _server.pushAll( { ":3\r\n", "$2\r\n20\r\n", "$-1\r\n", "$-1\r\n" } );
    const CacheReply rank = run( CacheRequest::makeScoreRank( "z", "m" ) );
    SW_EXPECT_EQUAL( rank._integer, int64{ 3 } );
    SW_EXPECT_EQUAL( rank._score, int64{ 20 } );
    SW_EXPECT_TRUE( run( CacheRequest::makeScoreRank( "z", "m" ) )._result == ServiceStoreResult::NotFound );
    SW_EXPECT_EQUAL( takeCommands(), string( "ZREVRANK g:z m | ZSCORE g:z m | ZREVRANK g:z m | ZSCORE g:z m" ) );

    _server.pushAll( { "*4\r\n$1\r\na\r\n$1\r\n9\r\n$1\r\nb\r\n$1\r\n8\r\n", "*1\r\n$1\r\na\r\n" } );
    const CacheReply range = run( CacheRequest::makeScoreRange( "z", 2, 2 ) );
    SW_REQUIRE_EQUAL( range._listMember.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( range._listMember[1]._member, string( "b" ) );
    SW_EXPECT_EQUAL( range._listMember[1]._score, int64{ 8 } );
    SW_EXPECT_EQUAL( takeCommands(), string( "ZREVRANGE g:z 2 3 WITHSCORES" ) );
    SW_EXPECT_TRUE( run( CacheRequest::makeScoreRange( "z", 0, 1 ) )._result == ServiceStoreResult::Invalid );
    (void)takeCommands();

    SW_EXPECT_TRUE( run( CacheRequest::makeScoreRange( "z", 0, 0 ) )._result == ServiceStoreResult::Ok ); // 0 개는 묻지 않는다
    SW_EXPECT_EQUAL( takeCommands(), string() );
}

// 결함: 범위 답의 점수 하나가 깨지면 오류인데 앞 원소들을 담은 채 돌려줬다.
SW_TEST_CASE_F( RESPStoreTest, InvalidRangeReturnsNoMembers )
{
    start();
    _server.pushAll( { "*4\r\n$1\r\na\r\n$1\r\n9\r\n$1\r\nb\r\n$3\r\n2.5\r\n" } );
    const CacheReply range = run( CacheRequest::makeScoreRange( "z", 0, 2 ) );
    SW_EXPECT_TRUE( range._result == ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( range._listMember.empty() );
}

SW_TEST_CASE_F( RESPStoreTest, MalformedRequestIsNotSent )
{
    start();
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "Bad Key" ) )._result == ServiceStoreResult::Invalid );
    SW_EXPECT_EQUAL( takeCommands(), string() );
}

// 답 시한을 넘기면 기다리던 요청이 실패하고, 다음 요청은 새 연결로 간다.
SW_TEST_CASE_F( RESPStoreTest, TimeoutFailsWaitingRequestsAndReconnects )
{
    start();
    SW_EXPECT_LOG( "RespConnection.RESPConnectionAborted" );
    (void)_store.submit( CacheRequest::makeGet( "a" ) );
    (void)_store.submit( CacheRequest::makeGet( "b" ) );
    SW_EXPECT_TRUE( poll().empty() );
    _clock.advance( sw::Duration::fromMilliseconds( 2001 ) );
    const vector<CacheReply> listReply = poll();
    SW_REQUIRE_EQUAL( listReply.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( listReply[0]._result == ServiceStoreResult::Unavailable );
    SW_EXPECT_TRUE( listReply[1]._result == ServiceStoreResult::Unavailable );
    SW_EXPECT_EQUAL( _server._openedCount, 1 );

    _clock.advance( sw::Duration::fromMilliseconds( 6000 ) );
    _server.pushAll( { "$1\r\nv\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "c" ) )._result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( _server._openedCount, 2 );
}

// 서버가 연결을 닫으면 기다리던 요청이 실패한다.
SW_TEST_CASE_F( RESPStoreTest, ServerCloseFailsWaitingRequests )
{
    start();
    SW_EXPECT_LOG( "RespConnection.RESPConnectionClosed" );
    (void)_store.submit( CacheRequest::makeGet( "a" ) );
    SW_EXPECT_TRUE( poll().empty() );
    _server._transport->close( _server._lastHandle, StreamCloseMode::Abort );
    const vector<CacheReply> listReply = poll();
    SW_REQUIRE_EQUAL( listReply.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( listReply[0]._result == ServiceStoreResult::Unavailable );
}

// 비밀번호가 있으면 첫 명령이 AUTH 다(사용자 이름은 있을 때만).
SW_TEST_CASE_F( RESPStoreTest, AuthGoesFirst )
{
    RESPCacheStore::Desc config;
    config._endpoint._userName = "user";
    config._password = "pw";
    start( config );
    _server.pushAll( { "+OK\r\n", "$-1\r\n" } );
    SW_EXPECT_TRUE( run( CacheRequest::makeGet( "k" ) )._result == ServiceStoreResult::NotFound );
    SW_EXPECT_EQUAL( takeCommands(), string( "AUTH user pw | GET g:k" ) );
}

// 사용자 이름만 있고 비밀번호가 없으면 AUTH 가 나가지 않아 인증 없이 붙는다 - 저장소가 시작을 거절한다(공장 조립 없이도 막힌다).
SW_TEST_CASE_F( RESPStoreTest, UserNameWithoutPasswordIsRejected )
{
    RESPCacheStore::Desc config;
    config._endpoint._address  = NetAddress::makeLoopback( FakeRESPServer::kPort );
    config._endpoint._userName = "user";
    StreamTransportDesc settings;
    settings._ioThreadCount = 0;
    SW_EXPECT_FALSE( _store.initialize( _network.createTransport(), settings, config, nullptr ).has_value() );
}

// TLS 를 청한 엔드포인트가 TLS 문맥 없이 오면 평문으로 열지 않고 시작을 거절한다.
SW_TEST_CASE_F( RESPStoreTest, TLSEndpointWithoutContextIsRejected )
{
    RESPCacheStore::Desc config;
    config._endpoint._address = NetAddress::makeLoopback( FakeRESPServer::kPort );
    config._endpoint._bTLS    = SW_TRUE;
    StreamTransportDesc settings;
    settings._ioThreadCount = 0;
    SW_EXPECT_FALSE( _store.initialize( _network.createTransport(), settings, config, nullptr ).has_value() );
}

// 결함: AUTH 가 거절된 연결이 물러섬(최대 5 초)마다 끝없이 다시 접속해 같은 비밀로 거절당하고 오류 로그를 쌓았다. 거절된 연결은 다시 잇지 않는다.
SW_TEST_CASE_F( RESPStoreTest, RejectedAuthNeverReconnects )
{
    RESPCacheStore::Desc config;
    config._password = "wrong";
    config._endpoint._timeout  = Duration::fromMilliseconds( 1 );
    start( config );
    SW_EXPECT_LOG( "RespConnection.RESPAUTHRejected" );
    SW_EXPECT_LOG( "RespConnection.RESPConnectionAborted" );
    for ( int32 index = 0; index < 64; ++index )
    {
        _server._listReply.emplace_back( "-WRONGPASS\r\n" );
    }
    poll(); // 명령 연결도 시작 때 열려 있다 - 거절된다
    const int32 openedAfterCommand = _server._openedCount;

    _store.subscribe( "chan" );
    for ( int32 round = 0; round < 8; ++round )
    {
        (void)collectMessages();
    }
    SW_EXPECT_TRUE( _server._openedCount - openedAfterCommand <= 1 ); // 구독 연결이 처음 한 번 붙고 거절된다

    const int32 opened = _server._openedCount;
    for ( int32 round = 0; round < 4; ++round )
    {
        _clock.advance( sw::Duration::fromMilliseconds( 6000 ) ); // 물러섬 상한(5 초)을 넘겨도
        (void)_store.submit( CacheRequest::makeGet( "k" ) );
        (void)poll();
        (void)collectMessages();
    }
    SW_EXPECT_EQUAL( opened, _server._openedCount );
}

// 결함: 온전한 답이 아닌 바이트(잘린 답 · TLS 핸드셰이크)도 물러섬을 풀어, 답하다 마는 서버를 물러서지 않고 두드렸다. 보내기가 져서 끊긴 연결은 물러섬이 아예 없었다.
SW_TEST_CASE_F( RESPStoreTest, PartialAnswersDoNotResetTheBackoff )
{
    start();
    SW_EXPECT_LOG( "RespConnection.RESPConnectionClosed" );
    for ( int32 round = 0; round < 16; ++round )
    {
        (void)_store.submit( CacheRequest::makeGet( "k" ) );
        (void)poll();
        _server.send( _server._lastHandle, "+" );
        (void)poll();
        _server._transport->close( _server._lastHandle, StreamCloseMode::Abort );
        (void)poll();
        _clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    }
    SW_EXPECT_TRUE( _server._openedCount <= 8 ); // 100 ms 마다 시도해도 두 배씩 늘어난 물러섬이 1.6 초 동안 여섯 번쯤만 받는다
}

// 결함: 오류 답(-ERR max number of clients · -DENIED)도 물러섬을 풀어, 거절하고 끊는 서버를 물러서지 않고 두드렸다.
SW_TEST_CASE_F( RESPStoreTest, ErrorRepliesDoNotResetTheBackoff )
{
    start();
    SW_EXPECT_LOG( "RespConnection.RESPConnectionClosed" );
    for ( int32 round = 0; round < 16; ++round )
    {
        (void)_store.submit( CacheRequest::makeGet( "k" ) );
        (void)poll();
        _server.send( _server._lastHandle, "-ERR max number of clients reached\r\n" );
        (void)poll();
        _server._transport->close( _server._lastHandle, StreamCloseMode::Abort );
        (void)poll();
        _clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    }
    SW_EXPECT_TRUE( _server._openedCount <= 8 ); // 100 ms 마다 시도해도 두 배씩 늘어난 물러섬이 1.6 초 동안 여섯 번쯤만 받는다
}

// 구독: 접두어를 붙여 구독하고, 받은 메시지는 접두어를 떼어 준다. 다른 접두어의 메시지는 버린다.
SW_TEST_CASE_F( RESPStoreTest, SubscribeDeliversMessagesWithoutPrefix )
{
    start();
    _store.subscribe( "chan" );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string( "SUBSCRIBE g:chan" ) );
    const StreamConnectionHandle subscribed = _server._lastHandle;

    _server.send( subscribed, "*3\r\n$9\r\nsubscribe\r\n$6\r\ng:chan\r\n:1\r\n" );
    _server.send( subscribed, "*3\r\n$7\r\nmessage\r\n$6\r\ng:chan\r\n$2\r\nhi\r\n" );
    _server.send( subscribed, "*3\r\n$7\r\nmessage\r\n$6\r\nx:chan\r\n$2\r\nno\r\n" );
    const vector<CacheMessage> listMessage = collectMessages();
    SW_REQUIRE_EQUAL( listMessage.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listMessage[0]._channel, string( "chan" ) );
    SW_EXPECT_TRUE( sw::CacheStoreTestAccess::getBytes( listMessage[0] ) == bytes( "hi" ) );

    _store.subscribe( "chan" ); // 이미 구독한 채널은 다시 보내지 않는다
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string() );

    _store.unsubscribe( "chan" );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string( "UNSUBSCRIBE g:chan" ) );
    _store.subscribe( "Bad Channel" );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string() );
}

// 결함: 구독 · 해지가 서버의 확인을 `_timeout` 까지 기다려, 서비스 틱이 부르는 채팅 채널 입장 · 퇴장이 틱을 세웠다. 답하지 않는 서버 앞에서도 바로 돌아온다.
SW_TEST_CASE_F( RESPStoreTest, SubscribeDoesNotWaitForConfirmation )
{
    RESPCacheStore::Desc config;
    config._endpoint._timeout = Duration::fromSeconds( 10 ); // 기다렸다면 이 시한까지 선다
    start( config );
    const Deadline budget = Deadline::after( ClockReference::realTime(), Duration::fromSeconds( 5 ) );
    _store.subscribe( "chan" );
    _store.unsubscribe( "chan" );
    SW_EXPECT_FALSE( budget.isExpired() );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string( "SUBSCRIBE g:chan | UNSUBSCRIBE g:chan" ) );
}

// 구독 연결이 끊기면 물러섬 뒤 채널을 모두 다시 구독한다.
SW_TEST_CASE_F( RESPStoreTest, ReconnectResubscribes )
{
    RESPCacheStore::Desc config;
    config._endpoint._timeout = Duration::fromMilliseconds( 200 ); // 첫 물러섬의 위 끝(100 ms)보다 길다 — 물러섬의 지터가 0 이어서 곧바로 다시 접속해도 확인 시한에 걸리지 않는다
    start( config );
    SW_EXPECT_LOG( "RespConnection.RESPConnectionClosed" );
    _store.subscribe( "b" );
    _store.subscribe( "a" );
    (void)collectMessages();
    (void)takeCommands();

    _server._transport->close( _server._lastHandle, StreamCloseMode::Abort );
    (void)collectMessages();
    _clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string( "SUBSCRIBE g:a | SUBSCRIBE g:b" ) );
}

// 결함: 구독 연결이 확인을 기다리는 수를 들지 않아 저장소가 따로 셌다. I/O 스레드가 잠금 밖의 수를 맞췄고, 끊긴 연결의 늦은 확인이 새 구독의 확인으로 세어졌다.
SW_TEST_CASE( RESPConnectionTest, SubscribeConnectionHoldsItsUnconfirmedCommands )
{
    SW_EXPECT_LOG( "RespConnection.RESPConnectionClosed" );
    LoopbackStreamNetwork network;
    FakeRESPServer        server;
    server.start( network );
    ManualClock         clock{ MonotonicMilliseconds{ 1000 } };
    SubscribePeer       peer{ clock };
    StreamTransportDesc settings;
    settings._ioThreadCount = 0;
    peer._transport         = network.createTransport();
    SW_REQUIRE_TRUE( peer._transport->initialize( &peer, settings ) );
    const auto poll = [&peer, &server]()
    {
        for ( int32 round = 0; round < 4; ++round )
        {
            (void)peer._transport->pollIO( 0 );
            (void)server._transport->pollIO( 0 );
        }
    };

    SW_REQUIRE_TRUE( peer._connection.beginConnect( *peer._transport, NetAddress::makeLoopback( FakeRESPServer::kPort ), nullptr, nullptr, Duration::fromMilliseconds( 5000 ) ) );
    SW_EXPECT_TRUE( peer._connection.sendCommand( *peer._transport, RESPCommand{ "SUBSCRIBE" }.addText( "a" ), RESPConnection::CommandTag{} ) );
    SW_EXPECT_TRUE( peer._connection.sendCommand( *peer._transport, RESPCommand{ "SUBSCRIBE" }.addText( "b" ), RESPConnection::CommandTag{} ) );
    poll();
    SW_EXPECT_EQUAL( 2, peer._connection.getAwaitingCount() );

    server.send( server._lastHandle, "*3\r\n$9\r\nsubscribe\r\n$1\r\na\r\n:1\r\n*3\r\n$7\r\nmessage\r\n$1\r\na\r\n$2\r\nhi\r\n" );
    poll();
    SW_EXPECT_EQUAL( 1, peer._connection.getAwaitingCount() ); // 메시지는 확인이 아니다
    vector<RESPValue> listValue;
    peer._connection.takePushValues( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() ); // 확인은 넘기지 않는다
    SW_EXPECT_TRUE( listValue[0]._listElement[0].isText( "message" ) );

    server._transport->close( server._lastHandle, StreamCloseMode::Abort );
    poll();
    SW_EXPECT_EQUAL( 0, peer._connection.getAwaitingCount() ); // 끊긴 연결의 확인은 기다리지 않고, 다음 연결로 넘어가지도 않는다
    vector<RESPConnection::ReplyRecord> listRecord;
    peer._connection.takeReplyRecords( listRecord );
    SW_EXPECT_TRUE( listRecord.empty() );
    peer._transport->shutdown();
    server._transport->shutdown();
}

// 결함: 구독 확인에 시한이 없어, 답하지 않는 서버(핸드셰이크 · 프록시에서 멎음)에 붙은 구독 연결이 그대로 남아 메시지를 영영 잃었다.
SW_TEST_CASE_F( RESPStoreTest, UnconfirmedSubscriptionReconnects )
{
    RESPCacheStore::Desc config;
    config._endpoint._timeout = Duration::fromMilliseconds( 200 ); // 첫 물러섬의 위 끝(100 ms)보다 길다 — 물러섬의 지터가 0 이어서 곧바로 다시 접속해도 확인 시한에 걸리지 않는다
    start( config );
    SW_EXPECT_LOG( "RespConnection.RESPConnectionAborted" );
    _store.subscribe( "a" );
    (void)collectMessages();
    const int32 opened = _server._openedCount;
    SW_EXPECT_EQUAL( takeCommands(), string( "SUBSCRIBE g:a" ) );

    _clock.advance( sw::Duration::fromMilliseconds( 201 ) ); // 확인 시한을 넘긴다
    (void)collectMessages();
    _clock.advance( sw::Duration::fromMilliseconds( 100 ) ); // 물러섬이 지난다
    (void)collectMessages();
    SW_EXPECT_EQUAL( _server._openedCount, opened + 1 );
    SW_EXPECT_EQUAL( takeCommands(), string( "SUBSCRIBE g:a" ) );
}

// 결함: 말이 없는 구독 연결을 묻지 않아, 반쯤 끊긴 연결을 알아채지 못했다.
SW_TEST_CASE_F( RESPStoreTest, SilentSubscriptionIsPingedAndReplaced )
{
    RESPCacheStore::Desc config;
    config._endpoint._timeout = Duration::fromMilliseconds( 200 ); // 첫 물러섬의 위 끝(100 ms)보다 길다 — 물러섬의 지터가 0 이어서 곧바로 다시 접속해도 확인 시한에 걸리지 않는다
    start( config );
    SW_EXPECT_LOG( "RespConnection.RESPConnectionAborted" );
    _store.subscribe( "a" );
    (void)collectMessages();
    const StreamConnectionHandle subscribed = _server._lastHandle;
    _server.send( subscribed, "*3\r\n$9\r\nsubscribe\r\n$3\r\ng:a\r\n:1\r\n" );
    (void)collectMessages();
    (void)takeCommands();

    _server.pushAll( { "*2\r\n$4\r\npong\r\n$0\r\n\r\n" } );
    _clock.advance( sw::Duration::fromMilliseconds( 15000 ) );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string( "PING" ) ); // 한 번 묻고, 답이 왔으니 그대로 쓴다
    const int32 opened = _server._openedCount;

    _clock.advance( sw::Duration::fromMilliseconds( 15000 ) );
    (void)collectMessages();
    SW_EXPECT_EQUAL( takeCommands(), string( "PING" ) ); // 이번에는 답이 없다
    _clock.advance( sw::Duration::fromMilliseconds( 201 ) );
    (void)collectMessages();
    _clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    (void)collectMessages();
    SW_EXPECT_EQUAL( _server._openedCount, opened + 1 );
    SW_EXPECT_EQUAL( takeCommands(), string( "SUBSCRIBE g:a" ) );
}

// 끝내면 기다리던 요청은 실패로 끝나고, 뒤 요청은 바로 실패다. 두 번 끝내도 된다.
SW_TEST_CASE_F( RESPStoreTest, ShutdownFailsEverything )
{
    start();
    (void)_store.submit( CacheRequest::makeGet( "a" ) );
    SW_EXPECT_TRUE( poll().empty() );
    _store.shutdown();
    _store.shutdown();

    (void)_store.submit( CacheRequest::makeGet( "b" ) );
    vector<CacheReply> listReply;
    SW_EXPECT_EQUAL( _store.pollReplies( listReply ), 2 );
    SW_EXPECT_TRUE( listReply[0]._result == ServiceStoreResult::Unavailable );
    SW_EXPECT_TRUE( listReply[1]._result == ServiceStoreResult::Unavailable );
    _store.subscribe( "chan" );
    _store.unsubscribe( "chan" );
}

// 시작 조건: 전송과 주소가 있어야 한다. 시작 전 요청은 실패로 돌아온다.
SW_TEST_CASE_F( RESPStoreTest, InitializeNeedsTransportAndAddress )
{
    (void)_store.submit( CacheRequest::makeGet( "a" ) );
    vector<CacheReply> listReply;
    SW_EXPECT_EQUAL( _store.pollReplies( listReply ), 1 );
    SW_EXPECT_TRUE( listReply[0]._result == ServiceStoreResult::Unavailable );

    string        error;
    RESPCacheStore::Desc config;
    config._endpoint._address = NetAddress::makeLoopback( FakeRESPServer::kPort );
    StreamTransportDesc settings;
    settings._ioThreadCount = 0;
    error                   = test::TestRunner::describeError( _store.initialize( nullptr, settings, config, nullptr ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_FALSE( error.empty() );
    error.clear();
    error = test::TestRunner::describeError( _store.initialize( _network.createTransport(), settings, RESPCacheStore::Desc{}, nullptr ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_FALSE( error.empty() );
}

SW_TEST_FILE_END()
