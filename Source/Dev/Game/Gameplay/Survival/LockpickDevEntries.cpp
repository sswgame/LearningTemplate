#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Survival/LockpickComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct LockpickDevEntries
     * @brief `LockpickComponent` 의 감시 값입니다. 값은 그 형식의 공개 함수가 낸다.
     */
    REFLECT()
    struct LockpickDevEntries final : DevEntryExtension<LockpickDevEntries, LockpickComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Lock.Open", Tooltip = "1 once the lock is picked" )
        int32 isOpen() const { return getTarget().isOpen() ? 1 : 0; }
        FUNCTION( Watch = "Lock.Wear", Tooltip = "Attempts the current pick has taken" )
        int32 getWear() const { return getTarget().getWear(); }
    };
} // namespace sw

#include "LockpickDevEntries.cpp.gen.inl"
