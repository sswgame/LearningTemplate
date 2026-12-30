#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Survival/BodyPartAimComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct BodyPartAimDevEntries
     * @brief `BodyPartAimComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct BodyPartAimDevEntries final : DevEntryExtension<BodyPartAimDevEntries, BodyPartAimComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Aim.Part", Tooltip = "Picked part: 0 torso, 1 head, 2 legs" )
        int32 getPartIndex() const { return static_cast<int32>( getTarget().getPart() ); }
    };
} // namespace sw

#include "BodyPartAimDevEntries.cpp.gen.inl"
