/**
 * @file PushNotificationDispatcherTestAccess.h
 * @brief 푸시 발송기 안을 보는 테스트 창구입니다. `PROPERTY( NoSave )` 개발 구성 칸(`_stats` · `_mapDelivery` · `_store` · `_accountWindow`)을 읽습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "PushNotificationDispatcherTestAccess.h is test-only"
#endif

namespace sw
{
    struct PushNotificationDispatcherTestAccess
    {
        static constexpr const utf8* kNotifyTopic = "notifyTopic";
        static constexpr const utf8* kDeleteAccount = "deleteAccount";

        static constexpr const utf8* kStatsField         = "_stats";
        static constexpr const utf8* kDeliveryField      = "_mapDelivery";
        static constexpr const utf8* kStoreField         = "_store";
        static constexpr const utf8* kAccountWindowField = "_accountWindow";

        static const PushDispatcherStats& getStats( const PushNotificationDispatcher& dispatcher ) { return test::ReflectedFieldRead::readReference<PushDispatcherStats>( dispatcher, kStatsField ); }
        /** @brief 보냈고 아직 끝나지 않은(재시도를 기다리는 것 포함) 배달 수입니다. */
        static int32 getInFlightCount( const PushNotificationDispatcher& dispatcher )
        {
            return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<uint64, PushNotificationDispatcher::Delivery>>( dispatcher, kDeliveryField ).size() );
        }
        /** @brief 저장소에 맡겨 두고 끝나지 않은 일과 계정 도배 셈을 기다리는 일의 합입니다. */
        static int32 getPendingJobCount( const PushNotificationDispatcher& dispatcher )
        {
            return test::ReflectedFieldRead::readReference<ServiceStoreTracker>( dispatcher, kStoreField ).getOpenCount() + test::ReflectedFieldRead::readReference<SharedWindowCounter>( dispatcher, kAccountWindowField ).getPendingCount();
        }
        static int32              notifyTopic( PushNotificationDispatcher& self, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now ) { return test::ReflectedMethod<int32( string_view, const PushNotificationMessage&, UnixMilliseconds )>::call( self, kNotifyTopic, topic, message, now ); }
        static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) { return test::ReflectedMethod<ServiceStoreResult( IServiceStoreConnection&, AccountID, UnixMilliseconds )>::callStatic<PushNotificationDispatcher>( kDeleteAccount, connection, accountID, now ); }
    };
} // namespace sw
