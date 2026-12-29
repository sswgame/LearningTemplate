/**
 * @file AbilityTestAccess.h
 * @brief 테스트가 `Ability` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AbilityTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilityTestAccess @brief `Ability` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilityTestAccess
    {
        static constexpr const utf8* kCommitAbility = "commitAbility";
        static constexpr const utf8* kCommitOrCancelAbility = "commitOrCancelAbility";
        static constexpr const utf8* kEndAbility = "endAbility";
        static constexpr const utf8* kMakeOutgoingSpec = "makeOutgoingSpec";
        static constexpr const utf8* kApplyEffectSpecToOwner = "applyEffectSpecToOwner";
        static constexpr const utf8* kWaitDelay = "waitDelay";
        static constexpr const utf8* kGetActiveTaskCount = "getActiveTaskCount";

        static bool               commitAbility( Ability& self ) { return test::ReflectedMethod<bool()>::call( self, kCommitAbility ); }
        static bool               commitOrCancelAbility( Ability& self ) { return test::ReflectedMethod<bool()>::call( self, kCommitOrCancelAbility ); }
        static void               endAbility( Ability& self ) { test::ReflectedMethod<void()>::call( self, kEndAbility ); }
        static AbilityEffectSpec  makeOutgoingSpec( const Ability& self, const hashed_string& effectID ) { return test::ReflectedMethod<AbilityEffectSpec( const hashed_string& )>::call( self, kMakeOutgoingSpec, effectID ); }
        static ActiveEffectHandle applyEffectSpecToOwner( Ability& self, const AbilityEffectSpec& spec ) { return test::ReflectedMethod<ActiveEffectHandle( const AbilityEffectSpec& )>::call( self, kApplyEffectSpecToOwner, spec ); }

        template <typename Object, typename... Args>
        static decltype( auto ) waitDelay( Object& self, Args&&... args )
        {
            return test::ReflectedMethod<AbilityTask*( Duration, const Delegate<void()>& )>::call( self, kWaitDelay, std::forward<Args>( args )... );
        }
        static uint32 getActiveTaskCount( const Ability& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetActiveTaskCount ); }
    };
} // namespace sw
