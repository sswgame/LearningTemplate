/**
 * @file TickRegistryTestAccess.h
 * @brief 테스트가 `TickRegistry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#if defined( SW_SHIPPING )
    #error "TickRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TickRegistryTestAccess @brief `TickRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TickRegistryTestAccess
    {
        static void   setBatchPathEnabled( TickRegistry& self, bool bEnabled ) { self.setBatchPathEnabled( bEnabled ); }
        static bool   hasPrerequisites( const TickRegistry& self ) { return self._prerequisiteCount > 0; }
        static uint32 getStageItemCount( const TickRegistry& self ) { return self.getStageItemCount(); }
    };
} // namespace sw
