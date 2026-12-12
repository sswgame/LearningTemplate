#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallClient.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallWire.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <cmath>
#include <limits>

namespace sw
{
    RemoteCallClient::RemoteCallClient()
        : _targets{}
        , _rejections{}
        , _messageWriter{}
        , _pPeers{ nullptr }
        , _pRouter{ nullptr }
        , _invokedCount{ 0 }
        , _sequenceAllocator{}
        , _targetSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &RemoteCallClient::releaseTarget, this ) }
    {
    }

    Subscription RemoteCallClient::registerTarget( uint32 targetID, const TypeInfo& type, void* pInstance )
    {
        if ( pInstance == nullptr || _targets.findTarget( targetID ) != nullptr )
        {
            SW_LOG_ERROR_ID( "RemoteCall.ClientTargetRefused", "Remote call target %# (%#) was not registered - the instance is null or the id is already taken", targetID, type._name.c_str() );
            return Subscription{};
        }
        if ( _targets.validateRemoteCallContract( type, FunctionNetRole::Client ) == false )
            return Subscription{};
        _targets._mapTarget[targetID] = RemoteCallTargets::Target{ &type, pInstance, 0 };
        return _targetSubscriptions.issue( RemoteCallWire::toRegistrationID( targetID ) );
    }

    void RemoteCallClient::releaseTarget( uint64 registrationID )
    {
        _targets._mapTarget.erase( RemoteCallWire::fromRegistrationID( registrationID ) );
    }

    uint32 RemoteCallClient::callServer( uint32 targetID, const TypeInfo& type, string_view functionName, const vector<ReflectedValue>& listCallArgument )
    {
        const FunctionInfo*               pFunction       = RemoteCallWire::findFunction( type, functionName );
        const bool                        bServerFunction = pFunction != nullptr && RemoteCallWire::isRoleReceivedBy( pFunction->_metadata->_netRole, NetPeerRole::Server );
        const uint32                      sequence        = _sequenceAllocator.getNextValue();
        NetChannelKind                    channel         = NetChannelKind::ReliableOrdered;
        const bool                        bWritable       = _pPeers != nullptr && bServerFunction;
        const RemoteCallWire::WriteResult written =
            bWritable ? RemoteCallWire::writeCall( _messageWriter, sequence, targetID, RemoteCallWire::getWorldGeneration( _pRouter ), *pFunction, listCallArgument, channel ) : RemoteCallWire::WriteResult::BadArgument;
        if ( written == RemoteCallWire::WriteResult::BadArgument )
        {
            SW_LOG_ERROR_ID( "RemoteCall.ServerCallRefused", "Remote call to %#::%# was not sent - no such Server function, too many arguments, or an argument does not fit its parameter",
                             type._name.c_str(), functionName );
            return 0;
        }
        static_cast<void>( _sequenceAllocator.allocate() ); // 보내려 쓴 호출만 번호를 쓴다(위에서 미리 본 `sequence` 와 같은 값)
        if ( written == RemoteCallWire::WriteResult::TooLarge )
        {
            SW_LOG_ERROR_ID( "RemoteCall.ServerCallTooLarge", "Remote call %# is %# bytes - an unreliable call must fit one %#-byte message", functionName, _messageWriter.getByteCount(),
                             NetConnection::kMaxSingleMessageSize );
            return 0;
        }
        return _messageWriter.send( *_pPeers, NetSendTarget::peers() ) > 0 ? sequence : 0; // 채널은 `writeCall` 이 시작에서 골랐다
    }

    uint64 RemoteCallClient::readHoldKey( NetRemoteCallMessage::Call, BitReader& body ) const
    {
        return RemoteCallWire::readTargetID( body );
    }

    NetHandleResult RemoteCallClient::receive( NetRemoteCallMessage::Call, const NetMessageContext& context, BitReader& body )
    {
        RemoteCallWire::CallHead call;
        if ( RemoteCallWire::readHead( body, call ) == false )
            return NetHandleResult::Malformed;
        const bool                       bOtherWorld = call.isFromOtherWorld( RemoteCallWire::getWorldGeneration( _pRouter ) );
        const RemoteCallTargets::Target* pTarget     = bOtherWorld ? nullptr : _targets.findTarget( call._targetID );
        // 대상이 아직 서지 않았다(씬 로드 · 스폰 복제보다 먼저 왔다) — 신뢰 호출은 라우터가 보류한다. 비신뢰는 늦으면 쓸모가 없어 버린다.
        const bool bEarlierWorld  = bOtherWorld && ( _pRouter == nullptr || _pRouter->isLaterWorld( call._worldGeneration ) == false ); // 뒤 월드의 것이면 그 씬이 설 때까지 기다린다
        const bool bTargetPending = pTarget == nullptr && bEarlierWorld == false;
        if ( bTargetPending && context._channel == NetChannelKind::ReliableOrdered )
            return NetHandleResult::NotReady;
        const FunctionInfo* pFunction = pTarget != nullptr ? _targets.findFunctionByID( *pTarget->_pType, call._functionID )._pFunction : nullptr;
        if ( pFunction == nullptr || RemoteCallWire::isRoleReceivedBy( pFunction->_metadata->_netRole, NetPeerRole::Client ) == false )
        {
            // 클라이언트는 서버를 끊지 않는다 — 대상이 이미 사라졌을 수 있다(서버가 먼저 보냈다). 로그만 남긴다.
            SW_LOG_WARNING_ID( "RemoteCall.ClientCallDropped", "Remote call (function id %#) for target %# was dropped - no such target or Client function here", call._functionID, call._targetID );
            return NetHandleResult::Handled;
        }
        vector<ReflectedValue> listArgument;
        if ( RemoteCallWire::readArguments( body, call, *pFunction, listArgument ) != ReadResult::Read )
            return NetHandleResult::Malformed;
        if ( ReflectionInvoke::call( *pFunction, pTarget->_pInstance, listArgument ) != ReflectCallResult::Ok )
            return NetHandleResult::Malformed;
        ++_invokedCount;
        return NetHandleResult::Handled;
    }

    NetHandleResult RemoteCallClient::receive( NetRemoteCallMessage::Rejected, const NetMessageContext& context, const RemoteCallRejectedBody& body )
    {
        (void)context;
        RemoteCallRejectNotification notification;
        notification._sequence = body._sequence;
        notification._error    = body._error; // 등록 열거자 밖 까닭은 본문 읽기가 거절했다
        _rejections.push( notification );
        return NetHandleResult::Handled;
    }

    void RemoteCallClient::pollRejections( vector<RemoteCallRejectNotification>& outListNotification )
    {
        _rejections.moveAllTo( outListNotification );
    }
} // namespace sw
