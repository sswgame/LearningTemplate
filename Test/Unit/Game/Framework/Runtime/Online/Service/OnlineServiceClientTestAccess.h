/**
 * @file OnlineServiceClientTestAccess.h
 * @brief 테스트가 `OnlineServiceClient` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "OnlineServiceClientTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct OnlineServiceClientTestAccess @brief `OnlineServiceClient` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OnlineServiceClientTestAccess
    {
        static constexpr const utf8* kConnectionField = "_connection";
        static constexpr const utf8* kCancelRequests = "cancelRequests";

        static StreamConnectionHandle getConnection( const OnlineServiceClient& self ) { return test::ReflectedFieldRead::readReference<StreamConnectionHandle>( self, kConnectionField ); }
        static void                   cancelRequests( OnlineServiceClient& self, uint16 methodRange ) { test::ReflectedMethod<void( uint16 )>::call( self, kCancelRequests, methodRange ); }
    };
} // namespace sw
