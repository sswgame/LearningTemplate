#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/WinchComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWinchField{};
        template <>
        constexpr PrivateField<&WinchComponent::_hookedObjectID> kWinchField<struct HookedObjectID>{};
    } // namespace

    /**
     * @struct WinchDevEntries
     * @brief `WinchComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct WinchDevEntries final : DevEntryExtension<WinchDevEntries, WinchComponent>
    {
        REFLECT_BODY();

        /** @brief 갈고리에 걸린 물건이 있으면 true 입니다. */
        FUNCTION( Watch = "Winch.Hooked", Tooltip = "1 while a body hangs on the hook" )
        bool isHooked() const { return kWinchField<HookedObjectID>.read( getTarget() ) != 0; }
    };
} // namespace sw

#include "WinchDevEntries.cpp.gen.inl"
