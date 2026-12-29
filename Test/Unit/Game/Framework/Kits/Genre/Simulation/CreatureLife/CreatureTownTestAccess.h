/**
 * @file CreatureTownTestAccess.h
 * @brief 테스트가 `CreatureTown` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureTown.h"

#if defined( SW_SHIPPING )
    #error "CreatureTownTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CreatureTownTestAccess @brief `CreatureTown` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CreatureTownTestAccess
    {
        static bool                setObject( CreatureTown& self, int32 x, int32 y, const hashed_string& object ) { return self.setObject( x, y, object ); }
        static const TownCreature* findCreature( const CreatureTown& self, const hashed_string& speciesID ) { return self.findCreature( speciesID ); }
    };
} // namespace sw
