#include "pch.h"

#include "Foundation/Network/Request/NetRequestServer.h"

#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Registry/StaticAutoRegister.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/Clock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Network/Request/StreamMessageEndpoint.h"

namespace sw
{
    /** @brief 요청 프레임의 머리(id · 메서드 · 시한 · 멱등 키 · 추적 id)와 몸의 위치입니다. */
    struct NetRequestServer::RequestHeader
    {
        NetIdempotencyKey _key{};
        LogTraceID        _traceID{};
        uint64            _requestID{ 0 };
        Duration          _timeout{};
        const uint8*      _pPayload{ nullptr };
        int32             _payloadSize{ 0 };
        uint16            _method{ 0 };
    };

    /** @brief 요청 하나를 받을지 정한 결과입니다. 잠금 안에서 정하고 잠금 밖에서 따른다. */
    struct NetRequestServer::RequestAdmission
    {
        ENUM()
        enum class Action : uint8
        {
            Dispatch = 0, ///< 처리기를 부른다
            Reply,        ///< 바로 답한다(모르는 메서드 · 과부하 · 기억한 응답)
            Wait,         ///< 처리 중인 같은 키 — 첫 응답을 같이 받는다
            Closed,       ///< 꺼진 서버다(`shutdown` 뒤, `initialize` 전). 설정도 끝점도 없어 버린다
        };
        NetRequestContext  _context{};
        SecretBuffer       _replyBytes{};
        NetRequestFunction _function{};
        NetRequestStatus   _replyStatus{ NetRequestStatus::Ok };
        Action             _action{ Action::Dispatch };
    };

    namespace
    {
        /** @brief 멱등 범위 해시에 넣는 바이트의 자리입니다: 주체 · 키 위 · 키 아래(u64 셋) · 메서드(u16) · 연결 범위 깃발(u8). */
        constexpr size_t kKeyHighOffset   = sizeof( uint64 );
        constexpr size_t kKeyLowOffset    = kKeyHighOffset + sizeof( uint64 );
        constexpr size_t kMethodOffset    = kKeyLowOffset + sizeof( uint64 );
        constexpr size_t kScopeFlagOffset = kMethodOffset + sizeof( uint16 );
        constexpr size_t kScopeInputSize  = kScopeFlagOffset + sizeof( uint8 );
    } // namespace

    bool NetRequestServer::ScopeKey::operator==( const ScopeKey& other ) const
    {
        return _owner == other._owner && _keyHigh == other._keyHigh && _keyLow == other._keyLow && _method == other._method && _bConnectionScope == other._bConnectionScope;
    }

    NetRequestServer::ScopeKey NetRequestServer::makeScopeKey( uint64 owner, const NetIdempotencyKey& key, uint16 method, bool bConnectionScope ) const
    {
        ScopeKey scope{ owner, key.getHigh(), key.getLow(), 0, method, static_cast<uint8>( bConnectionScope ? SW_TRUE : SW_FALSE ) };
        uint8    arrInput[kScopeInputSize]{};
        ByteOrderCodec::writeUint64( arrInput, scope._owner );
        ByteOrderCodec::writeUint64( arrInput + kKeyHighOffset, scope._keyHigh );
        ByteOrderCodec::writeUint64( arrInput + kKeyLowOffset, scope._keyLow );
        ByteOrderCodec::writeUint16( arrInput + kMethodOffset, scope._method );
        arrInput[kScopeFlagOffset] = scope._bConnectionScope;
        scope._hash                = SecureUtil::sipHash24( _scopeHashKey, arrInput, sizeof( arrInput ) );
        return scope;
    }

    NetRequestServer::NetRequestServer()
        : NetRequestServer{ ClockReference::realTime() }
    {
    }

    NetRequestServer::NetRequestServer( ClockReference clock )
        : _clock{ clock }
        , _scopeHashKey{ SecureRandom::nextUint64(), SecureRandom::nextUint64() }
        , _mutex{}
        , _serialAllocator{}
        , _mapHandler{}
        , _mapInFlight{}
        , _mapSerialByRequest{}
        , _mapInFlightCount{}
        , _mapPrincipal{}
        , _mapRefusalBucket{}
        , _mapIdempotency{}
        , _mapOwnerUsage{}
        , _listExpiry{}
        , _writerMutex{}
        , _writer{ BitWriter::makeSecret() }
        , _settings{}
        , _pEndpoint{}
        , _idempotencyBodyBytes{ 0 }
    {
    }

    void NetRequestServer::initialize( StreamMessageEndpoint* pEndpoint, const NetRequestServerDesc& settings )
    {
        // 설정은 요청 기록과 같은 잠금, 끝점은 보내기와 같은 잠금 아래에서만 만진다(다시 정하려면 shutdown). 설정이 없으면 꺼진 서버다.
        {
            scoped_lock<mutex> lock{ _mutex };
            _settings.set( settings );
        }
        scoped_lock<mutex> writerLock{ _writerMutex };
        _pEndpoint.set( pEndpoint );
    }

    void NetRequestServer::shutdown()
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _mapInFlight.clear();
            _mapSerialByRequest.clear();
            _mapInFlightCount.clear();
            // 주체는 연결 핸들에 묶인다. 다시 켠 전송은 핸들을 처음부터 다시 내므로, 남겨 두면 새 연결이 주체를 정하기도 전에 옛 계정으로 처리기에 닿는다.
            _mapPrincipal.clear();
            _mapRefusalBucket.clear();
            _mapIdempotency.clear();
            _mapOwnerUsage.clear();
            _idempotencyBodyBytes = 0;
            _listExpiry.clear();
            _settings.reset();
        }
        // 다른 스레드의 `respond` 가 잠금 밖에서 보내는 중일 수 있다. 보내기가 쥔 잠금을 잡아 그 보내기가 끝난 뒤에 끝점을 놓는다.
        scoped_lock<mutex> writerLock{ _writerMutex };
        _pEndpoint.reset();
    }

    bool NetRequestServer::registerMethod( uint16 method, const NetRequestFunction& function )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        const bool              bInserted = _mapHandler.emplace( method, function ).second;
        if ( bInserted == false )
        {
            // 거절을 돌려받은 쪽(OnlineServiceHost)이 앞서 올린 번호를 되돌린다 — 멈추지 않는다.
            StringBuilder<constant::buffer::kMax32> methodText;
            methodText.appendFormat( "%#", static_cast<uint32>( method ) );
            RegistrationUtil::reportRejected( RegistrationResult::DuplicateName, "Net request method", methodText.view(), nullptr, DuplicateNamePolicy::Reject );
        }
        return bInserted;
    }

    void NetRequestServer::unregisterMethod( uint16 method )
    {
        scoped_lock<mutex> lock{ _mutex };
        _mapHandler.erase( method );
    }

    void NetRequestServer::setPrincipal( StreamConnectionHandle handle, uint64 principalID )
    {
        scoped_lock<mutex> lock{ _mutex };
        _mapPrincipal[handle.getPacked()] = principalID;
    }

    void NetRequestServer::sendResponse( StreamConnectionHandle handle, uint64 requestID, NetRequestStatus status, const uint8* pBody, int32 bodySize )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _writerMutex };
        if ( _pEndpoint.isSet() == false )
            return; // 꺼졌다 — 늦게 끝난 처리기의 응답은 연결이 닫힌 것과 같이 버린다
        _writer.clear();
        _writer.writeVarUint( requestID );
        const int32 statusBit = _writer.getBitCount();
        _writer.writeBits( static_cast<uint32>( status ), NetRequestWire::kStatusBits );
        _writer.alignToByte();
        if ( bodySize > 0 )
            _writer.writeBytes( pBody, bodySize );
        const StreamSendResult result = _pEndpoint->sendFrame( handle, StreamFrameType::Response, _writer.getBytes().data(), _writer.getByteCount() );
        if ( result != StreamSendResult::TooLarge )
            return; // 닫혔으면 클라이언트도 닫힘으로 끝낸다
        // 응답이 프레임 상한을 넘었다 — 버리면 클라이언트는 시한까지 기다린다. 상태부터 다시 써 본문 없는 TooLarge 로 바로 끝낸다(gRPC RESOURCE_EXHAUSTED 자리).
        _writer.truncate( statusBit );
        _writer.writeBits( static_cast<uint32>( NetRequestStatus::TooLarge ), NetRequestWire::kStatusBits );
        _writer.alignToByte();
        (void)_pEndpoint->sendFrame( handle, StreamFrameType::Response, _writer.getBytes().data(), _writer.getByteCount() );
    }

    void NetRequestServer::handleCancelFrame( StreamConnectionHandle handle, const uint8* pBody, int32 bodySize )
    {
        BitReader    reader( pBody, bodySize );
        const uint64 requestID = reader.readVarUint();
        if ( reader.hasFailed() )
            return;
        scoped_lock<mutex> lock{ _mutex };
        const auto         found = _mapSerialByRequest.find( RequestKey{ handle.getPacked(), requestID } );
        if ( found != _mapSerialByRequest.end() )
            _mapInFlight[found->second]._bCancelled = SW_TRUE;
    }

    bool NetRequestServer::readRequestHeader( const uint8* pBody, int32 bodySize, RequestHeader& outHeader )
    {
        BitReader reader( pBody, bodySize );
        outHeader                 = RequestHeader{};
        outHeader._requestID      = reader.readVarUint();
        outHeader._method         = static_cast<uint16>( reader.readBits( NetRequestWire::kMethodBits ) );
        const uint64 timeoutMilli = reader.readVarUint();
        if ( reader.readBool() )
            outHeader._key = NetRequestWire::readID128<NetIdempotencyKey>( reader );
        if ( reader.readBool() )
            outHeader._traceID = NetRequestWire::readID128<LogTraceID>( reader );
        if ( outHeader._traceID.isValid() == false )
            outHeader._traceID = LogTraceID::create(); // 클라이언트가 싣지 않았으면 서버가 만든다 — 서버 쪽 줄은 늘 요청마다 갈린다
        if ( reader.hasFailed() )
            return false;
        // 와이어의 uint64 를 그대로 나노초로 곱하면 int64 가 감겨 기한이 바로 지나거나 오지 않는다. 범위 밖이면 깨진 머리로 본다(상한은 `acceptRequest` 가 설정으로 본다).
        if ( Duration::fromKeyUnit( timeoutMilli, constant::time::kNanosecondsPerMillisecond, outHeader._timeout ) == false )
            return false;
        NetRequestWire::findPayload( reader, pBody, bodySize, outHeader._pPayload, outHeader._payloadSize );
        return true;
    }

    NetRequestServer::RequestAdmission NetRequestServer::acceptRequest( StreamConnectionHandle handle, const RequestHeader& header )
    {
        RequestAdmission   admission;
        scoped_lock<mutex> lock{ _mutex };
        if ( _settings.isSet() == false )
        {
            admission._action = RequestAdmission::Action::Closed; // 설정은 `shutdown` 이 같은 잠금 아래에서 놓는다 — 이 뒤로 설정을 짚지 않는다
            return admission;
        }
        if ( header._timeout > _settings->_maxRequestTimeout )
        {
            admission._action      = RequestAdmission::Action::Reply;
            admission._replyStatus = NetRequestStatus::Malformed;
            return admission;
        }
        const auto handlerFound  = _mapHandler.find( header._method );
        int32&     inFlightCount = _mapInFlightCount[handle.getPacked()];
        if ( handlerFound == _mapHandler.end() || inFlightCount >= _settings->_maxInFlightPerConnection )
        {
            admission._action      = RequestAdmission::Action::Reply;
            admission._replyStatus = handlerFound == _mapHandler.end() ? NetRequestStatus::UnknownMethod : NetRequestStatus::Overloaded;
            return admission;
        }
        admission._function                       = handlerFound->second;
        const auto                 principalFound = _mapPrincipal.find( handle.getPacked() );
        const uint64               principalID    = principalFound != _mapPrincipal.end() ? principalFound->second : 0;
        const MonotonicNanoseconds now            = _clock.now();
        InFlight                   inFlight;
        inFlight._token    = NetRequestToken{ handle, header._requestID, _serialAllocator.allocate(), header._method };
        inFlight._deadline = now + header._timeout;
        if ( header._key.isValid() )
        {
            const bool bPrincipal = principalID != 0;
            inFlight._scope       = makeScopeKey( bPrincipal ? principalID : handle.getPacked(), header._key, header._method, bPrincipal == false );
            auto found            = _mapIdempotency.find( inFlight._scope );
            if ( found == _mapIdempotency.end() )
            {
                // 새 키는 주인 몫 안에서만 받는다. 넘친 주인이 서버 전체 상한을 채워 다른 주인의 끝난 기억을 밀어내지 못하게 한다.
                OwnerUsage& usage           = _mapOwnerUsage[makeOwnerKey( inFlight._scope )];
                const bool  bOwnerOverQuota = usage._entryCount >= _settings->_maxIdempotencyEntriesPerOwner || usage._bodyBytes >= _settings->_maxIdempotencyBytesPerOwner;
                if ( bOwnerOverQuota )
                {
                    if ( usage._entryCount == 0 )
                        _mapOwnerUsage.erase( makeOwnerKey( inFlight._scope ) ); // 몫이 0 인 설정 — 빈 기록을 남기지 않는다
                    admission._action      = RequestAdmission::Action::Reply;
                    admission._replyStatus = NetRequestStatus::Overloaded;
                    return admission;
                }
                ++usage._entryCount;
                found = _mapIdempotency.emplace( inFlight._scope, IdempotencyEntry{} ).first;
            }
            IdempotencyEntry& entry = found->second;
            if ( entry._bDone == SW_TRUE )
            {
                admission._action      = RequestAdmission::Action::Reply; // 이미 끝난 키 — 처리하지 않고 기억한 응답
                admission._replyStatus = entry._status;
                admission._replyBytes.assign( entry._body.data(), entry._body.size() );
                return admission;
            }
            // 같은 키 대기자는 진행 수에 들지 않는다 — 상한 없이 쌓으면 같은 키 재시도를 몰아 보내 메모리를 늘릴 수 있었다(감사 N-12). 진행 상한과 같은 수까지만.
            // 처리 중 요청의 시한이 지났으면 새 대기자를 받지 않는다 — 처리기가 답할 때까지(또는 기록을 버릴 때까지) 기다리게 하면 끝이 없다.
            const bool bWaitRefused = entry._bInProgress == SW_TRUE &&
                                      ( static_cast<int32>( entry._listWaiter.size() ) >= _settings->_maxInFlightPerConnection || entry._expireTime <= now );
            if ( bWaitRefused )
            {
                admission._action      = RequestAdmission::Action::Reply;
                admission._replyStatus = NetRequestStatus::Overloaded;
                return admission;
            }
            if ( entry._bInProgress == SW_TRUE )
            {
                admission._action = RequestAdmission::Action::Wait;
                entry._listWaiter.push_back( inFlight._token );
                return admission;
            }
            entry._bInProgress    = SW_TRUE;
            entry._expireTime     = inFlight._deadline;
            inFlight._bIdempotent = SW_TRUE;
        }
        ++inFlightCount;
        _mapSerialByRequest[RequestKey{ handle.getPacked(), header._requestID }] = inFlight._token._serial;
        NetRequestContext& context                                               = admission._context;
        context._token                                                           = inFlight._token;
        context._idempotencyKey                                                  = header._key;
        context._traceID                                                         = header._traceID;
        context._principalID                                                     = principalID;
        context._deadline                                                        = inFlight._deadline;
        context._pBody                                                           = header._pPayload;
        context._bodySize                                                        = header._payloadSize;
        _mapInFlight.emplace( inFlight._token._serial, inFlight );
        return admission;
    }

    bool NetRequestServer::consumeRefusal( StreamConnectionHandle handle )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _settings.isSet() == false )
                return false; // 꺼진 서버다 — 답하지 않는다
            const MonotonicNanoseconds now      = _clock.now();
            const auto                 inserted = _mapRefusalBucket.emplace( handle.getPacked(), TokenBucket{} );
            TokenBucket&               bucket   = inserted.first->second;
            if ( inserted.second )
                bucket.initialize( _settings->_maxRefusedRequestsPerSecond, Duration::fromSeconds( 1 ) / _settings->_maxRefusedRequestsPerSecond, now );
            if ( bucket.tryConsume( now ) )
                return true;
        }
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      writerLock{ _writerMutex };
        if ( _pEndpoint.isSet() )
            _pEndpoint->close( handle, StreamCloseMode::Graceful ); // 앞서 보낸 답은 나간다
        return false;
    }

    bool NetRequestServer::handleFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        if ( type == StreamFrameType::Cancel )
        {
            handleCancelFrame( handle, pBody, bodySize );
            return true;
        }
        if ( type != StreamFrameType::Request )
            return false;
        RequestHeader header;
        if ( readRequestHeader( pBody, bodySize, header ) == false )
        {
            if ( consumeRefusal( handle ) )
                sendResponse( handle, header._requestID, NetRequestStatus::Malformed, nullptr, 0 ); // id 를 못 읽었으면 0 — 클라이언트는 시한으로 끝낸다
            return true;
        }
        const RequestAdmission admission = acceptRequest( handle, header );
        switch ( admission._action )
        {
            case RequestAdmission::Action::Dispatch:
            {
                LogContext::Scope scope( LogContext{ admission._context._traceID, admission._context._principalID } ); // 처리기 · 그가 맡긴 저장소 작업의 로그 줄에 같은 태그
                admission._function( *this, admission._context );                                                      // 어떤 잠금도 쥐지 않은 채
                break;
            }
            case RequestAdmission::Action::Reply:
            {
                if ( consumeRefusal( handle ) )
                    sendResponse( handle, header._requestID, admission._replyStatus, admission._replyBytes.data(), static_cast<int32>( admission._replyBytes.size() ) );
                break;
            }
            case RequestAdmission::Action::Wait:
            {
                (void)consumeRefusal( handle ); // 답은 첫 응답과 함께 나간다. 세기만 한다
                break;
            }
            case RequestAdmission::Action::Closed:
            {
                break;
            }
        }
        return true;
    }

    bool NetRequestServer::respond( const NetRequestToken& token, NetRequestStatus status, const uint8* pBody, int32 bodySize, NetResponseRetention retention )
    {
        vector<NetRequestToken> listWaiter;
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         found = _mapInFlight.find( token._serial );
            if ( found == _mapInFlight.end() )
                return false; // 이미 답했거나, 시한과 기억 수명이 지나 버렸다(`update`)
            const InFlight inFlight = found->second;
            _mapInFlight.erase( found );
            releaseInFlightLocked( inFlight );
            const auto foundEntry  = inFlight._bIdempotent == SW_TRUE ? _mapIdempotency.find( inFlight._scope ) : _mapIdempotency.end();
            const bool bRemembered = foundEntry != _mapIdempotency.end();
            if ( bRemembered && retention == NetResponseRetention::Discard )
            {
                // 다시 시도할 결과다 — 기다리던 같은 키 요청은 이 응답을 받고, 키는 비워 다음 재시도를 처리기가 다시 받는다.
                listWaiter.swap( foundEntry->second._listWaiter );
                removeIdempotencyLocked( foundEntry );
            }
            else if ( bRemembered )
            {
                const MonotonicNanoseconds now   = _clock.now();
                IdempotencyEntry&          entry = foundEntry->second;
                OwnerUsage&                usage = _mapOwnerUsage[makeOwnerKey( inFlight._scope )];
                const int64                delta = static_cast<int64>( bodySize > 0 ? bodySize : 0 ) - static_cast<int64>( entry._body.size() );
                entry._status                    = status;
                entry._body.assign( pBody, static_cast<size_t>( bodySize > 0 ? bodySize : 0 ) );
                _idempotencyBodyBytes += delta;
                usage._bodyBytes += delta;
                entry._bInProgress = SW_FALSE;
                entry._bDone       = SW_TRUE;
                entry._expireTime  = now + _settings->_idempotencyTTL;
                listWaiter.swap( entry._listWaiter );
                _listExpiry.emplace_back( inFlight._scope, entry._expireTime );
                evictIdempotencyLocked( now );
            }
        }
        sendResponse( token._handle, token._requestID, status, pBody, bodySize ); // 연결이 닫혔으면 엔드포인트가 Closed 로 버린다 — 기억은 이미 했다
        for ( const NetRequestToken& waiter : listWaiter )
        {
            sendResponse( waiter._handle, waiter._requestID, status, pBody, bodySize );
        }
        return true;
    }

    bool NetRequestServer::isCancelled( const NetRequestToken& token ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         found = _mapInFlight.find( token._serial );
        return found != _mapInFlight.end() && found->second._bCancelled == SW_TRUE;
    }

    void NetRequestServer::onConnectionClosed( StreamConnectionHandle handle )
    {
        // 처리 중 기록은 지우지 않는다 — 처리기가 나중에 답하면 멱등 기억이 남아 재접속한 재시도가 받는다. 연결별 수 · 주체만 지운다.
        scoped_lock<mutex> lock{ _mutex };
        _mapInFlightCount.erase( handle.getPacked() );
        _mapPrincipal.erase( handle.getPacked() );
        _mapRefusalBucket.erase( handle.getPacked() );
    }

    void NetRequestServer::update()
    {
        vector<NetRequestToken> listTimedOut; // 시한이 지나 DeadlineExceeded 로 답할 대기자
        int32                   abandonedCount = 0;
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _settings.isSet() == false )
                return;
            const MonotonicNanoseconds now = _clock.now();
            // 처리 중 기록은 연결 × `_maxInFlightPerConnection` 개로 묶여 매 틱 훑어도 된다(클라이언트의 `update` 와 같은 모양).
            for ( auto iterator = _mapInFlight.begin(); iterator != _mapInFlight.end(); )
            {
                const InFlight& inFlight = iterator->second;
                if ( inFlight._deadline > now )
                {
                    ++iterator;
                    continue;
                }
                const auto foundEntry = inFlight._bIdempotent == SW_TRUE ? _mapIdempotency.find( inFlight._scope ) : _mapIdempotency.end();
                if ( foundEntry != _mapIdempotency.end() )
                {
                    vector<NetRequestToken>& listWaiter = foundEntry->second._listWaiter;
                    listTimedOut.insert( listTimedOut.end(), listWaiter.begin(), listWaiter.end() );
                    listWaiter.clear();
                }
                if ( inFlight._deadline + _settings->_idempotencyTTL > now )
                {
                    ++iterator;
                    continue;
                }
                // 시한에 기억 수명을 더한 때까지 답이 없다 — 처리기가 토큰을 잃었다. 키와 처리 중 수를 놓는다(늦은 `respond` 는 false).
                ++abandonedCount;
                if ( foundEntry != _mapIdempotency.end() )
                    removeIdempotencyLocked( foundEntry );
                const InFlight abandoned = inFlight;
                iterator                 = _mapInFlight.erase( iterator ); // 지우기가 끝 칸을 당겨 오므로 돌려받은 자리에서 잇는다
                releaseInFlightLocked( abandoned );
            }
            evictIdempotencyLocked( now );
        }
        for ( const NetRequestToken& waiter : listTimedOut )
        {
            sendResponse( waiter._handle, waiter._requestID, NetRequestStatus::DeadlineExceeded, nullptr, 0 );
        }
        if ( abandonedCount > 0 )
        {
            SW_LOG_WARNING_ID( "Net.RequestAbandoned", "NetRequestServer: 시한과 기억 수명이 지나도록 답이 없는 요청 %# 개를 버렸다(처리기가 토큰을 잃었다). 그 멱등 키를 놓는다",
                               abandonedCount );
        }
    }

    void NetRequestServer::removeIdempotencyLocked( unordered_map<ScopeKey, IdempotencyEntry>::iterator found )
    {
        const int64 bodyBytes = static_cast<int64>( found->second._body.size() );
        _idempotencyBodyBytes -= bodyBytes;
        const auto foundUsage = _mapOwnerUsage.find( makeOwnerKey( found->first ) );
        if ( foundUsage != _mapOwnerUsage.end() )
        {
            foundUsage->second._bodyBytes -= bodyBytes;
            if ( --foundUsage->second._entryCount <= 0 )
                _mapOwnerUsage.erase( foundUsage );
        }
        _mapIdempotency.erase( found );
    }

    void NetRequestServer::releaseInFlightLocked( const InFlight& inFlight )
    {
        _mapSerialByRequest.erase( RequestKey{ inFlight._token._handle.getPacked(), inFlight._token._requestID } );
        const auto foundCount = _mapInFlightCount.find( inFlight._token._handle.getPacked() );
        if ( foundCount != _mapInFlightCount.end() && --foundCount->second <= 0 )
            _mapInFlightCount.erase( foundCount );
    }

    void NetRequestServer::evictIdempotencyLocked( MonotonicNanoseconds now )
    {
        const auto isOverCapacity = [this]() SW_REQUIRES_LOCK( _mutex )
        { return static_cast<int32>( _mapIdempotency.size() ) > _settings->_maxIdempotencyEntries || _idempotencyBodyBytes > _settings->_maxIdempotencyBytes; };
        while ( _listExpiry.empty() == false )
        {
            if ( _listExpiry.front().second > now && isOverCapacity() == false )
                break;
            const auto found                  = _mapIdempotency.find( _listExpiry.front().first );
            const bool bExpiredEntryCompleted = found != _mapIdempotency.end() && found->second._bDone == SW_TRUE && found->second._expireTime == _listExpiry.front().second;
            if ( bExpiredEntryCompleted )
                removeIdempotencyLocked( found );
            _listExpiry.pop_front();
        }
    }
} // namespace sw

#include "NetRequestServer.cpp.gen.inl"
