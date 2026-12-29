/**
 * @file INetMessageHandlerTestAccess.h
 * @brief 테스트가 `INetMessageHandler` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Foundation/Network/Message/INetMessageHandler.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "INetMessageHandlerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct INetMessageHandlerTestAccess @brief `INetMessageHandler` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct INetMessageHandlerTestAccess
    {
        static constexpr const utf8* kHandleMessage = "handleMessage";

        static NetHandleResult handleMessage( INetMessageHandler& self, int32 connectionID, vector_reference<const uint8> bytes )
        {
            return test::ReflectedMethod<NetHandleResult( int32, const uint8*, int32, NetChannelType )>::call( self, kHandleMessage, connectionID, bytes.data(), static_cast<int32>( bytes.size() ), NetChannelType::ReliableOrdered );
        }

        static NetHandleResult handleMessage( INetMessageHandler& self, int32 connectionID, const uint8* pData, int32 size, NetChannelType channel = NetChannelType::ReliableOrdered )
        {
            return test::ReflectedMethod<NetHandleResult( int32, const uint8*, int32, NetChannelType )>::call( self, kHandleMessage, connectionID, pData, size, channel );
        }
    };
} // namespace sw
