#include "pch.h"

#include "Foundation/Network/Transport/Stream/StreamPeer.h"

#include "Core/Container/SecretBuffer.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

namespace sw
{
    StreamPeer::StreamPeer( StreamConnectionHandle handle, unique_ptr<ITLSSession> tlsSession )
        : _cipherBytes{}
        , _tlsSession{ std::move( tlsSession ) }
        , _handle{ handle }
    {
    }

    StreamPeer::~StreamPeer() = default;

    unique_ptr<StreamPeer> StreamPeer::open( StreamConnectionHandle handle, ITLSContext* pTLSContext )
    {
        if ( handle.isValid() == false )
            return nullptr;
        unique_ptr<ITLSSession> tlsSession;
        if ( pTLSContext != nullptr )
        {
            tlsSession = pTLSContext->createSession();
            // 만들다 실패한 세션은 보낼 레코드가 없어 핸드셰이크 보내기가 성공으로 보인다 — 열어 주면 주인이 시한까지 기다린다.
            if ( tlsSession == nullptr || tlsSession->getState() == TLSSessionState::Failed )
                return nullptr;
        }
        return make_unique<StreamPeer>( handle, std::move( tlsSession ) );
    }

    StreamSendResult StreamPeer::writePlain( IStreamTransport& transport, const uint8* pData, size_t size )
    {
        if ( _tlsSession == nullptr )
            return transport.send( _handle, pData, static_cast<int32>( size ) );
        if ( _tlsSession->writePlaintext( pData, static_cast<int32>( size ) ) == false )
            return StreamSendResult::Closed;
        return flushCiphertext( transport );
    }

    StreamPeerReadResult StreamPeer::readReceived( IStreamTransport& transport, const uint8* pData, int32 size, SecretBuffer& outPlainBytes )
    {
        if ( _tlsSession == nullptr )
        {
            outPlainBytes.append( pData, static_cast<size_t>( size ) );
            return StreamPeerReadResult::Read;
        }
        // 세션이 내놓은 레코드(핸드셰이크 답 · 세션 표 · 모아 둔 평문)를 보내지 못하면 TLS 흐름이 끊긴다 — 버리지 않고 결과로 돌려 주인이 닫게 한다.
        const bool             bFed          = _tlsSession->feedCiphertext( pData, size );
        const StreamSendResult feedFlush     = flushCiphertext( transport ); // 핸드셰이크 답 · 핸드셰이크가 끝나며 내보낸 모아 둔 평문 · 실패 경고
        const bool             bRead         = bFed && _tlsSession->getState() != TLSSessionState::Failed && _tlsSession->readPlaintext( outPlainBytes );
        const StreamSendResult readFlush     = flushCiphertext( transport ); // 읽기가 내놓은 레코드(키 갱신 답)
        const bool             bSendRejected = IStreamTransport::isQueued( feedFlush ) == false || IStreamTransport::isQueued( readFlush ) == false;
        if ( bRead == false )
            return StreamPeerReadResult::SecurityFailed;
        if ( bSendRejected == false )
            return StreamPeerReadResult::Read;
        const bool bQueueFull = feedFlush == StreamSendResult::QueueFull || readFlush == StreamSendResult::QueueFull;
        return bQueueFull ? StreamPeerReadResult::SendQueueFull : StreamPeerReadResult::SendClosed;
    }

    StreamSendResult StreamPeer::flushHandshake( IStreamTransport& transport )
    {
        return _tlsSession != nullptr ? flushCiphertext( transport ) : StreamSendResult::Queued;
    }

    StreamSendResult StreamPeer::sendCloseNotify( IStreamTransport& transport )
    {
        if ( _tlsSession == nullptr || _tlsSession->getState() != TLSSessionState::Established )
            return StreamSendResult::Queued;
        _tlsSession->close();
        return flushCiphertext( transport );
    }

    const utf8* StreamPeer::getFailureText() const
    {
        return getState() == TLSSessionState::Failed ? _tlsSession->getFailureText() : "the transport did not take the TLS records";
    }

    TLSSessionState StreamPeer::getState() const
    {
        return _tlsSession != nullptr ? _tlsSession->getState() : TLSSessionState::Established;
    }

    bool StreamPeer::isEstablished() const
    {
        return getState() == TLSSessionState::Established;
    }

    string StreamPeer::getNegotiatedProtocol() const
    {
        return _tlsSession != nullptr ? _tlsSession->getNegotiatedProtocol() : string();
    }

    StreamSendResult StreamPeer::flushCiphertext( IStreamTransport& transport )
    {
        _cipherBytes.clear();
        _tlsSession->takeCiphertext( _cipherBytes );
        if ( _cipherBytes.empty() )
            return StreamSendResult::Queued;
        const StreamSendResult result = transport.send( _handle, _cipherBytes.data(), static_cast<int32>( _cipherBytes.size() ) );
        StreamLimit::releaseScratch( _cipherBytes ); // 전송이 바이트를 옮겼다 — 큰 몸 한 번의 블록을 연결이 쥐고 있지 않게
        return result;
    }
} // namespace sw
