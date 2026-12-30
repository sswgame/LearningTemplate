#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Client/Panel/PhoneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kPhoneField{};
        template <>
        constexpr PrivateField<&PhoneComponent::_callCount> kPhoneField<struct CallCount>{};
    } // namespace

    /**
     * @struct PhoneDevEntries
     * @brief `PhoneComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PhoneDevEntries final : DevEntryExtension<PhoneDevEntries, PhoneComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Phone.Calls", Tooltip = "Number of calls answered since begin play" )
        int32 getCallCount() const { return kPhoneField<CallCount>.read( getTarget() ); }
    };
} // namespace sw

#include "PhoneDevEntries.cpp.gen.inl"
