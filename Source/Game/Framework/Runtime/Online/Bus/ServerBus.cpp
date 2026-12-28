#include "pch.h"

#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"

#include "Core/Log/LogOnce.h"
#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"

namespace sw
{
    namespace
    {
        const utf8* describeReadResult( const ServerBusReadResult result )
        {
            switch ( result )
            {
                case ServerBusReadResult::Read:
                    return "read";
                case ServerBusReadResult::OtherTopic:
                    return "other topic";
                case ServerBusReadResult::VersionMismatch:
                    return "semantic version differs";
                case ServerBusReadResult::Unreadable:
                    return "a known field could not be read (unknown enumerator, changed type) or the bytes are broken";
                case ServerBusReadResult::OutOfRange:
                    return "a value is outside its declared range";
            }
            return "unknown";
        }
    } // namespace

    bool IServerBusTransport::isValidTopic( string_view topic )
    {
        return StringUtil::isTokenText( topic, kMaxTopicSize, "_." );
    }

    bool IServerBusTransport::validateMessage( string_view topic, const uint8* pData, int32 size )
    {
        const bool bValid = isValidTopic( topic ) && 0 <= size && size <= kMaxMessageSize && ( size == 0 || pData != nullptr );
        if ( bValid == false )
            SW_LOG_WARNING_ID( "ServerBus.InvalidMessage", "Dropped a bus message: topic '%#' size %#", topic, size );
        return bValid;
    }

    bool IServerBusTransport::validateSubscription( string_view topic )
    {
        if ( isValidTopic( topic ) )
            return true;
        SW_LOG_WARNING_ID( "ServerBus.InvalidTopic", "Ignored a bus subscription to an invalid topic '%#'", topic );
        return false;
    }

    const SerializeContext& MixedBuildCodec::getReadContext()
    {
        static const SerializeContext s_context = []
        {
            SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Snapshot );
            context.setSkipUnknownProperties( true );
            context.setSkipUnreadableProperties( false );
            return context;
        }();
        return s_context;
    }

    void MixedBuildCodec::logEncodeFailure( const hashed_string& typeFullyQualifiedName, uint32 version, bool bInRange )
    {
        SW_LOG_ERROR_ID( "ServerBus.EncodeFailed", "%# (version %#) is not written: %#", typeFullyQualifiedName.c_str(), version, bInRange ? "a field has no binary handler" : "a value is out of its declared range" );
    }

    ServerBusReadLog::ServerBusReadLog( MetricRegistry& registry )
        : _pRejected{ registry.registerCounter( "server_bus_rejected_total", "Server bus messages this process could not read (semantic version, unknown field, range)" ) }
    {
        // 이름이 고정이라 거절은 같은 이름을 다른 종류로 올린 조립 실수뿐이다 — 세지 않고 서지 않는다.
        if ( _pRejected == nullptr )
            reportFatalError( "ServerBusReadLog could not register server_bus_rejected_total (the name is taken by another metric kind)" );
    }

    void ServerBusReadLog::recordRejected( const hashed_string& typeFullyQualifiedName, string_view topic, ServerBusReadResult result, uint32 readVersion ) const
    {
        _pRejected->add(); // 지표는 매번 센다. 로그는 (타입, 결과, 받은 버전)마다 한 번이다
        const uint64 key = ( static_cast<uint64>( typeFullyQualifiedName.getHash() ) << 32 ) ^ ( static_cast<uint64>( result ) << 24 ) ^ readVersion;
        if ( LogOnce::tryClaim( LogOnceType::BusMessageRejected, key ) == false )
            return;
        SW_LOG_ERROR_ID( "ServerBus.MessageRejected", "Dropped a bus message on '%#' (%#, read version %#): %# - logged once per type, result and version", topic, typeFullyQualifiedName.c_str(), readVersion,
                         describeReadResult( result ) );
    }

    void ServerBusReadLog::recordTooLarge( const hashed_string& typeFullyQualifiedName, string_view topic, int32 byteCount )
    {
        SW_LOG_ERROR_ID( "ServerBus.MessageTooLarge", "Bus message %# on '%#' is %# bytes, over the %# byte limit - not published", typeFullyQualifiedName.c_str(), topic, byteCount, IServerBusTransport::kMaxMessageSize );
    }

    void ServerBusReadLog::recordInvalidTopic( const hashed_string& typeFullyQualifiedName, string_view topic )
    {
        SW_LOG_ERROR_ID( "ServerBus.PublishTopicInvalid", "버스 메시지 %# 를 발행하지 않았다: 주제 '%#' 가 규칙([0-9a-z_.], 1..%# B) 밖이다", typeFullyQualifiedName.c_str(), topic,
                         IServerBusTransport::kMaxTopicSize );
    }
} // namespace sw
