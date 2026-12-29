/**
 * @file NetSessionSubsystemTestAccess.h
 * @brief 테스트가 `NetSessionSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "NetSessionSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetSessionSubsystemTestAccess @brief `NetSessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSessionSubsystemTestAccess
    {
        static constexpr const utf8* kCombineWireContent = "combineWireContent";
        static constexpr const utf8* kTryMakeServerParams = "tryMakeServerParams";
        static constexpr const utf8* kTryGetServerTick = "tryGetServerTick";

        static uint32 combineWireContent( uint32 wireVersion, const NetSessionWireContent& wireContent ) { return test::ReflectedMethod<uint32( uint32, const NetSessionWireContent& )>::callStatic<NetSessionSubsystem>( kCombineWireContent, wireVersion, wireContent ); }
        static bool   tryMakeServerParams( NetSessionSubsystem& self, const ServerConfig& config, NetSessionParams& outParams ) { return test::ReflectedMethod<bool( const ServerConfig&, NetSessionParams& )>::call( self, kTryMakeServerParams, config, outParams ); }
        static bool   tryGetServerTick( const NetSessionSubsystem& self, uint64& outTick ) { return test::ReflectedMethod<bool( uint64& )>::call( self, kTryGetServerTick, outTick ); }
    };
} // namespace sw
