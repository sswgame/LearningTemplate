#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/FeatureDemo/MedievalDemoComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMedievalField{};
        template <>
        constexpr PrivateField<&MedievalDemoComponent::_stamina> kMedievalField<struct Stamina>{};
        template <>
        constexpr PrivateField<&MedievalDemoComponent::_moveRunner> kMedievalField<struct MoveRunner>{};
    } // namespace

    /**
     * @struct MedievalDemoDevEntries
     * @brief `MedievalDemoComponent` 의 감시 값 가운데 함수로 올리는 것입니다. 칸 그대로인 감시 값은 그 형식의 `PROPERTY( Watch )` 다.
     */
    REFLECT()
    struct MedievalDemoDevEntries final : DevEntryExtension<MedievalDemoDevEntries, MedievalDemoComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Med.Stamina", Tooltip = "Stamina left" )
        int32 getStamina() const { return static_cast<int32>( kMedievalField<Stamina>.read( getTarget() ).getValue() ); }
        FUNCTION( Watch = "Med.ComboCancels", Tooltip = "Moves chained into the recovery of the previous one" )
        int32 getComboCancels() const { return kMedievalField<MoveRunner>.read( getTarget() ).getCancelCount(); }
    };
} // namespace sw

#include "MedievalDemoDevEntries.cpp.gen.inl"
