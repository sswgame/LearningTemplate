/**
 * @file AbilityCatalogTestAccess.h
 * @brief 테스트가 `AbilityCatalog` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#if defined( SW_SHIPPING )
    #error "AbilityCatalogTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AbilityCatalogTestAccess @brief `AbilityCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AbilityCatalogTestAccess
    {
        static expected<shared_ptr<const AbilityEffectDef>> addEffect( AbilityCatalog& self, const AbilityEffectDef& def ) { return self.addEffect( def ); }
        static expected<int32>                              addAbility( AbilityCatalog& self, const AbilityDef& def ) { return self.addAbility( def ); }
        static expected<int32>                              addAbilitySet( AbilityCatalog& self, const AbilitySetDef& def ) { return self.addAbilitySet( def ); }
        static expected<int32>                              addCue( AbilityCatalog& self, const AbilityCueDef& def ) { return self.addCue( def ); }
    };
} // namespace sw
