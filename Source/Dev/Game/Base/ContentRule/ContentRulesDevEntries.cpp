#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct ContentRulesDevEntries
     * @brief `ContentRulesComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ContentRulesDevEntries final : DevEntryExtension<ContentRulesDevEntries, ContentRulesComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "ContentRules.Value", Tooltip = "Effective value of rule key on the target (-1 when not declared)" )
        int32 readValue( const hashed_string& id ) const
        {
            const ContentRuleDef* const pDef = ReflectedMethod<const ContentRuleDef*( const hashed_string& )>::call( getTarget(), "findRule", id );
            return pDef != nullptr ? getTarget().getEffectiveValue( *pDef ) : ContentRulesComponent::kNotDeclared;
        }
    };
} // namespace sw

#include "ContentRulesDevEntries.cpp.gen.inl"
