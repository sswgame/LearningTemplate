#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Survival/LockpickComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kLockpickField{};
        template <>
        constexpr PrivateField<&LockpickComponent::_state> kLockpickField<struct State>{};
    } // namespace

    /**
     * @struct LockpickDevEntries
     * @brief `LockpickComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct LockpickDevEntries final : DevEntryExtension<LockpickDevEntries, LockpickComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Lock.Open", Tooltip = "1 once the lock is picked" )
        int32 isOpen() const { return kLockpickField<State>.read( getTarget() )._bOpen == SW_TRUE ? 1 : 0; }
        FUNCTION( Watch = "Lock.Wear", Tooltip = "Attempts the current pick has taken" )
        int32 getWear() const { return kLockpickField<State>.read( getTarget() )._wear; }
    };
} // namespace sw

#include "LockpickDevEntries.cpp.gen.inl"
