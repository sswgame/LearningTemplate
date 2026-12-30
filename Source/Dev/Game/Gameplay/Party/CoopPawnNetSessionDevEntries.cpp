#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopPawnNetSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCoopPawnNetSessionField{};
        template <>
        constexpr PrivateField<&CoopPawnNetSessionComponent::_listPickup> kCoopPawnNetSessionField<struct Pickup>{};
    } // namespace

    /**
     * @struct CoopPawnNetSessionDevEntries
     * @brief `CoopPawnNetSessionComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CoopPawnNetSessionDevEntries final : DevEntryExtension<CoopPawnNetSessionDevEntries, CoopPawnNetSessionComponent>
    {
        REFLECT_BODY();

        /** @brief 클라이언트: 서버에서 사라져 이 월드에서 감춘 씬 픽업 수입니다. */
        FUNCTION( Watch = "Coop.HiddenPickupCount", Tooltip = "Scene pickups hidden on this client because the server no longer has them" )
        int32 getHiddenPickupCount() const
        {
            int32 count = 0;
            for ( const auto& pickup : kCoopPawnNetSessionField<Pickup>.read( getTarget() ) )
            {
                count += pickup._bHidden == SW_TRUE ? 1 : 0;
            }
            return count;
        }
    };
} // namespace sw

#include "CoopPawnNetSessionDevEntries.cpp.gen.inl"
