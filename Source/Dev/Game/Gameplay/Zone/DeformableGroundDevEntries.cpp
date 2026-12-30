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
    } // namespace

    /**
     * @struct DeformableGroundDevEntries
     * @brief `DeformableGroundComponent` 의 감시 값입니다. 파인 칸 수는 검사에만 쓰여 여기서 센다.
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
        FUNCTION( Watch = "DeepGround.RefillSpeed", Tooltip = "Refill speed of the first deep ground component, snowfall included" )
        float32 getCurrentRefillSpeed() const { return getTarget().getCurrentRefillSpeed(); }
    };
} // namespace sw

#include "DeformableGroundDevEntries.cpp.gen.inl"
