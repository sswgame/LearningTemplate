/**
 * @file AbilityClassRegistryTestAccess.h
 * @brief 테스트가 `AbilityClassRegistry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AbilityClassRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilityClassRegistryTestAccess @brief `AbilityClassRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilityClassRegistryTestAccess
    {
        static constexpr const utf8* kRegisterAbilityFactory = "registerAbilityFactory";

        static Subscription registerAbilityClass( AbilityClassRegistry& self, const hashed_string& className, AbilityFactoryFunction factory ) { return test::ReflectedMethod<Subscription( const hashed_string&, AbilityFactoryFunction )>::call( self, kRegisterAbilityFactory, className, factory ); }
    };
} // namespace sw
