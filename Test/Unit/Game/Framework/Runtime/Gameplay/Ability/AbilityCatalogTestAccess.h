/**
 * @file AbilityCatalogTestAccess.h
 * @brief 테스트가 `AbilityCatalog` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AbilityCatalogTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilityCatalogTestAccess @brief `AbilityCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilityCatalogTestAccess
    {
        static constexpr const utf8* kAddEffect = "addEffect";
        static constexpr const utf8* kAddAbility = "addAbility";
        static constexpr const utf8* kAddAbilitySet = "addAbilitySet";
        static constexpr const utf8* kAddCue = "addCue";

        static expected<shared_ptr<const AbilityEffectDef>> addEffect( AbilityCatalog& self, const AbilityEffectDef& def ) { return test::ReflectedMethod<expected<shared_ptr<const AbilityEffectDef>>( const AbilityEffectDef& )>::call( self, kAddEffect, def ); }
        static expected<int32>                              addAbility( AbilityCatalog& self, const AbilityDef& def ) { return test::ReflectedMethod<expected<int32>( const AbilityDef& )>::call( self, kAddAbility, def ); }
        static expected<int32>                              addAbilitySet( AbilityCatalog& self, const AbilitySetDef& def ) { return test::ReflectedMethod<expected<int32>( const AbilitySetDef& )>::call( self, kAddAbilitySet, def ); }
        static expected<int32>                              addCue( AbilityCatalog& self, const AbilityCueDef& def ) { return test::ReflectedMethod<expected<int32>( const AbilityCueDef& )>::call( self, kAddCue, def ); }
    };
} // namespace sw
