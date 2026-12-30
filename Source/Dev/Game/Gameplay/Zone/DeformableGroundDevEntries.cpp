#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Zone/DeformableGroundComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kDeformableGroundField{};
        template <>
        constexpr PrivateField<&DeformableGroundComponent::_listCellDepth> kDeformableGroundField<struct CellDepth>{};
        template <>
        constexpr PrivateField<&DeformableGroundComponent::_currentRefillSpeed> kDeformableGroundField<struct CurrentRefillSpeed>{};
    } // namespace

    /**
     * @struct DeformableGroundDevEntries
     * @brief `DeformableGroundComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct DeformableGroundDevEntries final : DevEntryExtension<DeformableGroundDevEntries, DeformableGroundComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 파인 칸 수입니다. */
        FUNCTION( Watch = "DeepGround.CarvedCellCount", Tooltip = "Cells of the first deep ground component that are dug now" )
        uint32 countCarvedCells() const
        {
            uint32 count = 0;
            for ( const uint8 cellDepth : kDeformableGroundField<CellDepth>.read( getTarget() ) )
            {
                count += cellDepth > 0 ? 1u : 0u;
            }
            return count;
        }
        /** @brief 마지막 틱에 쓴 되메움 속도(m/s, 강설 몫 포함)입니다. */
        FUNCTION( Watch = "DeepGround.RefillSpeed", Tooltip = "Refill speed of the first deep ground component, snowfall included" )
        float32 getCurrentRefillSpeed() const { return kDeformableGroundField<CurrentRefillSpeed>.read( getTarget() ); }
    };
} // namespace sw

#include "DeformableGroundDevEntries.cpp.gen.inl"
