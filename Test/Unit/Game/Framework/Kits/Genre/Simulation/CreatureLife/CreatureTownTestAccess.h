/**
 * @file CreatureTownTestAccess.h
 * @brief 테스트가 `CreatureTown` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureTown.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CreatureTownTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CreatureTownTestAccess @brief `CreatureTown` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CreatureTownTestAccess
    {
        static constexpr const utf8* kSetObject = "setObject";
        static constexpr const utf8* kFindCreature = "findCreature";

        static bool                setObject( CreatureTown& self, int32 x, int32 y, const hashed_string& object ) { return test::ReflectedMethod<bool( int32, int32, const hashed_string& )>::call( self, kSetObject, x, y, object ); }
        static const TownCreature* findCreature( const CreatureTown& self, const hashed_string& speciesID ) { return test::ReflectedMethod<const TownCreature*( const hashed_string& )>::call( self, kFindCreature, speciesID ); }
    };
} // namespace sw
