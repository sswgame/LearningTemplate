#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Client/View/RadioComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRadioField{};
        template <>
        constexpr PrivateField<&RadioComponent::_station> kRadioField<struct Station>{};
    } // namespace

    /**
     * @struct RadioDevEntries
     * @brief `RadioComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct RadioDevEntries final : DevEntryExtension<RadioDevEntries, RadioComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Radio.Station", Tooltip = "0 off, otherwise the station number" )
        int32 getStation() const { return kRadioField<Station>.read( getTarget() ); }
    };
} // namespace sw

#include "RadioDevEntries.cpp.gen.inl"
