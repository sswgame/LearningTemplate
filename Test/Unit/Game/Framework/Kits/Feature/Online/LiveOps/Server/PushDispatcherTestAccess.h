/**
 * @file PushDispatcherTestAccess.h
 * @brief 테스트가 푸시 발송기의 진행 중 배달 수와 맡긴 일 수를 개발 구성 칸(`PROPERTY( Transient )`)으로 읽는 길입니다. 배포 코드에는 이 형식이 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    struct PushDispatcherTestAccess
    {
        static constexpr const utf8* kDeliveryMapField   = "_mapDelivery";
        static constexpr const utf8* kStoreField         = "_store";
        static constexpr const utf8* kAccountWindowField = "_accountWindow";

        /** @brief 보내는 중이거나 재시도를 기다리는 배달 수입니다. */
        static int32 getInFlightCount( const PushNotificationDispatcher& dispatcher )
        {
            return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<uint64, PushNotificationDispatcher::Delivery>>( dispatcher, kDeliveryMapField ).size() );
        }

        /** @brief 저장소에 맡기고 회수하지 않은 일과 계정 도배 셈의 대기 수를 더한 수입니다. */
        static int32 getPendingJobCount( const PushNotificationDispatcher& dispatcher )
        {
            return test::ReflectedFieldRead::readReference<ServiceStoreTracker>( dispatcher, kStoreField ).getOpenCount() +
                   test::ReflectedFieldRead::readReference<SharedWindowCounter>( dispatcher, kAccountWindowField ).getPendingCount();
        }
    };
} // namespace sw
