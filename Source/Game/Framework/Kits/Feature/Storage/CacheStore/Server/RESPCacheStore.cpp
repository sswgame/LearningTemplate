#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/RESPCacheStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Clock.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

#include <algorithm>
#include <chrono>

namespace sw
{
    namespace
    {
        struct RESPCacheStoreInternal
        {
            static constexpr Duration kSubscribePingPeriod = Duration::fromMilliseconds( 15000 ); ///< 구독 연결이 이만큼 말이 없으면 PING 을 보낸다(방화벽 · NAT 의 유휴 시한보다 짧게)

            // 단계 번호다. 한 요청의 몇 번째 명령인지를 나타내며, 답 순서는 연결이 지킨다.
            static constexpr uint32 kStepFirst          = 0;
            static constexpr uint32 kStepSecond         = 1;
            static constexpr uint32 kStepThird          = 2;
            static constexpr uint32 kStepFourth         = 3;
            static constexpr uint32 kStepCompareUnwatch = 2;
            static constexpr uint32 kStepCompareMulti   = 3;
            static constexpr uint32 kStepCompareWrite   = 4;
            static constexpr uint32 kStepCompareExec    = 5;

            static bool isWrongType( const RESPValue& value ) { return value.isError() && StringUtil::startsWith( value.getText(), "WRONGTYPE" ); }

            /**
             * @brief `PX` · `PEXPIRE` 의 정수 밀리초입니다. 올림한다 — 0 쪽으로 버리면 1 ms 아래 양수 TTL 이 `PX 0`(서버가 거절해 Invalid)이나 `PEXPIRE 0`(키를 바로 지움)이 된다.
             *        메모리 구현은 나노초 그대로 만료를 건다. @p ttl 은 0 보다 커야 한다.
             */
            static int64 toExpireMilliseconds( Duration ttl ) { return ( ttl.toNanoseconds() - 1 ) / constant::time::kNanosecondsPerMillisecond + 1; }
        };
    } // namespace

    /** @brief 연산마다 보내는 명령과 그 답을 읽는 법입니다. 연산을 더하면 여기 한 줄을 더하고, 빠지면 컴파일되지 않습니다. */
    struct RESPCacheStore::OperationOps
    {
        using Internal = RESPCacheStoreInternal;

        struct Row
        {
            void ( *_send )( RESPCacheStore& self, Operation& operation, const string& key ); ///< @p key 는 접두어를 붙인 키다
            void ( *_readReply )( RESPCacheStore& self, Operation& operation, uint32 step, const RESPValue& value );
        };

        // ---- 보내기 ----
        static void sendGet( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, RESPCommand{ "GET" }.addText( key ), Internal::kStepFirst );
        }

        static void sendSet( RESPCacheStore& self, Operation& operation, const string& key )
        {
            RESPCommand command = makeSetCommand( operation._request, key );
            if ( operation._request._condition == CacheCondition::IfAbsent )
                command.addText( "NX" );
            else if ( operation._request._condition == CacheCondition::IfPresent )
                command.addText( "XX" );
            self.sendCommand( operation, command, Internal::kStepFirst );
        }

        static void sendErase( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, makeEraseCommand( operation._request, key ), Internal::kStepFirst );
        }

        static void sendWatchedGet( RESPCacheStore& self, Operation& operation, const string& key )
        {
            // WATCH 는 이 연결의 상태이므로 GET 답을 볼 때까지 뒤 요청을 내보내지 않는다.
            self._blockingRequestID = operation._reply._requestID;
            self.sendCommand( operation, RESPCommand{ "WATCH" }.addText( key ), Internal::kStepFirst );
            self.sendCommand( operation, RESPCommand{ "GET" }.addText( key ), Internal::kStepSecond );
        }

        static void sendIncrement( RESPCacheStore& self, Operation& operation, const string& key )
        {
            const CacheRequest& request = operation._request;
            if ( request._ttl <= Duration::zero() )
            {
                self.sendCommand( operation, RESPCommand{ "INCRBY" }.addText( key ).addInteger( request._delta ), Internal::kStepFirst );
                return;
            }
            // 새로 생긴 키에만 만료를 건다. 키가 없을 때만 0을 만료와 함께 두고 더하며, 한 트랜잭션으로 처리하므로 Lua 가 필요 없다.
            self.sendCommand( operation, RESPCommand{ "MULTI" }, Internal::kStepFirst );
            self.sendCommand( operation, RESPCommand{ "SET" }.addText( key ).addText( "0" ).addText( "PX" ).addInteger( Internal::toExpireMilliseconds( request._ttl ) ).addText( "NX" ),
                              Internal::kStepSecond );
            self.sendCommand( operation, RESPCommand{ "INCRBY" }.addText( key ).addInteger( request._delta ), Internal::kStepThird );
            self.sendCommand( operation, RESPCommand{ "EXEC" }, Internal::kStepFourth );
        }

        static void sendExpire( RESPCacheStore& self, Operation& operation, const string& key )
        {
            const Duration ttl = operation._request._ttl;
            if ( ttl <= Duration::zero() )
                self.sendCommand( operation, makeEraseCommand( operation._request, key ), Internal::kStepFirst );
            else
                self.sendCommand( operation, RESPCommand{ "PEXPIRE" }.addText( key ).addInteger( Internal::toExpireMilliseconds( ttl ) ), Internal::kStepFirst );
        }

        static void sendScoreSet( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, RESPCommand{ "ZADD" }.addText( key ).addInteger( operation._request._score ).addText( operation._request._member ), Internal::kStepFirst );
        }

        static void sendScoreAdd( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, RESPCommand{ "ZINCRBY" }.addText( key ).addInteger( operation._request._score ).addText( operation._request._member ), Internal::kStepFirst );
        }

        static void sendScoreRemove( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, RESPCommand{ "ZREM" }.addText( key ).addText( operation._request._member ), Internal::kStepFirst );
        }

        static void sendScoreRank( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, RESPCommand{ "ZREVRANK" }.addText( key ).addText( operation._request._member ), Internal::kStepFirst );
            self.sendCommand( operation, RESPCommand{ "ZSCORE" }.addText( key ).addText( operation._request._member ), Internal::kStepSecond );
        }

        static void sendScoreRange( RESPCacheStore& self, Operation& operation, const string& key )
        {
            const int64 stopIndex = static_cast<int64>( operation._request._offset ) + operation._request._count - 1;
            self.sendCommand( operation, RESPCommand{ "ZREVRANGE" }.addText( key ).addInteger( operation._request._offset ).addInteger( stopIndex ).addText( "WITHSCORES" ),
                              Internal::kStepFirst );
        }

        static void sendPublish( RESPCacheStore& self, Operation& operation, const string& key )
        {
            self.sendCommand( operation, RESPCommand{ "PUBLISH" }.addText( key ).addBytes( accessValue( operation._request ).reveal() ), Internal::kStepFirst );
        }

        static RESPCommand makeEraseCommand( const CacheRequest&, string_view key )
        {
            RESPCommand command{ "DEL" };
            command.addText( key );
            return command;
        }

        // ---- 답 읽기 ----
        static void readGet( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            CacheReply& reply = operation._reply;
            if ( value.isNull() || Internal::isWrongType( value ) )
                reply._result = ServiceStoreResult::NotFound; // 정렬 집합 키는 값으로는 없는 것이다. 메모리 구현과 같다
            else if ( value._type != RESPValueType::BulkString )
                reply._result = ServiceStoreResult::Invalid;
            else
                accessValue( reply ).assign( value._bytes.data(), value._bytes.size() ); // 캐시 답 형식(`CacheReply`)은 저장소 공용이다. 둘 다 지우는 버퍼다
        }

        static void readSet( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            if ( value.isNull() )
                operation._reply._result = ServiceStoreResult::Conflict;
            else if ( value.isText( "OK" ) == false )
                operation._reply._result = ServiceStoreResult::Invalid;
        }

        /** @brief 바꾼 키 · 멤버 수입니다. 0 이면 없던 것이다. */
        static void readChangedCount( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            if ( value._type != RESPValueType::Integer )
                operation._reply._result = ServiceStoreResult::Invalid;
            else if ( value._integer == 0 )
                operation._reply._result = ServiceStoreResult::NotFound;
        }

        static void readCompareAndSet( RESPCacheStore& self, Operation& operation, uint32 step, const RESPValue& value ) { readCompare( self, operation, step, value, &RESPCacheStore::makeSetCommand ); }

        static void readCompareAndErase( RESPCacheStore& self, Operation& operation, uint32 step, const RESPValue& value ) { readCompare( self, operation, step, value, &OperationOps::makeEraseCommand ); }

        /** @brief WATCH · GET 의 답을 보고, 값이 기대와 같으면 @p makeWriteCommand 의 쓰기를 한 트랜잭션으로 보냅니다. */
        static void readCompare( RESPCacheStore& self, Operation& operation, uint32 step, const RESPValue& value, RESPCommand ( *makeWriteCommand )( const CacheRequest& request, string_view key ) )
        {
            CacheReply& reply = operation._reply;
            if ( step == Internal::kStepFirst ) // WATCH 의 답이다. 지켜보지 못하면 비교와 쓰기가 한 덩어리가 아니다
            {
                if ( value.isText( "OK" ) == false )
                    reply._result = ServiceStoreResult::Invalid;
                return;
            }
            if ( step == Internal::kStepSecond ) // GET 의 답이다. 다음 명령을 정한다
            {
                const SecretBytes& expectedBytes = accessExpected( operation._request );
                const bool         bMatches      = value._type == RESPValueType::BulkString && SecureUtil::equalsConstantTime( value._bytes.view(), expectedBytes.revealText() ); // 메모리 저장소와 같이 시간이 값에 매이지 않게 견준다
                const bool         bHasValue     = value._type == RESPValueType::BulkString || value.isNull() || Internal::isWrongType( value );                                  // 그 밖은 읽지 못한 답이다(`readGet` 과 같은 가름)
                if ( reply._result == ServiceStoreResult::Ok && bHasValue == false )
                    reply._result = ServiceStoreResult::Invalid; // 오류(-LOADING · -NOPERM)를 Conflict 로 답하면 부른 쪽이 남이 바꾼 것으로 안다
                else if ( reply._result == ServiceStoreResult::Ok && bMatches == false )
                    reply._result = ServiceStoreResult::Conflict;
                if ( reply._result != ServiceStoreResult::Ok )
                {
                    self.sendCommand( operation, RESPCommand{ "UNWATCH" }, Internal::kStepCompareUnwatch );
                }
                else
                {
                    const string key = self.makeKey( operation._request._key );
                    self.sendCommand( operation, RESPCommand{ "MULTI" }, Internal::kStepCompareMulti );
                    self.sendCommand( operation, makeWriteCommand( operation._request, key ), Internal::kStepCompareWrite );
                    self.sendCommand( operation, RESPCommand{ "EXEC" }, Internal::kStepCompareExec );
                }
                self.resumeAfterWatch( operation );
                return;
            }
            if ( step != Internal::kStepCompareExec )
                return;
            const bool bWritten = value._type == RESPValueType::Array && value._listElement.size() == 1 && value._listElement[0].isError() == false;
            if ( value.isNull() )
                reply._result = ServiceStoreResult::Conflict; // WATCH 뒤에 다른 곳에서 값을 바꿨다
            else if ( bWritten == false )
                reply._result = ServiceStoreResult::Invalid; // 트랜잭션이 서지 않았거나 안의 쓰기가 졌다
        }

        /** @brief INCRBY 의 답입니다. 만료가 있으면 MULTI · SET NX · INCRBY · EXEC 중 EXEC 의 둘째 원소가 결과입니다. */
        static void readIncrement( RESPCacheStore&, Operation& operation, uint32 step, const RESPValue& value )
        {
            CacheReply& reply          = operation._reply;
            const bool  bSingleCommand = operation._request._ttl <= Duration::zero();
            if ( bSingleCommand )
            {
                if ( value._type == RESPValueType::Integer )
                    reply._integer = value._integer;
                else
                    reply._result = ServiceStoreResult::Invalid; // 정수가 아닌 값이거나 범위를 넘었다
                return;
            }
            if ( step != Internal::kStepFourth )
                return; // MULTI 와 QUEUED 의 답이다
            const bool bExecuted = value._type == RESPValueType::Array && value._listElement.size() == 2;
            if ( bExecuted == false || value._listElement[1]._type != RESPValueType::Integer )
            {
                reply._result = ServiceStoreResult::Invalid;
                return;
            }
            reply._integer = value._listElement[1]._integer;
        }

        /** @brief WATCH · GET 뒤 셈에 남은 만큼만 빼는 MULTI · INCRBY · EXEC 의 답입니다. 뺄 것이 없으면(없는 키 · 0 이하) UNWATCH 로 끝냅니다. */
        static void readDecrementClamped( RESPCacheStore& self, Operation& operation, uint32 step, const RESPValue& value )
        {
            CacheReply& reply = operation._reply;
            if ( step == Internal::kStepFirst ) // WATCH 의 답이다. 지켜보지 못하면 읽기와 빼기가 한 덩어리가 아니다
            {
                if ( value.isText( "OK" ) == false )
                    reply._result = ServiceStoreResult::Invalid;
                return;
            }
            if ( step == Internal::kStepSecond ) // GET 의 답이다. 셈에 남은 만큼만 뺀다
            {
                int64 current = 0;
                if ( reply._result == ServiceStoreResult::Ok && value.isNull() )
                    reply._result = ServiceStoreResult::NotFound; // 없는 키는 만들지 않는다
                else if ( reply._result == ServiceStoreResult::Ok && value.tryReadIntegerText( current ) == false )
                    reply._result = ServiceStoreResult::Invalid; // 정수가 아닌 값이거나 다른 종류의 키(WRONGTYPE)
                const int64 taken = current < operation._request._delta ? current : operation._request._delta;
                if ( reply._result != ServiceStoreResult::Ok || taken <= 0 )
                {
                    reply._integer = current; // 뺄 것이 없다 — 0 이하인 셈은 그대로 둔다
                    self.sendCommand( operation, RESPCommand{ "UNWATCH" }, Internal::kStepCompareUnwatch );
                }
                else
                {
                    // `INCRBY` 는 만료를 건드리지 않는다. 그 사이 다른 곳이 셈을 바꿨으면 EXEC 가 널이라 넘치게 빼지 않는다.
                    self.sendCommand( operation, RESPCommand{ "MULTI" }, Internal::kStepCompareMulti );
                    self.sendCommand( operation, RESPCommand{ "INCRBY" }.addText( self.makeKey( operation._request._key ) ).addInteger( -taken ), Internal::kStepCompareWrite );
                    self.sendCommand( operation, RESPCommand{ "EXEC" }, Internal::kStepCompareExec );
                }
                self.resumeAfterWatch( operation );
                return;
            }
            if ( step != Internal::kStepCompareExec )
                return;
            const bool bWritten = value._type == RESPValueType::Array && value._listElement.size() == 1 && value._listElement[0]._type == RESPValueType::Integer;
            if ( value.isNull() )
                reply._result = ServiceStoreResult::Conflict; // WATCH 뒤에 다른 곳에서 셈을 바꿨다 — 부른 쪽이 다시 맡긴다
            else if ( bWritten == false )
                reply._result = ServiceStoreResult::Invalid;
            else
                reply._integer = value._listElement[0]._integer;
        }

        static void readScoreSet( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            if ( value._type != RESPValueType::Integer )
                operation._reply._result = ServiceStoreResult::Invalid; // WRONGTYPE
        }

        static void readScoreAdd( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            int64 score = 0;
            if ( value.tryReadIntegerText( score ) == false )
            {
                operation._reply._result = ServiceStoreResult::Invalid;
                return;
            }
            operation._reply._integer = score;
            operation._reply._score   = score;
        }

        /** @brief ZREVRANK(첫 단계)와 ZSCORE(둘째 단계)의 답입니다. 앞 단계가 실패했으면 뒤 답은 보지 않습니다. */
        static void readScoreRank( RESPCacheStore&, Operation& operation, uint32 step, const RESPValue& value )
        {
            CacheReply& reply = operation._reply;
            if ( reply._result != ServiceStoreResult::Ok )
                return;
            if ( value.isNull() )
            {
                reply._result = ServiceStoreResult::NotFound;
                return;
            }
            if ( step == Internal::kStepFirst )
            {
                if ( value._type == RESPValueType::Integer )
                    reply._integer = value._integer;
                else
                    reply._result = ServiceStoreResult::Invalid; // WRONGTYPE
                return;
            }
            int64 score = 0;
            if ( value.tryReadIntegerText( score ) )
                reply._score = score;
            else
                reply._result = ServiceStoreResult::Invalid;
        }

        static void readScoreRange( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            CacheReply& reply = operation._reply;
            if ( value._type != RESPValueType::Array || value._listElement.size() % 2 != 0 )
            {
                reply._result = ServiceStoreResult::Invalid;
                return;
            }
            for ( size_t index = 0; index < value._listElement.size(); index += 2 )
            {
                CacheReply::ScoredMember& member = reply._listMember.emplace_back();
                member._member                   = string( value._listElement[index].getText() );
                if ( value._listElement[index + 1].tryReadIntegerText( member._score ) == false )
                {
                    reply._result = ServiceStoreResult::Invalid;
                    reply._listMember.clear();
                    return;
                }
            }
        }

        static void readPublish( RESPCacheStore&, Operation& operation, uint32, const RESPValue& value )
        {
            if ( value._type == RESPValueType::Integer )
                operation._reply._integer = value._integer;
            else
                operation._reply._result = ServiceStoreResult::Invalid;
        }

        static const Row& getRow( CacheOperation operation )
        {
            static constexpr EnumArray<CacheOperation, Row> kArrRow = EnumArray<CacheOperation, Row>::makeKeyed( {
                {             CacheOperation::Get,                     { &OperationOps::sendGet, &OperationOps::readGet }},
                {             CacheOperation::Set,                     { &OperationOps::sendSet, &OperationOps::readSet }},
                {           CacheOperation::Erase,          { &OperationOps::sendErase, &OperationOps::readChangedCount }},
                {   CacheOperation::CompareAndSet,    { &OperationOps::sendWatchedGet, &OperationOps::readCompareAndSet }},
                { CacheOperation::CompareAndErase,  { &OperationOps::sendWatchedGet, &OperationOps::readCompareAndErase }},
                {       CacheOperation::Increment,         { &OperationOps::sendIncrement, &OperationOps::readIncrement }},
                {CacheOperation::DecrementClamped, { &OperationOps::sendWatchedGet, &OperationOps::readDecrementClamped }},
                {          CacheOperation::Expire,         { &OperationOps::sendExpire, &OperationOps::readChangedCount }},
                {        CacheOperation::ScoreSet,           { &OperationOps::sendScoreSet, &OperationOps::readScoreSet }},
                {        CacheOperation::ScoreAdd,           { &OperationOps::sendScoreAdd, &OperationOps::readScoreAdd }},
                {     CacheOperation::ScoreRemove,    { &OperationOps::sendScoreRemove, &OperationOps::readChangedCount }},
                {       CacheOperation::ScoreRank,         { &OperationOps::sendScoreRank, &OperationOps::readScoreRank }},
                {      CacheOperation::ScoreRange,       { &OperationOps::sendScoreRange, &OperationOps::readScoreRange }},
                {         CacheOperation::Publish,             { &OperationOps::sendPublish, &OperationOps::readPublish }},
            } );
            return kArrRow[operation];
        }
    };

    RESPCacheStore::RESPCacheStore( ClockReference clock )
        : _clock{ clock }
        , _streamEvents{ *this }
        , _settings{}
        , _transportSettings{}
        , _mutex{}
        , _commandConnection{ false, clock }
        , _subscribeConnection{ true, clock }
        , _messageBuffer{}
        , _listChannel{}
        , _listOperation{}
        , _transport{}
        , _tlsContext{}
        , _subscribeActivityTime{ 0 }
        , _requestIDAllocator{}
        , _blockingRequestID{ 0 }
        , _bInitialized{ SW_FALSE }
        , _bShutdown{ SW_FALSE }
    {
    }

    RESPCacheStore::~RESPCacheStore()
    {
        shutdown();
    }

    expected<void> RESPCacheStore::initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const Desc& settings,
                                               unique_ptr<ITLSContext> tlsContext )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        if ( transport == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "RESP store needs a stream transport" } );
        if ( settings._endpoint._address.isValid() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "RESP store needs a host:port endpoint" } );
        // TLS 는 연결이 받는 문맥(`beginConnect` 의 `pTLSContext`)으로만 켜진다 — TLS 를 청한 엔드포인트가 문맥 없이 오면 AUTH 비밀번호가 평문으로 나갈 수 있어 시작에서 멈춘다
        if ( settings._endpoint._bTLS == SW_TRUE && tlsContext == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "RESP store: the endpoint asks for TLS but no TLS context was given" } );
        // 사용자 이름만 있고 비밀번호가 없으면 AUTH 가 나가지 않아 인증 없이 붙는다 — 설정을 받는 이 자리에서 멈춘다
        if ( settings._endpoint._userName.empty() == false && settings._password.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "RESP store: user= needs the password, AUTH is not sent without it" } );
        _settings.set( settings );
        _transportSettings.set( transportSettings );
        _transport.set( std::move( transport ) );
        _tlsContext.set( std::move( tlsContext ) );
        if ( _transport->initialize( &_streamEvents, _transportSettings.get() ) == false )
        {
            _transport.reset();
            _settings.reset();
            _transportSettings.reset();
            _tlsContext.reset();
            return unexpected( Error{ Error::Type::InvalidArgument, "RESP store could not start its stream transport" } );
        }
        _bInitialized = SW_TRUE;
        scoped_lock<mutex> lock{ _mutex };
        (void)ensureCommandConnection(); // 연결 실패는 물러섬 뒤 다음 요청이 다시 시도한다
        return {};
    }

    uint64 RESPCacheStore::submit( const CacheRequest& request )
    {
        const uint64 requestID      = _requestIDAllocator.allocate();
        Operation&   operation      = _listOperation.emplace_back();
        operation._request          = request;
        operation._reply._requestID = requestID;
        operation._reply._operation = request._operation;
        if ( _bInitialized == SW_FALSE || _bShutdown == SW_TRUE )
        {
            finishOperation( operation, ServiceStoreResult::Unavailable );
            return requestID;
        }
        if ( request.isWellFormed() == false )
        {
            finishOperation( operation, ServiceStoreResult::Invalid );
            return requestID;
        }
        if ( request._operation == CacheOperation::ScoreRange && request._count <= 0 )
        {
            finishOperation( operation, ServiceStoreResult::Ok );
            return requestID;
        }
        // 비교 후 쓰기가 GET 답을 기다리는 동안은 내보내지 않는다. 막힘이 풀리면 `sendDeferredOperations` 가 맡긴 순서대로 보낸다.
        if ( _blockingRequestID == 0 )
            sendOperation( operation );
        return requestID;
    }

    int32 RESPCacheStore::pollReplies( vector<CacheReply>& outListReply )
    {
        if ( _bInitialized == SW_TRUE && _bShutdown == SW_FALSE )
        {
            pollTransport();
            vector<RESPConnection::ReplyRecord> listRecord;
            {
                scoped_lock<mutex> lock{ _mutex };
                _commandConnection.takeReplyRecords( listRecord );
            }
            for ( const RESPConnection::ReplyRecord& record : listRecord )
            {
                Operation* pOperation = findOperation( record._tag._requestID );
                if ( pOperation == nullptr || pOperation->_bDone == SW_TRUE )
                    continue;
                if ( record._bFailed == SW_TRUE )
                    failOperation( *pOperation );
                else
                    handleReply( *pOperation, record._tag._step, record._value );
            }
            abortTimedOutRequests();
        }
        int32 replyCount = 0;
        while ( _listOperation.empty() == false && _listOperation.front()._bDone == SW_TRUE )
        {
            outListReply.push_back( std::move( _listOperation.front()._reply ) );
            _listOperation.pop_front();
            ++replyCount;
        }
        return replyCount;
    }

    void RESPCacheStore::subscribe( string_view channel )
    {
        const bool bCannotSubscribe = _bInitialized == SW_FALSE || _bShutdown == SW_TRUE || CacheRequest::isValidKey( channel ) == false;
        if ( bCannotSubscribe )
            return;
        // 확인을 기다리지 않는다 — 서비스 틱이 부르는 길이라(채팅 채널 입장 · 퇴장이 버스 주제를 바꾼다) 기다리면 모든 서비스가 시한까지 선다.
        // 확인은 펌프가 받고, 오지 않으면 `maintainSubscribeConnection` 이 시한에 연결을 끊어 채널을 다시 구독한다. 확인 전에 발행된 메시지는 못 받는다(배달은 최대 한 번).
        // 채널 목록은 다시 연결할 때 잠금 아래에서 다시 구독하며 읽는다(`ensureSubscribeConnection`) — 고치는 것도 잠금 아래에서 한다.
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        // 이미 구독한 채널이면 정렬 · 중복 제거 뒤 개수가 그대로다(채널은 수십 이하, 다시 구독하는 순서는 상관없다).
        const size_t channelCount = _listChannel.size();
        _listChannel.emplace_back( channel );
        VectorUtil::sortUnique( _listChannel );
        if ( _listChannel.size() == channelCount )
            return;
        if ( _subscribeConnection.getState() == NetConnectionState::Disconnected )
            (void)ensureSubscribeConnection(); // 열리면 모든 채널을 다시 구독한다. 이 채널도 포함한다
        else
            sendSubscribeCommand( RESPCommand{ "SUBSCRIBE" }.addText( makeKey( channel ) ) );
    }

    void RESPCacheStore::unsubscribe( string_view channel )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( VectorUtil::removeSingle( _listChannel, channel ) == 0 )
            return;
        if ( _subscribeConnection.getState() == NetConnectionState::Disconnected )
            return;
        sendSubscribeCommand( RESPCommand{ "UNSUBSCRIBE" }.addText( makeKey( channel ) ) ); // 확인은 `subscribe` 와 같이 기다리지 않는다
    }

    int32 RESPCacheStore::pollMessages( vector<CacheMessage>& outListMessage )
    {
        if ( _bInitialized == SW_TRUE && _bShutdown == SW_FALSE )
        {
            pollTransport();
            vector<RESPValue> listValue;
            {
                const ScopedDeferredLog deferredLog;
                scoped_lock<mutex>      lock{ _mutex };
                if ( _listChannel.empty() == false )
                    maintainSubscribeConnection();
                _subscribeConnection.takePushValues( listValue );
            }
            for ( const RESPValue& value : listValue )
            {
                handlePushValue( value );
            }
        }
        return static_cast<int32>( _messageBuffer.takeAll( outListMessage ) );
    }

    void RESPCacheStore::shutdown()
    {
        if ( _bInitialized == SW_FALSE || _bShutdown == SW_TRUE )
            return;
        _bShutdown = SW_TRUE;
        {
            scoped_lock<mutex> lock{ _mutex };
            _commandConnection.closeForShutdown( *_transport.get() );
            _subscribeConnection.closeForShutdown( *_transport.get() );
        }
        for ( Operation& operation : _listOperation )
        {
            if ( operation._bDone == SW_FALSE )
                failOperation( operation );
        }
        _transport->shutdown(); // 콜백이 우리 락을 잡으므로 락 밖에서 호출한다
        {
            scoped_lock<mutex> lock{ _mutex };
            _listChannel.clear();
        }
        _messageBuffer.clear();
        _blockingRequestID = 0;
    }

    void RESPCacheStore::handleOpened( StreamConnectionHandle handle, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( _commandConnection.handleOpened( *_transport.get(), handle ) == false )
            (void)_subscribeConnection.handleOpened( *_transport.get(), handle );
    }

    void RESPCacheStore::handleReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( _commandConnection.handleReceived( *_transport.get(), handle, pData, size ) )
            return;
        if ( _subscribeConnection.handleReceived( *_transport.get(), handle, pData, size ) )
            _subscribeActivityTime = _clock.now();
    }

    void RESPCacheStore::handleClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( _commandConnection.handleClosed( handle, reason ) == false )
            (void)_subscribeConnection.handleClosed( handle, reason );
    }

    void RESPCacheStore::pollTransport()
    {
        if ( _transportSettings->_ioThreadCount == 0 )
            (void)_transport->pollIO( 0 );
    }

    RESPCacheStore::Operation* RESPCacheStore::findOperation( uint64 requestID )
    {
        if ( _listOperation.empty() )
            return nullptr;
        const uint64 firstRequestID = _listOperation.front()._reply._requestID;
        if ( requestID < firstRequestID || requestID - firstRequestID >= _listOperation.size() )
            return nullptr;
        return &_listOperation[static_cast<size_t>( requestID - firstRequestID )];
    }

    void RESPCacheStore::sendDeferredOperations()
    {
        for ( Operation& operation : _listOperation )
        {
            if ( _blockingRequestID != 0 )
                return;
            if ( operation._bDone == SW_TRUE || operation._bSent == SW_TRUE )
                continue;
            sendOperation( operation );
        }
    }

    void RESPCacheStore::sendOperation( Operation& operation )
    {
        operation._bSent  = SW_TRUE;
        operation._sentAt = _clock.now();
        bool bConnected   = false;
        {
            scoped_lock<mutex> lock{ _mutex };
            bConnected = ensureCommandConnection();
        }
        if ( bConnected == false )
        {
            finishOperation( operation, ServiceStoreResult::Unavailable ); // 백오프 중이므로 기다리게 하지 않는다
            return;
        }
        OperationOps::getRow( operation._request._operation )._send( *this, operation, makeKey( operation._request._key ) );
    }

    void RESPCacheStore::sendCommand( Operation& operation, const RESPCommand& command, uint32 step )
    {
        if ( operation._bDone == SW_TRUE )
            return;
        bool bSent = false;
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ _mutex };
            bSent = _commandConnection.sendCommand( *_transport.get(), command, RESPConnection::CommandTag{ operation._reply._requestID, step } );
        }
        if ( bSent )
            ++operation._awaitingReplyCount;
        else
            failOperation( operation );
    }

    void RESPCacheStore::handleReply( Operation& operation, uint32 step, const RESPValue& value )
    {
        --operation._awaitingReplyCount;
        OperationOps::getRow( operation._request._operation )._readReply( *this, operation, step, value );
        if ( operation._awaitingReplyCount == 0 && operation._bDone == SW_FALSE )
            operation._bDone = SW_TRUE;
    }

    void RESPCacheStore::resumeAfterWatch( const Operation& operation )
    {
        // 이 요청의 명령은 모두 전송됐으므로 뒤 요청이 이어서 나가도 WATCH 사이에 끼지 않는다.
        if ( _blockingRequestID != operation._reply._requestID )
            return;
        _blockingRequestID = 0;
        sendDeferredOperations();
    }

    void RESPCacheStore::finishOperation( Operation& operation, ServiceStoreResult result )
    {
        operation._reply._result      = result;
        operation._awaitingReplyCount = 0;
        operation._bDone              = SW_TRUE;
    }

    void RESPCacheStore::failOperation( Operation& operation )
    {
        accessValue( operation._reply ).secureZero();
        operation._reply._listMember.clear();
        finishOperation( operation, ServiceStoreResult::Unavailable );
        if ( _blockingRequestID == operation._reply._requestID )
        {
            _blockingRequestID = 0;
            if ( _bShutdown == SW_FALSE )
                sendDeferredOperations();
        }
    }

    bool RESPCacheStore::ensureCommandConnection()
    {
        if ( _commandConnection.getState() != NetConnectionState::Disconnected )
            return true;
        return beginConnection( _commandConnection );
    }

    bool RESPCacheStore::ensureSubscribeConnection()
    {
        if ( _subscribeConnection.getState() != NetConnectionState::Disconnected )
            return true;
        if ( beginConnection( _subscribeConnection ) == false )
            return false;
        _subscribeActivityTime = _clock.now();
        // 새 연결에는 구독이 없으므로 채널을 모두 다시 구독한다. 끊긴 동안의 메시지는 받지 못하며, 배달은 최대 한 번이다.
        for ( const string& channel : _listChannel )
        {
            sendSubscribeCommand( RESPCommand{ "SUBSCRIBE" }.addText( makeKey( channel ) ) ); // 연결 중이라 모아 둔다
        }
        return true;
    }

    void RESPCacheStore::maintainSubscribeConnection()
    {
        if ( _subscribeConnection.getState() != NetConnectionState::Disconnected )
        {
            const Duration silent = _clock.now() - _subscribeActivityTime;
            if ( _subscribeConnection.getAwaitingCount() == 0 )
            {
                if ( silent >= RESPCacheStoreInternal::kSubscribePingPeriod )
                    sendSubscribeCommand( RESPCommand{ "PING" } ); // 구독 중에도 받는 명령이다(RESP2 의 답은 `pong` 배열)
            }
            else if ( silent > _settings->_endpoint._timeout )
            {
                _subscribeConnection.abort( *_transport.get(), "subscription commands timed out" );
            }
        }
        (void)ensureSubscribeConnection(); // 연결 실패는 물러섬 뒤 다음 펌프가 다시 시도한다
    }

    void RESPCacheStore::sendSubscribeCommand( const RESPCommand& command )
    {
        if ( _subscribeConnection.getAwaitingCount() == 0 )
            _subscribeActivityTime = _clock.now(); // 답을 기다리기 시작한다
        (void)_subscribeConnection.sendCommand( *_transport.get(), command, RESPConnection::CommandTag{} );
    }

    void RESPCacheStore::abortTimedOutRequests()
    {
        const Duration             timeout  = _settings->_endpoint._timeout;
        const MonotonicNanoseconds now      = _clock.now();
        bool                       bExpired = false;
        for ( const Operation& operation : _listOperation )
        {
            if ( operation._bDone == SW_TRUE || operation._bSent == SW_FALSE )
                continue;
            bExpired = now - operation._sentAt > timeout;
            break; // 답은 보낸 순서대로 오므로 가장 오래된 것만 보면 된다
        }
        if ( bExpired == false )
            return;
        vector<RESPConnection::ReplyRecord> listRecord;
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ _mutex };
            _commandConnection.abort( *_transport.get(), "request timed out" );
            _commandConnection.takeReplyRecords( listRecord );
        }
        for ( const RESPConnection::ReplyRecord& record : listRecord )
        {
            Operation* pOperation = findOperation( record._tag._requestID );
            if ( pOperation != nullptr && pOperation->_bDone == SW_FALSE )
                failOperation( *pOperation );
        }
    }

    void RESPCacheStore::handlePushValue( const RESPValue& value )
    {
        if ( value._listElement.size() < 3 ) // 연결이 `message` 배열만 넘긴다
            return;
        const string_view channel = value._listElement[1].getText();
        if ( StringUtil::startsWith( channel, _settings->_endpoint._keyPrefix ) == false )
            return;
        _messageBuffer.push( CacheMessage{} );
        CacheMessage& message    = _messageBuffer.getLast();
        message._channel         = string( channel.substr( _settings->_endpoint._keyPrefix.size() ) );
        const SecretBuffer& body = value._listElement[2]._bytes;
        accessBytes( message ).assign( body.data(), body.size() );
    }

    string RESPCacheStore::makeKey( string_view key ) const
    {
        string prefixed = _settings->_endpoint._keyPrefix;
        prefixed.append( key.data(), key.size() );
        return prefixed;
    }

    RESPCommand RESPCacheStore::makeSetCommand( const CacheRequest& request, string_view key )
    {
        RESPCommand command{ "SET" };
        command.addText( key ).addBytes( accessValue( request ).reveal() );
        if ( request._ttl > Duration::zero() )
            command.addText( "PX" ).addInteger( RESPCacheStoreInternal::toExpireMilliseconds( request._ttl ) ); // RESP `PX` · `PEXPIRE` 는 정수 밀리초다
        return command;
    }

    bool RESPCacheStore::beginConnection( RESPConnection& connection )
    {
        if ( connection.canConnect() == false )
            return false;
        const optional<RESPCommand> authCommand = makeAuthCommand();
        return connection.beginConnect( *_transport.get(), _settings->_endpoint._address, _tlsContext.get().get(), authCommand.findValue(), _settings->_maxBackoff );
    }

    optional<RESPCommand> RESPCacheStore::makeAuthCommand() const
    {
        if ( _settings->_password.empty() )
            return nullopt;
        RESPCommand command{ "AUTH" };
        if ( _settings->_endpoint._userName.empty() == false )
            command.addText( _settings->_endpoint._userName );
        command.addText( _settings->_password.reveal() );
        return optional<RESPCommand>{ std::move( command ) };
    }
} // namespace sw
