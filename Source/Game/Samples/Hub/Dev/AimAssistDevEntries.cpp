#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/AimAssistComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAimAssistField{};
        template <>
        constexpr PrivateField<&AimAssistComponent::_aimError> kAimAssistField<struct AimError>{};
    } // namespace

    /**
     * @struct AimAssistDevEntries
     * @brief `AimAssistComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AimAssistDevEntries final : DevEntryExtension<AimAssistDevEntries, AimAssistComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "AimAssist.AimError", Tooltip = "Radians between the view and the held target (-1 without a target)" )
        float32 getAimError() const { return kAimAssistField<AimError>.read( getTarget() ); }
    };
} // namespace sw

#include "AimAssistDevEntries.cpp.gen.inl"
