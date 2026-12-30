#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Samples/Hub/Client/CommerceKioskComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct CommerceKioskDevEntries
     * @brief `CommerceKioskComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CommerceKioskDevEntries final : DevEntryExtension<CommerceKioskDevEntries, CommerceKioskComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Commerce.PanelOpen", Tooltip = "Whether a commerce panel screen is open" )
        bool isPanelOpen() const { return getTarget().hasOpenScreen(); }
    };
} // namespace sw

#include "CommerceKioskDevEntries.cpp.gen.inl"
