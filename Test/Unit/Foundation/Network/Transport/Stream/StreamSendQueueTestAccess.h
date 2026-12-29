/**
 * @file StreamSendQueueTestAccess.h
 * @brief 테스트가 `StreamSendQueue` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"

#include "Foundation/Network/Transport/Stream/StreamConnectionState.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "StreamSendQueueTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 보낼 줄의 개발 구성 칸(`PROPERTY( Transient )`)을 읽는 테스트 창구입니다. */
    struct StreamSendQueueTestAccess
    {
        static constexpr const utf8* kQueuedBytesField = "_queuedBytes";

        static constexpr const utf8* kFreeBufferField = "_listFreeBuffer";

        /** @brief 다시 쓰려고 든 빈 덩이 수입니다. */
        static int32 getSpareChunkCount( const StreamSendQueue& queue )
        {
            return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<SecretBuffer>>( queue, kFreeBufferField ).size() );
        }
        static int32 getQueuedBytes( const StreamSendQueue& self ) { return test::ReflectedFieldRead::read<int32>( self, kQueuedBytesField ); }
    };
} // namespace sw
