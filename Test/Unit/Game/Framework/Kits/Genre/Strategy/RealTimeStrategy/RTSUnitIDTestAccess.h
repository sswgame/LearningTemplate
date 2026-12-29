/**
 * @file RTSUnitIDTestAccess.h
 * @brief 테스트가 `RTSUnitID` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSUnitID.h"

#if defined( SW_SHIPPING )
    #error "RTSUnitIDTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RTSUnitIDTestAccess @brief `RTSUnitID` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RTSUnitIDTestAccess
    {
        /** @brief 명령 · 상태 바이트에 싣는 `(generation << 32) | index` 입니다. */
        static uint64 getPacked( const RTSUnitID& self ) { return SlotHandle::make( self.index(), self.generation() ).getPacked(); }
    };
} // namespace sw
