#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Survival/CombatBuildComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCombatBuildField{};
        template <>
        constexpr PrivateField<&CombatBuildComponent::_buildCount> kCombatBuildField<struct BuildCount>{};
    } // namespace

    /**
     * @struct CombatBuildDevEntries
     * @brief `CombatBuildComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CombatBuildDevEntries final : DevEntryExtension<CombatBuildDevEntries, CombatBuildComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Build.Count", Tooltip = "Barricades built or repaired at once" )
        int32 getBuildCount() const { return kCombatBuildField<BuildCount>.read( getTarget() ); }
    };
} // namespace sw

#include "CombatBuildDevEntries.cpp.gen.inl"
