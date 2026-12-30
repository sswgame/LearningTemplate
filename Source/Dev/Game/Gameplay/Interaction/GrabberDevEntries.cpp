#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/GrabberComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct GrabberDevEntries
     * @brief `GrabberComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct GrabberDevEntries final : DevEntryExtension<GrabberDevEntries, GrabberComponent>
    {
        REFLECT_BODY();

        /** @brief 살아 있는 든 것의 이름입니다. 빈손이면 `none` 입니다. */
        FUNCTION( Watch = "Grab.Held", Tooltip = "Name of the object the target's GrabberComponent holds; none when it holds nothing" )
        string describeHeld() const
        {
            const GameObject* const pHeld = ReflectedMethod<const GameObject*()>::call( getTarget(), "findHeld" );
            return pHeld != nullptr ? string( pHeld->getName().c_str() ) : string( "none" );
        }
    };
} // namespace sw

#include "GrabberDevEntries.cpp.gen.inl"
