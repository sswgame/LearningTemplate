/**
 * @file NetMessageRouterTestAccess.h
 * @brief 테스트가 `NetMessageRouter` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "NetMessageRouterTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`PROPERTY( Transient )` 칸을 읽는다). */
    struct NetMessageRouterTestAccess
    {
        static constexpr const utf8* kDispatchEvent = "dispatchEvent";

        static constexpr const utf8* kHeldField           = "_heldQueue";
        static constexpr const utf8* kMalformedField      = "_malformedCount";
        static constexpr const utf8* kOtherWorldField     = "_otherWorldCount";
        static constexpr const utf8* kOverLimitField      = "_overLimitCount";
        static constexpr const utf8* kDeliveryFailedField = "_deliveryFailedCount";

        /** @brief 보류 중인 메시지 수입니다. */
        static int32 getHeldMessageCount( const NetMessageRouter& router )
        {
            const NetMessageRouter::HeldMessageQueue& heldQueue = test::ReflectedFieldRead::readReference<NetMessageRouter::HeldMessageQueue>( router, kHeldField );
            size_t                                    count     = 0;
            for ( int32 connectionID = 0; connectionID < heldQueue.getConnectionCount(); ++connectionID )
            {
                count += heldQueue.findConnection( connectionID )->size();
            }
            return static_cast<int32>( count );
        }
        /** @brief 처리기가 Malformed 를 반환해 세고 버린 메시지 수입니다. */
        static const DevCounter& getMalformedCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kMalformedField ); }
        /** @brief 다른 월드의 메시지라 처리기에 넘기지 않은 수입니다. */
        static const DevCounter& getOtherWorldCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kOtherWorldField ); }
        /** @brief 서버 수신 상한을 넘어 버린 비신뢰 메시지 수입니다. */
        static const DevCounter& getOverLimitCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kOverLimitField ); }
        /** @brief 보류했다가 시한 · 상한 · 월드 바뀜으로 전하지 못한 메시지 수입니다. */
        static const DevCounter& getDeliveryFailedCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kDeliveryFailedField ); }
        static void              dispatchEvent( NetMessageRouter& self, const NetEndpointEvent& event ) { test::ReflectedMethod<void( const NetEndpointEvent& )>::call( self, kDispatchEvent, event ); }
    };
} // namespace sw
