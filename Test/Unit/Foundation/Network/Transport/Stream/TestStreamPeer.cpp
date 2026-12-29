/**
 * @file TestStreamPeer.cpp
 * @brief 스트림 피어(`StreamPeer`) — TLS 세션이 내놓은 레코드를 전송이 받지 못하면 읽기가 실패로 끝나 주인이 연결을 닫는다.
 */
#include "pch.h"

#include "Core/Container/SecretBuffer.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Network/Transport/Stream/StreamPeer.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"

SW_TEST_FILE_BEGIN( TestStreamPeer )

using namespace sw;

namespace
{
    /** @brief 사건을 버리는 처리기입니다. */
    class IgnoringStreamHandler final : public IStreamHandler
    {
    public:
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)handle;
            (void)remote;
            (void)origin;
        }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            (void)handle;
            (void)pData;
            (void)size;
        }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            (void)reason;
        }
    };

    /** @brief 열린 TLS 세션 흉내입니다. 받은 암호문마다 보낼 레코드 한 바이트(핸드셰이크 답 · 세션 표 자리)를 내놓는다. */
    class RecordEmittingTLSSession final : public ITLSSession
    {
    public:
        TLSSessionState getState() const override { return TLSSessionState::Established; }
        bool            feedCiphertext( const uint8* pData, int32 size ) override
        {
            (void)pData;
            _pendingRecordCount += size > 0 ? 1 : 0;
            return true;
        }
        bool readPlaintext( SecretBuffer& outBytes ) override
        {
            (void)outBytes;
            return true;
        }
        bool writePlaintext( const uint8* pData, int32 size ) override
        {
            (void)pData;
            (void)size;
            return true;
        }
        void takeCiphertext( vector<uint8>& outBytes ) override
        {
            for ( ; _pendingRecordCount > 0; --_pendingRecordCount )
            {
                outBytes.push_back( 0x17 );
            }
        }
        void        close() override {}
        const utf8* getFailureText() const override { return "record emitting session"; }
        string      getNegotiatedProtocol() const override { return string(); }

    private:
        int32 _pendingRecordCount{ 0 };
    };
} // namespace

/**
 * @brief [StreamPeerTest] 세션이 내놓은 레코드를 전송이 받지 못하면(닫힌 연결) `readReceived` 가 `SendClosed` 다 — 주인은 연결을 닫는다
 * @details 고치기 전에는 보내기 결과를 버려 읽기가 성공이었다. 보내지 못한 TLS 레코드는 잃은 채 연결이 이어져 핸드셰이크 · 세션 흐름이 어긋났다.
 */
SW_TEST_CASE( StreamPeerTest, ReadFailsWhenTheSessionRecordCannotBeSent )
{
    LoopbackStreamNetwork        network;
    unique_ptr<IStreamTransport> transport = network.createTransport();
    IgnoringStreamHandler        handler;
    StreamTransportDesc          settings;
    settings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( transport->initialize( &handler, settings ) );
    StreamPeer   peer( StreamConnectionHandle::make( 1, 1 ), make_unique<RecordEmittingTLSSession>() ); // 열린 적 없는 연결 — 보내기는 Closed 다
    const uint8  arrCipher[1] = { 0x16 };
    SecretBuffer plainBytes;
    SW_EXPECT_TRUE( peer.readReceived( *transport, arrCipher, 1, plainBytes ) == StreamPeerReadResult::SendClosed );
    transport->shutdown();
}

SW_TEST_FILE_END()
