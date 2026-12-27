#include "pch.h"

#include "Foundation/Network/Message/NetRequestClient.h"

#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Message/NetRequestWire.h"
#include "Foundation/Network/Message/StreamMessageEndpoint.h"

namespace sw
{
    NetRequestClient::NetRequestClient()
        : NetRequestClient{ ClockReference::realTime() }
    {
    }

    NetRequestClient::NetRequestClient( ClockReference clock )
        : _clock{ clock }
        , _mutex{}
        , _pendingMap{}
        , _writer{ BitWriter::makeSecret() }
        , _pEndpoint{ nullptr }
        , _requestIDAllocator{}
        , _maxPendingRequests{ 1024 }
    {
    }

    void NetRequestClient::initialize( StreamMessageEndpoint* pEndpoint, int32 maxPendingRequests )
    {
        // 시작 전 설정도 잠금 아래에 둔다 — 그래야 이 칸들이 `_mutex` 아래라는 선언(SW_GUARDED_BY)이 예외 없이 맞다.
        ScopedLock<mutex> lock{ _mutex };
        _pEndpoint          = pEndpoint;
        _maxPendingRequests = maxPendingRequests;
    }

    void NetRequestClient::shutdown()
    {
        unordered_map<uint64, Pending> pendingMap;
        {
            ScopedLock<mutex> lock{ _mutex };
            pendingMap = std::move( _pendingMap );
            _pendingMap.clear();
            _pEndpoint = nullptr; // 끈 뒤의 `sendRequest` 는 끝점이 없는 것으로 답한다 — 주인이 곧 지울 끝점을 가리킨 채 남지 않는다
        }
        for ( auto& [requestID, pending] : pendingMap )
        {
            complete( requestID, pending, NetRequestStatus::Cancelled, nullptr, 0 );
        }
    }

    void NetRequestClient::complete( uint64 requestID, const Pending& pending, NetRequestStatus status, const uint8* pBody, int32 bodySize )
    {
        if ( pending._onResponse.isBound() == false )
            return;
        NetResponse response;
        response._pBody     = pBody;
        response._bodySize  = bodySize;
        response._requestID = requestID;
        response._method    = pending._method;
        response._status    = status;
        pending._onResponse( response );
    }

    uint64 NetRequestClient::sendRequest( StreamConnectionHandle handle, uint16 method, const uint8* pBody, int32 bodySize, const NetRequestParams& params,
                                          Delegate<void( const NetResponse& )> onResponse )
    {
        Pending pending;
        pending._onResponse        = std::move( onResponse );
        pending._handle            = handle;
        pending._method            = method;
        pending._deadline          = _clock.now() + params._timeout;
        NetRequestStatus failure   = NetRequestStatus::Ok;
        uint64           requestID = 0;
        Pending          failed; // 보내지 못한 요청만 여기로 옮긴다. `pending` 은 표나 이곳 중 한 곳으로만 옮기고 다시 읽지 않는다
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            if ( _pEndpoint == nullptr || static_cast<int32>( _pendingMap.size() ) >= _maxPendingRequests )
            {
                failure = NetRequestStatus::Overloaded;
                failed  = std::move( pending );
            }
            else
            {
                requestID = _requestIDAllocator.allocate();
                _writer.clear();
                _writer.writeVarUint( requestID );
                _writer.writeBits( method, NetRequestWire::kMethodBits );
                _writer.writeVarUint( static_cast<uint64>( params._timeout.toMilliseconds() ) );
                _writer.writeBool( params._idempotencyKey.isValid() );
                if ( params._idempotencyKey.isValid() )
                    NetRequestWire::writeID128( _writer, params._idempotencyKey );
                const LogTraceID traceID = params._traceID.isValid() ? params._traceID : LogContext::getCurrent()._traceID;
                _writer.writeBool( traceID.isValid() );
                if ( traceID.isValid() )
                    NetRequestWire::writeID128( _writer, traceID );
                _writer.alignToByte();
                if ( bodySize > 0 )
                    _writer.writeBytes( pBody, bodySize );
                // 줄에 먼저 넣는다 — 같은 연결의 응답이 다른 스레드의 poll 로 보내기보다 먼저 올 수 있다.
                _pendingMap.emplace( requestID, std::move( pending ) );
                const StreamSendResult result  = _pEndpoint->sendFrame( handle, StreamFrameKind::Request, _writer.getBytes().data(), _writer.getByteCount() );
                const bool             bTooBig = result == StreamSendResult::TooLarge;
                const bool             bLost   = result == StreamSendResult::Closed || result == StreamSendResult::QueueFull;
                if ( bTooBig || bLost )
                {
                    failed = std::move( _pendingMap[requestID] );
                    _pendingMap.erase( requestID );
                    failure = bTooBig ? NetRequestStatus::TooLarge : NetRequestStatus::ConnectionLost; // 큰 요청은 연결을 잃은 것이 아니다 — 재접속 · 재시도로 낫지 않는다
                }
            }
        }
        if ( failure != NetRequestStatus::Ok )
        {
            complete( requestID, failed, failure, nullptr, 0 );
            return 0;
        }
        return requestID;
    }

    bool NetRequestClient::cancel( uint64 requestID )
    {
        Pending pending;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            const auto              found = _pendingMap.find( requestID );
            if ( found == _pendingMap.end() )
                return false;
            pending = std::move( found->second );
            _pendingMap.erase( found );
            _writer.clear();
            _writer.writeVarUint( requestID );
            (void)_pEndpoint->sendFrame( pending._handle, StreamFrameKind::Cancel, _writer.getBytes().data(), _writer.getByteCount() );
        }
        complete( requestID, pending, NetRequestStatus::Cancelled, nullptr, 0 );
        return true;
    }

    bool NetRequestClient::handleFrame( StreamConnectionHandle handle, StreamFrameKind kind, const uint8* pBody, int32 bodySize )
    {
        if ( kind != StreamFrameKind::Response )
            return false;
        BitReader              reader( pBody, bodySize );
        const uint64           requestID = reader.readVarUint();
        const NetRequestStatus status    = static_cast<NetRequestStatus>( reader.readBits( NetRequestWire::kStatusBits ) );
        if ( reader.hasFailed() || status >= NetRequestStatus::Count )
            return true; // 깨진 응답 — 그 요청은 시한으로 끝난다
        Pending pending;
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        found = _pendingMap.find( requestID );
            if ( found == _pendingMap.end() || found->second._handle != handle )
                return true; // 이미 끝났다(시한 · 취소) — 늦은 응답
            pending = std::move( found->second );
            _pendingMap.erase( found );
        }
        const uint8* pPayload    = nullptr;
        int32        payloadSize = 0;
        NetRequestWire::findPayload( reader, pBody, bodySize, pPayload, payloadSize );
        complete( requestID, pending, status, pPayload, payloadSize );
        return true;
    }

    template <typename TPredicate>
    void NetRequestClient::completeWhere( TPredicate shouldComplete, NetRequestStatus status )
    {
        vector<pair<uint64, Pending>> completedList;
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( auto iterator = _pendingMap.begin(); iterator != _pendingMap.end(); )
            {
                if ( shouldComplete( iterator->second ) )
                {
                    completedList.emplace_back( iterator->first, std::move( iterator->second ) );
                    iterator = _pendingMap.erase( iterator );
                }
                else
                {
                    ++iterator;
                }
            }
        }
        for ( auto& [requestID, pending] : completedList )
        {
            complete( requestID, pending, status, nullptr, 0 );
        }
    }

    void NetRequestClient::onConnectionClosed( StreamConnectionHandle handle )
    {
        completeWhere( [handle]( const Pending& pending )
        { return pending._handle == handle; }, NetRequestStatus::ConnectionLost );
    }

    void NetRequestClient::update()
    {
        const MonotonicNanoseconds now = _clock.now();
        completeWhere( [now]( const Pending& pending )
        { return pending._deadline <= now; }, NetRequestStatus::DeadlineExceeded );
    }

    int32 NetRequestClient::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<int32>( _pendingMap.size() );
    }
} // namespace sw
