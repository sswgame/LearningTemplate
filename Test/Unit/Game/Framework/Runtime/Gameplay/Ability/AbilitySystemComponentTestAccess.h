/**
 * @file AbilitySystemComponentTestAccess.h
 * @brief 테스트가 `AbilitySystemComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AbilitySystemComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilitySystemComponentTestAccess @brief `AbilitySystemComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilitySystemComponentTestAccess
    {
        static constexpr const utf8* kAddAttributeSet = "addAttributeSet";
        static constexpr const utf8* kFindActiveEffect = "findActiveEffect";
        static constexpr const utf8* kAdvanceTime = "advanceTime";
        static constexpr const utf8* kFindAttributeSetFor = "findAttributeSetFor";
        static constexpr const utf8* kGetInvulnerableTag = "getInvulnerableTag";
        static constexpr const utf8* kGetActiveEffectStackCount = "getActiveEffectStackCount";
        static constexpr const utf8* kGiveAbility = "giveAbility";
        static constexpr const utf8* kClearAbility = "clearAbility";
        static constexpr const utf8* kCancelAbilitiesWithTags = "cancelAbilitiesWithTags";

        static void              advanceTime( AbilitySystemComponent& self, GameSeconds frameTime ) { test::ReflectedMethod<void( GameSeconds )>::call( self, kAdvanceTime, frameTime ); }
        static AttributeSet*     addAttributeSet( AbilitySystemComponent& self, unique_ptr<AttributeSet> pAttributeSet ) { return test::ReflectedMethod<AttributeSet*( unique_ptr<AttributeSet> )>::call( self, kAddAttributeSet, std::move( pAttributeSet ) ); }
        static AttributeSet*     findAttributeSetFor( const AbilitySystemComponent& self, const hashed_string& name ) { return test::ReflectedMethod<AttributeSet*( const hashed_string& )>::call( self, kFindAttributeSetFor, name ); }
        static TagID             getInvulnerableTag() { return test::ReflectedMethod<TagID()>::callStatic<AbilitySystemComponent>( kGetInvulnerableTag ); }
        static int32             getActiveEffectStackCount( const AbilitySystemComponent& self, ActiveEffectHandle handle ) { return test::ReflectedMethod<int32( ActiveEffectHandle )>::call( self, kGetActiveEffectStackCount, handle ); }
        static bool              isActiveEffect( const AbilitySystemComponent& self, ActiveEffectHandle handle ) { return test::ReflectedMethod<const ActiveEffect*( ActiveEffectHandle )>::call( self, kFindActiveEffect, handle ) != nullptr; }
        static bool              isAbilityActive( const AbilitySystemComponent& self, AbilitySpecHandle handle )
        {
            const Ability* const pAbility = self.findAbility( handle );
            return pAbility != nullptr && pAbility->isActive();
        }
        static AbilitySpecHandle giveAbility( AbilitySystemComponent& self, unique_ptr<Ability> pAbility, int32 level = 1, int32 inputID = AbilitySpecHandle::kNoInputID ) { return test::ReflectedMethod<AbilitySpecHandle( unique_ptr<Ability>&&, int32, int32 )>::call( self, kGiveAbility, std::move( pAbility ), level, inputID ); }
        static bool              clearAbility( AbilitySystemComponent& self, AbilitySpecHandle handle ) { return test::ReflectedMethod<bool( AbilitySpecHandle )>::call( self, kClearAbility, handle ); }
        static void              cancelAbilitiesWithTags( AbilitySystemComponent& self, const TagContainer& tags, const Ability* pIgnore = nullptr ) { test::ReflectedMethod<void( const TagContainer&, const Ability* )>::call( self, kCancelAbilitiesWithTags, tags, pIgnore ); }
    };
} // namespace sw
