#include "pch.h"

#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"

namespace sw
{
    LocalServerBus::LocalServerBus( LocalServerBusBroker* pBroker, uint64 serverID )
        : _pBroker{ pBroker }
        , _serverID{ serverID }
        , _subscriberID{ 0 }
        , _subscriberRegistration{ pBroker->registerSubscriber( _subscriberID ) }
        , _sequenceAllocator{}
    {
    }

    LocalServerBus::~LocalServerBus() = default; // 구독자는 구독이 지운다

    void LocalServerBus::publish( string_view topic, const uint8* pData, int32 size )
    {
        if ( validateMessage( topic, pData, size ) == false )
            return;
        const ServerBusMessage message( vector<uint8>( pData, pData + size ), string{ topic }, _serverID, _sequenceAllocator.allocate() );
        (void)_pBroker->deliver( message.getTopic(), [&message]
        { return ServerBusMessage( message ); } ); // 받는 버스마다 제 사본
    }

    void LocalServerBus::subscribe( string_view topic )
    {
        if ( validateSubscription( topic ) == false )
            return;
        _pBroker->subscribe( _subscriberID, topic );
    }

    void LocalServerBus::unsubscribe( string_view topic )
    {
        _pBroker->unsubscribe( _subscriberID, topic );
    }

    int32 LocalServerBus::pollMessages( vector<ServerBusMessage>& outListMessage )
    {
        return _pBroker->takeMessages( _subscriberID, outListMessage );
    }
} // namespace sw
