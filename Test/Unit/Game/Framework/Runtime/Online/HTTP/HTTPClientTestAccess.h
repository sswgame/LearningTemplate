/**
 * @file HTTPClientTestAccess.h
 * @brief HTTP 클라이언트 안을 보는 테스트 창구입니다. 연결 표 `_mapSession` 과 잠금 `_mutex` 를 `PROPERTY( Transient )` 개발 구성 칸으로 읽고, 끝나지 않은 요청 수는 개발 메서드 `countPendingLocked` 로 부릅니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"

#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "HTTPClientTestAccess.h is test-only"
#endif

namespace sw
{
    struct HTTPClientTestAccess
    {
        static constexpr const utf8* kMutexField            = "_mutex";
        static constexpr const utf8* kMapSessionField       = "_mapSession";
        static constexpr const utf8* kCountPendingLockedFun = "countPendingLocked";

        /** @brief 끝나지 않은 요청 수(기다리는 것 + 날아가는 것)입니다. */
        static int32 getPendingCount( HTTPClient& client )
        {
            ScopedLock<mutex> lock{ test::ReflectedFieldRead::edit<mutex>( client, kMutexField ) };
            return test::ReflectedMethod<int32()>::call( client, kCountPendingLockedFun );
        }

        /** @brief 열려 있는 연결의 수입니다. */
        static int32 getSessionCount( HTTPClient& client )
        {
            ScopedLock<mutex> lock{ test::ReflectedFieldRead::edit<mutex>( client, kMutexField ) };
            return static_cast<int32>( test::ReflectedFieldRead::edit<unordered_map<uint64, unique_ptr<HTTPClient::Session>>>( client, kMapSessionField ).size() );
        }
    };
} // namespace sw
