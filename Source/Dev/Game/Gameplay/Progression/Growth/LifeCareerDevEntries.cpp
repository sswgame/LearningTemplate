#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeCareerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kLifeCareerField{};
        template <>
        constexpr PrivateField<&LifeCareerComponent::_generation> kLifeCareerField<struct Generation>{};
        template <>
        constexpr PrivateField<&LifeCareerComponent::_ageDays> kLifeCareerField<struct AgeDays>{};
        template <>
        constexpr PrivateField<&LifeCareerComponent::_performance> kLifeCareerField<struct Performance>{};
        template <>
        constexpr PrivateField<&LifeCareerComponent::_earned> kLifeCareerField<struct Earned>{};
    } // namespace

    /**
     * @struct LifeCareerDevEntries
     * @brief `LifeCareerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct LifeCareerDevEntries final : DevEntryExtension<LifeCareerDevEntries, LifeCareerComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Career.Generation", Tooltip = "Generation of the family line, from 1" )
        int32 getGeneration() const { return kLifeCareerField<Generation>.read( getTarget() ); }
        FUNCTION( Watch = "Career.AgeDays", Tooltip = "Days lived" )
        int32 getAgeDays() const { return kLifeCareerField<AgeDays>.read( getTarget() ); }
        FUNCTION( Watch = "Career.Performance", Tooltip = "Performance towards the next level (0..100)" )
        int32 getPerformance() const { return kLifeCareerField<Performance>.read( getTarget() ); }
        FUNCTION( Watch = "Career.Earned", Tooltip = "Money earned by shifts" )
        int32 getEarned() const { return kLifeCareerField<Earned>.read( getTarget() ); }
    };
} // namespace sw

#include "LifeCareerDevEntries.cpp.gen.inl"
