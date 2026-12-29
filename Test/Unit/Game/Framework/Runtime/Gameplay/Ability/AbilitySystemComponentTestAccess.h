/**
 * @file AbilitySystemComponentTestAccess.h
 * @brief 테스트가 `AbilitySystemComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#if defined( SW_SHIPPING )
    #error "AbilitySystemComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilitySystemComponentTestAccess @brief `AbilitySystemComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilitySystemComponentTestAccess
    {
        static void              advanceTime( AbilitySystemComponent& self, GameSeconds frameTime ) { self.advanceTime( frameTime ); }
        static AttributeSet*     addAttributeSet( AbilitySystemComponent& self, unique_ptr<AttributeSet> pAttributeSet ) { return self.addAttributeSet( std::move( pAttributeSet ) ); }
        static AttributeSet*     findAttributeSetFor( const AbilitySystemComponent& self, const hashed_string& name ) { return self.findAttributeSetFor( name ); }
        static TagID             getInvulnerableTag() { return AbilitySystemComponent::getInvulnerableTag(); }
        static int32             getActiveEffectStackCount( const AbilitySystemComponent& self, ActiveEffectHandle handle ) { return self.getActiveEffectStackCount( handle ); }
        static bool              isActiveEffect( const AbilitySystemComponent& self, ActiveEffectHandle handle ) { return self.findActiveEffect( handle ) != nullptr; }
        static bool              isAbilityActive( const AbilitySystemComponent& self, AbilitySpecHandle handle )
        {
            const Ability* const pAbility = self.findAbility( handle );
            return pAbility != nullptr && pAbility->isActive();
        }
        static AbilitySpecHandle giveAbility( AbilitySystemComponent& self, unique_ptr<Ability> pAbility, int32 level = 1, int32 inputID = AbilitySpecHandle::kNoInputID ) { return self.giveAbility( std::move( pAbility ), level, inputID ); }
        static bool              clearAbility( AbilitySystemComponent& self, AbilitySpecHandle handle ) { return self.clearAbility( handle ); }
        static void              cancelAbilitiesWithTags( AbilitySystemComponent& self, const TagContainer& tags, const Ability* pIgnore = nullptr ) { self.cancelAbilitiesWithTags( tags, pIgnore ); }
    };
} // namespace sw
