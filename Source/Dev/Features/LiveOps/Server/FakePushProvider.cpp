#include "pch.h"

#include "Dev/Features/LiveOps/Server/FakePushProvider.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsDevExtension.h"

#include "Foundation/Network/DevOnlineExtension.h"

namespace sw
{
    namespace
    {
        struct FakePushProviderInternal
        {
            static unique_ptr<IPushNotificationProvider> createFakePushProvider()
            {
                return make_unique<FakePushProvider>();
            }

            static constexpr LiveOpsDevExtension kDevExtension{
                { FakePushProvider::kProviderID, &createFakePushProvider }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    // 개발 기능 DLL 이 올라올 때 키트의 확장점에 가짜 종류 이름과 제공자 공장을 건다. 배포는 이 DLL 이 없어 칸이 비고, 제공자 파일의 그 종류는 키트가 "모르는 종류" 로 거절한다.
    // shortcut: 키트가 쥔 가짜 제공자의 가상 표가 이 DLL 에 있어 이 DLL 만 따로 내리면 안 된다, 서버 키트 리로드 순서를 통합에서 확인하고 어긋나면 올린다.
    SW_REGISTER_DEV_ONLINE_EXTENSION( LiveOpsDevExtension, FakePushProviderInternal::kDevExtension );

    FakePushProvider::FakePushProvider()
        : _listSent{}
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
        string topicText( topic );
        queueResult( deliveryID, topicText );
        _listSent.push_back( SentRecord{ message, {}, std::move( topicText ), deliveryID } );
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
} // namespace sw
