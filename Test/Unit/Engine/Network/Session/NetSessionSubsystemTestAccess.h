/**
 * @file NetSessionSubsystemTestAccess.h
 * @brief 테스트가 `NetSessionSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#if defined( SW_SHIPPING )
    #error "NetSessionSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetSessionSubsystemTestAccess @brief `NetSessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSessionSubsystemTestAccess
    {
        static uint32 combineWireContent( uint32 wireVersion, const NetSessionWireContent& wireContent ) { return NetSessionSubsystem::combineWireContent( wireVersion, wireContent ); }
        static bool   tryMakeServerParams( NetSessionSubsystem& self, const ServerConfig& config, NetSessionParams& outParams ) { return self.tryMakeServerParams( config, outParams ); }
        static bool   tryGetServerTick( const NetSessionSubsystem& self, uint64& outTick ) { return self.tryGetServerTick( outTick ); }
    };
} // namespace sw
