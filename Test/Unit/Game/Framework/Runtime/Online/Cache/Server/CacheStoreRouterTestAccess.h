/**
 * @file CacheStoreRouterTestAccess.h
 * @brief 테스트가 `CacheStoreRouter` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "CacheStoreRouterTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CacheStoreRouterTestAccess @brief `CacheStoreRouter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CacheStoreRouterTestAccess
    {
        static constexpr const utf8* kRepliesField = "_replies";

        static int32 getPendingCount( const CacheStoreRouter& self ) { return test::ReflectedFieldRead::readReference<PendingRequestTable<uint64, CacheReply>>( self, kRepliesField ).getOpenCount(); }
    };
} // namespace sw
