#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallCodec.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct RemoteCallServerInternal
        {
            /** @brief @p mapBucket 에서 @p key 의 버킷(없으면 @p burstCount · @p refillInterval 로 만든다)을 하나 씁니다. 비었으면 false 입니다. */
            template <typename TKey>
            [[nodiscard]] static bool tryConsumeBucket( unordered_map<TKey, TokenBucket>& mapBucket, TKey key, int32 burstCount, Duration refillInterval, MonotonicNanoseconds now )
            {
                auto bucketIt = mapBucket.find( key );
                if ( bucketIt == mapBucket.end() )
                {
                    TokenBucket bucket;
                    bucket.initialize( burstCount, refillInterval, now );
                    bucketIt = mapBucket.emplace( key, bucket ).first;
                }
                return bucketIt->second.tryConsume( now );
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // RemoteCallTargets
    // ------------------------------------------------------------------------------
    const RemoteCallTargets::Target* RemoteCallTargets::findTarget( uint32 targetID ) const
    {
        const auto iter = _mapTarget.find( targetID );
        return iter != _mapTarget.end() ? &iter->second : nullptr;
    }

    uint32 RemoteCallTargets::getFunctionID( const FunctionInfo& function )
    {
        return function._hashName.getHash();
    }

    RemoteCallTargets::RemoteFunction RemoteCallTargets::findFunctionByID( const TypeInfo& type, uint32 functionID ) const
    {
        const FunctionTable& table = getOrCreateFunctionTable( type );
        const auto           iter  = table._mapFunction.find( functionID );
        return iter != table._mapFunction.end() ? iter->second : RemoteFunction{};
    }

    RemoteCallTargets::FunctionTable& RemoteCallTargets::getOrCreateFunctionTable( const TypeInfo& type ) const
    {
        const uint32   generation = TypeTableGeneration::getCurrent(); // 짓기 앞에서 읽는다 — 짓는 사이 바뀌면 다음 조회가 다시 짓는다
        FunctionTable& table      = _mapFunctionTable[&type];
        if ( table._typeTableGeneration == generation )
            return table;
        table                      = FunctionTable{};
        table._typeTableGeneration = generation;
        for ( const TypeInfo* pLevel : type.getTypeChain() )
        {
            for ( const FunctionInfo& function : pLevel->_listMethod )
            {
                const FunctionInfo* pValidator = function._metadata->hasFlag( FunctionMetadataFlag::Validate ) ? RemoteCallCodec::findValidator( type, function ) : nullptr;
                (void)table._mapFunction.emplace( getFunctionID( function ), RemoteFunction{ &function, pValidator } ); // 파생부터라 먼저 들어간 것이 이긴다
            }
        }
        return table;
    }

    bool RemoteCallTargets::validateRemoteCallContract( const TypeInfo& type, FunctionNetRole role )
    {
        FunctionTable& table = getOrCreateFunctionTable( type );
        if ( table._contractGeneration == table._typeTableGeneration )
            return true;
        bool bValid = true;
        for ( const TypeInfo* pLevel : type.getTypeChain() )
        {
            for ( const FunctionInfo& function : pLevel->_listMethod )
            {
                const bool bClientRole = role != FunctionNetRole::Server && function._metadata->_netRole == FunctionNetRole::Multicast;
                if ( function._metadata->_netRole != role && bClientRole == false )
                    continue;
                // 함수별 상한은 서버가 받는 호출에만 지킨다 — 다른 역할에 적은 상한은 아무도 지키지 않는다.
                if ( function._metadata->_maxCallsPerSecond > 0 && function._metadata->_netRole != FunctionNetRole::Server )
                {
                    SW_LOG_ERROR_ID( "RemoteCall.RateOnNonServerFunction", "Remote function %#::%# has MaxCallsPerSecond but is not a Server function - only the server enforces call rates",
                                     type._name.c_str(), function._name.c_str() );
                    bValid = false;
                }
                // 인자를 받는 서버 함수는 검증 짝이 있어야 한다 — 클라이언트가 고른 값이 검증 없이 서버 상태에 닿지 않는다.
                const bool bServerWithArguments = function._metadata->_netRole == FunctionNetRole::Server && function._listParameter.empty() == false;
                if ( bServerWithArguments && function._metadata->hasFlag( FunctionMetadataFlag::Validate ) == false )
                {
                    SW_LOG_ERROR_ID( "RemoteCall.ServerFunctionNotValidated",
                                     "Remote function %#::%# is a Server function with arguments but is not marked Validate - add Validate and a 'bool validate%#( same parameters )' FUNCTION()",
                                     type._name.c_str(), function._name.c_str(), function._name.c_str() );
                    bValid = false;
                }
                // 와이어는 이름 해시로 함수를 가리킨다 — 사슬에서 먼저 찾히는 함수가 이 함수(또는 같은 이름의 재정의)가 아니면 번호가 겹친 것이다.
                const RemoteFunction byID  = findFunctionByID( type, getFunctionID( function ) );
                const FunctionInfo*  pByID = byID._pFunction;
                if ( pByID == nullptr || pByID->_name != function._name )
                {
                    SW_LOG_ERROR_ID( "RemoteCall.FunctionIDCollision", "Remote function %#::%# has the same wire id (name hash) as %# - rename one of them", type._name.c_str(),
                                     function._name.c_str(), pByID != nullptr ? pByID->_name.c_str() : "nothing" );
                    bValid = false;
                }
                for ( const FunctionParameterInfo& parameter : function._listParameter )
                {
                    const RemoteCallCodec::ArgumentOps* pArgumentOps = RemoteCallCodec::findArgumentOps( parameter );
                    const bool                          bWire        = pArgumentOps == &RemoteCallCodec::kEnumArgument
                                                                         ? GameInstanceSubsystem::getSubsystem<TypeRegistry>().findEnum( parameter._pType->_pGetTypeName() ) != nullptr
                                                                         : pArgumentOps != nullptr;
                    // 서버가 받는 이름 인자(`hashed_string`)는 받은 글을 전역 이름 풀에 넣는다 — 풀은 지우지 않으므로 클라이언트가 고른 글마다 메모리가 영영 는다.
                    const bool bInternedFromClient = function._metadata->_netRole == FunctionNetRole::Server && parameter._pType->_builtinIndex == ReflectBuiltinIndex::khashed_string;
                    if ( bInternedFromClient )
                    {
                        SW_LOG_ERROR_ID( "RemoteCall.ServerNameArgument", "Remote function %#::%# takes hashed_string %# - a Server function takes a string (or an enum) so client text is not interned forever",
                                         type._name.c_str(), function._name.c_str(), parameter._name.c_str() );
                        bValid = false;
                        continue;
                    }
                    if ( bWire )
                        continue;
                    SW_LOG_ERROR_ID( "RemoteCall.ParameterNotWire", "Remote function %#::%# takes '%#' %# - remote arguments must be a string, number, bool or enum",
                                     type._name.c_str(), function._name.c_str(), parameter._typeName.c_str(), parameter._name.c_str() );
                    bValid = false;
                }
                if ( function._metadata->hasFlag( FunctionMetadataFlag::Validate ) == false )
                    continue;
                const FunctionInfo* pValidator      = RemoteCallCodec::findValidator( type, function );
                const bool          bReturnsBool    = pValidator != nullptr && pValidator->_pReturnType != nullptr && pValidator->_pReturnType->_pGetTypeName() == ReflectBuiltinInfo::getReflectTypeName<bool>();
                bool                bSameParameters = pValidator != nullptr && pValidator->_listParameter.size() == function._listParameter.size();
                for ( size_t index = 0; bSameParameters && index < function._listParameter.size(); ++index )
                {
                    bSameParameters = pValidator->_listParameter[index]._typeName == function._listParameter[index]._typeName;
                }
                if ( bReturnsBool && bSameParameters )
                    continue;
                SW_LOG_ERROR_ID( "RemoteCall.ValidatorMissing", "Remote function %#::%# is marked Validate but has no reflected 'bool validate%#( same parameters )' - add the FUNCTION() validator",
                                 type._name.c_str(), function._name.c_str(), function._name.c_str() );
                bValid = false;
            }
        }
        if ( bValid ) // 어긴 타입은 적지 않는다 — 다시 등록하면 다시 알린다
            table._contractGeneration = table._typeTableGeneration;
        return bValid;
    }

    // ------------------------------------------------------------------------------
    // RemoteCallServer
    // ------------------------------------------------------------------------------
    RemoteCallServer::RemoteCallServer()
        : _targets{}
        , _mapSession{}
        , _mapCallBucket{}
        , _mapRejectBucket{}
        , _mapFunctionCallBucket{}
        , _mapFunctionRate{}
        , _config{}
        , _stats{}
        , _messageWriter{}
        , _pPeers{ nullptr }
        , _pRouter{ nullptr }
        , _pClock{ []() -> MonotonicNanoseconds
    { return DeterministicRunUtil::getRunClock().now(); } } // 클라이언트의 호출은 프레임마다 온다 — 배속 실행에서 벽시계로 재면 정상 호출이 상한에 걸린다
        , _sessionSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &RemoteCallServer::releaseSessionTarget, this ) }
        , _targetSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &RemoteCallServer::releaseTarget, this ) }
    {
    }

    void RemoteCallServer::setClock( ClockFunction pClock )
    {
        SW_ASSERT( pClock != nullptr );
        _pClock = pClock;
    }

    bool RemoteCallServer::initialize( INetPeers* pPeers, const NetMessageRouter& router, const RemoteCallServerDesc& config )
    {
        if ( config._callBurstCount <= 0 || config._callRefillInterval <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "RemoteCall.RateLimitMissing", "Remote call server needs a call rate limit - burst %# and refill interval %# ms must both be positive (set them in the game data)",
                             config._callBurstCount, config._callRefillInterval.toMilliseconds() );
            return false;
        }
        _mapFunctionRate.clear();
        bool bRatesValid = true;
        for ( const RemoteCallFunctionRate& rate : config._listFunctionRate )
        {
            bRatesValid = addFunctionRate( rate ) && bRatesValid; // 틀린 줄을 한 번에 모두 알린다
        }
        if ( bRatesValid == false )
            return false;
        _pPeers  = pPeers;
        _pRouter = &router;
        _config  = config;
        _mapCallBucket.clear();
        _mapRejectBucket.clear();
        _mapFunctionCallBucket.clear();
        return true;
    }

    bool RemoteCallServer::addFunctionRate( const RemoteCallFunctionRate& rate )
    {
        const TypeInfo* const     pType           = GameInstanceSubsystem::getSubsystem<TypeRegistry>().findType( rate._typeName );
        const FunctionInfo* const pFunction       = pType != nullptr ? RemoteCallCodec::findFunction( *pType, rate._functionName.view() ) : nullptr;
        const bool                bServerFunction = pFunction != nullptr && RemoteCallCodec::isRoleReceivedBy( pFunction->_metadata->_netRole, NetPeerRole::Server );
        const bool                bUnlimited      = bServerFunction && pFunction->_metadata->_maxCallsPerSecond == 0;
        const bool                bUsable         = bUnlimited && rate._maxCallsPerSecond > 0;
        if ( bUsable && _mapFunctionRate.emplace( RemoteCallTargets::getFunctionID( *pFunction ), static_cast<uint32>( rate._maxCallsPerSecond ) ).second )
            return true;
        SW_LOG_ERROR_ID( "RemoteCall.FunctionRateRefused", "원격 함수 %#::%# 의 호출률 상한 %# 을 받지 않는다 — Server 함수가 아니거나, 1 미만이거나, 그 이름의 상한이 이미 있다(데이터의 다른 줄 · MaxCallsPerSecond)",
                         rate._typeName.c_str(), rate._functionName.c_str(), rate._maxCallsPerSecond );
        return false;
    }

    bool RemoteCallServer::tryConsumeFunctionCall( int32 connectionID, const FunctionInfo& function, MonotonicNanoseconds now )
    {
        const uint32 functionID     = RemoteCallTargets::getFunctionID( function );
        const auto   rateIt         = _mapFunctionRate.find( functionID );
        const uint32 callsPerSecond = rateIt != _mapFunctionRate.end() ? rateIt->second : function._metadata->_maxCallsPerSecond;
        if ( callsPerSecond == 0 )
            return true; // 함수 상한을 적지 않았다 — 연결 상한만 받는다(계약)
        // 한꺼번에 N 번, 그 뒤로 1 초에 N 번이다. 간격을 나노초로 나눠 밀리초로 버릴 때 상한이 N 보다 커지지 않게 한다.
        const Duration refillInterval = Duration::fromSeconds( 1 ) / static_cast<int64>( callsPerSecond );
        const int32    burstCount     = static_cast<int32>( MathUtil::min( callsPerSecond, static_cast<uint32>( std::numeric_limits<int32>::max() ) ) );
        return RemoteCallServerInternal::tryConsumeBucket( _mapFunctionCallBucket[connectionID], static_cast<uint64>( functionID ), burstCount, refillInterval, now );
    }

    Subscription RemoteCallServer::registerTarget( uint32 targetID, const TypeInfo& type, void* pInstance, int32 ownerConnectionID )
    {
        const bool bBadTarget = pInstance == nullptr || targetID == RemoteCallTargets::kSessionTargetID;
        if ( bBadTarget || _targets.findTarget( targetID ) != nullptr )
        {
            SW_LOG_ERROR_ID( "RemoteCall.ServerTargetRefused", "Remote call target %# (%#) was not registered - the instance is null, the id is the session id 0 or already taken", targetID,
                             type._name.c_str() );
            return Subscription{};
        }
        if ( _targets.validateRemoteCallContract( type, FunctionNetRole::Server ) == false )
            return Subscription{};
        _targets._mapTarget[targetID] = RemoteCallTargets::Target{ &type, pInstance, ownerConnectionID };
        return _targetSubscriptions.issue( RemoteCallCodec::toRegistrationID( targetID ) );
    }

    void RemoteCallServer::releaseTarget( uint64 registrationID )
    {
        _targets._mapTarget.erase( RemoteCallCodec::fromRegistrationID( registrationID ) );
    }

    Subscription RemoteCallServer::registerSessionTarget( int32 connectionID, const TypeInfo& type, void* pInstance )
    {
        if ( pInstance == nullptr || hasSessionTarget( connectionID ) )
        {
            SW_LOG_ERROR_ID( "RemoteCall.SessionTargetRefused", "Remote call session of connection %# (%#) was not registered - the instance is null or the connection already has one", connectionID,
                             type._name.c_str() );
            return Subscription{};
        }
        if ( _targets.validateRemoteCallContract( type, FunctionNetRole::Server ) == false )
            return Subscription{};
        _mapSession[connectionID] = RemoteCallTargets::Target{ &type, pInstance, connectionID };
        return _sessionSubscriptions.issue( RemoteCallCodec::toRegistrationID( static_cast<uint32>( connectionID ) ) );
    }

    void RemoteCallServer::releaseSessionTarget( uint64 registrationID )
    {
        _mapSession.erase( static_cast<int32>( RemoteCallCodec::fromRegistrationID( registrationID ) ) );
    }

    const RemoteCallTargets::Target* RemoteCallServer::findCallTarget( uint32 targetID, int32 connectionID ) const
    {
        if ( targetID != RemoteCallTargets::kSessionTargetID )
            return _targets.findTarget( targetID );
        const auto iter = _mapSession.find( connectionID );
        return iter != _mapSession.end() ? &iter->second : nullptr;
    }

    bool RemoteCallServer::callClient( uint32 targetID, string_view functionName, const vector<ReflectedValue>& listCallArgument )
    {
        return sendClientCall( _targets.findTarget( targetID ), targetID, functionName, listCallArgument );
    }

    bool RemoteCallServer::callSession( int32 connectionID, string_view functionName, const vector<ReflectedValue>& listCallArgument )
    {
        return sendClientCall( findCallTarget( RemoteCallTargets::kSessionTargetID, connectionID ), RemoteCallTargets::kSessionTargetID, functionName, listCallArgument );
    }

    bool RemoteCallServer::sendClientCall( const RemoteCallTargets::Target* pTarget, uint32 targetID, string_view functionName, const vector<ReflectedValue>& listCallArgument )
    {
        const FunctionInfo*                pFunction       = pTarget != nullptr ? RemoteCallCodec::findFunction( *pTarget->_pType, functionName ) : nullptr;
        const bool                         bClientFunction = pFunction != nullptr && RemoteCallCodec::isRoleReceivedBy( pFunction->_metadata->_netRole, NetPeerRole::Client );
        NetChannelType                     channel         = NetChannelType::ReliableOrdered;
        const bool                         bWritable       = _pPeers != nullptr && bClientFunction;
        const RemoteCallCodec::WriteResult written =
            bWritable ? RemoteCallCodec::writeCall( _messageWriter, 0, targetID, RemoteCallCodec::getWorldGeneration( *_pRouter ), *pFunction, listCallArgument, channel ) : RemoteCallCodec::WriteResult::BadArgument;
        if ( written == RemoteCallCodec::WriteResult::BadArgument )
        {
            SW_LOG_ERROR_ID( "RemoteCall.ClientCallRefused", "Remote call to client function '%#' on target %# was not sent - no such target or Client function, or an argument does not fit its parameter",
                             functionName, targetID );
            return false;
        }
        if ( written == RemoteCallCodec::WriteResult::TooLarge )
        {
            SW_LOG_ERROR_ID( "RemoteCall.ClientCallTooLarge", "Remote call to client function '%#' is %# bytes - an unreliable call must fit one %#-byte message", functionName,
                             _messageWriter.getByteCount(), NetConnection::kMaxSingleMessageSize );
            return false;
        }
        // `Multicast` 는 대상을 가진 모든 클라이언트가 받는다(언리얼 `NetMulticast`). 주인에게만 보내면 다른 클라이언트의 같은 대상이 끝내 부르지 못한다.
        // 세션 대상(id 0)은 연결마다 다른 객체라 주인에게만 간다. 채널은 `writeCall` 이 시작에서 골랐다.
        const bool          bMulticast = pFunction->_metadata->_netRole == FunctionNetRole::Multicast && targetID != RemoteCallTargets::kSessionTargetID;
        const NetSendTarget sendTarget = bMulticast ? NetSendTarget::all() : NetSendTarget::connection( pTarget->_ownerConnectionID );
        const int32         sentCount  = _messageWriter.send( *_pPeers, sendTarget );
        return sentCount > 0 || ( bMulticast && _pPeers->getConnectedCount() == 0 ); // 받을 클라이언트가 없는 멀티캐스트는 보낼 것이 없어 실패가 아니다
    }

    void RemoteCallServer::onMessageDeliveryFailed( int32 connectionID, uint8 /*type*/, uint64 key, NetDeliveryFailure reason )
    {
        // 보류를 선언한 종류는 호출 하나다
        ++_stats._deliveryFailedCount;
        SW_LOG_WARNING_ID( "RemoteCall.ClientCallDeliveryFailed", "Remote call for target %# never ran on connection %# (reason %#) - the target did not appear there", key, connectionID, static_cast<int32>( reason ) );
    }

    NetHandleResult RemoteCallServer::receive( NetMessageKey<NetRemoteCallInvokeMessage>, const NetMessageContext& context, const RemoteCallBody& call )
    {
        // 상한은 대상 · 함수 찾기 앞에서 본다 — 없는 대상 · 함수를 쏟아붓는 호출도 같은 버킷을 쓴다.
        const MonotonicNanoseconds now = _pClock();
        if ( RemoteCallServerInternal::tryConsumeBucket( _mapCallBucket, context._connectionID, _config._callBurstCount, _config._callRefillInterval, now ) == false )
        {
            ++_stats._rateLimitedCount;
            sendRejected( context._connectionID, call._sequence, RemoteCallError::RateLimited );
            return NetHandleResult::Handled;
        }
        const RemoteCallTargets::Target* pTarget =
            RemoteCallCodec::isFromOtherWorld( call, RemoteCallCodec::getWorldGeneration( *_pRouter ) ) ? nullptr : findCallTarget( call._targetID, context._connectionID );
        if ( pTarget == nullptr )
        {
            sendRejected( context._connectionID, call._sequence, RemoteCallError::UnknownTarget );
            return NetHandleResult::Handled;
        }
        // 주인이 아닌 연결의 호출은 남의 아바타를 움직이려는 것이다 — 결함이거나 조작이라 끊는다(언리얼 소유 연결 규칙).
        if ( pTarget->_ownerConnectionID != context._connectionID )
        {
            disconnectViolator( context._connectionID, call._functionID, "it does not own the target" );
            return NetHandleResult::Handled;
        }
        const RemoteCallTargets::RemoteFunction remoteFunction = _targets.findFunctionByID( *pTarget->_pType, call._functionID );
        const FunctionInfo*                     pFunction      = remoteFunction._pFunction;
        if ( pFunction == nullptr )
        {
            sendRejected( context._connectionID, call._sequence, RemoteCallError::UnknownFunction );
            return NetHandleResult::Handled;
        }
        if ( RemoteCallCodec::isRoleReceivedBy( pFunction->_metadata->_netRole, NetPeerRole::Server ) == false )
        {
            disconnectViolator( context._connectionID, call._functionID, "the function is not a Server function" );
            return NetHandleResult::Handled;
        }
        if ( pFunction->_metadata->hasFlag( FunctionMetadataFlag::Reliable ) && context._channel != NetChannelType::ReliableOrdered )
        {
            disconnectViolator( context._connectionID, call._functionID, "a Reliable function arrived on an unreliable channel" );
            return NetHandleResult::Handled;
        }
        if ( tryConsumeFunctionCall( context._connectionID, *pFunction, now ) == false )
        {
            ++_stats._rateLimitedCount;
            sendRejected( context._connectionID, call._sequence, RemoteCallError::RateLimited );
            return NetHandleResult::Handled;
        }
        if ( RemoteCallCodec::hasExtraArguments( call, *pFunction ) )
        {
            sendRejected( context._connectionID, call._sequence, RemoteCallError::ArgumentMismatch );
            return NetHandleResult::Handled;
        }
        vector<ReflectedValue> listArgument; // 함수 몸이 다시 부르거나 보내도(`callSession`) 이 호출의 인자는 그대로다
        if ( RemoteCallCodec::readArguments( call, *pFunction, listArgument ) != ReadResult::Read )
            return NetHandleResult::Malformed;
        if ( pFunction->_metadata->hasFlag( FunctionMetadataFlag::Validate ) )
        {
            // 짝은 등록이 확인했다(`validateRemoteCallContract`) — 여기서 없으면 등록 뒤 모듈이 바뀐 것이라 부르지 않는다.
            const FunctionInfo* pValidator = remoteFunction._pValidator;
            ReflectedValue      validatorResult;
            const bool          bCalled = pValidator != nullptr && ReflectionInvoke::call( *pValidator, pTarget->_pInstance, listArgument, &validatorResult ) == ReflectCallResult::Ok;
            if ( bCalled == false )
            {
                sendRejected( context._connectionID, call._sequence, RemoteCallError::ArgumentMismatch );
                return NetHandleResult::Handled;
            }
            const bool* pPassed = validatorResult.findValue<bool>();
            if ( pPassed == nullptr || *pPassed == false )
            {
                ++_stats._validationFailedCount;
                SW_LOG_WARNING_ID( "RemoteCall.ValidationFailed", "Remote call %# from connection %# failed its validator - disconnecting the connection", pFunction->_name.c_str(),
                                   context._connectionID );
                if ( _pPeers != nullptr )
                    _pPeers->disconnect( context._connectionID, NetLinger::none() );
                return NetHandleResult::Handled;
            }
        }
        if ( ReflectionInvoke::call( *pFunction, pTarget->_pInstance, listArgument ) != ReflectCallResult::Ok )
        {
            sendRejected( context._connectionID, call._sequence, RemoteCallError::ArgumentMismatch );
            return NetHandleResult::Handled;
        }
        ++_stats._invokedCount;
        return NetHandleResult::Handled;
    }

    void RemoteCallServer::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        _mapSession.erase( connectionID );
        _sessionSubscriptions.detach( RemoteCallCodec::toRegistrationID( static_cast<uint32>( connectionID ) ) ); // 같은 슬롯의 다음 연결을 옛 구독이 내리지 않게
        _mapCallBucket.erase( connectionID );
        _mapRejectBucket.erase( connectionID );
        _mapFunctionCallBucket.erase( connectionID ); // 연결마다 표가 따로라 다른 연결의 칸을 훑지 않는다
        for ( auto iter = _targets._mapTarget.begin(); iter != _targets._mapTarget.end(); )
        {
            if ( iter->second._ownerConnectionID != connectionID )
            {
                ++iter;
                continue;
            }
            _targetSubscriptions.detach( RemoteCallCodec::toRegistrationID( iter->first ) ); // 같은 번호의 다음 대상을 옛 구독이 내리지 않게
            iter = _targets._mapTarget.erase( iter );
        }
    }

    void RemoteCallServer::sendRejected( int32 connectionID, uint32 sequence, RemoteCallError error )
    {
        ++_stats._rejectedCount;
        if ( _pPeers == nullptr )
            return;
        // 거절 알림은 신뢰 채널을 쓰므로 작은 요청을 쏟아 신뢰 창을 채우는 증폭이 된다 — 호출과 같은 비율로만 답하고 넘치면 센다.
        if ( RemoteCallServerInternal::tryConsumeBucket( _mapRejectBucket, connectionID, _config._callBurstCount, _config._callRefillInterval, _pClock() ) == false )
        {
            ++_stats._rejectSuppressedCount;
            return;
        }
        RemoteCallRejectedBody body;
        body._sequence = sequence;
        body._error    = error;
        if ( _messageWriter.writeMessage<NetRemoteCallMessage::Table, NetRemoteCallRejectedMessage>( body ) )
            (void)_messageWriter.send( *_pPeers, NetSendTarget::connection( connectionID ) ); // 끊긴 연결이면 보낼 곳이 없다
    }

    void RemoteCallServer::disconnectViolator( int32 connectionID, uint32 functionID, const utf8* pWhy )
    {
        ++_stats._violationCount;
        SW_LOG_WARNING_ID( "RemoteCall.Violation", "Remote call (function id %#) from connection %# was refused (%#) - disconnecting the connection", functionID, connectionID, pWhy );
        if ( _pPeers != nullptr )
            _pPeers->disconnect( connectionID, NetLinger::none() );
    }
} // namespace sw
