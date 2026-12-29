/**
 * @file AbilityTestAccess.h
 * @brief 테스트가 `Ability` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"

#if defined( SW_SHIPPING )
    #error "AbilityTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilityTestAccess @brief `Ability` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilityTestAccess
    {
        static bool               commitAbility( Ability& self ) { return self.commitAbility(); }
        static bool               commitOrCancelAbility( Ability& self ) { return self.commitOrCancelAbility(); }
        static void               endAbility( Ability& self ) { self.endAbility(); }
        static AbilityEffectSpec  makeOutgoingSpec( const Ability& self, const hashed_string& effectID ) { return self.makeOutgoingSpec( effectID ); }
        static ActiveEffectHandle applyEffectSpecToOwner( Ability& self, const AbilityEffectSpec& spec ) { return self.applyEffectSpecToOwner( spec ); }

        template <typename Object, typename... Args>
        static decltype( auto ) waitDelay( Object& self, Args&&... args )
        {
            return self.waitDelay( std::forward<Args>( args )... );
        }
        static uint32 getActiveTaskCount( const Ability& self ) { return self.getActiveTaskCount(); }
    };
} // namespace sw
