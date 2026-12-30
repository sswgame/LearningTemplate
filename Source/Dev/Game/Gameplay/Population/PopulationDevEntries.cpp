#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kPopulationField{};
        template <>
        constexpr PrivateField<&PopulationComponent::_listCrowd> kPopulationField<struct Crowd>{};
        template <>
        constexpr PrivateField<&PopulationComponent::_listTraffic> kPopulationField<struct Traffic>{};
    } // namespace

    /**
     * @struct PopulationDevEntries
     * @brief `PopulationComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PopulationDevEntries final : DevEntryExtension<PopulationDevEntries, PopulationComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Population.Crowd", Tooltip = "Pedestrians the Population component on target keeps now" )
        int32 getCrowdCount() const { return static_cast<int32>( kPopulationField<Crowd>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Population.Traffic", Tooltip = "Traffic cars the Population component on target keeps now" )
        int32 getTrafficCount() const { return static_cast<int32>( kPopulationField<Traffic>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "PopulationDevEntries.cpp.gen.inl"
