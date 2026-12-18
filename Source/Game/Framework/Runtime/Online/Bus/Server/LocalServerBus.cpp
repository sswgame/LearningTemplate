#include "pch.h"

#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"

namespace sw
{
    LocalServerBus::LocalServerBus( LocalServerBusHub* pHub, uint64 serverID )
        : _pHub{ pHub }
        , _serverID{ serverID }
        , _inboxID{ 0 }
        , _inboxSubscription{ pHub->registerInbox( _inboxID ) }
        , _sequenceAllocator{}
    {
    }

    LocalServerBus::~LocalServerBus() = default; // 받은편지함은 구독이 지운다

    void LocalServerBus::publish( string_view topic, const uint8* pData, int32 size )
    {
        const bool bValid = isValidTopic( topic ) && 0 <= size && size <= kMaxMessageSize && ( size == 0 || pData != nullptr );
        if ( bValid == false )
        {
            SW_LOG_WARNING_ID( "ServerBus.InvalidMessage", "Dropped a bus message: topic '%#' size %#", topic, size );
            return;
        }
        const ServerBusMessage message( vector<uint8>( pData, pData + size ), string{ topic }, _serverID, _sequenceAllocator.allocate() );
        (void)_pHub->deliver( message.getTopic(), [&message]()
        { return message; } ); // 받는 버스마다 제 사본
    }

    void LocalServerBus::subscribe( string_view topic )
    {
        if ( isValidTopic( topic ) == false )
        {
            SW_LOG_WARNING_ID( "ServerBus.InvalidTopic", "Ignored a bus subscription to an invalid topic '%#'", topic );
            return;
        }
        _pHub->subscribe( _inboxID, topic );
    }

    void LocalServerBus::unsubscribe( string_view topic )
    {
        _pHub->unsubscribe( _inboxID, topic );
    }

    int32 LocalServerBus::pollMessages( vector<ServerBusMessage>& outListMessage )
    {
        return _pHub->takeMessages( _inboxID, outListMessage );
    }
} // namespace sw
