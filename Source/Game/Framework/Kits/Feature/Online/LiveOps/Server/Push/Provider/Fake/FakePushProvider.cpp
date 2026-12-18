#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/Fake/FakePushProvider.h"

namespace sw
{
    FakePushProvider::FakePushProvider()
        : _listSent{}
        , _deliveryQueue{}
        , _mapTokenToScript{}
    {
    }

    void FakePushProvider::scriptResult( string_view deviceToken, PushDeliveryStatus status, int32 count, Duration retryAfter )
    {
        Script& script         = _mapTokenToScript[string( deviceToken )];
        script._status         = status;
        script._remainingCount = count;
        script._retryAfter     = retryAfter;
    }

    void FakePushProvider::send( uint64 deliveryID, const string& deviceToken, const string& locale, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        (void)locale;
        (void)now;
        _listSent.push_back( SentRecord{ message, deviceToken, {}, deliveryID } );
        queueResult( deliveryID, deviceToken );
    }

    void FakePushProvider::sendToTopic( uint64 deliveryID, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        (void)now;
        _listSent.push_back( SentRecord{ message, {}, string( topic ), deliveryID } );
        queueResult( deliveryID, string( topic ) );
    }

    void FakePushProvider::queueResult( uint64 deliveryID, const string& scriptKey )
    {
        const auto scriptIt = _mapTokenToScript.find( scriptKey );
        if ( scriptIt == _mapTokenToScript.end() || scriptIt->second._remainingCount <= 0 )
        {
            _deliveryQueue.complete( deliveryID, PushDeliveryStatus::Delivered );
            return;
        }
        Script& script = scriptIt->second;
        --script._remainingCount;
        _deliveryQueue.complete( deliveryID, script._status, script._retryAfter );
    }

    int32 FakePushProvider::pollResults( vector<PushDeliveryResult>& outListResult )
    {
        return _deliveryQueue.pollResults( outListResult );
    }
} // namespace sw
