#include "pch.h"

#include "Foundation/Network/Transport/StreamPeer.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"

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
            if ( tlsSession == nullptr )
                return nullptr;
        }
        return make_unique<StreamPeer>( handle, std::move( tlsSession ) );
    }

    bool StreamPeer::writePlain( IStreamTransport& transport, const uint8* pData, size_t size )
    {
        if ( _tlsSession == nullptr )
        {
            const StreamSendResult result = transport.send( _handle, pData, static_cast<int32>( size ) );
            return result == StreamSendResult::Queued || result == StreamSendResult::QueuedAboveHighWatermark;
        }
        if ( _tlsSession->writePlaintext( pData, static_cast<int32>( size ) ) == false )
            return false;
        return flushCiphertext( transport );
    }

    bool StreamPeer::readReceived( IStreamTransport& transport, const uint8* pData, int32 size, SecretBuffer& outPlainBytes )
    {
        if ( _tlsSession == nullptr )
        {
            outPlainBytes.append( pData, static_cast<size_t>( size ) );
            return true;
        }
        // 세션이 내놓은 레코드(핸드셰이크 답 · 세션 표 · 모아 둔 평문)를 보내지 못하면 TLS 흐름이 끊긴다 — 버리지 않고 실패로 돌려 주인이 닫게 한다.
        const bool bFed         = _tlsSession->feedCiphertext( pData, size );
        const bool bFlushedFeed = flushCiphertext( transport ); // 핸드셰이크 답 · 세션 표
        const bool bRead        = bFed && _tlsSession->getState() != TLSSessionState::Failed && _tlsSession->readPlaintext( outPlainBytes );
        const bool bFlushedRead = flushCiphertext( transport ); // 핸드셰이크가 끝나며 내보낸 모아 둔 평문
        return bRead && bFlushedFeed && bFlushedRead;
    }

    bool StreamPeer::flushHandshake( IStreamTransport& transport )
    {
        return _tlsSession == nullptr || flushCiphertext( transport );
    }

    const utf8* StreamPeer::getFailureText() const
    {
        return _tlsSession != nullptr ? _tlsSession->getFailureText() : "stream failure";
    }

    bool StreamPeer::isEstablished() const
    {
        return _tlsSession == nullptr || _tlsSession->getState() == TLSSessionState::Established;
    }

    string StreamPeer::getNegotiatedProtocol() const
    {
        return _tlsSession != nullptr ? _tlsSession->getNegotiatedProtocol() : string();
    }

    bool StreamPeer::flushCiphertext( IStreamTransport& transport )
    {
        _cipherBytes.clear();
        _tlsSession->takeCiphertext( _cipherBytes );
        if ( _cipherBytes.empty() )
            return true;
        const StreamSendResult result = transport.send( _handle, _cipherBytes.data(), static_cast<int32>( _cipherBytes.size() ) );
        return result == StreamSendResult::Queued || result == StreamSendResult::QueuedAboveHighWatermark;
    }
} // namespace sw
