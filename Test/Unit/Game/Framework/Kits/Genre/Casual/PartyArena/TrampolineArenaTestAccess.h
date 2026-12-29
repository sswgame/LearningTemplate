/**
 * @file TrampolineArenaTestAccess.h
 * @brief 테스트가 `TrampolineArena` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"

#if defined( SW_SHIPPING )
    #error "TrampolineArenaTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TrampolineArenaTestAccess @brief `TrampolineArena` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TrampolineArenaTestAccess
    {
        static float32 computeBounceHeight( const TrampolineArena& self, int32 combo ) { return self.computeBounceHeight( combo ); }
        static void    step( TrampolineArena& self ) { self.step(); }
    };
} // namespace sw
