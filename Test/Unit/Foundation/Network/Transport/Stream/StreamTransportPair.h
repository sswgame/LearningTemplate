/**
 * @file StreamTransportPair.h
 * @brief 스트림 전송 테스트가 함께 쓰는 사건 기록기와 서버 · 클라이언트 전송 한 쌍입니다(Tests 폴더라 배포에 없다).
 * @details I/O 스레드 없이 `pollIO` 로 도는 전송을 테스트 스레드가 번갈아 돌린다. 장식자(PROXY · WebSocket)를 거는 리그는 이 쌍을 이어받아 `start` 만 더한다.
 */
#pragma once
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"

namespace sw::test
{
    /** @brief 받은 사건을 모으는 처리기입니다. I/O 스레드가 부를 수 있어 잠근다. */
    class StreamTestRecorder final : public IStreamHandler
    {
    public:
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            scoped_lock<mutex> lock{ _mutex };
            (void)origin;
            _listOpened.push_back( handle );
            _listRemote.push_back( remote );
        }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            scoped_lock<mutex> lock{ _mutex };
            (void)handle;
            _receivedBytes.insert( _receivedBytes.end(), pData, pData + size );
        }
        void onStreamWritable( StreamConnectionHandle handle ) override
        {
            scoped_lock<mutex> lock{ _mutex };
            (void)handle;
            ++_writableCount;
        }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            scoped_lock<mutex> lock{ _mutex };
            (void)handle;
            _listClosedReason.push_back( reason );
        }

        int32 getOpenedCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return static_cast<int32>( _listOpened.size() );
        }
        StreamConnectionHandle getOpened( int32 index ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _listOpened[static_cast<size_t>( index )];
        }
        vector<NetAddress> copyRemoteList() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _listRemote;
        }
        int32 getReceivedCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return static_cast<int32>( _receivedBytes.size() );
        }
        vector<uint8> copyReceived() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _receivedBytes;
        }
        int32 getClosedCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return static_cast<int32>( _listClosedReason.size() );
        }
        StreamCloseReason getClosedReason( int32 index ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _listClosedReason[static_cast<size_t>( index )];
        }
        int32 getWritableCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _writableCount;
        }

    private:
        mutable mutex                  _mutex;
        vector<StreamConnectionHandle> _listOpened;
        vector<NetAddress>             _listRemote;
        vector<StreamCloseReason>      _listClosedReason;
        vector<uint8>                  _receivedBytes;
        int32                          _writableCount{ 0 };
    };

    /** @brief 서버 · 클라이언트 전송 한 쌍과 "조건이 설 때까지 돌리기" 입니다. */
    struct StreamTransportPair
    {
        StreamTestRecorder                _serverRecorder{}; ///< 전송보다 먼저 선언 — 전송이 먼저 죽으며 닫힘을 알린다
        StreamTestRecorder                _clientRecorder{};
        unique_ptr<LoopbackStreamNetwork> _network{};
        unique_ptr<IStreamTransport>      _server{};
        unique_ptr<IStreamTransport>      _client{};

        /** @brief @p predicate 가 설 때까지(최대 @p timeoutMilli) 두 전송을 돕니다. 시한은 멈춘 실행을 잡는 그물이고, 판정은 조건이다. */
        template <typename TPredicate>
        bool runUntil( TPredicate&& predicate, int64 timeoutMilli = 10000 )
        {
            return TestRunner::waitUntil( [this, &predicate]()
            {
                if ( predicate() )
                    return true;
                (void)_server->pollIO( 0 );
                (void)_client->pollIO( 0 );
                return predicate();
            }, Duration::fromMilliseconds( timeoutMilli ) );
        }

        void shutdown() const
        {
            _client->shutdown();
            _server->shutdown();
        }
    };

    /**
     * @brief 가짜 서버(RESP · HTTP · Postgres)가 듣기 시작하는 두 길입니다. 실패하면 그 테스트를 멈춘다.
     * @details `SW_REQUIRE_*` 가 `return;` 으로 멈추므로 결과는 반환값이 아니라 @p outTransport 로 준다. 실패해도 만든 전송은 거기 남아 주인이 `shutdown` 한다.
     */
    struct StreamTransportTestUtil
    {
        /** @brief 루프백 망에 I/O 스레드 없는 전송을 열어 @p port 에서 듣습니다. 부르는 쪽이 `pollIO` 로 돌린다. */
        static void listenLoopback( LoopbackStreamNetwork& network, IStreamHandler& handler, uint16 port, unique_ptr<IStreamTransport>& outTransport )
        {
            outTransport = network.createTransport();
            StreamTransportDesc settings;
            settings._ioThreadCount = 0;
            SW_REQUIRE_TRUE( outTransport->initialize( &handler, settings ) );
            SW_REQUIRE_TRUE( outTransport->listen( NetAddress::makeLoopback( port ) ) );
        }

        /** @brief 이 플랫폼의 실제 전송을 전용 I/O 스레드로 열어 아무 루프백 포트에서 듣습니다(라이브러리가 답을 막고 기다리는 끝점 테스트). */
        static void listenPlatform( IStreamHandler& handler, unique_ptr<IStreamTransport>& outTransport )
        {
            outTransport = StreamTransportFactory::createPlatformTransport();
            SW_REQUIRE_TRUE( outTransport != nullptr );
            SW_REQUIRE_TRUE( outTransport->initialize( &handler, StreamTransportDesc{} ) );
            SW_REQUIRE_TRUE( outTransport->listen( NetAddress::makeLoopback( 0 ) ) );
        }
    };
} // namespace sw::test
