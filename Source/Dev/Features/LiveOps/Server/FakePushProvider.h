/**
 * @file FakePushProvider.h
 * @brief 가짜 푸시 제공자입니다. 보낸 것을 기록하고, 토큰(토픽 발송은 토픽 이름)마다 정해 둔 결과를 다음 `pollResults` 에 돌려줍니다. 기본 결과는 Delivered 이며 테스트와 개발 서버에서 씁니다.
 * @details 개발 기능 DLL(`DevFeature_Server_LiveOps`)에만 있다 — 배포는 이 코드를 짓지 않는다. 키트에는 `LiveOpsDevExtension` 칸만 있고 이 DLL 이 값을 건다.
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/IPushNotificationProvider.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FakePushProvider
     * @brief id 가 "fake" 인 가짜 제공자입니다.
     */
    REFLECT( DevReflect )
    class FakePushProvider final : public IPushNotificationProvider
    {
    public:
        REFLECT_BODY( DevReflect );
        struct SentRecord
        {
            PushNotificationMessage _message{};
            string                  _deviceToken{}; ///< 토픽 발송이면 비어 있다
            string                  _topic{};       ///< 기기 발송이면 비어 있다
            uint64                  _deliveryID{ 0 };
        };

        static constexpr const utf8* kProviderID = "fake"; ///< 제공자 id 이자 제공자 파일의 `type`(`LiveOpsDevExtension::_fake`)

        FakePushProvider();

        string_view getProviderID() const override { return kProviderID; }
        void        send( uint64 deliveryID, const string& deviceToken, const string& locale, const PushNotificationMessage& message, UnixMilliseconds now ) override;
        bool        supportsTopics() const override { return true; }
        void        sendToTopic( uint64 deliveryID, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now ) override;

    public:
        struct Script
        {
            Duration           _retryAfter{};
            int32              _remainingCount{ 0 };
            PushDeliveryStatus _status{ PushDeliveryStatus::Delivered };
        };

    private:
        /** @brief 정해 둔 결과를 한 번 소비해 다음 `pollResults` 에 올립니다. */
        void queueResult( uint64 deliveryID, const string& scriptKey );

    private:
        PROPERTY( NoSave )
        vector<SentRecord> _listSent;
        PROPERTY( NoSave )
        unordered_map<string, Script> _mapTokenToScript;
    };
} // namespace sw
