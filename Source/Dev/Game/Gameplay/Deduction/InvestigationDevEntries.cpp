#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/InvestigationComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct InvestigationDevEntries
     * @brief `InvestigationComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct InvestigationDevEntries final : DevEntryExtension<InvestigationDevEntries, InvestigationComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Investigation.Location", Tooltip = "Id of the current location" )
        string getLocationText() const { return string( getTarget().getLocation().c_str() ); }
    };
} // namespace sw

#include "InvestigationDevEntries.cpp.gen.inl"
