#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHousingPlotField{};
        template <>
        constexpr PrivateField<&HousingPlotComponent::_furnitureState> kHousingPlotField<struct FurnitureState>{};
        template <>
        constexpr PrivateField<&HousingPlotComponent::_lastUse> kHousingPlotField<struct LastUse>{};
        template <>
        constexpr PrivateField<&HousingPlotComponent::_ghostCheck> kHousingPlotField<struct GhostCheck>{};
    } // namespace

    /**
     * @struct HousingPlotDevEntries
     * @brief `HousingPlotComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HousingPlotDevEntries final : DevEntryExtension<HousingPlotDevEntries, HousingPlotComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Housing.VisitCount", Tooltip = "Visits counted on the target housing plot" )
        int32 getVisitCount() const { return getTarget().getLayout().getVisitCount(); }
        FUNCTION( Watch = "Housing.PlotSizeX", Tooltip = "Cells of the target housing plot along X, expansions included" )
        int32 getPlotSizeX() const { return getTarget().getLayout().getSizeX(); }
        FUNCTION( Watch = "Housing.PlotSizeZ", Tooltip = "Cells of the target housing plot along Z, expansions included" )
        int32 getPlotSizeZ() const { return getTarget().getLayout().getSizeZ(); }
        /** @brief 지금 사는 입주 NPC 수입니다. */
        FUNCTION( Watch = "Housing.ResidentCount", Tooltip = "Residents living on the target housing plot" )
        uint32 getResidentCount() const
        {
            vector<const HousingResidentDef*> listResident;
            ReflectedMethod<void( vector<const HousingResidentDef*>& )>::call( getTarget(), "computeResidents", listResident );
            return static_cast<uint32>( listResident.size() );
        }
        /** @brief 켜 둔 조명 수입니다. */
        FUNCTION( Watch = "Housing.LitCount", Tooltip = "Lights switched on on the target housing plot" )
        uint32 getLitCount() const
        {
            return static_cast<uint32>( ContainerUtil::countIf( getTarget().getLayout().getPlacements(), []( const HousingPlacement& placement )
            { return placement._bSwitchedOn; } ) );
        }
        FUNCTION( Watch = "Housing.SeatPlacement", Tooltip = "Placement id of the seat in use on the target housing plot (0 none)" )
        uint32 getSeatPlacement() const { return kHousingPlotField<FurnitureState>.read( getTarget() ).getSeatPlacement(); }
        FUNCTION( Watch = "Housing.StoredItemCount", Tooltip = "Items held by the storage furniture of the target housing plot" )
        int32 getStoredItemCount() const { return kHousingPlotField<FurnitureState>.read( getTarget() ).getStoredItemCount(); }
        FUNCTION( Watch = "Housing.LastUse", Tooltip = "Result of the target housing plot's last furniture use" )
        HousingUseResult getLastUse() const { return kHousingPlotField<LastUse>.read( getTarget() ); }
        FUNCTION( Watch = "Housing.PlacementCount", Tooltip = "Placements on the target housing plot" )
        uint32 getPlacementCount() const { return static_cast<uint32>( getTarget().getLayout().getPlacements().size() ); }
        FUNCTION( Watch = "Housing.DecorScore", Tooltip = "Sum of the decor values of the parts placed on the target housing plot" )
        int32 getDecorScore() const { return getTarget().getLayout().computeDecorScore(); }
        FUNCTION( Watch = "Housing.RoomCount", Tooltip = "Rooms closed by walls on the target housing plot" )
        uint32 getRoomCount() const
        {
            vector<HousingLayout::Room> listRoom;
            getTarget().getLayout().computeRooms( listRoom );
            return static_cast<uint32>( listRoom.size() );
        }
        FUNCTION( Watch = "Housing.BedroomCount", Tooltip = "Closed rooms with a bed on the target housing plot" )
        uint32 getBedroomCount() const
        {
            vector<HousingLayout::Room> listRoom;
            getTarget().getLayout().computeRooms( listRoom );
            return static_cast<uint32>( ContainerUtil::countIf( listRoom, []( const HousingLayout::Room& room )
            { return room.hasFunction( HousingFurnitureFunction::Bed ); } ) );
        }
        FUNCTION( Watch = "Housing.BestRoomDecor", Tooltip = "Highest decor score of a closed room on the target housing plot" )
        int32 getBestRoomDecor() const
        {
            vector<HousingLayout::Room> listRoom;
            getTarget().getLayout().computeRooms( listRoom );
            int32 best = 0;
            for ( const HousingLayout::Room& room : listRoom )
            {
                best = MathUtil::max( best, room._decor );
            }
            return best;
        }
        /** @brief 고스트가 서 있고 놓을 수 있는 자리면 true 입니다. */
        FUNCTION( Watch = "Housing.GhostPlaceable", Tooltip = "1 when the target housing plot's ghost stands where the part can go" )
        bool isGhostPlaceable() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bGhostShown" ) && kHousingPlotField<GhostCheck>.read( getTarget() )._result == HousingPlaceResult::Ok; }
        FUNCTION( Watch = "Housing.LandBound", Tooltip = "1 when the target housing plot claimed its cells on the shared land" )
        bool hasClaimedLand() const { return getTarget().getLayout().hasClaimedLand(); }
    };
} // namespace sw

#include "HousingPlotDevEntries.cpp.gen.inl"
