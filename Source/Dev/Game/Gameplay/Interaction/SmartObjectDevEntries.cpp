#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSmartObjectField{};
        template <>
        constexpr PrivateField<&SmartObjectComponent::_listClaimant> kSmartObjectField<struct Claimant>{};
        template <>
        constexpr PrivateField<&SmartObjectComponent::_mutex> kSmartObjectField<struct Mutex>{};
    } // namespace

    /**
     * @struct SmartObjectDevEntries
     * @brief `SmartObjectComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SmartObjectDevEntries final : DevEntryExtension<SmartObjectDevEntries, SmartObjectComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "SmartObject.FreeSlots", Tooltip = "Free slots of the smart object on target" )
        int32 countFreeSlots() const
        {
            scoped_lock<mutex> lock{ kSmartObjectField<Mutex>.edit( getTarget() ) };
            return VectorUtil::countBy<&GameObjectHandle::isValid>( kSmartObjectField<Claimant>.read( getTarget() ), false );
        }
    };
} // namespace sw

#include "SmartObjectDevEntries.cpp.gen.inl"
